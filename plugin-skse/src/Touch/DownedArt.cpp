#include "Touch/DownedArt.h"

#include "LodestoneGuard.h"

#include "Touch/Downed.h"

#include "REL/Offset2ID.h"

#include <filesystem>
#include <intrin.h>

// Only Mercy of Arkay raises a downed ally. Two things live here:
//  - the hooks on the start (virtual 0x14), the queued start (0x0F) and the update (0x04) of the value-modifier effects:
//    an effect that gives life to a downed group member runs its original with the magnitude at 0 and gets it back after.
//    Damage is never touched. The life cure that Lodestone or the engine reaches by another way, or a script that restores
//    life (D046), is outside. Absorb is left alone as well: its life goes to the caster and is not held;
//  - a reading, off by default (Lifewarden-read-av.flag), of ModifyActorValue (virtual 0x20) and of
//    ActorValueOwner::ModActorValue (virtual 06): it only logs, never blocks.
namespace LFW::Touch::Downed
{
	namespace
	{
		constexpr const char* kPluginName = "Lifewarden.esl";
		constexpr RE::FormID kMercyCureId = 0x80F;
		constexpr auto kHealth = RE::ActorValue::kHealth;

		RE::FormID mercyCure{};
		Group group;
		std::atomic_uint epoch{};
		std::atomic_bool groupAny{};
		std::atomic_uint ignoredCount{};
		std::atomic_uint riseLines{};
		std::atomic_uint lifeTraceCount{};
		std::atomic_uint modifyCalls{};  // virtual 0x20 calls in this minute (flag only)
		std::atomic_uint modifyLines{};
		std::atomic_uint readCount{};
		std::atomic_bool tracing{};  // Lifewarden-read-av.flag: log every life gain, before any filter
		std::atomic_uint traceModifyCount{};
		std::atomic_uint traceReadCount{};
		std::atomic_uint groupLines{};
		constexpr unsigned kTraceCap = 300;
		std::atomic_bool wantRead{};            // the read flag is present: the hook goes in once a player exists to check against
		std::atomic_bool readTried{};
		std::atomic_bool noOriginalLogged{};    // a thunk with no original is reported once per boot
		std::atomic_uint answeredEpoch{ ~0u };  // the epoch whose first answer was logged
		std::atomic_uint droppedLines{};
		std::atomic_bool ready{};
		bool modifyReadInstalled{};  // set once, before the poller starts

		// ---- the group copy: Lodestone.GroupGetMembers once a second ----

		struct MembersDone : RE::BSScript::IStackCallbackFunctor
		{
			explicit MembersDone(unsigned a_epoch) : generation(a_epoch) {}
			void operator()(RE::BSScript::Variable a_result) override
			{
				const auto current = epoch.load();
				if (generation != current) {
					if (droppedLines.fetch_add(1) < 20) {
						SKSE::log::info("Downed: group answer dropped, asked in epoch {} and now epoch {}", generation, current);
					}
					return;
				}
				std::vector<std::uint32_t> ids;
				const auto array = a_result.Unpack<std::vector<RE::Actor*>>();
				for (auto* actor : array) {
					if (actor) {
						ids.push_back(actor->GetFormID());
					}
				}
				if (answeredEpoch.exchange(generation) != generation) {
					SKSE::log::info("Downed: first group answer of epoch {}: array of {}, {} not None", generation, array.size(), ids.size());
				}
				NoteGroup(ids);
			}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
			unsigned generation;
		};

		std::atomic_bool pollFailing{};
		std::jthread poller;

		void TryInstallRead();
		void ReportSlots(const char* a_when);

		void PollMembers()
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!LodestoneGuard::Present() || !vm || !player || !player->Is3DLoaded()) {
				return;
			}
			TryInstallRead();
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new MembersDone(epoch.load()) };
			if (!vm->DispatchStaticCall(RE::BSFixedString("Lodestone"), RE::BSFixedString("GroupGetMembers"), RE::MakeFunctionArguments(), done)) {
				if (!pollFailing.exchange(true)) {
					SKSE::log::error("Downed: the VM refused Lodestone.GroupGetMembers; trying again every second");
				}
			} else if (pollFailing.exchange(false)) {
				SKSE::log::info("Downed: Lodestone.GroupGetMembers answers again");
			}
		}

		void PollLoop(std::stop_token a_token)
		{
			unsigned seconds = 0;
			while (!a_token.stop_requested()) {
				std::this_thread::sleep_for(std::chrono::seconds(1));
				if (tracing.load() && ++seconds % 60 == 0 && ready) {
					if (modifyReadInstalled) {
						SKSE::log::info("Downed trace: modify calls in the last 60 s: {}", modifyCalls.exchange(0));
					}
					ReportSlots("each minute");
				}
				if (ready && LodestoneGuard::Present() && !a_token.stop_requested()) {
					SKSE::GetTaskInterface()->AddTask([] { PollMembers(); });
				}
			}
		}

		// ---- the facts ----

		bool IsDowned(RE::Actor* a_actor)
		{
			const auto* state = a_actor ? a_actor->AsActorState() : nullptr;
			return state && state->IsBleedingOut();  // not Actor::IsInBleedout: no AE relocation in 1.6.1170
		}

		Facts FactsOf(RE::Actor* a_actor, const RE::ActiveEffect* a_effect)
		{
			Facts f;
			f.isPlayer = a_actor == RE::PlayerCharacter::GetSingleton();
			f.inGroup = !f.isPlayer && group.Contains(a_actor->GetFormID());
			if (f.inGroup) {
				f.downed = IsDowned(a_actor);
				f.dead = a_actor->IsDead();
				f.fromMercy = a_effect && a_effect->spell && a_effect->spell->GetFormID() == mercyCure;
			}
			return f;
		}

		// ---- the life-effect hooks ----

		constexpr std::size_t kModifyPos = 0x20, kStartPos = 0x14, kQueuedPos = 0x0F, kUpdatePos = 0x04;
		enum class Kind { Plain, Dual, WithConditions };

		using ModifyFn = void (*)(RE::ValueModifierEffect*, RE::Actor*, float, RE::ActorValue);
		using StartFn = void (*)(RE::ValueModifierEffect*);
		using UpdateFn = void (*)(RE::ValueModifierEffect*, float);

		struct Slot
		{
			std::uintptr_t vtable{};
			Kind kind{};
			const char* name{};
			ModifyFn modify{};
			StartFn start{};
			StartFn queued{};
			UpdateFn update{};
		};
		std::array<Slot, 7> slots{};
		std::size_t slotCount{};
		std::array<std::atomic_bool, 4> noOriginalAt{};  // start, queued start, update, modify: reported once per boot each

		const Slot* FindSlot(const RE::ValueModifierEffect* a_self)
		{
			const auto vtable = *reinterpret_cast<const std::uintptr_t*>(a_self);
			for (std::size_t i = 0; i < slotCount; ++i) {
				if (slots[i].vtable == vtable) {
					return &slots[i];
				}
			}
			return nullptr;
		}

		void NoOriginal(std::size_t a_which, const char* a_what, const RE::ValueModifierEffect* a_self)
		{
			if (!noOriginalAt[a_which].exchange(true)) {
				SKSE::log::error("Downed: the {} hook ran on a table it has no original for (vtable {:X}); the call is dropped", a_what,
					*reinterpret_cast<const std::uintptr_t*>(a_self));
			}
		}

		// Where an address is: module file name and offset in it. The executable on disk is encrypted, so the offset is what is read.
		std::string Where(std::uintptr_t a_address)
		{
			REX::W32::MEMORY_BASIC_INFORMATION info{};
			if (REX::W32::VirtualQuery(reinterpret_cast<const void*>(a_address), &info, sizeof(info)) && info.allocationBase) {
				char path[260]{};
				if (REX::W32::GetModuleFileNameA(static_cast<REX::W32::HMODULE>(info.allocationBase), path, sizeof(path))) {
					std::string name = path;
					const auto cut = name.find_last_of("\\/");
					if (cut != std::string::npos) {
						name = name.substr(cut + 1);
					}
					return std::format("{}+{:X}", name, a_address - reinterpret_cast<std::uintptr_t>(info.allocationBase));
				}
			}
			return std::format("{:X}", a_address);
		}

		// The Actor behind the MagicTarget of an effect. ActiveEffect::GetTargetActor of the headers casts the MagicTarget
		// pointer as it is, which is the trap of the base subobjects; the offset here is the one of AsMagicTarget(), and the
		// result is accepted only if that accessor gives the same pointer back.
		RE::Actor* TargetActorOf(const RE::ValueModifierEffect* a_self)
		{
			auto* target = a_self->target;
			if (!target || !target->MagicTargetIsActor()) {
				return nullptr;
			}
			const auto offset = REL::Module::get().version().compare(SKSE::RUNTIME_SSE_1_6_629) == std::strong_ordering::less ? 0x98 : 0xA0;
			auto* actor = reinterpret_cast<RE::Actor*>(reinterpret_cast<std::uintptr_t>(target) - offset);
			return actor->AsMagicTarget() == target ? actor : nullptr;
		}

		bool GivesLifeAttribute(RE::ValueModifierEffect* a_self, const Slot& a_slot)
		{
			if (a_self->actorValue == kHealth) {
				return true;
			}
			switch (a_slot.kind) {
			case Kind::Dual:
				return static_cast<RE::DualValueModifierEffect*>(a_self)->GetAdditionalActorValue() == kHealth;
			case Kind::WithConditions:
				return static_cast<RE::ValueAndConditionsEffect*>(a_self)->actorValue == kHealth;
			default:
				return false;
			}
		}

		float LifeOf(RE::Actor* a_actor)
		{
			auto* owner = a_actor->AsActorValueOwner();
			return owner ? owner->GetActorValue(kHealth) : 0.f;
		}

		const char* PointName(Point a_at)
		{
			return a_at == Point::Start ? "start" : a_at == Point::QueuedStart ? "queued start" : "update";
		}

		struct Judgement
		{
			RE::Actor* actor{};  // set only for an effect that gives life to a group member
			Facts facts{};
			EffectFacts effect{};
			Hold hold{ Hold::Leave };
		};

		// Cheapest first: is there a group, is it a life effect, does it give, and only then who it works on.
		Judgement Judge(RE::ValueModifierEffect* a_self, const Slot& a_slot, Point a_at)
		{
			Judgement j;
			if (!groupAny.load(std::memory_order_relaxed) || !GivesLifeAttribute(a_self, a_slot)) {
				return j;
			}
			const auto* base = a_self->effect ? a_self->effect->baseEffect : nullptr;
			const auto flags = base ? base->data.flags : decltype(base->data.flags){};
			j.effect = { true, flags.any(RE::EffectSetting::EffectSettingData::Flag::kDetrimental),
				flags.any(RE::EffectSetting::EffectSettingData::Flag::kRecover), a_self->magnitude };
			if (!GivesLife(j.effect)) {
				return j;
			}
			auto* actor = TargetActorOf(a_self);
			if (!actor) {
				return j;
			}
			const auto facts = FactsOf(actor, a_self);
			if (!facts.inGroup) {
				return j;
			}
			j.actor = actor;
			j.facts = facts;
			j.hold = Decide(j.effect, facts, a_at);
			return j;
		}

		template <class Call>
		void Run(RE::ValueModifierEffect* a_self, const Slot& a_slot, Point a_at, Call&& a_call)
		{
			const auto j = Judge(a_self, a_slot, a_at);
			if (!j.actor) {
				a_call();
				return;
			}
			const float before = LifeOf(j.actor);
			{
				MagnitudeHold hold(a_self->magnitude, j.hold);
				a_call();
			}
			const float after = LifeOf(j.actor);
			const auto spell = a_self->spell ? a_self->spell->GetFormID() : 0u;
			if (j.hold != Hold::Leave) {
				if (ignoredCount.fetch_add(1) < 40) {
					SKSE::log::info("Downed: ignored a life effect on {:08X} (spell {:08X}, magnitude {:.2f}, at {}{}): life {:.2f} -> {:.2f}",
						j.actor->GetFormID(), spell, j.effect.magnitude, PointName(a_at), j.hold == Hold::ZeroForGood ? ", held to its end" : "",
						before, after);
				}
				if (after > before + 0.01f && riseLines.fetch_add(1) < 40) {
					SKSE::log::error("Downed: life rose by {:.2f} on {:08X} although its effect was held (spell {:08X}, at {}): the hook is not where life comes in",
						after - before, j.actor->GetFormID(), spell, PointName(a_at));
				}
			}
			if (tracing.load(std::memory_order_relaxed) && lifeTraceCount.fetch_add(1) < kTraceCap) {
				SKSE::log::info("Downed trace: life effect at {} slot={} actor={:08X} spell={:08X} magnitude={:.2f} downed={} dead={} held={} life {:.2f} -> {:.2f}",
					PointName(a_at), a_slot.name, j.actor->GetFormID(), spell, j.effect.magnitude, j.facts.downed, j.facts.dead,
					static_cast<int>(j.hold), before, after);
			}
		}

		void StartThunk(RE::ValueModifierEffect* a_self)
		{
			const auto* slot = FindSlot(a_self);
			if (!slot || !slot->start) {
				NoOriginal(0, "start", a_self);
				return;
			}
			Run(a_self, *slot, Point::Start, [&] { slot->start(a_self); });
		}

		void QueuedStartThunk(RE::ValueModifierEffect* a_self)
		{
			const auto* slot = FindSlot(a_self);
			if (!slot || !slot->queued) {
				NoOriginal(1, "queued start", a_self);
				return;
			}
			Run(a_self, *slot, Point::QueuedStart, [&] { slot->queued(a_self); });
		}

		void UpdateThunk(RE::ValueModifierEffect* a_self, float a_delta)
		{
			const auto* slot = FindSlot(a_self);
			if (!slot || !slot->update) {
				NoOriginal(2, "update", a_self);
				return;
			}
			Run(a_self, *slot, Point::Update, [&] { slot->update(a_self, a_delta); });
		}

		// Virtual 0x20, only with the flag, only reading: the first calls whole, and the number of calls each minute.
		void ModifyReadThunk(RE::ValueModifierEffect* a_self, RE::Actor* a_actor, float a_value, RE::ActorValue a_av)
		{
			const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - REL::Module::get().base();
			const auto* slot = FindSlot(a_self);
			if (!slot || !slot->modify) {
				NoOriginal(3, "modify", a_self);
				return;
			}
			modifyCalls.fetch_add(1, std::memory_order_relaxed);
			if (modifyLines.fetch_add(1) < 40) {
				SKSE::log::info("Downed trace: modify slot={} actor={:08X} value={:.2f} attribute={} spell={:08X} caller=+{:X}", slot->name,
					a_actor ? a_actor->GetFormID() : 0u, a_value, static_cast<int>(a_av), a_self->spell ? a_self->spell->GetFormID() : 0u, caller);
			}
			slot->modify(a_self, a_actor, a_value, a_av);
		}

		void InstallLifeHooks(bool a_readModify)
		{
			struct Table { const std::array<REL::VariantID, 1>* ids; Kind kind; const char* name; };
			const Table tables[] = {
				{ &RE::VTABLE_ValueModifierEffect, Kind::Plain, "ValueModifier" }, { &RE::VTABLE_DualValueModifierEffect, Kind::Dual, "Dual" },
				{ &RE::VTABLE_ValueAndConditionsEffect, Kind::WithConditions, "ValueAndConditions" },
				{ &RE::VTABLE_PeakValueModifierEffect, Kind::Plain, "Peak" }, { &RE::VTABLE_AccumulatingValueModifierEffect, Kind::Plain, "Accumulating" },
				{ &RE::VTABLE_TargetValueModifierEffect, Kind::Plain, "Target" }, { &RE::VTABLE_AbsorbEffect, Kind::Plain, "Absorb" } };
			// Every original is read before any slot is written: from the first write on, a thunk may run. Lodestone swaps the
			// same positions; whatever is there now, its own or the engine's, is what gets called.
			for (const auto& table : tables) {
				REL::Relocation<std::uintptr_t> vtbl{ (*table.ids)[0] };
				const auto* words = reinterpret_cast<const std::uintptr_t*>(vtbl.address());
				slots[slotCount++] = { vtbl.address(), table.kind, table.name, reinterpret_cast<ModifyFn>(words[kModifyPos]),
					reinterpret_cast<StartFn>(words[kStartPos]), reinterpret_cast<StartFn>(words[kQueuedPos]), reinterpret_cast<UpdateFn>(words[kUpdatePos]) };
				SKSE::log::info("Downed: table {} at {} originals: start {} queued {} update {} modify {}", table.name, Where(vtbl.address()),
					Where(slots[slotCount - 1].start ? reinterpret_cast<std::uintptr_t>(slots[slotCount - 1].start) : 0),
					Where(reinterpret_cast<std::uintptr_t>(slots[slotCount - 1].queued)), Where(reinterpret_cast<std::uintptr_t>(slots[slotCount - 1].update)),
					Where(reinterpret_cast<std::uintptr_t>(slots[slotCount - 1].modify)));
			}
			for (std::size_t i = 0; i < slotCount; ++i) {
				REL::Relocation<std::uintptr_t> vtbl{ slots[i].vtable };
				vtbl.write_vfunc(kStartPos, reinterpret_cast<std::uintptr_t>(&StartThunk));
				vtbl.write_vfunc(kQueuedPos, reinterpret_cast<std::uintptr_t>(&QueuedStartThunk));
				vtbl.write_vfunc(kUpdatePos, reinterpret_cast<std::uintptr_t>(&UpdateThunk));
				if (a_readModify) {
					vtbl.write_vfunc(kModifyPos, reinterpret_cast<std::uintptr_t>(&ModifyReadThunk));
				}
			}
			modifyReadInstalled = a_readModify;
		}

		// Whether the positions still hold our pointers; who is there if not (the module and the offset in it).
		void ReportSlots(const char* a_when)
		{
			std::string text;
			for (std::size_t i = 0; i < slotCount; ++i) {
				const auto* words = reinterpret_cast<const std::uintptr_t*>(slots[i].vtable);
				const struct { std::size_t pos; std::uintptr_t ours; bool expected; } checks[] = {
					{ kStartPos, reinterpret_cast<std::uintptr_t>(&StartThunk), true }, { kQueuedPos, reinterpret_cast<std::uintptr_t>(&QueuedStartThunk), true },
					{ kUpdatePos, reinterpret_cast<std::uintptr_t>(&UpdateThunk), true },
					{ kModifyPos, reinterpret_cast<std::uintptr_t>(&ModifyReadThunk), modifyReadInstalled } };
				for (const auto& c : checks) {
					if (c.expected && words[c.pos] != c.ours) {
						text += std::format(" {}[{:X}]={}", slots[i].name, c.pos, Where(words[c.pos]));
					}
				}
			}
			if (text.empty()) {
				SKSE::log::info("Downed trace: {}: all positions still hold our pointers", a_when);
			} else {
				SKSE::log::info("Downed trace: {}: positions taken by someone else (a thunk that comes before ours calls ours):{}", a_when, text);
			}
		}

		// ---- the reading of ActorValueOwner::ModActorValue (virtual 06), off by default ----

		using ReadFn = void (*)(RE::ActorValueOwner*, RE::ACTOR_VALUE_MODIFIER, RE::ActorValue, float);
		struct ReadSlot
		{
			std::uintptr_t vtable{};
			ReadFn original{};
		};
		std::array<ReadSlot, 2> readSlots{};
		std::size_t readCountSlots{};

		// The Actor that owns an ActorValueOwner subobject. The offset is the one the accessor AsActorValueOwner() uses
		// (0xB0 before 1.6.629, 0xB8 after); a static_cast here would compile to the fixed offset of the SE+AE build.
		// The result is accepted only if the accessor, applied to it, gives the same pointer back.
		RE::Actor* ActorOfOwner(RE::ActorValueOwner* a_owner)
		{
			if (!a_owner) {
				return nullptr;
			}
			const auto offset = REL::Module::get().version().compare(SKSE::RUNTIME_SSE_1_6_629) == std::strong_ordering::less ? 0xB0 : 0xB8;
			auto* actor = reinterpret_cast<RE::Actor*>(reinterpret_cast<std::uintptr_t>(a_owner) - offset);
			return actor->AsActorValueOwner() == a_owner ? actor : nullptr;
		}

		std::atomic_bool controlLogged{};  // the control line of the read hook, once per boot

		void ReadThunk(RE::ActorValueOwner* a_self, RE::ACTOR_VALUE_MODIFIER a_mod, RE::ActorValue a_av, float a_value)
		{
			ReadFn original{};
			const auto vtable = *reinterpret_cast<const std::uintptr_t*>(a_self);
			for (std::size_t i = 0; i < readCountSlots; ++i) {
				if (readSlots[i].vtable == vtable) {
					original = readSlots[i].original;
				}
			}
			if (!original) {
				if (!noOriginalLogged.exchange(true)) {
					SKSE::log::error("Downed: the read hook ran on a table it does not know (vtable {:X}); the call is dropped", vtable);
				}
				return;
			}
			if (a_av == kHealth && a_value > 0.f && !controlLogged.exchange(true)) {
				// The control of the probe: without a line here saying "same=yes", the silence of the lines below proves nothing.
				auto* actor = ActorOfOwner(a_self);
				const auto id = actor ? actor->GetFormID() : 0u;
				auto* looked = id ? RE::TESForm::LookupByID(id) : nullptr;
				SKSE::log::info("Downed trace: read control owner={:X} actor={:08X} lookup same={}", reinterpret_cast<std::uintptr_t>(a_self), id,
					looked && looked == static_cast<RE::TESForm*>(actor) ? "yes" : "no");
			}
			if (tracing.load(std::memory_order_relaxed) && a_av == kHealth && a_value > 0.f && traceReadCount.fetch_add(1) < kTraceCap) {
				auto* actor = ActorOfOwner(a_self);
				if (!actor) {
					return original(a_self, a_mod, a_av, a_value);
				}
				const auto facts = FactsOf(actor, nullptr);
				SKSE::log::info("Downed trace: read modifier={} actor={:08X} value={:.2f} groupAny={} inGroup={} downed={} dead={} player={}",
					static_cast<int>(a_mod), actor->GetFormID(), a_value, groupAny.load(), facts.inGroup, facts.downed, facts.dead, facts.isPlayer);
			}
			if (a_av == kHealth && a_value > 0.f && groupAny.load(std::memory_order_relaxed)) {
				auto* actor = ActorOfOwner(a_self);
				if (!actor) {
					return original(a_self, a_mod, a_av, a_value);
				}
				const auto facts = FactsOf(actor, nullptr);
				if (facts.inGroup && facts.downed && !facts.dead) {
					const auto n = readCount.fetch_add(1);
					if (n < 400) {
						SKSE::log::info("Downed read: ModActorValue added {:.2f} of life (modifier {}) to downed {:08X}", a_value,
							static_cast<int>(a_mod), actor->GetFormID());
					}
				}
			}
			original(a_self, a_mod, a_av, a_value);
		}

		// The table index is checked against a class we do not hook: the ActorValueOwner subobject of the player must
		// point at the sixth table of PlayerCharacter, which is built the same way.
		void InstallRead();

		bool AvoTableIsRight()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* avo = player ? player->AsActorValueOwner() : nullptr;
			if (!avo) {
				return false;
			}
			REL::Relocation<std::uintptr_t> expected{ RE::VTABLE_PlayerCharacter[5] };
			return *reinterpret_cast<const std::uintptr_t*>(avo) == expected.address();
		}

		// Whether the original of virtual 0x20 of ValueModifierEffect is the function of Address Library id 35086. The id is looked
		// for in the table of offsets, never asked for by number: a missing id must not stop the game.
		void ReportIdAddress()
		{
			try {
				constexpr std::uint64_t kId = 35086;
				const REL::Offset2ID table;
				const auto base = REL::Module::get().base();
				std::size_t offset = 0;
				for (const auto& entry : table) {
					if (entry.id == kId) {
						offset = static_cast<std::size_t>(entry.offset);
						break;
					}
				}
				const auto original = slotCount ? reinterpret_cast<std::uintptr_t>(slots[0].modify) : 0;
				if (!offset) {
					SKSE::log::info("Downed trace: id {} is not in the Address Library of this runtime; the original of 0x20 is at {}", kId, Where(original));
				} else {
					SKSE::log::info("Downed trace: id {} is at +{:X}; the original of 0x20 of ValueModifierEffect is at {} ({})", kId, offset, Where(original),
						original == base + offset ? "the same function" : "not the same function");
				}
			} catch (const std::exception& e) {
				SKSE::log::error("Downed trace: the Address Library id could not be checked ({})", e.what());
			}
		}

		void TryInstallRead()
		{
			if (!wantRead || readTried.exchange(true)) {
				return;
			}
			ReportSlots("at the read install");
			ReportIdAddress();
			if (!AvoTableIsRight()) {
				SKSE::log::error("Downed: the ActorValueOwner table of the player is not table 5 of PlayerCharacter; the reading is not installed");
				return;
			}
			try {
				InstallRead();
				SKSE::log::info("Downed: the reading of ModActorValue is installed on table 5 of Actor and Character");
			} catch (const std::exception& e) {
				SKSE::log::error("Downed: the reading of ModActorValue did not install ({})", e.what());
			}
		}

		void InstallRead()
		{
			// ActorValueOwner is the sixth table of Actor and of Character: TESObjectREFR takes four (TESForm, BSHandleRefObject,
			// the animation event sink, IAnimationGraphManagerHolder), MagicTarget the fifth.
			const REL::VariantID ids[] = { RE::VTABLE_Actor[5], RE::VTABLE_Character[5] };
			for (const auto& id : ids) {
				REL::Relocation<std::uintptr_t> vtbl{ id };
				const auto* words = reinterpret_cast<const std::uintptr_t*>(vtbl.address());
				readSlots[readCountSlots++] = { vtbl.address(), reinterpret_cast<ReadFn>(words[0x06]) };
			}
			for (std::size_t i = 0; i < readCountSlots; ++i) {
				REL::Relocation<std::uintptr_t> vtbl{ readSlots[i].vtable };
				vtbl.write_vfunc(0x06, reinterpret_cast<std::uintptr_t>(&ReadThunk));
			}
		}
	}

	void NoteGroup(const std::vector<std::uint32_t>& a_ids)
	{
		if (group.Replace(a_ids) && groupLines.fetch_add(1) < 200) {
			const auto now = group.Snapshot();
			std::string list;
			for (const auto id : now) {
				list += std::format(" {:08X}", id);
			}
			SKSE::log::info("Downed: group copy changed, {} member(s):{}", now.size(), list.empty() ? " none" : list);
		}
		groupAny = !a_ids.empty();
	}

	void OnLifecycle()
	{
		++epoch;
		group.Clear();
		groupAny = false;
	}

	void Install()
	{
		if (auto* handler = RE::TESDataHandler::GetSingleton()) {
			if (auto* cure = handler->LookupForm<RE::SpellItem>(kMercyCureId, kPluginName)) {
				mercyCure = cure->GetFormID();
			}
		}
		if (!mercyCure) {
			SKSE::log::error("Downed: the delivery spell of Mercy of Arkay is missing; the rule is not installed");
			return;
		}
		const bool flag = std::filesystem::exists("Data/SKSE/Plugins/Lifewarden-read-av.flag");
		try {
			InstallLifeHooks(flag);
		} catch (const std::exception& e) {
			SKSE::log::error("Downed: the life-effect hooks did not install ({}); the game goes on without the rule", e.what());
			return;
		}
		ready = true;
		poller = std::jthread(PollLoop);
		if (flag) {
			tracing = true;
			wantRead = true;  // installed by the first poll that finds the player loaded
		}
		SKSE::log::info("Downed: mercy cure={:08X} modify hooks={} reading={} trace={}", mercyCure, slotCount, wantRead.load(), tracing.load());
	}
}
