#include "Touch/EmbraceArt.h"

#include "LodestoneGuard.h"

#include "Touch/Embrace.h"
#include "Touch/EmbraceFX.h"
#include "Touch/Xp.h"
#include "Touch/XpPay.h"

#include <RE/B/BSTimer.h>

// Shadow Embrace, the live part. The damage is the engine's (an aimed spell); this file only sees each hit,
// blames on it the life the victim loses, and at the arrival asks the Lodestone to apply the cure spell to
// the ally with the computed magnitude. The art (threads, arms, circle) hangs on that and never decides it.
namespace LFW::Touch::Embrace
{
	namespace
	{
		constexpr const char* kPluginName = "Lifewarden.esl";
		constexpr auto kHealth = RE::ActorValue::kHealth;
		using Active = RE::ActiveEffect;
		using Handle = RE::ActorHandle;
		using Point = RE::NiPoint3;

		RE::SpellItem* spell{};
		RE::SpellItem* cure{};
		FX fx;
		bool artReady{};
		std::atomic_uint generation{};

		// What the rule does not need to know about a launch: the actors, the effect object that tells it apart,
		// the art and the ally that was selected when it hit.
		struct Aux
		{
			Handle victim, chosen;
			RE::FormID victimId{};
			const Active* effect{};
			unsigned serial{};
			bool answered{};
			Point lastChest{};
			FX::Sprite grip, link, halo, ring;

			void Drop()
			{
				for (auto* sprite : { &grip, &link, &halo, &ring }) {
					FX::Drop(*sprite);
				}
				*this = Aux{};
			}
		};

		std::array<Job, kSlots> jobs;
		std::array<Aux, kSlots> aux;
		std::array<RE::FormID, kSlots> victims{};
		unsigned nextSerial{};

		struct Notice
		{
			RE::FormID victim{};
			float ttl{};
		};
		std::mutex noticeLock;
		std::vector<Notice> notices;
		std::vector<Notice> active;  // the notices the frame is working on (game thread only)
		float scanFor{}, scanIn{};

		float Life(RE::Actor* a_actor) { return a_actor->AsActorValueOwner()->GetActorValue(kHealth); }

		bool Present(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			return a_actor && !a_actor->IsDisabled() && a_actor->Is3DLoaded() && a_actor->GetParentCell() &&
				a_actor->GetPosition().GetDistance(a_player->GetPosition()) < 4096.f;
		}

		Person MakePerson(RE::Actor* a_actor, RE::Actor* a_victim, RE::PlayerCharacter* a_player)
		{
			Person who;
			if (!a_actor) {
				return who;
			}
			who.exists = true;
			who.dead = a_actor->IsDead();
			who.downed = a_actor->AsActorState() && a_actor->AsActorState()->IsBleedingOut();
			who.loaded = Present(a_actor, a_player);
			who.isPlayer = a_actor == a_player;
			who.isVictim = a_actor == a_victim;
			who.hostile = !who.isPlayer && (a_actor->IsHostileToActor(a_player) || a_player->IsHostileToActor(a_actor));
			who.distance = a_actor->GetPosition().GetDistance(a_player->GetPosition());
			return who;
		}

		Point Chest(RE::Actor* a_actor)
		{
			auto* root = a_actor->Get3D(false);
			auto* bone = root ? root->GetObjectByName(RE::BSFixedString("NPC Spine2 [Spn2]")) : nullptr;
			return bone ? bone->world.translate : a_actor->GetPosition() + Point{ 0, 0, 80.f * a_actor->GetScale() };
		}

		// ---- the cure goes through the Lodestone ---------------------------------------------------

		struct CureDone : RE::BSScript::IStackCallbackFunctor
		{
			CureDone(RE::FormID a_victim, RE::FormID a_recipient, float a_heal) : victim(a_victim), recipient(a_recipient), heal(a_heal) {}
			void operator()(RE::BSScript::Variable a_result) override
			{
				const bool applied = a_result.Unpack<bool>();
				if (applied) {
					SKSE::log::info("Embrace cure applied victim={:08X} recipient={:08X} heal={:.2f}", victim, recipient, heal);
				} else {
					SKSE::log::warn("Embrace cure REFUSED by the Lodestone victim={:08X} recipient={:08X} heal={:.2f}", victim, recipient, heal);
				}
			}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
			RE::FormID victim, recipient;
			float heal;
		};

		bool ApplyCure(RE::Actor* a_recipient, RE::PlayerCharacter* a_player, RE::FormID a_victim, float a_heal)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!LodestoneGuard::Present() || !vm || !cure) {
				return false;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new CureDone(a_victim, a_recipient->GetFormID(), a_heal) };
			RE::SpellItem* spellArg = cure;
			RE::Actor* target = a_recipient;
			RE::Actor* caster = a_player;
			return vm->DispatchStaticCall(RE::BSFixedString("Lodestone"), RE::BSFixedString("ApplySpellTo"),
				RE::MakeFunctionArguments(std::move(spellArg), std::move(target), std::move(caster), static_cast<float>(a_heal), true), done);
		}

		// ---- the ally that was selected when the launch hit ----------------------------------------

		struct SelectedDone : RE::BSScript::IStackCallbackFunctor
		{
			SelectedDone(unsigned a_slot, unsigned a_serial, unsigned a_generation) : slot(a_slot), serial(a_serial), epoch(a_generation) {}
			void operator()(RE::BSScript::Variable a_result) override
			{
				auto* actor = a_result.Unpack<RE::Actor*>();
				const RE::FormID id = actor ? actor->GetFormID() : 0u;
				SKSE::GetTaskInterface()->AddTask([id, this_slot = slot, this_serial = serial, this_epoch = epoch] {
					if (this_epoch != generation.load() || aux[this_slot].serial != this_serial || !jobs[this_slot].used) {
						return;
					}
					auto* chosen = id ? RE::TESForm::LookupByID<RE::Actor>(id) : nullptr;
					aux[this_slot].answered = true;
					auto* player = RE::PlayerCharacter::GetSingleton();
					bool fixed = false;
					if (chosen && player && chosen != player) {
						auto victimRef = aux[this_slot].victim.get();
						fixed = FixChosen(MakePerson(chosen, victimRef.get(), player));
						if (fixed) {
							aux[this_slot].chosen = chosen->GetHandle();
						}
					}
					SKSE::log::info("Embrace selected slot={} serial={} ally={:08X} fixed={}", this_slot, this_serial, id, fixed);
				});
			}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
			unsigned slot, serial, epoch;
		};

		void AskSelected(unsigned a_slot)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!LodestoneGuard::Present() || !vm) {
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new SelectedDone(a_slot, aux[a_slot].serial, generation.load()) };
			if (!vm->DispatchStaticCall(RE::BSFixedString("Lodestone"), RE::BSFixedString("GroupGetSelected"), RE::MakeFunctionArguments(), done)) {
				SKSE::log::warn("Embrace: the VM refused Lodestone.GroupGetSelected; this launch heals the player");
			}
		}

		// ---- life to one ally, or to all the group (Siphon, Oath of Shadow) ----------------------------

		// Game thread. The first of a_ids that can receive, or every one that can, gets up to a_amount, never more than it is missing.
		void GiveTo(RE::FormID a_victim, float a_amount, const std::vector<RE::FormID>& a_ids, bool a_all)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || a_amount <= kEpsilon) {
				return;
			}
			auto* victim = RE::TESForm::LookupByID<RE::Actor>(a_victim);
			std::vector<RE::FormID> done;
			for (const auto id : a_ids) {
				if (!id || std::find(done.begin(), done.end(), id) != done.end()) {
					continue;
				}
				done.push_back(id);
				auto* who = RE::TESForm::LookupByID<RE::Actor>(id);
				if (!who || !Usable(MakePerson(who, victim, player))) {
					continue;
				}
				const float missing = who->GetActorValueMax(kHealth) - Life(who);
				const float heal = std::min(a_amount, std::max(0.f, missing));
				SKSE::log::info("Embrace give victim={:08X} -> {:08X} amount={:.2f} missing={:.1f} heal={:.2f}", a_victim, id, a_amount, missing, heal);
				if (heal > kEpsilon && !ApplyCure(who, player, a_victim, heal)) {
					SKSE::log::error("Embrace: the VM refused Lodestone.ApplySpellTo; {:.2f} of life is not given", heal);
				}
				if (!a_all) {
					return;
				}
			}
		}

		struct GiveDone : RE::BSScript::IStackCallbackFunctor
		{
			GiveDone(RE::FormID a_victim, float a_amount, bool a_all, std::vector<RE::FormID> a_first, unsigned a_epoch) :
				victim(a_victim), amount(a_amount), all(a_all), ids(std::move(a_first)), epoch(a_epoch) {}
			void operator()(RE::BSScript::Variable a_result) override
			{
				std::vector<RE::FormID> list = ids;
				if (all) {
					for (auto* actor : a_result.Unpack<std::vector<RE::Actor*>>()) {
						if (actor) {
							list.push_back(actor->GetFormID());
						}
					}
				} else if (auto* actor = a_result.Unpack<RE::Actor*>()) {
					list.push_back(actor->GetFormID());
				}
				list.push_back(0x14);  // the player, last: the one that receives when nobody else can, and a member of the group
				SKSE::GetTaskInterface()->AddTask([=, this_victim = victim, this_amount = amount, this_all = all, this_epoch = epoch] {
					if (this_epoch == generation.load()) {
						GiveTo(this_victim, this_amount, list, this_all);
					}
				});
			}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
			RE::FormID victim;
			float amount;
			bool all;
			std::vector<RE::FormID> ids;
			unsigned epoch;
		};

		void Ask(RE::FormID a_victim, float a_amount, bool a_all, std::vector<RE::FormID> a_first)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (LodestoneGuard::Present() && vm) {
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new GiveDone(a_victim, a_amount, a_all, a_first, generation.load()) };
				if (vm->DispatchStaticCall(RE::BSFixedString("Lodestone"), RE::BSFixedString(a_all ? "GroupGetMembers" : "GroupGetSelected"),
						RE::MakeFunctionArguments(), done)) {
					return;
				}
			}
			SKSE::log::warn("Embrace: no answer from the group; the life goes to the player");
			a_first.push_back(0x14);
			GiveTo(a_victim, a_amount, a_first, a_all);
		}

		// ---- seeing the hits -----------------------------------------------------------------------

		class Applied final : public RE::BSTEventSink<RE::TESMagicEffectApplyEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESMagicEffectApplyEvent* a_event, RE::BSTEventSource<RE::TESMagicEffectApplyEvent>*) override
			{
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (a_event && player && a_event->caster.get() == player && a_event->target && a_event->target.get() != player &&
					a_event->magicEffect == damageId()) {
					std::scoped_lock guard(noticeLock);
					if (notices.size() < 16) {
						notices.push_back({ a_event->target->GetFormID(), .32f });
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}

		public:
			static RE::FormID& damageId()
			{
				static RE::FormID id{};
				return id;
			}
		} applied;

		bool Claimed(const Active* a_effect, float a_elapsed)
		{
			for (std::size_t i = 0; i < kSlots; ++i) {
				if (aux[i].effect == a_effect && Holds(jobs[i], a_elapsed)) {
					return true;
				}
			}
			return false;
		}

		// A launch is one active effect of the spell on a victim, cast by the player, not claimed by a job yet.
		void Detect(RE::PlayerCharacter* a_player, RE::Actor* a_victim)
		{
			auto* list = a_victim->AsMagicTarget()->GetActiveEffectList();
			if (!list) {
				return;
			}
			if (!MayOpen(a_victim->IsDead(), true)) {
				return;
			}
			const auto casterHandle = a_player->GetHandle();
			for (auto* x : *list) {
				if (!x || x->spell != static_cast<RE::MagicItem*>(spell) || x->elapsedSeconds > .65f || x->caster != casterHandle ||
					x->flags.any(Active::Flag::kDispelled, Active::Flag::kInactive) || Claimed(x, x->elapsedSeconds)) {
					continue;
				}
				const int slot = FreeSlot(jobs);
				if (slot < 0) {
					SKSE::log::warn("Embrace: no free slot for a launch on {:08X} (twelve cures are still owed)", a_victim->GetFormID());
					return;
				}
				const auto s = static_cast<std::size_t>(slot);
				Job job;
				job.used = true;
				job.rate = std::abs(x->magnitude);
				job.dual = x->flags.any(Active::Flag::kDual);
				job.ledger.before = std::max(0.f, Life(a_victim));
				job.ledger.cap = Capacity(job.rate, x->duration);
				jobs[s] = job;
				aux[s].Drop();
				aux[s].victim = a_victim->GetHandle();
				aux[s].victimId = a_victim->GetFormID();
				aux[s].effect = x;
				jobs[s].lastElapsed = x->elapsedSeconds;
				aux[s].serial = ++nextSerial;
				aux[s].lastChest = Chest(a_victim);
				victims[s] = a_victim->GetFormID();
				SKSE::log::info("Embrace hit victim={:08X} slot={} serial={} combined={} magnitude={:.2f} duration={:.2f} capacity={:.2f} life={:.1f}",
					a_victim->GetFormID(), slot, aux[s].serial, job.dual, job.rate, x->duration, job.ledger.cap, job.ledger.before);
				AskSelected(static_cast<unsigned>(slot));
			}
		}

		Seen LookFor(const Aux& a_aux, RE::Actor* a_victim)
		{
			Seen seen;
			auto* list = a_victim->AsMagicTarget()->GetActiveEffectList();
			if (!list || !a_aux.effect) {
				return seen;
			}
			for (auto* x : *list) {
				if (x == a_aux.effect && !x->flags.any(Active::Flag::kDispelled, Active::Flag::kInactive)) {
					seen.inList = true;
					seen.elapsed = x->elapsedSeconds;
					return seen;
				}
			}
			return seen;
		}

		void Release(std::size_t a_slot)
		{
			aux[a_slot].Drop();
			jobs[a_slot] = Job{};
			victims[a_slot] = 0;
		}

		// The cure instant: who receives (revalidated now, else the player), how much, and the delivery.
		void Deliver(std::size_t a_slot, RE::PlayerCharacter* a_player, RE::Actor* a_victim)
		{
			auto& job = jobs[a_slot];
			auto chosenRef = aux[a_slot].chosen.get();
			RE::Actor* chosen = chosenRef.get();
			const auto who = Resolve(MakePerson(chosen, a_victim, a_player), MakePerson(a_player, a_victim, a_player));
			RE::Actor* recipient = who == Who::Chosen ? chosen : who == Who::Player ? static_cast<RE::Actor*>(a_player) : nullptr;
			if (!recipient) {
				SKSE::log::warn("Embrace cure victim={:08X}: nobody can receive; the loss {:.2f} is not paid", aux[a_slot].victimId, job.ledger.lost);
				return;
			}
			if (Tuning::OathOfShadow()) {
				// Oath of Shadow: what the one selected would have, as the share of the life taken (never past what the effect carries), and
				// half of it to each one near, the selected one among them. Each is capped by what it is missing.
				const float whole = job.ledger.Pay(std::numeric_limits<float>::max());
				SKSE::log::info("Embrace return victim={:08X} to the group, first {:08X}: loss={:.2f} whole={:.2f} half={:.2f}", aux[a_slot].victimId,
					recipient->GetFormID(), job.ledger.lost, whole, whole * .5f);
				Ask(aux[a_slot].victimId, whole * .5f, true, { recipient->GetFormID() });
				return;
			}
			const float life = Life(recipient);
			const float missing = recipient->GetActorValueMax(kHealth) - life;
			const float heal = job.ledger.Pay(missing);
			SKSE::log::info("Embrace return victim={:08X} -> {:08X} ({}) combined={} loss={:.2f} heal={:.2f} life={:.1f} missing={:.1f}", aux[a_slot].victimId,
				recipient->GetFormID(), who == Who::Chosen ? "selected" : "player", job.dual, job.ledger.lost, heal, life, missing);
			if (heal <= kEpsilon) {
				return;
			}
			if (!ApplyCure(recipient, a_player, aux[a_slot].victimId, heal)) {
				SKSE::log::error("Embrace: the VM refused Lodestone.ApplySpellTo; {:.2f} of life is not given", heal);
			}
		}

		// The art of one launch for this frame. Never touches the rule.
		void Draw(std::size_t a_slot, float a_age, const Plan& a_plan, RE::PlayerCharacter* a_player, RE::Actor* a_victim)
		{
			auto& job = jobs[a_slot];
			auto& a = aux[a_slot];
			const int variant = job.dual ? 1 : 0;
			if (a_victim) {
				a.lastChest = Chest(a_victim);
			}
			auto chosenRef = a.chosen.get();
			RE::Actor* chosen = chosenRef.get();
			const auto who = Resolve(MakePerson(chosen, a_victim, a_player), MakePerson(a_player, a_victim, a_player));
			RE::Actor* recipient = who == Who::Chosen ? chosen : who == Who::Player ? static_cast<RE::Actor*>(a_player) : nullptr;

			auto place = [&](FX::Sprite& sprite, int index, Point at, float size, RE::Actor* facing) {
				if (index < 0 || !facing) {
					FX::Drop(sprite);
					return;
				}
				// both arms start behind the actor and cross in front of the chest
				const float yaw = facing->GetAngleZ();
				const float c = std::cos(yaw), sn = std::sin(yaw);
				fx.Place(sprite, static_cast<unsigned>(index), at, size, RE::NiMatrix3({ -sn, c, 0 }, { -c, -sn, 0 }, { 0, 0, 1 }));
			};
			if (a_plan.showGrip && a_victim) {
				place(a.grip, FrameIndex(a_age, variant, 0, 34), a.lastChest, std::clamp(a_victim->GetScale(), .65f, 1.6f), a_victim);
			}
			if (!job.sent || !recipient) {
				return;
			}
			const float flight = a_age - kLaunch;
			if (a_plan.startFlight) {
				fx.Sound(static_cast<unsigned>(variant), a.lastChest);
			}
			const int frame = FrameIndex(flight, variant, 34, 48);
			if (frame >= 0) {
				fx.Link(a.link, a.lastChest, Chest(recipient), static_cast<unsigned>(frame));
			} else {
				FX::Drop(a.link);
			}
			const float arrived = a_age - kArrival;
			if (arrived >= 0.f) {
				if (a_plan.cure) {
					fx.Sound(static_cast<unsigned>(2 + variant), Chest(recipient));
				}
				const float size = std::clamp(recipient->GetScale(), .65f, 1.6f);
				place(a.halo, FrameIndex(arrived, variant, 82, 60), Chest(recipient), size, recipient);
				const float grow = std::clamp(.24f + arrived, 0.f, 1.f) * std::clamp((2.5f - arrived) * 1.6f, 0.f, 1.f);
				place(a.ring, 284, recipient->GetPosition(), size * grow, recipient);
			}
		}
	}

	void Install()
	{
		auto* handler = RE::TESDataHandler::GetSingleton();
		auto* events = RE::ScriptEventSourceHolder::GetSingleton();
		if (!handler || !events) {
			SKSE::log::error("Embrace: data handler or event source missing");
			return;
		}
		spell = handler->LookupForm<RE::SpellItem>(kSpellId, kPluginName);
		cure = handler->LookupForm<RE::SpellItem>(kCureId, kPluginName);
		auto* damage = handler->LookupForm<RE::EffectSetting>(kDamageId, kPluginName);
		if (!spell || !cure || !damage) {
			SKSE::log::error("Embrace: records missing spell={} cure={} damage={}", spell != nullptr, cure != nullptr, damage != nullptr);
			spell = nullptr;
			return;
		}
		Applied::damageId() = damage->GetFormID();
		artReady = fx.Load();
		events->AddEventSink<RE::TESMagicEffectApplyEvent>(&applied);
		SKSE::log::info("Embrace ready spell={:08X} damage={:08X} cure={:08X} art={}", spell->GetFormID(), damage->GetFormID(), cure->GetFormID(), artReady);
	}

	void OnLifecycle()
	{
		// Game thread only. A launch that still owes its life loses it here: nothing goes into the save.
		++generation;
		int owed = 0;
		for (std::size_t i = 0; i < kSlots; ++i) {
			if (jobs[i].used && jobs[i].sent && !jobs[i].cured) {
				++owed;
			}
			Release(i);
		}
		if (owed) {
			SKSE::log::info("Embrace: {} pending cure(s) dropped by the load", owed);
		}
		{
			std::scoped_lock guard(noticeLock);
			notices.clear();
		}
		active.clear();
		scanFor = scanIn = 0.f;
		fx.parent.reset();
	}

	void GiveLife(std::uint32_t a_victim, float a_amount)
	{
		if (a_amount > kEpsilon) {
			Ask(a_victim, a_amount, false, {});
		}
	}

	void Tick(bool a_charging)
	{
		if (!spell) {
			return;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* ui = RE::UI::GetSingleton();
		if (!player || !ui || ui->GameIsPaused()) {
			return;
		}
		bool any = false;
		for (const auto& job : jobs) {
			any = any || job.used;
		}
		{
			std::scoped_lock guard(noticeLock);
			for (auto& n : notices) {
				active.push_back(n);
			}
			notices.clear();
		}
		if (!any && active.empty() && !a_charging && scanFor <= 0.f) {
			return;
		}
		if (player->IsDead()) {
			OnLifecycle();
			return;
		}
		if (!player->Is3DLoaded()) {
			return;  // a transition: the clocks wait, nothing is lost
		}
		const float dt = std::clamp(RE::BSTimer::GetSingleton()->delta, 0.f, .15f);

		for (auto& n : active) {
			if (auto* victim = RE::TESForm::LookupByID<RE::Actor>(n.victim); victim && Present(victim, player)) {
				Detect(player, victim);
			}
			n.ttl -= dt;
		}
		std::erase_if(active, [](const Notice& n) { return n.ttl <= 0.f; });

		// A short fallback for a game that does not send the application event: the same effects, the same launches.
		if (a_charging) {
			scanFor = 3.5f;
		}
		if (scanFor > 0.f) {
			scanFor -= dt;
			scanIn -= dt;
			if (scanIn <= 0.f) {
				scanIn = .10f;
				if (auto* lists = RE::ProcessLists::GetSingleton()) {
					lists->ForEachHighActor([&](RE::Actor* a) {
						if (a != player && Present(a, player)) {
							Detect(player, a);
						}
						return RE::BSContainer::ForEachResult::kContinue;
					});
				}
			}
		}

		float sums[kSlots]{};
		for (std::size_t i = 0; i < kSlots; ++i) {
			if (jobs[i].used) {
				sums[i] = RateSum(jobs, victims, victims[i]);
			}
		}
		bool artWanted = false;
		for (std::size_t i = 0; i < kSlots; ++i) {
			if (!jobs[i].used) {
				continue;
			}
			auto victimRef = aux[i].victim.get();
			RE::Actor* victim = victimRef.get();
			const bool present = victim && Present(victim, player);
			Frame f;
			f.dt = dt;
			f.sum = sums[i];
			f.victimPresent = present;
			f.victimDead = present && victim->IsDead();
			f.victimLife = present ? Life(victim) : 0.f;
			// ownership outlives the reading: the job keeps its effect while it is listed
			const bool owns = KeepOwning(jobs[i], present ? LookFor(aux[i], victim) : Seen{});
			f.effectLive = owns;
			const float age = jobs[i].age;
			const auto plan = Advance(jobs[i], f);
			if (plan.startFlight) {
				SKSE::log::info("Embrace flight victim={:08X} combined={} loss={:.2f}", aux[i].victimId, jobs[i].dual, jobs[i].ledger.lost);
			}
			if (plan.cure) {
				Deliver(i, player, present ? victim : nullptr);
			}
			if (plan.noDrain) {
				SKSE::log::info("Embrace no drain victim={:08X}: no threads, no cure", aux[i].victimId);
			}
			if (artReady && !plan.noDrain) {
				artWanted = true;
				if (!fx.parent) {
					fx.Begin(player);
				}
				if (fx.parent) {
					Draw(i, age, plan, player, present ? victim : nullptr);
				}
			}
			if (plan.end) {
				SKSE::log::info("Embrace xp victim={:08X} took={:.1f} of {:.1f}", aux[i].victimId, jobs[i].ledger.lost, jobs[i].ledger.cap);
				PayXp(0x83A, Xp::Part(jobs[i].ledger.lost, jobs[i].ledger.cap));
				Release(i);
			}
		}
		if (!artWanted) {
			fx.parent.reset();
		}
	}
}
