#include "Touch/ShadowArt.h"

#include "LodestoneGuard.h"

#include "Touch/EmbraceArt.h"
#include "Touch/Shadow.h"
#include "Touch/ShotTrace.h"
#include "Touch/Xp.h"
#include "Touch/XpPay.h"

#include <RE/B/BSModelDB.h>
#include <RE/B/BSTimer.h>

#include "Touch/ShadowXp.h"
#include "Touch/Tuning.h"
#include "Touch/Twilight.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>

// The charge art in the hands of the shadow spells, the edge of the blade per hand and the probe of a hit on
// an ally. The spells themselves are launched by the engine: nothing here starts, times or ends a cast.
namespace LFW::Touch::Shadow
{
	namespace
	{
		constexpr const char* kPluginName = "Lifewarden.esl";

		using State = RE::MagicCaster::State;
		static_assert(static_cast<int>(State::kNone) == kStateNone && static_cast<int>(State::kUnk02) == kStateUnk02 &&
			static_cast<int>(State::kUnk04) == kStateUnk04 && static_cast<int>(State::kCharging) == kStateCharging &&
			static_cast<int>(State::kCasting) == kStateCasting && static_cast<int>(State::kUnk08) == kStateUnk08 &&
			static_cast<int>(State::kUnk09) == kStateUnk09, "MagicCaster::State changed: Shadow.h must follow");

		RE::SpellItem* spells[kSpellCount]{};
		RE::NiPointer<RE::NiNode> models[kSpellCount][2];
		bool ready[kSpellCount]{};
		RE::FormID projectileBase[kSpellCount][2]{};
		std::atomic<int> charging{ -1 };
		constexpr int kEmbraceIndex = 2;  // index of Shadow Embrace in kSpells
		static_assert(kSpellCount == 3 && kSpells[kEmbraceIndex].id == 0x83A, "kSpells changed: the Embrace index must follow");

		// ---- the art in the hands -------------------------------------------------------------------

		struct Hand
		{
			RE::NiPointer<RE::NiAVObject> art;
			int key{ -1 };
			float start{};

			void Reset()
			{
				if (art && art->parent) {
					art->parent->DetachChild(art.get());
				}
				art.reset();
				key = -1;
			}

			void Show(RE::NiNode* a_parent, int a_spell, int a_style, float a_t, bool a_firstPerson, float a_dir)
			{
				if (!a_parent || a_spell < 0 || !ready[a_spell]) {
					Reset();
					return;
				}
				const int wanted = a_spell * 2 + a_style;
				if (!art || a_parent != art->parent || key != wanted) {
					Reset();
					auto* model = models[a_spell][a_style].get();
					art.reset(static_cast<RE::NiAVObject*>(model->Clone()));
					if (!art || art.get() == model) {
						art.reset();
						return;
					}
					a_parent->AttachChild(art.get());
					if (art->parent != a_parent) {
						art.reset();
						return;
					}
					key = wanted;
					start = a_t;
				}
				const float a = Angle(a_dir, a_t, start);
				art->local.rotate = RE::NiMatrix3({ std::cos(a), 0, -std::sin(a) }, { 0, 1, 0 }, { std::sin(a), 0, std::cos(a) });
				art->local.translate = { 0, 0, 0 };
				art->local.scale = Scale(a_firstPerson, a_t, start, a);
				RE::NiUpdateData u{};
				u.time = a_t;
				art->Update(u);
			}
		};

		Hand hands[2];
		int lastMode{};

		void ClearArt()
		{
			for (auto& h : hands) {
				h.Reset();
			}
			lastMode = 0;
			charging = -1;
		}

		float Now()
		{
			return static_cast<float>(RE::BSTimer::GetSingleton()->smoothedRunTimeMS) * .001f;
		}

		// ---- the shot trace -----------------------------------------------------------------------
		// A line at the birth and one at the end of every bolt of the three shadow spells: where it started, which actor was
		// nearest to its line, where it ended, what the engine says it hit, and how closest it came to that actor. Nothing runs
		// for a missile that is not one of ours but the comparison of its base. A cast that took the magic and gave no bolt
		// in a second says so too.
		constexpr std::uint32_t kTraceIds[6] = { 0x822, 0x826, 0x833, 0x838, 0x845, 0x84A };
		constexpr double kBoltWindow = 1.0;       // seconds a cast has to show a bolt
		constexpr float kShotQuiet = .3f;         // seconds with no update that end a bolt
		constexpr float kShotMost = 15.f;         // seconds that end a bolt whatever
		constexpr float kReach = 4096.f;          // the line the nearest actor is looked for on
		RE::FormID traceBase[6]{};

		struct Shot
		{
			RE::FormID ref{};
			RE::FormID base{};
			int hand{};
			float born{};
			float seen{};
			ShotTrace::Point last{};
			float moved{};
			std::uint32_t flags{};
			int result{};
			int impacts{};
			std::string hit{ "nothing" };
			RE::FormID closest{};
			ShotTrace::Approach approach;
		};
		std::mutex shotLock;
		std::vector<Shot> shots;
		ShotTrace::CastWatch castWatch;
		const char* watchSpell[2]{ "", "" };
		float watchMagicka[2]{};
		bool resumeShots = false;  // the game was paused: the clocks of the trace start again
		float lastShotSweep = -1.f;
		bool prevCasting[2]{};

		ShotTrace::Point Pt(const RE::NiPoint3& a) { return { a.x, a.y, a.z }; }

		// Where an actor is aimed at: the middle of it.
		ShotTrace::Point Middle(RE::Actor* a_actor)
		{
			auto p = Pt(a_actor->GetPosition());
			p.z += a_actor->GetHeight() * .5f;
			return p;
		}

		bool IsTraced(RE::FormID a_base)
		{
			for (const auto id : traceBase) {
				if (id && id == a_base) {
					return true;
				}
			}
			return false;
		}

		void ShotBorn(RE::MissileProjectile* a_missile, RE::FormID a_base, float a_now)
		{
			const auto& data = a_missile->GetProjectileRuntimeData();
			const auto at = Pt(a_missile->GetPosition());
			auto dir = Pt(data.linearVelocity);
			if (ShotTrace::Length(dir) <= 0.f) {
				dir = Pt(data.velocity);
			}
			const float len = ShotTrace::Length(dir);
			if (len > 0.f) {
				dir = { dir.x / len, dir.y / len, dir.z / len };
			}
			const float reach = data.range > 0.f ? std::min(data.range, kReach) : kReach;
			const ShotTrace::Point end{ at.x + dir.x * reach, at.y + dir.y * reach, at.z + dir.z * reach };
			std::vector<ShotTrace::Candidate> around;
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				lists->ForEachHighActor([&](RE::Actor* a) {
					if (a && a != player && !a->IsDead() && a->Is3DLoaded()) {
						around.push_back({ a->GetFormID(), Middle(a) });
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			const auto closest = ShotTrace::NearestToSegment(around, at, end);
			Shot shot;
			shot.ref = a_missile->GetFormID();
			shot.base = a_base;
			shot.hand = static_cast<int>(data.castingSource);
			shot.born = a_now;
			shot.seen = a_now;
			shot.last = at;
			shot.closest = closest ? closest->id : 0;
			if (closest) {
				const auto* a = RE::TESForm::LookupByID<RE::Actor>(closest->id);
				SKSE::log::info("Shadow shot born ref={:08X} base={:08X} hand={} at=({:.0f},{:.0f},{:.0f}) dir=({:.2f},{:.2f},{:.2f}) range={:.0f} nearest={:08X} off-line={:.0f} to-it={:.0f} actors={}",
					shot.ref, a_base, shot.hand, at.x, at.y, at.z, dir.x, dir.y, dir.z, data.range, closest->id, closest->distance,
					a ? ShotTrace::Length(Middle(const_cast<RE::Actor*>(a)) - at) : -1.f, around.size());
			} else {
				SKSE::log::info("Shadow shot born ref={:08X} base={:08X} hand={} at=({:.0f},{:.0f},{:.0f}) dir=({:.2f},{:.2f},{:.2f}) range={:.0f} nearest=none actors={}",
					shot.ref, a_base, shot.hand, at.x, at.y, at.z, dir.x, dir.y, dir.z, data.range, around.size());
			}
			std::scoped_lock guard(shotLock);
			castWatch.Born(data.flags.any(RE::Projectile::Flags::kIsDual) ? 3 : (shot.hand == 0 ? 1 : (shot.hand == 1 ? 2 : 0)), a_now);
			if (shots.size() >= 32) {
				shots.erase(shots.begin());
			}
			shots.push_back(std::move(shot));
		}

		void ShotEnd(const Shot& a_shot, const char* a_reason, float a_now)
		{
			if (a_shot.approach.Any()) {
				SKSE::log::info("Shadow shot end ref={:08X} base={:08X} reason={} at=({:.0f},{:.0f},{:.0f}) moved={:.0f} life={:.2f}s hit={} impacts={} result={} flags={:X} least-approach={:.0f} to {:08X} in {} steps",
					a_shot.ref, a_shot.base, a_reason, a_shot.last.x, a_shot.last.y, a_shot.last.z, a_shot.moved, a_now - a_shot.born, a_shot.hit, a_shot.impacts,
					a_shot.result, a_shot.flags, a_shot.approach.least, a_shot.closest, a_shot.approach.steps);
			} else {
				SKSE::log::info("Shadow shot end ref={:08X} base={:08X} reason={} at=({:.0f},{:.0f},{:.0f}) moved={:.0f} life={:.2f}s hit={} impacts={} result={} flags={:X} least-approach=none (actor {:08X})",
					a_shot.ref, a_shot.base, a_reason, a_shot.last.x, a_shot.last.y, a_shot.last.z, a_shot.moved, a_now - a_shot.born, a_shot.hit, a_shot.impacts,
					a_shot.result, a_shot.flags, a_shot.closest);
			}
		}

		// After the engine's own update of the bolt: where it is now, what it touched, and whether it is over.
		void ShotStep(RE::MissileProjectile* a_missile, float a_now)
		{
			const auto ref = a_missile->GetFormID();
			std::scoped_lock guard(shotLock);
			auto it = std::find_if(shots.begin(), shots.end(), [&](const Shot& s) { return s.ref == ref; });
			if (it == shots.end()) {
				return;
			}
			auto& data = a_missile->GetProjectileRuntimeData();
			const auto at = Pt(a_missile->GetPosition());
			if (it->closest) {
				if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(it->closest)) {
					it->approach.Add(Middle(actor), it->last, at);
				}
			}
			it->last = at;
			it->seen = a_now;
			it->moved = data.distanceMoved;
			it->flags = data.flags.underlying();
			it->result = static_cast<int>(a_missile->GetMissileRuntimeData().impactResult);
			int count = 0;
			for (auto* impact : data.impacts) {
				if (!impact) {
					continue;
				}
				if (++count == 1) {
					if (auto target = impact->collidee.get()) {
						it->hit = target->As<RE::Actor>() ? std::format("actor {:08X}", target->GetFormID()) : std::format("object {:08X}", target->GetFormID());
					} else {
						it->hit = std::format("terrain or nothing (layer {})", static_cast<int>(impact->collidedLayer.underlying()));
					}
				}
			}
			it->impacts = count;
			if (data.flags.any(RE::Projectile::Flags::kDestroyed)) {
				ShotEnd(*it, "destroyed", a_now);
				shots.erase(it);
			}
		}

		// A bolt that stopped updating is over, whatever took it; a cast that took the magic and gave no bolt is told.
		void ShotSweep(float a_now)
		{
			std::scoped_lock guard(shotLock);
			// A pause or a stall is not time the bolts or the casts had: they start their clocks again.
			if (resumeShots || (lastShotSweep >= 0.f && a_now - lastShotSweep > .5f)) {
				for (auto& s : shots) {
					s.seen = a_now;
				}
				castWatch.Resume(a_now);
				resumeShots = false;
			}
			lastShotSweep = a_now;
			for (auto it = shots.begin(); it != shots.end();) {
				const bool quiet = a_now - it->seen > kShotQuiet;
				if (quiet || a_now - it->born > kShotMost) {
					ShotEnd(*it, quiet ? "vanished (no update)" : "too long", a_now);
					it = shots.erase(it);
				} else {
					++it;
				}
			}
			for (int hand = 0; hand < 2; ++hand) {
				if (castWatch.Expired(hand, a_now, kBoltWindow)) {
					auto* player = RE::PlayerCharacter::GetSingleton();
					SKSE::log::warn("Shadow cast {}: the {} hand cast and no bolt of ours was born in {:.0f} s (magicka {:.1f} then, {:.1f} now)", watchSpell[hand],
						hand ? "right" : "left", kBoltWindow, watchMagicka[hand], player ? player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kMagicka) : -1.f);
				}
			}
		}

		// The edge of the casting state of a hand that carries a shadow spell: the magic is taken there.
		void ShotCasts(const HandFacts (&a_facts)[2], float a_now)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			for (int i = 0; i < 2; ++i) {
				const bool casting = a_facts[i].spell >= 0 && a_facts[i].state == kStateCasting;
				if (casting && !prevCasting[i]) {
					std::scoped_lock guard(shotLock);
					if (!castWatch.armed[i]) {
						watchSpell[i] = kSpells[a_facts[i].spell].name;
						watchMagicka[i] = player ? player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kMagicka) : -1.f;
					}
					castWatch.Arm(i, a_now);
				}
				prevCasting[i] = casting;
			}
		}

		// ---- a shadow spell that reaches an ally (probe) --------------------------------------------
		// Damage must never land on the player or a member of the group. The effect carries conditions that
		// refuse it; this probe only reports what the game did anyway (life, combat, hostility), so a test
		// can prove it. The bounty is not visible from here.

		struct Watch
		{
			RE::FormID id{};
			float life0{};
			float start{};
			int next{};
			int spell{};
		};
		constexpr float kWatchAt[] = { .25f, 1.f, 3.f };
		std::vector<Watch> watches;

		// Experience of Shadow Blade and Wither: the life the victim loses after the hit, over what the spell can do,
		// read when the effect is over. (Shadow Embrace is paid by its own ledger, in EmbraceArt.cpp.)
		ShadowXp::LifeRing lifeRing;
		ShadowXp::SiphonBook siphonBook;
		RE::BGSPerk* bladePerks[3]{};  // Open Wound 1 and 2, Executioner (hidden, given by the talents)
		ShadowXp::Pairing pairing;
		ShadowXp::Book xpBook;
		float lastSweep{};

		// Twilight: after a cure the shadow spells cost 25% less for 8 s, after a shadow hit the cures do. The discount adds
		// to the talents' own (Cold Edge) over the base cost of the table, and the result is rounded once. The costs live
		// in memory only: a load puts the records back by itself, and the talent script writes its own again.
		struct TwilightState
		{
			bool enabled{};
			int mode{};                // 0 none, 1 shadow spells cheaper, 2 cure spells cheaper
			double until{};
			RE::SpellItem* spell[9]{};  // the three shadow spells, then the six cure hands
			Twilight::Slot slot[9]{};
		};
		TwilightState twi;
		std::mutex twiLock;
		constexpr std::uint32_t kTwiCureHands[6] = { 0x802, 0x806, 0x80A, 0x80E, 0x812, 0x816 };
		constexpr float kTwiDiscount = .25f;
		constexpr double kTwiSeconds = 8.0;

		double TwiNow()
		{
			using namespace std::chrono;
			return duration<double>(steady_clock::now().time_since_epoch()).count();
		}

		void TwiRestoreLocked()
		{
			for (int i = 0; i < 9; ++i) {
				if (twi.slot[i].changed && twi.spell[i]) {
					twi.spell[i]->data.costOverride = twi.slot[i].Restore(twi.spell[i]->data.costOverride);
				}
				twi.slot[i].changed = false;
			}
			twi.mode = 0;
		}

		void TwiArmLocked(int a_mode)
		{
			TwiRestoreLocked();
			if (!twi.enabled) {
				return;
			}
			const int from = a_mode == 1 ? 0 : 3;
			const int to = a_mode == 1 ? 3 : 9;
			for (int i = from; i < to; ++i) {
				auto* sp = twi.spell[i];
				const auto* row = Xp::Find((i < 3 ? kSpells[i].id : kTwiCureHands[i - 3]));
				if (!sp || !row || sp->data.costOverride == 0) {
					continue;
				}
				const auto before = static_cast<std::uint32_t>(sp->data.costOverride);
				sp->data.costOverride = twi.slot[i].Arm(before, static_cast<std::uint32_t>(row->baseCost), kTwiDiscount);
				SKSE::log::info("Twilight {} cost {} -> {}", row->name, before, sp->data.costOverride);
			}
			twi.mode = a_mode;
			twi.until = TwiNow() + kTwiSeconds;
		}

		void TwiTick()
		{
			std::scoped_lock guard(twiLock);
			if (twi.mode && TwiNow() >= twi.until) {
				SKSE::log::info("Twilight ends: 8 s");
				TwiRestoreLocked();
			}
		}

		void TwiShadowHit()
		{
			std::scoped_lock guard(twiLock);
			if (twi.enabled) {
				SKSE::log::info("Twilight: a shadow spell hit; the cures cost less");
				TwiArmLocked(2);
			}
		}
		std::mutex hitLock;
		struct PendingHit
		{
			RE::FormID id;
			int spell;
			RE::FormID source;
			RE::FormID projectile;
			std::uint32_t flags;
		};
		std::vector<PendingHit> pendingHits;

		bool IsAlly(RE::Actor* a_actor)
		{
			// Same rule as the conditions on the damage effect: the player, a group member, and a commanded actor
			// that is not hostile to the player (a necromancer's reanimated dead and a hostile conjurer's atronach
			// are enemies and take the damage).
			auto* player = RE::PlayerCharacter::GetSingleton();
			return a_actor && (a_actor == player || a_actor->IsPlayerTeammate() || (a_actor->IsCommandedActor() && !a_actor->IsHostileToActor(player)));
		}

		int SpellOfHit(const RE::TESHitEvent* a_event)
		{
			for (int i = 0; i < kSpellCount; ++i) {
				if ((spells[i] && a_event->source == spells[i]->GetFormID()) ||
					(a_event->projectile && (a_event->projectile == projectileBase[i][0] || a_event->projectile == projectileBase[i][1]))) {
					return i;
				}
			}
			return -1;
		}

		class Hits final : public RE::BSTEventSink<RE::TESHitEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
			{
				if (a_event && a_event->target) {
					const int spell = SpellOfHit(a_event);
					if (spell >= 0) {
						std::scoped_lock guard(hitLock);
						if (pendingHits.size() < 16) {
							pendingHits.push_back({ a_event->target->GetFormID(), spell, a_event->source, a_event->projectile,
								static_cast<std::uint32_t>(a_event->flags.underlying()) });
						}
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		} hitSink;

		// What the victim lost, paid when its window is over (or when the spell is cast over it again).
		void SettleWindow(const ShadowXp::Window& a_window)
		{
			auto* actor = RE::TESForm::LookupByID<RE::Actor>(a_window.id);
			const bool dead = !actor || actor->IsDead();
			const float now = dead ? 0.f : actor->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
			const float part = xpBook.Pay(a_window, now, dead);
			SKSE::log::info("Shadow xp {} victim={:08X} before={:.1f} now={:.1f} dead={} of {:.1f} part={:.3f}", kSpells[a_window.spell].name, a_window.id,
				a_window.life0, now, dead, a_window.total, part);
			PayXp(kSpells[a_window.spell].id, part);
		}

		// The life of the hostile actors near the player, every frame, so that the life before a blow can be read after it.
		void NoteLives(float a_now)
		{
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				int seen = 0;
				lists->ForEachHighActor([&](RE::Actor* a_actor) {
					if (a_actor && !a_actor->IsDead() && !IsAlly(a_actor)) {
						lifeRing.Note(a_actor->GetFormID(), a_now, a_actor->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth));
					}
					return ++seen < 64 ? RE::BSContainer::ForEachResult::kContinue : RE::BSContainer::ForEachResult::kStop;
				});
			}
			if (a_now - lastSweep > 2.f) {
				lastSweep = a_now;
				lifeRing.Sweep(a_now);
			}
		}

		// The Wither effects of the player on a victim, oldest first.
		std::vector<RE::ActiveEffect*> WithersOn(RE::Actor* a_victim)
		{
			std::vector<RE::ActiveEffect*> out;
			auto* list = a_victim->AsMagicTarget()->GetActiveEffectList();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!list || !spells[1] || !player) {
				return out;
			}
			const auto handle = player->GetHandle();
			for (auto* x : *list) {
				if (x && x->spell == static_cast<RE::MagicItem*>(spells[1]) && x->caster == handle &&
					!x->flags.any(RE::ActiveEffect::Flag::kDispelled, RE::ActiveEffect::Flag::kInactive)) {
					out.push_back(x);
				}
			}
			std::sort(out.begin(), out.end(), [](const RE::ActiveEffect* a, const RE::ActiveEffect* b) { return a->elapsedSeconds > b->elapsedSeconds; });
			return out;
		}

		void SpreadFrom(RE::Actor* a_dead, float a_now);

		// The Wither effect of the player on every hostile near, read about ten times a second: who has it now is who is counted when
		// it dies, with a window of experience or without one, and the limit of one (two with the Tormentor) comes from this reading too.
		ShadowXp::Withered withered;
		ShadowXp::SpreadSkip spreadSkip;
		std::atomic_uint spreadEpoch{};
		float lastWitherScan{ -1.f };

		void ScanWithers(float a_now)
		{
			if (a_now - lastWitherScan < .1f && a_now >= lastWitherScan) {
				return;
			}
			lastWitherScan = a_now;
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists) {
				return;
			}
			const auto most = static_cast<std::size_t>(Tuning::WitherMax());
			int seen = 0;
			lists->ForEachHighActor([&](RE::Actor* a) {
				if (a && !a->IsDead() && !IsAlly(a)) {
					auto effects = WithersOn(a);
					withered.Seen(a->GetFormID(), static_cast<int>(effects.size()), a_now);
					for (std::size_t i = 0; effects.size() - i > most; ++i) {
						SKSE::log::info("Wither on {:08X}: the oldest ends ({} running, {} allowed)", a->GetFormID(), effects.size() - i, most);
						effects[i]->Dispel(true);
					}
				}
				return ++seen < 64 ? RE::BSContainer::ForEachResult::kContinue : RE::BSContainer::ForEachResult::kStop;
			});
		}

		// Whatever the victim of a Wither dies of, while the Wither runs: the windows are paid, the Grave Tithe gives magicka back, and the
		// Spreading Rot passes the Wither on. Once per death, however many Withers were on it.
		void WitherDeaths(float a_now)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			const auto dead = withered.Died(
				[](std::uint32_t id) {
					auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
					return actor && actor->IsDead();
				},
				a_now);
			for (const auto id : dead) {
				auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
				for (const auto& w : xpBook.TakeVictim(id, 1)) {
					SettleWindow(w);
				}
				if (!actor || !player || !spells[1]) {
					continue;
				}
				SKSE::log::info("Wither death {:08X}: tithe={} rot={}", id, Tuning::GraveTithe(), Tuning::SpreadingRot());
				if (Tuning::GraveTithe()) {
					// What the player pays for the spell now, skill, perks and Twilight included (the script reads the same number).
					const float cost = spells[1]->CalculateMagickaCost(player);
					const float back = ShadowXp::Tithe(cost);
					if (back > 0.f) {
						player->AsActorValueOwner()->RestoreActorValue(RE::ActorValue::kMagicka, back);
					}
					SKSE::log::info("Grave Tithe: cost {:.1f}, {:.1f} magicka back", cost, back);
				}
				if (Tuning::SpreadingRot()) {
					SpreadFrom(actor, a_now);
				}
			}
		}

		// What one Blade can take from this victim, the player's hidden perks included (the heal never goes past it).
		float SiphonCap(RE::Actor* a_victim, float a_life0, float a_total)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !a_victim) {
				return a_total;
			}
			const auto has = [&](int i) { return bladePerks[i] && player->HasPerk(bladePerks[i]); };
			const int wound = has(1) ? 2 : (has(0) ? 1 : 0);
			const float max = a_victim->GetActorValueMax(RE::ActorValue::kHealth);
			const float factor = ShadowXp::BladeFactor(wound, !WithersOn(a_victim).empty(), has(2), max > 0.f && a_life0 >= 0.f ? a_life0 / max : -1.f);
			// What the engine says the Blade is worth with no target: the perks that do not look at the victim, and the channel the
			// Lodestone keeps for the Intelligence Matters, start from the record's number. The arguments are (owner, spell, no target, &value).
			float asked = a_total;
			if (spells[0]) {
				float value = a_total;
				RE::BGSEntryPoint::HandleEntryPoint(RE::BGSEntryPoint::ENTRY_POINT::kModSpellMagnitude, player, spells[0], static_cast<RE::Actor*>(nullptr), &value);
				if (std::isfinite(value) && value >= 0.f) {
					asked = value;
				}
			}
			SKSE::log::info("Siphon ceiling victim={:08X}: record {:.1f} asked {:.1f} x {:.2f} (wound {} executioner {}) = {:.1f}", a_victim->GetFormID(), a_total, asked,
				factor, wound, has(2), asked * factor);
			return asked * factor;
		}

		// Siphon: a Blade that took life heals a part of it as soon as the loss is read, not when its window ends. One blow, one cure.
		void SiphonTick(float a_now)
		{
			const float share = Tuning::SiphonShare();
			if (share <= 0.f) {
				return;
			}
			const auto cures = siphonBook.Tick(a_now, share, [](std::uint32_t id) {
				auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
				const bool dead = !actor || actor->IsDead();
				return std::make_pair(dead ? 0.f : actor->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth), dead);
			});
			for (const auto& cure : cures) {
				SKSE::log::info("Siphon victim={:08X} heal={:.2f}", cure.id, cure.heal);
				Embrace::GiveLife(cure.id, cure.heal);
			}
		}

		struct SpreadDone : RE::BSScript::IStackCallbackFunctor
		{
			SpreadDone(RE::FormID a_victim, unsigned a_epoch) : victim(a_victim), epoch(a_epoch) {}
			void operator()(RE::BSScript::Variable a_result) override
			{
				if (a_result.Unpack<bool>()) {
					return;
				}
				SKSE::GetTaskInterface()->AddTask([id = victim, e = epoch] {
					if (e != spreadEpoch.load()) {
						return;
					}
					const bool removed = xpBook.RemoveNewest(id, 1);
					SKSE::log::warn("Spreading Rot REFUSED by the Lodestone victim={:08X}; its window is dropped unpaid ({})", id, removed);
				});
			}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
			RE::FormID victim;
			unsigned epoch;
		};

		void SpreadFrom(RE::Actor* a_dead, float a_now)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* lists = RE::ProcessLists::GetSingleton();
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!player || !lists || !vm || !spells[1]) {
				return;
			}
			std::vector<ShadowXp::Candidate> around;
			std::map<RE::FormID, RE::Actor*> byId;
			lists->ForEachHighActor([&](RE::Actor* a) {
				if (a && a != a_dead && !a->IsDead() && !IsAlly(a) && a->IsHostileToActor(player) && a->Is3DLoaded()) {
					const bool has = !WithersOn(a).empty() || xpBook.Count(a->GetFormID(), 1) > 0;
					around.push_back({ a->GetFormID(), a->GetPosition().GetDistance(a_dead->GetPosition()), has });
					byId[a->GetFormID()] = a;
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			const auto pick = ShadowXp::SpreadTarget(around);
			if (!pick) {
				SKSE::log::info("Spreading Rot: nobody within {:.0f} of {:08X}", ShadowXp::kSpreadRadius, a_dead->GetFormID());
				return;
			}
			auto* target = byId[*pick];
			if (!LodestoneGuard::Present() || spells[1]->effects.empty() || !spells[1]->effects[0]) {
				SKSE::log::warn("Spreading Rot: the Lodestone or the effect is missing for {:08X}", *pick);
				return;
			}
			const auto& item = spells[1]->effects[0]->effectItem;
			const float dur = static_cast<float>(item.duration);
			// The window opens at once, whether or not a hit event comes; a refusal below takes it back out.
			ShadowXp::Window window;
			window.id = *pick;
			window.spell = 1;
			window.life0 = std::max(lifeRing.Before(*pick, a_now), target->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth));
			window.total = dur > 0.f ? item.magnitude * dur : item.magnitude;
			window.endAt = a_now + (dur > 0.f ? std::min(dur + .4f, 12.f) : .6f);
			spreadSkip.Arm(*pick, a_now);
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new SpreadDone(*pick, spreadEpoch.load()) };
			RE::SpellItem* spellArg = spells[1];
			RE::Actor* targetArg = target;
			RE::Actor* casterArg = player;
			const bool sent = vm->DispatchStaticCall(RE::BSFixedString("Lodestone"), RE::BSFixedString("ApplySpellTo"),
				RE::MakeFunctionArguments(std::move(spellArg), std::move(targetArg), std::move(casterArg), static_cast<float>(item.magnitude), false), done);
			SKSE::log::info("Spreading Rot: {:08X} -> {:08X}, sent={} window before={:.1f} total={:.1f}", a_dead->GetFormID(), *pick, sent, window.life0, window.total);
			if (!sent) {
				spreadSkip.Take(*pick, a_now + 100.f);
				return;
			}
			if (const auto old = xpBook.Open(window, static_cast<std::size_t>(Tuning::WitherMax()))) {
				SettleWindow(*old);
			}
		}

		void UpdateProbe(float a_now)
		{
			TwiTick();
			ShotSweep(a_now);
			NoteLives(a_now);
			std::vector<PendingHit> hits;
			{
				std::scoped_lock guard(hitLock);
				hits.swap(pendingHits);
			}
			auto* player = RE::PlayerCharacter::GetSingleton();
			for (const auto& hit : hits) {
				const auto id = hit.id;
				const auto spell = hit.spell;
				auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
				if (!actor) {
					continue;
				}
				const bool ally = IsAlly(actor);
				const bool isNew = pairing.IsNew(id, spell, a_now);
				const float life = actor->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
				SKSE::log::info("Shadow hit {} on {:08X} ally={} player={} teammate={} commanded={} life={:.1f} combat={} new={} source={:08X} projectile={:08X} flags={:X}",
					kSpells[spell].name, id, ally, actor == player, actor->IsPlayerTeammate(), actor->IsCommandedActor(), life, actor->IsInCombat(), isNew,
					hit.source, hit.projectile, hit.flags);
				if (!isNew) {
					continue;  // the second event of a hit already counted
				}
				if (spell == 1 && spreadSkip.Take(id, a_now)) {
					SKSE::log::info("Shadow hit {:08X}: the spread Wither, its window is open already", id);
					continue;
				}
				if (!ally) {
					TwiShadowHit();
				}
				if (spell < 2 && !ally && spells[spell] && !spells[spell]->effects.empty()) {
					const auto* item = spells[spell]->effects[0] ? &spells[spell]->effects[0]->effectItem : nullptr;
					if (item) {
						const float dur = static_cast<float>(item->duration);
						ShadowXp::Window window;
						window.id = id;
						window.spell = spell;
						window.life0 = lifeRing.Before(id, a_now);
						if (window.life0 < 0.f && !actor->IsDead()) {
							window.life0 = life;  // never read before the blow: the life now is all there is
						}
						window.total = dur > 0.f ? item->magnitude * dur : item->magnitude;
						window.endAt = a_now + (dur > 0.f ? std::min(dur + .4f, 12.f) : .6f);
						SKSE::log::info("Shadow window {} victim={:08X} before={:.1f} total={:.1f}", kSpells[spell].name, id, window.life0, window.total);
						if (const auto old = xpBook.Open(window, spell == 1 ? static_cast<std::size_t>(Tuning::WitherMax()) : 1)) {
							SettleWindow(*old);
						}
						if (spell == 0 && Tuning::SiphonShare() > 0.f) {
							siphonBook.Open({ id, window.life0, SiphonCap(actor, window.life0, window.total), window.endAt });
						}
					}
				}
				if (ally && watches.size() < 4) {
					watches.push_back({ id, life, a_now, 0, spell });
				}
			}
			for (const auto& due : xpBook.TakeDue(a_now)) {
				SettleWindow(due);
			}
			SiphonTick(a_now);
			ScanWithers(a_now);
			WitherDeaths(a_now);
			for (auto it = watches.begin(); it != watches.end();) {
				if (a_now - it->start < kWatchAt[it->next]) {
					++it;
					continue;
				}
				if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(it->id)) {
					const float life = actor->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
					SKSE::log::info("Shadow ally watch {} {:08X} +{:.2f}s life={:.1f} delta={:.1f} combat={} hostile-to-player={}", kSpells[it->spell].name,
						it->id, kWatchAt[it->next], life, life - it->life0, actor->IsInCombat(), actor == player ? false : actor->IsHostileToActor(player));
				}
				if (++it->next >= static_cast<int>(sizeof(kWatchAt) / sizeof(kWatchAt[0]))) {
					it = watches.erase(it);
				} else {
					++it;
				}
			}
		}

		// ---- the per-frame update --------------------------------------------------------------------

		void Update()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* ui = RE::UI::GetSingleton();
			auto* camera = RE::PlayerCamera::GetSingleton();
			if (!player || !ui || !camera) {
				return;
			}
			if (ui->GameIsPaused()) {
				resumeShots = true;
				return;
			}
			const float now = Now();
			UpdateProbe(now);  // reads hits whatever the hands carry: sheathing in the middle must not lose a reading
			if (!player->Is3DLoaded() || player->IsDead() || !player->AsActorState()->IsWeaponDrawn()) {
				prevCasting[0] = prevCasting[1] = false;
				ClearArt();
				return;
			}
			using Source = RE::MagicSystem::CastingSource;
			HandFacts facts[2];
			for (unsigned i = 0; i < 2; ++i) {
				auto* caster = player->GetMagicCaster(i ? Source::kRightHand : Source::kLeftHand);
				if (!caster || !caster->currentSpell) {
					continue;
				}
				for (int s = 0; s < kSpellCount; ++s) {
					if (spells[s] && caster->currentSpell == static_cast<RE::MagicItem*>(spells[s])) {
						facts[i] = { s, static_cast<int>(caster->state.get()), caster->GetIsDualCasting() };
					}
				}
			}
			ShotCasts(facts, now);
			const auto charge = Judge(facts);
			charging = Leading(charge);
			if (!charge.mask) {
				ClearArt();
				return;
			}
			const bool firstPerson = camera->IsInFirstPerson();
			auto* root = player->Get3D(firstPerson);
			if (!root) {
				ClearArt();
				return;
			}
			for (int i = 0; i < 2; ++i) {
				if (!(charge.mask & (1 << i))) {
					hands[i].Reset();
					continue;
				}
				auto* node = root->GetObjectByName(RE::BSFixedString(i ? "NPC R MagicNode [RMag]" : "NPC L MagicNode [LMag]"));
				hands[i].Show(node ? node->AsNode() : nullptr, charge.spell[i], Style(charge.dual), now, firstPerson, i ? 1.f : -1.f);
			}
			const int mode = charge.mask + (charge.dual ? 4 : 0) + (firstPerson ? 8 : 0) + 16 * (charge.spell[0] >= 0 ? charge.spell[0] : charge.spell[1]);
			if (lastMode != mode) {
				SKSE::log::info("Shadow charge spell={} mask={} combined={} first-person={} nodes L={} R={}", kSpells[Leading(charge)].name, charge.mask,
					charge.dual, firstPerson, static_cast<bool>(hands[0].art), static_cast<bool>(hands[1].art));
			}
			lastMode = mode;
		}

		class Frames final : public RE::BSTEventSink<RE::InputEvent*>
		{
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const*, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				Update();
				Embrace::Tick(charging.load() == kEmbraceIndex);
				return RE::BSEventNotifyControl::kContinue;
			}
		} frames;

		// ---- the edge of the blade per hand -----------------------------------------------------------

		struct BladeView
		{
			static inline RE::FormID violet{}, crimson{};
			static inline std::atomic<unsigned> reported{ 0 };

			static void Draw(RE::MissileProjectile* a_missile)
			{
				auto* base = a_missile->GetBaseObject();
				if (!base || (base->GetFormID() != violet && base->GetFormID() != crimson)) {
					return;
				}
				const auto& data = a_missile->GetProjectileRuntimeData();
				using Source = RE::MagicSystem::CastingSource;
				using Mode = Blade::Mode;
				const auto choice = Blade::Select(base->GetFormID() == violet, base->GetFormID() == crimson,
					data.flags.all(RE::Projectile::Flags::kIsDual), data.castingSource == Source::kLeftHand, data.castingSource == Source::kRightHand);
				auto* root = a_missile->Get3D();
				if (!root) {
					return;
				}
				bool shown = choice == Mode::Combined;
				if (choice == Mode::Left || choice == Mode::Right) {
					static const RE::BSFixedString leftName("LFWBladeLeft"), rightName("LFWBladeRight");
					shown = Blade::Apply(choice, root->GetObjectByName(leftName), root->GetObjectByName(rightName));
				}
				const unsigned bit = 1u << (static_cast<unsigned>(choice) + (shown ? 0u : 8u));
				if ((reported.load(std::memory_order_relaxed) & bit) == 0 && !(reported.fetch_or(bit) & bit)) {
					SKSE::log::info("Shadow blade base={:08X} source={} mode={} visible={}", base->GetFormID(), static_cast<int>(data.castingSource),
						static_cast<int>(choice), shown);
				}
			}

			static void Tick(RE::MissileProjectile* a_missile, float a_delta)
			{
				Draw(a_missile);
				const auto* base = a_missile->GetBaseObject();
				const bool traced = base && IsTraced(base->GetFormID());
				if (traced) {
					bool known = false;
					{
						std::scoped_lock guard(shotLock);
						known = std::any_of(shots.begin(), shots.end(), [&](const Shot& s) { return s.ref == a_missile->GetFormID(); });
					}
					if (!known) {
						ShotBorn(a_missile, base->GetFormID(), Now());
					}
				}
				original(a_missile, a_delta);
				if (traced) {
					ShotStep(a_missile, Now());
				}
			}

			static inline REL::Relocation<decltype(Tick)> original;
		};
	}

	void TwilightEnable(bool a_on)
	{
		std::scoped_lock guard(twiLock);
		if (!a_on) {
			TwiRestoreLocked();
		}
		twi.enabled = a_on;
	}

	void TwilightCure()
	{
		std::scoped_lock guard(twiLock);
		if (!twi.enabled) {
			return;
		}
		SKSE::log::info("Twilight: a cure landed; the shadow spells cost less");
		TwiArmLocked(1);
	}

	int Charging()
	{
		return charging.load();
	}

	void Install()
	{
		auto* handler = RE::TESDataHandler::GetSingleton();
		auto* devices = RE::BSInputDeviceManager::GetSingleton();
		if (!handler || !devices) {
			SKSE::log::error("Shadow: data handler or input manager missing");
			return;
		}
		for (int i = 0; i < 3; ++i) {
			bladePerks[i] = handler->LookupForm<RE::BGSPerk>(0x850 + i, kPluginName);
		}
		int loaded = 0;
		for (int s = 0; s < kSpellCount; ++s) {
			spells[s] = handler->LookupForm<RE::SpellItem>(kSpells[s].id, kPluginName);
			ready[s] = spells[s] != nullptr;
			twi.spell[s] = spells[s];
			for (int style = 0; style < 2 && ready[s]; ++style) {
				const auto path = fmt::format(R"(Lifewarden\{}\{}.nif)", kSpells[s].folder, style ? "ChargeCrimson" : "ChargeViolet");
				RE::BSModelDB::Demand(path.c_str(), models[s][style], RE::BSModelDB::DBTraits::ArgsType{});
				if (!models[s][style]) {
					SKSE::log::error("Shadow: missing {}", path);
					ready[s] = false;
				}
			}
			for (int p = 0; p < 2; ++p) {
				if (kSpells[s].projectiles[p]) {
					if (auto* base = handler->LookupForm<RE::BGSProjectile>(kSpells[s].projectiles[p], kPluginName)) {
						projectileBase[s][p] = base->GetFormID();
					}
				}
			}
			loaded += ready[s] ? 1 : 0;
		}
		// The edge per hand belongs to the blade only; the trace follows the bolts of all three spells. A flat hook on the
		// missile update, 0xAB on SE and AE.
		bool hooked = false;
		for (int i = 0; i < 6; ++i) {
			if (auto* base = handler->LookupForm<RE::BGSProjectile>(kTraceIds[i], kPluginName)) {
				traceBase[i] = base->GetFormID();
			}
		}
		const bool anyTraced = std::any_of(std::begin(traceBase), std::end(traceBase), [](RE::FormID id) { return id != 0; });
		if (!REL::Module::IsVR() && (anyTraced || (projectileBase[0][0] && projectileBase[0][1]))) {
			BladeView::violet = projectileBase[0][0];
			BladeView::crimson = projectileBase[0][1];
			REL::Relocation<std::uintptr_t> table{ RE::VTABLE_MissileProjectile[0] };
			BladeView::original = table.write_vfunc(0xAB, BladeView::Tick);
			hooked = true;
		}
		if (loaded) {
			devices->AddEventSink(&frames);
		}
		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESHitEvent>(&hitSink);
		}
		Embrace::Install();
		for (int i = 0; i < 6; ++i) {
			twi.spell[3 + i] = handler->LookupForm<RE::SpellItem>(kTwiCureHands[i], kPluginName);
		}
		SKSE::log::info("Shadow spells blade={:08X} wither={:08X} embrace={:08X} art={} blade-edge-hook={} shot-trace={}", spells[0] ? spells[0]->GetFormID() : 0u,
			spells[1] ? spells[1]->GetFormID() : 0u, spells[2] ? spells[2]->GetFormID() : 0u, loaded, hooked, hooked && anyTraced);
	}

	void OnLifecycle()
	{
		// Game thread only: the art is nodes of the player and of loaded cells.
		ClearArt();
		Embrace::OnLifecycle();
		{
			std::scoped_lock guard(shotLock);
			shots.clear();
			castWatch = {};
			resumeShots = false;
			lastShotSweep = -1.f;
			prevCasting[0] = prevCasting[1] = false;
		}
		watches.clear();
		xpBook.Clear();
		withered.Clear();
		spreadSkip.Clear();
		++spreadEpoch;
		lastWitherScan = -1.f;
		lifeRing.Clear();
		siphonBook.Clear();
		pairing.Clear();
		{
			std::scoped_lock guard(twiLock);
			TwiRestoreLocked();
		}
		std::scoped_lock guard(hitLock);
		pendingHits.clear();
	}
}
