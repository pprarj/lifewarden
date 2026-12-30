#include "Touch/TouchSession.h"

#include <chrono>
#include <thread>

#include "LodestoneGuard.h"

#include "Pose/PosePlayer.h"
#include "Pose/Resource.h"
#include "Touch/Blessing.h"
#include "Touch/HandAsk.h"
#include "Touch/HitSpare.h"
#include "Touch/PrecisionApi.h"
#include "Touch/TdmLock.h"
#include "Touch/TurnToTarget.h"
#include "Touch/BlessingFX.h"
#include "Touch/CastingHands.h"
#include "Touch/CostLedger.h"
#include "Touch/Downed.h"
#include "Touch/Prepose.h"
#include "Touch/DownedArt.h"
#include "Touch/Shadow.h"
#include "Touch/ShadowArt.h"
#include "Touch/Chain.h"
#include "Touch/ChainFX.h"
#include "Touch/EffectList.h"
#include <format>
#include "Touch/AegisFX.h"
#include "Touch/MaraFX.h"
#include "Touch/Mercy.h"
#include "Touch/MercyFX.h"
#include "Touch/RenewalFX.h"
#include "Touch/Shield.h"
#include "Touch/Timeline.h"
#include "Touch/Xp.h"
#include "Touch/XpPay.h"

#include <condition_variable>
#include <functional>
#include <map>
#include <set>
#include <limits>
#include <cstring>
#include <intrin.h>

namespace LFW::Touch
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Player = RE::PlayerCharacter;

		// Bleeding out (essential down or bleedout): the reading Mercy of Arkay uses; Actor::IsInBleedout has no address on 1.6.1170.
		bool IsDownedActor(RE::Actor* a_actor)
		{
			const auto* state = a_actor ? a_actor->AsActorState() : nullptr;
			return state && state->IsBleedingOut();
		}
		using Actor = RE::Actor;
		using Point = RE::NiPoint3;
		using Handle = RE::ActorHandle;

		// Shared with the Papyrus threads.
		std::mutex lock;
		Launcher launcher;  // launcher and pacer are only touched under `lock`
		Pacer pacer;
		Handle requested;  // the target the running cast was asked for / revalidated
		std::atomic_uint generation{};
		std::condition_variable_any wake;  // waits on `lock`
		std::jthread timer;

		EffectList list;  // effects that live on targets after their gesture; under `lock`
		// Shields the Papyrus thread took out of the list (a new one replaced or evicted them): the
		// game thread ends them (gives back, then takes the temporary health away). Under `lock`.
		std::vector<Removed> pendingEnds;
		std::atomic_uint listEpoch{};  // changes when the list is replaced by a load or a revert
		std::atomic<RE::FormID> wardTarget[WardSlots::kCount]{}, blowSource[WardSlots::kCount]{};  // who wears each shield; who hit them last
		std::atomic<float> wardLeft[WardSlots::kCount]{};  // what is left of each shield, in health points (read by the hit hook)
		// Health the doors of the Aegis still owe the victim (a loss queued for the game thread), and which shield it belongs to: the
		// generation changes whenever a slot changes hands or is cleared.
		std::atomic<float> wardPending[WardSlots::kCount]{};
		std::atomic<std::uint32_t> wardGen[WardSlots::kCount]{};
		std::atomic<std::uint32_t> gameThreadId{};  // the thread that ran the last Tick: a task of the game, not always the same thread

		// Game thread only.
		MaraFX effects;
		RenewalFX renewalFx;
		AegisFX aegisFx;
		CastingHands hands;
		struct BankHolder
		{
			std::vector<Pose::Joint> storage;
			Pose::Bank bank;
		};
		BankHolder maraBank, renewalBank, aegisBank, chainSelfBank, chainAllyBank;
		ChainFX chainFx;
		RE::SpellItem* renewalCure{};  // LFW_Spell_RenewalCure: the effect the DLL watches
		RE::SpellItem* shieldSpell{};  // LFW_Spell_AegisShield: the temporary health the DLL keeps the books of
		std::vector<std::uint32_t> effectsLogged;  // deliveries (sequence numbers) already seen and logged
		std::atomic_bool maraReady{}, renewalReady{}, aegisReady{}, mercyReady{}, chainReady{}, blessingReady{};

		// Mara's Blessing. The circle is born where the cast began and is judged at the cure instant; the art
		// outlives the gesture (5.22 s). The script hands the group at the start of the gesture (BlessingBegin,
		// under `lock`); at the cure instant the game thread picks who is inside and answers with the list.
		BlessingFX blessingFx;
		struct BlessingPending
		{
			std::uint32_t id{};
			std::vector<std::uint32_t> members;
		};
		std::vector<BlessingPending> blessPendings;  // under `lock`: lists the script handed over
		std::vector<std::uint32_t> blessOpen;        // under `lock`: casts that still accept a list (before their cure instant)
		Blessing::Book blessBook;                    // game thread only
		void DropBlessCast(std::uint32_t a_id);

		// Mercy of Arkay. The recharge is under `lock` (the clock is the pacer's); the selected member
		// is what the poller last heard from Lodestone, so the check of the cast never waits for Papyrus.
		MercyFX mercyFx;
		RE::SpellItem* mercySpell{};  // LFW_Spell_Mercy: the hand spell the engine's check is asked about
		MercyRecharge recharge;
		std::atomic<RE::FormID> selectedId{};
		std::atomic<std::uint32_t> mercyDrop{};  // a cast id whose cure was refused: its art goes
		std::jthread poller;
		NoticeGate notice;                        // game thread only
		double gestureStart{};                    // the pacer clock at the start of the running gesture (game thread)
		// The art on the ally lives from before the pulse to 4.6 s after it, longer than the gesture.
		struct MercyArt
		{
			bool active{}, swept{}, pulsed{};
			std::uint32_t id{}, target{};
			double start{};
			float beat{};
		} art;

		constexpr const char* kPluginName = "Lifewarden.esl";
		constexpr RE::FormID kRenewalCureId = 0x807;
		constexpr RE::FormID kShieldId = 0x80B;
		constexpr RE::FormID kMercyId = 0x80E;
		constexpr auto kHealth = RE::ActorValue::kHealth;

		// The books of the shield on the target (game thread only): the entry of the list keeps S and C
		// for the save, this keeps the last health seen too.
		std::map<std::uint32_t, Shield> shieldBooks;  // the books of each shield, by the seq of its entry (two with Twin Aegis)
		unsigned epochSeen{};
		// Experience of Renewal: what each live effect gave back, summed tick by tick and paid when it ends. Game thread only.
		struct RenewalBook
		{
			float life{};
			double t{};
			float healed{};
			float mag{};
			float dur{};
			bool ally{};  // the target is not the player
		};
		std::map<std::uint32_t, RenewalBook> renewalBooks;
		// Experience of Thread: what the hops gave back, by cast. Under `lock`.
		struct ChainBook
		{
			float healed{};
			float mag{};
		};
		std::map<std::uint32_t, ChainBook> chainBooks;

		// The art of the barrier: it follows the effect, and outlives it by the length of the break.
		struct Ward
		{
			bool shown{}, broken{};
			std::uint32_t target{};
			double lastImpact{ -10. }, brokenAt{};
			Point direction{ 0, 1, 0 }, anchor{};
			float scale{ 1.f };
		} wards[WardSlots::kCount];
		WardSlots wardSlots;
		constexpr float kBreakTail = 2.62f;  // seconds of the break and its sound after the shield is gone

		double RealSeconds()
		{
			return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
		}

		struct Shown
		{
			std::uint32_t id{};
			Gesture gesture{ Gesture::MarasTouch };
			bool female{}, pose{}, fx{}, landed{}, loggedNoOutput{};
			float carry{};         // the weight the pose had when the gesture took it over (Touch/Prepose.h)
			float weight{};        // the weight written to the pose in the last update
			bool chained{};        // the gesture took the body from a gesture it cut
			Prepose::Legs legs;    // the legs held for the gesture (Touch/Prepose.h)
			double legTime{};
			RE::TESObjectCELL* cell{};
			Point origin;
		} shown;

		// The art of a gesture that a new cast cut: it shrinks away over kTailTime instead of vanishing.
		// Each one keeps where it was, in the world, and shrinks; the list has a ceiling and the oldest goes first.
		struct Leftover
		{
			RE::NiPointer<RE::NiAVObject> node;
			double since{};
			float last{ 1.f };
			RE::TESObjectCELL* cell{};
		};
		std::vector<Leftover> leftovers;
		static constexpr float kTailTime = 0.30f;
		static constexpr std::size_t kTailMax = 16;

		// The pose of a gesture that a new cast cut: the body is kept for the new gesture of the same tick.
		struct Retained
		{
			bool valid{};
			float weight{};
			Prepose::Legs legs;
			double legTime{};
		} retained;

		// The six hand spells of Lifewarden.esl: the check of the cast tells their attempts from the engine's other questions.
		constexpr std::uint32_t kHandSpellIds[] = { 0x802, 0x806, 0x80A, 0x80E, 0x812, 0x816 };
		RE::SpellItem* handSpells[std::size(kHandSpellIds)]{};
		// The first and the last check of the cast per hand in the current attempt (0 left, 1 right): they tell a new
		// attempt (the line of Mercy's refusal speaks once per attempt).
		std::atomic<double> attemptFirst[2]{}, attemptLast[2]{};

		// Kynareth's Thread. What the script answered at the first impact, waiting for the game thread; the casts
		// that may still be answered; the target each cast was asked for; the casts that already paid (they got a cure
		// and their experience). All of it under `lock`, because the Papyrus threads answer.
		struct ChainPending
		{
			std::uint32_t id{}, first{};
			std::vector<std::uint32_t> members;
			Chain::Params params;
		};
		std::vector<ChainPending> chainPendings;
		std::vector<std::uint32_t> chainOpen, chainPaid;
		std::vector<std::pair<std::uint32_t, int>> chainAnswered;  // hops the script answered, by cast
		Chain::AskedBook chainAsked;
		Chain::Roster chainCasts;  // game thread only: every cast that still owes something
		void DropChainCast(std::uint32_t a_id);

		Point Bone(Actor* a_actor, const char* a_name, float a_height)
		{
			auto* root = a_actor->Get3D(false);
			auto* bone = root ? root->GetObjectByName(RE::BSFixedString(a_name)) : nullptr;
			return bone ? bone->world.translate : a_actor->GetPosition() + Point{ 0, 0, a_height * a_actor->GetScale() };
		}
		Point Chest(Actor* a_actor) { return Bone(a_actor, "NPC Spine2 [Spn2]", 80); }

		// The space a reference lives in: one interior cell, or one exterior world. A reference without a cell
		// has no space (id 0 in both), and never matches one that has.
		Blessing::Space SpaceOf(RE::TESObjectREFR* a_ref)
		{
			Blessing::Space space;
			auto* cell = a_ref ? a_ref->GetParentCell() : nullptr;
			if (!cell) {
				space.interior = true;  // an interior with no cell id: matches nothing real
				return space;
			}
			space.interior = cell->IsInteriorCell();
			if (space.interior) {
				space.cell = cell->GetFormID();
			} else if (auto* world = a_ref->GetWorldspace()) {
				space.world = world->GetFormID();
			}
			return space;
		}

		// The turn toward the ally (D079). StartGesture leaves the ally here from the script's thread; Tick, on the game thread,
		// takes it and turns the body over a fifth of a second.
		std::atomic<std::uint32_t> turnAsk{ 0 };
		struct TurnState
		{
			bool on{};
			float from{};
			double since{};
			std::uint32_t target{};
			float bodyFrom{};
			float cameraFrom{};
			bool free{};
		} turn;

		// The third person camera while it is the current state, or nullptr.
		static RE::ThirdPersonState* ThirdPerson()
		{
			auto* camera = RE::PlayerCamera::GetSingleton();
			auto* state = camera ? camera->currentState.get() : nullptr;
			return state && state->id == RE::CameraState::kThirdPerson ? static_cast<RE::ThirdPersonState*>(state) : nullptr;
		}

		// The camera looks along the body yaw plus its free offset; with the free rotation off it follows the body.
		static float CameraYaw(Player* a_player, const RE::ThirdPersonState* a_state)
		{
			return a_player->GetAngleZ() + (a_state && a_state->freeRotationEnabled ? a_state->freeRotation.x : 0.f);
		}

		void EndTurn(Player* a_player, const char* a_why)
		{
			if (!turn.on) {
				return;
			}
			const auto* state = ThirdPerson();
			SKSE::log::info("Turn: end ({}); body {:.1f} -> {:.1f} deg, camera {:.1f} -> {:.1f} deg, camera {}", a_why,
				turn.bodyFrom * 57.29578f, a_player->GetAngleZ() * 57.29578f, turn.cameraFrom * 57.29578f,
				CameraYaw(a_player, state) * 57.29578f,
				turn.free ? "free rotation, offset moved against the body" : "bound to the body, not compensated");
			turn = {};
		}

		// Why the body does not turn, or nullptr when it may. Third person only, and never against the game: a mount, a seat, a
		// kill move, locked controls, a swim, a target locked by True Directional Movement, or a body that is walking (its
		// path would bend).
		const char* NoTurn(Player* a_player)
		{
			auto* camera = RE::PlayerCamera::GetSingleton();
			if (!camera || !camera->IsInThirdPerson()) {
				return "not third person";
			}
			if (a_player->IsDead() || a_player->IsInKillMove() || a_player->IsInRagdollState() || a_player->IsStaggering() || a_player->IsOnMount()) {
				return "mount, kill move or down";
			}
			auto* state = a_player->AsActorState();
			if (state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal || state->IsSwimming()) {
				return "seated or swimming";
			}
			if (auto* controls = RE::ControlMap::GetSingleton();
				controls && (!controls->IsMovementControlsEnabled() || !controls->IsLookingControlsEnabled() || !controls->IsFightingControlsEnabled())) {
				return "controls locked";
			}
			const auto& move = state->actorState1;
			if (move.movingLeft || move.movingRight || move.movingForward || move.movingBack) {
				return "walking";
			}
			if (TdmLock::Locked()) {
				return "target locked (True Directional Movement)";
			}
			return nullptr;
		}

		void StepTurn(Player* a_player, double a_now)
		{
			if (const auto asked = turnAsk.exchange(0)) {
				turn = {};
				auto* ally = RE::TESForm::LookupByID<RE::Actor>(asked);
				if (!Tuning::TurnToTarget() || !ally || ally == a_player || !ally->Is3DLoaded()) {
					return;
				}
				if (const char* why = NoTurn(a_player)) {
					SKSE::log::info("Turn: not turning ({})", why);
					return;
				}
				const auto* state = ThirdPerson();
				turn = { true, a_player->GetAngleZ(), a_now, asked, a_player->GetAngleZ(), CameraYaw(a_player, state),
					state && state->freeRotationEnabled };
				SKSE::log::info("Turn: toward {:08X} from {:.1f} deg, camera {:.1f} deg, free rotation {}", asked,
					a_player->GetAngleZ() * 57.29578f, turn.cameraFrom * 57.29578f, turn.free ? "on" : "off");
			}
			if (!turn.on) {
				return;
			}
			auto* ally = RE::TESForm::LookupByID<RE::Actor>(turn.target);
			const float t = static_cast<float>(a_now - turn.since);
			if (!ally || !ally->Is3DLoaded() || t > Turn::kTime + .05f || NoTurn(a_player)) {
				EndTurn(a_player, "stopped");
				return;
			}
			const auto from = a_player->GetPosition();
			const auto to = ally->GetPosition();
			const float before = a_player->GetAngleZ();
			a_player->SetHeading(Turn::Game(Turn::At(turn.from, Turn::Heading(to.x - from.x, to.y - from.y), t)));
			// What the body turned, the free offset of the camera gives back in the same frame: the view stays where it was.
			if (auto* state = ThirdPerson(); state && state->freeRotationEnabled) {
				state->freeRotation.x -= Turn::Wrap(a_player->GetAngleZ() - before);
			}
			if (t >= Turn::kTime) {
				EndTurn(a_player, "arrived");
			}
		}

		// a_walks: the gesture of the spell survives walking (Renewal, the shield).
		bool PoseAllowed(Player* a_player, bool a_walks)
		{
			auto* camera = RE::PlayerCamera::GetSingleton();
			if (!camera || !camera->IsInThirdPerson() || !a_player->Is3DLoaded() || !a_player->GetParentCell() ||
				!a_player->GetCharController()) {
				return false;
			}
			auto* state = a_player->AsActorState();
			const auto& move = state->actorState1;
			if (!a_walks && (move.movingLeft || move.movingRight || move.movingForward || move.movingBack)) {
				return false;
			}
			const auto attack = state->GetAttackState();
			if (a_player->IsSneaking() || a_player->IsBlocking() ||
				(attack >= RE::ATTACK_STATE_ENUM::kDraw && attack <= RE::ATTACK_STATE_ENUM::kBowFollowThrough)) {
				return false;  // weapon strike, bash and bow; kFire..kFired are the spell's own
			}
			return !a_player->IsDead() && !a_player->IsInKillMove() && !a_player->IsInRagdollState() &&
			       !a_player->IsStaggering() && !a_player->IsOnMount() && !a_player->IsInMidair() &&
			       !state->IsSwimming() && !state->IsSprinting() &&
			       state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && CastingHands::Stable(a_player);
		}

		// Result callback of the beat call. The script returns nothing; the functor only
		// exists so the VM is never handed an empty callback.
		struct BeatDone : RE::BSScript::IStackCallbackFunctor
		{
			void operator()(RE::BSScript::Variable) override {}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
		};

		// The cure instant: calls the global function of the row of the spell
		// (script.function(id, target asked for)). Game thread only. A VM that refuses
		// the call is logged as an error.
		void SendBeat(std::uint32_t a_id, Gesture a_gesture, Player* a_player)
		{
			const auto& row = RowOf(a_gesture);
			std::uint32_t chainTarget{};
			{
				std::scoped_lock guard(lock);
				chainTarget = chainAsked.Peek(a_id);  // the target of THIS cast, not the one of the latest start
			}
			RE::Actor* asked = a_player;
			if (auto* actor = chainTarget ? RE::TESForm::LookupByID<Actor>(chainTarget) : nullptr; actor) {
				asked = actor;
			}
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			bool sent = false;
			if (vm) {
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new BeatDone() };
				sent = vm->DispatchStaticCall(RE::BSFixedString(row.script), RE::BSFixedString(row.function),
					RE::MakeFunctionArguments(static_cast<std::int32_t>(a_id), static_cast<RE::Actor*>(asked)), done);
			}
			if (sent) {
				SKSE::log::info("Beat id={} {} t={:.3f} asked={:08X}", a_id, row.name, BeatOf(row, shown.female),
					asked ? asked->GetFormID() : 0u);
			} else {
				SKSE::log::error("Beat id={} {} NOT delivered: the VM refused {}.{} (vm={})", a_id, row.name,
					row.script, row.function, vm != nullptr);
			}
		}

		// Who hit the wearer of the shield last (the barrier turns to face them).
		class Hits final : public RE::BSTEventSink<RE::TESHitEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
			{
				for (unsigned i = 0; i < WardSlots::kCount; ++i) {
					const auto id = wardTarget[i].load();
					if (id && a_event && a_event->target && a_event->target->GetFormID() == id && a_event->cause) {
						blowSource[i] = a_event->cause->GetFormID();
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		} hits;

		const Pose::GestureDef& DefOf(Gesture a_gesture)
		{
			switch (a_gesture) {
			case Gesture::MarasTouch:
				return Pose::kMaraTouch;
			case Gesture::Renewal:
				return Pose::kRenewal;
			case Gesture::Aegis:
				return Pose::kAegis;
			case Gesture::Mercy:
				// Mercy plays the same two tracks as Mara's Touch (the third, the ally's, is not in the DLL).
				return Pose::kMaraTouch;
			case Gesture::ChainSelf:
			case Gesture::ChainAlly:
				return Pose::kChain;
			case Gesture::Blessing:
				return Pose::kMaraTouch;  // the same two tracks as Mara's Touch and Mercy
			case Gesture::Count:
				break;
			}
			return Pose::kMaraTouch;  // Count is not a gesture
		}
		const Pose::Bank& BankOf(Gesture a_gesture)
		{
			switch (a_gesture) {
			case Gesture::MarasTouch:
			case Gesture::Mercy:
			case Gesture::Blessing:
				return maraBank.bank;
			case Gesture::Renewal:
				return renewalBank.bank;
			case Gesture::Aegis:
				return aegisBank.bank;
			case Gesture::ChainSelf:
				return chainSelfBank.bank;
			case Gesture::ChainAlly:
				return chainAllyBank.bank;
			case Gesture::Count:
				break;
			}
			return maraBank.bank;  // Count is not a gesture
		}
		bool ReadyOf(Gesture a_gesture)
		{
			switch (a_gesture) {
			case Gesture::MarasTouch:
				return maraReady.load();
			case Gesture::Renewal:
				return renewalReady.load();
			case Gesture::Aegis:
				return aegisReady.load();
			case Gesture::Mercy:
				return maraReady.load() && mercyReady.load();
			case Gesture::ChainSelf:
			case Gesture::ChainAlly:
				return chainReady.load();
			case Gesture::Blessing:
				return maraReady.load() && blessingReady.load();
			case Gesture::Count:
				break;
			}
			return false;  // Count is not a gesture
		}

		void ClearHandsOf(Gesture a_gesture, bool a_silence)
		{
			switch (a_gesture) {
			case Gesture::MarasTouch:
				effects.Reset();
				break;
			case Gesture::Renewal:
				renewalFx.ClearHands(a_silence);
				break;
			case Gesture::Aegis:
				aegisFx.ClearHands(a_silence);
				break;
			case Gesture::Mercy:
				mercyFx.ClearHands();
				if (a_silence) {
					mercyFx.SilenceChant();
				}
				break;
			case Gesture::ChainSelf:
			case Gesture::ChainAlly:
				chainFx.ClearHands(a_silence);
				break;
			case Gesture::Blessing:
				blessingFx.ClearHands(a_silence);
				break;
			case Gesture::Count:
				break;
			}
		}

		static void DetachLeftover(Leftover& a_one)
		{
			if (a_one.node && a_one.node->parent) {
				a_one.node->parent->DetachChild(a_one.node.get());
			}
			a_one.node.reset();
		}

		// Everything at once: a load, a new game, a change of cell.
		void EndTail()
		{
			for (auto& one : leftovers) {
				DetachLeftover(one);
			}
			leftovers.clear();
		}

		// The art of the cast that was cut leaves its effect object and joins the list; the object is free for the new cast.
		void SurrenderHandsOf(Gesture a_gesture, bool a_silence, RE::TESObjectCELL* a_cell)
		{
			std::vector<RE::NiPointer<RE::NiAVObject>> nodes;
			switch (a_gesture) {
			case Gesture::MarasTouch: effects.Surrender(nodes, a_silence); break;
			case Gesture::Renewal: renewalFx.Surrender(nodes, a_silence); break;
			case Gesture::Aegis: aegisFx.Surrender(nodes, a_silence); break;
			case Gesture::Mercy: mercyFx.Surrender(nodes, a_silence); break;
			case Gesture::ChainSelf:
			case Gesture::ChainAlly: chainFx.Surrender(nodes, a_silence); break;
			case Gesture::Blessing: blessingFx.Surrender(nodes, a_silence); break;
			case Gesture::Count: break;
			}
			const double now = RealSeconds();
			for (auto& node : nodes) {
				leftovers.push_back({ std::move(node), now, 1.f, a_cell });
			}
			while (leftovers.size() > kTailMax) {
				DetachLeftover(leftovers.front());
				leftovers.erase(leftovers.begin());
			}
			SKSE::log::info("Art left behind: {} nodes shrinking, {} in the list", nodes.size(), leftovers.size());
		}

		void TickTail()
		{
			if (leftovers.empty()) {
				return;
			}
			auto* player = Player::GetSingleton();
			const auto* cell = player ? player->GetParentCell() : nullptr;
			const double clock = RealSeconds();
			RE::NiUpdateData data{};
			data.time = static_cast<float>(RE::BSTimer::GetSingleton()->smoothedRunTimeMS) * .001f;
			for (auto& one : leftovers) {
				const float age = static_cast<float>(clock - one.since);
				const float ratio = 1.f - Ease(age / kTailTime);
				if (age >= kTailTime || ratio <= 0.01f || !one.node || one.cell != cell) {
					DetachLeftover(one);
					continue;
				}
				one.node->local.scale *= one.last > 0.f ? ratio / one.last : 1.f;
				one.node->Update(data);
				one.last = ratio;
			}
			std::erase_if(leftovers, [](const Leftover& a_one) { return !a_one.node; });
		}

		void Teardown(const char* a_why, bool a_keepPose = false)
		{
			if (!shown.id) {
				return;
			}
			if (a_keepPose && shown.pose && Pose::Active()) {
				retained = { true, shown.weight, shown.legs, shown.legTime };
			} else {
				Pose::Reset();
			}
			hands.Release();
			if (a_keepPose && shown.fx && shown.pose && retained.valid) {
				SurrenderHandsOf(shown.gesture, !shown.landed, shown.cell);  // the art shrinks away; the sound goes with it
			} else {
				ClearHandsOf(shown.gesture, !shown.landed);  // the sound plays out once the effect landed
			}
			if (shown.gesture == Gesture::Mercy && !shown.landed && art.active && art.id == shown.id) {
				art = {};  // cut before the pulse: nothing happens to the ally
				mercyFx.ClearAlly();
			}
			if (shown.gesture == Gesture::Blessing && !shown.landed) {
				DropBlessCast(shown.id);  // cut before the cure instant: no circle, nobody is blessed
			}
			if ((shown.gesture == Gesture::ChainSelf || shown.gesture == Gesture::ChainAlly) && !shown.landed &&
				chainCasts.Find(shown.id)) {
				DropChainCast(shown.id);  // cut before the first impact: nothing was thrown
			}
			SKSE::log::info("End id={} {} {} landed={}", shown.id, RowOf(shown.gesture).name, a_why, shown.landed);
			shown = {};
		}

		// A gesture whose mask has no legs leaves them to the game's cast pose, which crouches. With the player
		// standing still they are held where they were; the moment the player moves they go back to the game, for
		// the rest of the gesture.
		void ServeLegs(Player* a_player, const Pose::GestureDef& a_def, Prepose::Legs& a_legs, double& a_last, float a_follow)
		{
			if (a_def.rotate[6]) {
				return;  // the mask has the legs
			}
			const double now = RealSeconds();
			const float dt = a_last == 0 ? 0.f : static_cast<float>(now - a_last);
			a_last = now;
			const auto& move = a_player->AsActorState()->actorState1;
			const bool walking = move.movingLeft || move.movingRight || move.movingForward || move.movingBack;
			const bool was = a_legs.lost;
			Pose::HoldLegs(Prepose::LegStep(a_legs, dt, walking, a_follow));
			if (a_legs.lost && !was) {
				SKSE::log::info("Legs released: the player moved");
			}
		}

		void ReleasePose(const char* a_why, float a_moved = -1.f)
		{
			if (!shown.pose) {
				return;
			}
			Pose::Reset();
			hands.Release();
			shown.pose = false;
			{
				std::scoped_lock guard(lock);
				launcher.ReleasePose();
			}
			if (a_moved >= 0.f) {
				SKSE::log::info("Pose released id={} {} moved={:.1f} units", shown.id, a_why, a_moved);
			} else {
				SKSE::log::info("Pose released id={} {}", shown.id, a_why);
			}
		}

		bool ButtonDown(bool a_left);

		void Present(Player* a_player, std::uint32_t a_id, Gesture a_gesture)
		{
			shown = {};
			shown.id = a_id;
			shown.gesture = a_gesture;
			const auto& row = RowOf(a_gesture);
			shown.cell = a_player->GetParentCell();
			shown.origin = a_player->GetPosition();
			shown.female = a_player->GetActorBase() && static_cast<int>(a_player->GetActorBase()->GetSex()) == 1;
			const auto* camera = RE::PlayerCamera::GetSingleton();
			const bool first = camera && camera->IsInFirstPerson();
			bool carried = false;
			if (retained.valid) {
				// A new cast cut the one that was showing: the body keeps its pose and goes to the new gesture from
				// where it is, mixed in, without passing through the pose of the game.
				const auto kept = retained;
				retained = {};
				if (!first && Pose::Active() && PoseAllowed(a_player, row.walks) && Pose::Retarget(DefOf(a_gesture), BankOf(a_gesture))) {
					carried = true;
					shown.pose = true;
					shown.chained = true;
					shown.carry = kept.weight;
					shown.legs = kept.legs;
					shown.legTime = kept.legTime;
					hands.Hide(a_player);
					SKSE::log::info("Pose chained id={} {} weight={:.2f}", a_id, row.name, kept.weight);
				} else {
					Pose::Reset();
				}
			}
			if (!carried && !first && PoseAllowed(a_player, row.walks) && Pose::Begin(a_player, DefOf(a_gesture), BankOf(a_gesture))) {
				shown.pose = true;
				hands.Hide(a_player);
			}
			switch (a_gesture) {
			case Gesture::MarasTouch:
				shown.fx = effects.Begin(a_player);
				if (shown.fx) {
					effects.Sound(2, Chest(a_player));
				}
				break;
			case Gesture::Renewal:
				shown.fx = renewalFx.Bind(a_player);
				if (shown.fx) {
					renewalFx.Sound(Chest(a_player));
				}
				break;
			case Gesture::Aegis:
				shown.fx = aegisFx.Bind(a_player);
				if (shown.fx) {
					aegisFx.Sound(0, Chest(a_player));
				}
				break;
			case Gesture::Mercy:
				shown.fx = mercyFx.Bind(a_player);
				if (shown.fx) {
					mercyFx.Sound(shown.female ? 0 : 1, Chest(a_player));
					std::uint32_t asked{};
					{
						std::scoped_lock guard(lock);
						asked = chainAsked.Peek(a_id);
					}
					if (auto* actor = asked ? RE::TESForm::LookupByID<Actor>(asked) : nullptr; actor && actor != a_player) {
						art = { true, false, false, a_id, actor->GetFormID(), gestureStart, BeatOf(row, shown.female) };
					}
				}
				break;
			case Gesture::ChainSelf:
			case Gesture::ChainAlly:
				shown.fx = chainFx.Bind(a_player);
				if (shown.fx) {
					chainFx.Sound(0, Chest(a_player));
				}
				break;
			case Gesture::Blessing:
				shown.fx = blessingFx.Bind(a_player);
				if (shown.fx) {
					blessingFx.ClearArt();  // the art of an earlier cast gives way; its cure does not
					blessingFx.Sound(shown.female ? 0 : 1, Chest(a_player));
					blessBook.GiveArt(a_id);
				}
				break;
			case Gesture::Count:
				break;
			}
			if (!shown.pose) {
				std::scoped_lock guard(lock);
				launcher.ReleasePose();
			}
			SKSE::log::info("Begin id={} {} female={} pose={} first-person={} fx={} chained={}", a_id, row.name, shown.female, shown.pose, first,
				shown.fx, shown.chained);
		}

		void Update(Player* a_player, float a_t)
		{
			const auto& row = RowOf(shown.gesture);
			if (a_player->GetParentCell() != shown.cell) {
				ReleasePose("cell changed");
				ClearHandsOf(shown.gesture, false);
				shown.fx = false;
				return;
			}
			if (shown.pose) {
				const char* why = nullptr;
				const int shadow = Shadow::Charging();
				if (Shadow::PoseYields(true, shadow)) {
					why = Shadow::kYieldReason[shadow];  // a shadow spell takes the hand; the cure still falls at its instant
				} else if (!PoseAllowed(a_player, row.walks)) {
					why = "moved or state changed";
				} else if (!hands.Matches(a_player)) {
					why = "equipment changed";
				} else if (!Pose::MatchesView(a_player, false)) {
					why = "view changed";
				} else if (!row.walks && Prepose::Displaced(a_player->GetPosition().GetDistance(shown.origin))) {
					why = "displaced";  // past the slide of the end of a run, not at the first step
				} else if (!Pose::HasOutput() && a_t > .45f) {
					why = "no graph output";
				}
				if (why) {
					ReleasePose(why, a_player->GetPosition().GetDistance(shown.origin));
				}
			}
			const float bankTime = BankTime(a_t, shown.female, row);
			if (shown.pose) {
				shown.weight = Prepose::HandoffWeight(shown.carry, a_t, row);
				Pose::SetTime(bankTime, shown.weight);
				Pose::SetBlend(shown.chained ? Pose::ChainMix(a_t) : 1.f);
				ServeLegs(a_player, DefOf(shown.gesture), shown.legs, shown.legTime, Ease((row.end - a_t) / std::max(row.poseOut, 0.001f)));
			}
			if (!shown.fx) {
				return;
			}
			switch (shown.gesture) {
			case Gesture::Aegis: {
				// Hands, chalice and beam follow the gesture; the barrier belongs to the effect
				// and is driven by TickEffects.
				Handle asked;
				{
					std::scoped_lock guard(lock);
					asked = requested;
				}
				auto actor = asked.get();
				Actor* at = actor && actor->Is3DLoaded() ? actor.get() : a_player;
				const float scale = std::clamp(at->GetScale(), .55f, 1.55f);
				aegisFx.Charge(a_t, Bone(a_player, "NPC L Finger20 [LF20]", 88), Bone(a_player, "NPC R Finger20 [RF20]", 88),
					at->GetPosition() + Point{ 0, 0, kBarrierHeight * scale }, a_player->GetScale());
				return;
			}
			case Gesture::Mercy: {
				// The hands follow the gesture and only while the body is posed; the spirit and the seal on
				// the ally belong to the pulse and are driven by TickEffects.
				if (shown.pose) {
					mercyFx.Charge(a_t, a_t - BeatOf(row, shown.female), Bone(a_player, "NPC L Finger20 [LF20]", 88),
						Bone(a_player, "NPC R Finger20 [RF20]", 88), a_player->GetScale());
				} else {
					mercyFx.ClearHands();
				}
				return;
			}
			case Gesture::Renewal: {
				// The hand light follows the gesture; the aura of the target belongs to the
				// effect and is driven by TickEffects.
				renewalFx.Charge(a_t, Bone(a_player, "NPC L Finger20 [LF20]", 88), Bone(a_player, "NPC R Finger20 [RF20]", 88),
					a_player->GetScale());
				return;
			}
			case Gesture::MarasTouch: {
				const float age = a_t - kCure;
				effects.Charge(a_t, bankTime, Charge(bankTime, age), a_player->GetPosition(), a_player->GetScale(),
					Bone(a_player, "NPC L Finger20 [LF20]", 85), Bone(a_player, "NPC R Finger20 [RF20]", 85), shown.pose);
				if (shown.landed) {
					Handle target;
					{
						std::scoped_lock guard(lock);
						target = requested;
					}
					auto actor = target.get();
					Actor* at = actor ? actor.get() : a_player;
					if (!at->Is3DLoaded()) {
						at = a_player;
					}
					effects.Impact(at->GetPosition(), Chest(at), age, at->GetScale());
				}
				return;
			}
			case Gesture::Blessing: {
				// The hands, the flower and the dust follow the gesture and only while the body is posed;
				// the circle and the columns belong to the cast and are driven by DriveBlessing.
				if (shown.pose) {
					const float age = a_t - BeatOf(row, shown.female);
					blessingFx.Charge(a_t, Charge(bankTime, age), shown.origin, a_player->GetScale(),
						Bone(a_player, "NPC L Finger20 [LF20]", 85), Bone(a_player, "NPC R Finger20 [RF20]", 85));
				} else {
					blessingFx.ClearHands(false);
				}
				return;
			}
			case Gesture::ChainSelf:
			case Gesture::ChainAlly: {
				// The hand light follows the gesture; the arcs and the impacts belong to the chain and are
				// driven by DriveChain.
				auto ease = [](float x) {
					x = std::clamp(x, 0.f, 1.f);
					return x * x * (3.f - 2.f * x);
				};
				const float size = a_t < 2.2f ? a_player->GetScale() * ease((a_t - .06f) / .93f) * ease((2.14f - a_t) / .68f) : 0.f;
				chainFx.Charge(a_t, Bone(a_player, "NPC L Hand [LHnd]", 84), Bone(a_player, "NPC R Hand [RHnd]", 84), size);
				return;
			}
			case Gesture::Count:
				return;
			}
		}

		// What the engine says about the effect of one kind on one actor: it exists
		// (not dispelled, not inactive), how long it has been running and its magnitude.
		RE::SpellItem* SpellOf(Kind a_kind) { return a_kind == Kind::Shield ? shieldSpell : renewalCure; }

		Probe ProbeEffect(Kind a_kind, std::uint32_t a_target, float& a_magnitude)
		{
			Probe probe;
			a_magnitude = 0.f;
			auto* spell = SpellOf(a_kind);
			auto* actor = RE::TESForm::LookupByID<Actor>(a_target);
			if (!actor || !spell || actor->IsDead()) {
				return probe;
			}
			auto* magicTarget = actor->AsMagicTarget();
			auto* active = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
			if (!active) {
				return probe;
			}
			for (auto* effect : *active) {
				if (!effect || effect->spell != static_cast<RE::MagicItem*>(spell)) {
					continue;
				}
				if (effect->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled)) {
					continue;
				}
				probe.exists = true;
				probe.elapsed = effect->elapsedSeconds;
				probe.duration = effect->duration;
				a_magnitude = effect->magnitude;
				break;
			}
			return probe;
		}

		void DispelShield(Actor* a_actor)
		{
			auto* magicTarget = a_actor->AsMagicTarget();
			auto* active = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
			if (!active || !shieldSpell) {
				return;
			}
			std::vector<RE::ActiveEffect*> found;
			for (auto* effect : *active) {
				if (effect && effect->spell == static_cast<RE::MagicItem*>(shieldSpell)) {
					found.push_back(effect);
				}
			}
			for (auto* effect : found) {
				effect->Dispel(true);
			}
		}

		const char* WhyName(Why a_why)
		{
			static constexpr const char* names[] = { "replaced", "evicted", "gone", "done", "spent" };
			return names[static_cast<int>(a_why)];
		}

		// The end of a shield: first it gives back what the blows took (never more than S, never
		// more than what is missing), and only then does the temporary health go away, so the
		// maximum drops on a body that was made whole. a_effectOn: the engine effect is still there
		// (it is read once more and dispelled); otherwise something else already took it away.
		// Game thread only.
		void EndShield(const Entry& a_entry, bool a_effectOn)
		{
			auto* actor = RE::TESForm::LookupByID<Actor>(a_entry.target);
			Shield sh{ a_entry.a, a_entry.b, 0.f, false };
			if (const auto it = shieldBooks.find(a_entry.seq); it != shieldBooks.end()) {
				sh = it->second;
				shieldBooks.erase(it);
			}
			if (!actor || actor->IsDead()) {
				PayXp(0x80A, Xp::Part(sh.c, sh.s));
				return;
			}
			if (a_effectOn) {
				sh.Observe(actor->AsActorValueOwner()->GetActorValue(kHealth), actor->GetActorValueMax(kHealth));
			}
			SKSE::log::info("Aegis xp absorbed={:.1f} of {:.1f}", sh.c, sh.s);
			PayXp(0x80A, Xp::Part(sh.c, sh.s));
			const float missing = actor->GetActorValueMax(kHealth) - actor->AsActorValueOwner()->GetActorValue(kHealth);
			const float refund = sh.Refund(missing);
			if (refund > 0.f) {
				actor->AsActorValueOwner()->RestoreActorValue(kHealth, refund);
			}
			if (a_effectOn) {
				DispelShield(actor);
			}
			SKSE::log::info("Shield end target={:08X} seq={} S={:.1f} C={:.1f} refund={:.1f}", a_entry.target, a_entry.seq,
				sh.s, sh.c, refund);
		}

		// What the target's engine list holds of the spell of a kind, flags and time included, filters off.
		std::string ListHolds(Kind a_kind, std::uint32_t a_target)
		{
			auto* spell = SpellOf(a_kind);
			auto* actor = RE::TESForm::LookupByID<Actor>(a_target);
			if (!spell || !actor) {
				return "no actor or no spell";
			}
			auto* magicTarget = actor->AsMagicTarget();
			auto* active = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
			if (!active) {
				return "no list";
			}
			std::string out;
			for (auto* effect : *active) {
				if (effect && effect->spell == static_cast<RE::MagicItem*>(spell)) {
					out += std::format("[flags={:#x} inactive={} dispelled={} elapsed={:.2f} duration={:.2f}] ",
						static_cast<std::uint32_t>(effect->flags.underlying()), effect->flags.any(RE::ActiveEffect::Flag::kInactive),
						effect->flags.any(RE::ActiveEffect::Flag::kDispelled), effect->elapsedSeconds, effect->duration);
				}
			}
			return out.empty() ? "nothing" : out;
		}

		void LogEnd(const Entry& a_entry, Why a_why)
		{
			SKSE::log::info("Effect end kind={} seq={} target={:08X} why={}", NameOf(a_entry.kind), a_entry.seq, a_entry.target,
				WhyName(a_why));
			if (a_why == Why::Gone && !a_entry.engaged && !a_entry.loaded) {
				// Never seen: tell "it never came in" from "it came in and was ended" (the cause is inferred, so the
				// next failure must teach something).
				SKSE::log::info("Effect never arrived kind={} seq={} target={:08X}; the target's list holds of our spell: {}",
					NameOf(a_entry.kind), a_entry.seq, a_entry.target, ListHolds(a_entry.kind, a_entry.target));
			}
		}

		float Fade(float a_age)
		{
			return Ease(std::clamp((kShieldLimits.duration - a_age) / .85f, 0.f, 1.f));
		}

		// The barrier on its wearer and the break after it: follows the effect, never counts on its own.
		void DriveWard(unsigned a_slot, Player* a_player, double a_now, const Entry* a_live, const Probe* a_probe)
		{
			auto& ward = wards[a_slot];
			if (!aegisReady || !a_player->Is3DLoaded() || !aegisFx.Bind(a_player)) {
				if (aegisReady) {
					aegisFx.ClearWard(a_slot);  // Drop does not need Bind: no sprite stays on the scene
				}
				ward.shown = false;  // no art to draw: the slot is not held for it
				ward.broken = false;
				return;
			}
			if (a_live && a_probe) {
				auto* actor = RE::TESForm::LookupByID<Actor>(a_live->target);
				if (!actor || !actor->Is3DLoaded()) {
					aegisFx.ClearWard(a_slot);  // no 3D (door, travel): the art goes, the effect stays
					ward.shown = false;
					return;
				}
				const float scale = std::clamp(actor->GetScale(), .55f, 1.55f);
				const auto center = actor->GetPosition() + Point{ 0, 0, kBarrierHeight * scale };
				ward.shown = true;
				ward.target = a_live->target;
				ward.scale = scale;
				ward.anchor = center;
				aegisFx.Show(a_slot, center, scale, a_probe->elapsed, static_cast<float>(a_now - ward.lastImpact),
					shieldBooks.count(a_live->seq) ? shieldBooks[a_live->seq].Left100() : 100.f, ward.direction, Fade(a_probe->elapsed));
				return;
			}
			if (ward.shown) {
				ward.shown = false;
				if (!ward.broken) {
					aegisFx.ClearWard(a_slot);
				}
			}
			if (ward.broken) {
				const float since = static_cast<float>(a_now - ward.brokenAt);
				if (since > kBreakTail) {
					ward.broken = false;
					aegisFx.ClearWard(a_slot);
				} else {
					aegisFx.Show(a_slot, ward.anchor, ward.scale, 0.f, since, 0.f, ward.direction, 1.f);
				}
			}
		}

		// The spirit and the seal on the ally: they follow the cure the DLL announced, from before the pulse
		// to 4.6 s after it, whether or not the gesture is still running. Dead, gone or refused: the art goes.
		void DriveMercy(Player* a_player, double a_now)
		{
			if (!art.active) {
				return;
			}
			const float age = static_cast<float>(a_now - art.start) - art.beat;
			auto* actor = RE::TESForm::LookupByID<Actor>(art.target);
			const bool refused = mercyDrop.load() == art.id;
			if (refused || age >= kMercyArtEnd || !mercyReady || !actor || actor->IsDead()) {
				SKSE::log::info("Mercy art end id={} age={:.2f} {}", art.id, age,
					refused ? "refused" : (age >= kMercyArtEnd ? "complete" : "target lost"));
				art = {};
				mercyFx.ClearAlly();
				return;
			}
			if (!a_player->Is3DLoaded() || !mercyFx.Bind(a_player)) {
				return;
			}
			if (!actor->Is3DLoaded()) {
				mercyFx.ClearAlly();  // no 3D (door, travel): the art goes, the pulse still comes
				return;
			}
			const float scale = std::clamp(actor->GetScale(), .55f, 1.55f);
			if (!art.swept && age >= -1.05f) {
				art.swept = true;
				mercyFx.Sound(2, Chest(actor));
			}
			if (!art.pulsed && age >= 0.f) {
				art.pulsed = true;
				mercyFx.Sound(3, Chest(actor));
			}
			if (!mercyFx.Show(age, actor->GetPosition(), actor->GetAngleZ(), scale)) {
				SKSE::log::error("Mercy art model unavailable id={}", art.id);
				art = {};
				mercyFx.ClearAlly();
			}
		}

		// ---- Kynareth's Thread: the chain ----

		Actor* ActorOf(std::uint32_t a_id) { return a_id ? RE::TESForm::LookupByID<Actor>(a_id) : nullptr; }

		// What the rule asks of the game: the allies the group lists plus the player, and whether one still stands.
		struct GamePorts final : Chain::Ports
		{
			GamePorts(const std::vector<std::uint32_t>& a_members, Player* a_player) : members(a_members), player(a_player) {}

			bool Valid(std::uint32_t a_id) override
			{
				auto* actor = ActorOf(a_id);
				// A member who is bleeding out leaves the choice: only Mercy of Arkay raises them.
				return actor && !actor->IsDead() && actor->Is3DLoaded() && Downed::CanReceiveOurCure(IsDownedActor(actor));
			}

			std::vector<Chain::Candidate> Candidates(std::uint32_t a_from) override
			{
				auto* origin = ActorOf(a_from);
				const Point at = (origin ? origin : static_cast<Actor*>(player))->GetPosition();
				std::vector<std::uint32_t> ids = members;
				ids.push_back(player->GetFormID());
				std::vector<Chain::Candidate> out;
				for (const auto id : ids) {
					auto* actor = ActorOf(id);
					if (!actor) {
						continue;
					}
					const float max = actor->GetActorValueMax(kHealth);
					Chain::Candidate c;
					c.id = id;
					c.ratio = max > 0.f ? std::clamp(actor->AsActorValueOwner()->GetActorValue(kHealth) / max, 0.f, 1.f) : 1.f;
					c.distance = actor->GetPosition().GetDistance(at);
					c.valid = Valid(id);
					out.push_back(c);
				}
				return out;
			}

			const std::vector<std::uint32_t>& members;
			Player* player;
		};

		// Calls a global function of LFW_Thread with the arguments given; logs an error when the VM refuses.
		template <class... Args>
		void CallThread(const char* a_function, Args... a_args)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			bool sent = false;
			if (vm) {
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new BeatDone() };
				sent = vm->DispatchStaticCall(
					RE::BSFixedString("LFW_Thread"), RE::BSFixedString(a_function), RE::MakeFunctionArguments(std::move(a_args)...), done);
			}
			if (!sent) {
				SKSE::log::error("Chain: the VM refused LFW_Thread.{} (vm={})", a_function, vm != nullptr);
			}
		}

		// The cast got its experience (at the first hit that landed) or at least one cure: it paid for itself.
		bool ChainPaid(std::uint32_t a_id)
		{
			std::scoped_lock guard(lock);
			return std::find(chainPaid.begin(), chainPaid.end(), a_id) != chainPaid.end();
		}

		void LogSteps(Chain::Cast& a_cast, const std::vector<Chain::Step>& a_steps)
		{
			for (const auto& step : a_steps) {
				switch (step.kind) {
				case Chain::Step::Kind::Hit:
					SKSE::log::info("Chain id={} hit {} target={:08X} magnitude={:.2f}{}", a_cast.id, step.hop, step.target,
						step.magnitude, step.fell ? " (the ally was lost: it falls on the player)" : "");
					CallThread("OnHop", static_cast<std::int32_t>(a_cast.id), static_cast<RE::Actor*>(ActorOf(step.target)),
						static_cast<std::int32_t>(step.hop), static_cast<float>(step.magnitude));
					++a_cast.hops;
					if (step.hop >= 0 && step.hop < 4) {
						a_cast.landed[static_cast<std::size_t>(step.hop)] = true;
					}
					break;
				case Chain::Step::Kind::Lost:
					SKSE::log::info("Chain id={} hop {} lost: target={:08X} was gone at the impact", a_cast.id, step.hop, step.target);
					break;
				case Chain::Step::Kind::Chosen:
					SKSE::log::info("Chain id={} next target for hop {} = {:08X}", a_cast.id, step.hop, step.target);
					break;
				case Chain::Step::Kind::Ended:
					SKSE::log::info("Chain id={} ends after hop {}: nobody left to reach", a_cast.id, step.hop);
					break;
				}
			}
		}

		// A load, a new game, the death of the player: every cast ends, with its art, its answers and what it still owed.
		void ChainReset()
		{
			chainCasts.Clear();
			if (chainReady) {
				chainFx.ClearAll(true);
			}
			std::scoped_lock guard(lock);
			chainPendings.clear();
			chainAnswered.clear();
			chainOpen.clear();
			chainAsked.Clear();
			chainPaid.clear();
		}

		// A chain gesture is running (or its first impact is due): the cast is opened and takes the art of the old
		// ones. An old cast goes on by itself, with its own target and times, but silent.
		void OpenChainCast(std::uint32_t a_id, Gesture a_gesture, double a_start)
		{
			std::uint32_t asked{};
			{
				std::scoped_lock guard(lock);
				asked = chainAsked.Peek(a_id);
				chainOpen.push_back(a_id);
			}
			chainFx.ClearChain();
			chainCasts.Open(a_id, a_start, a_gesture == Gesture::ChainAlly, asked);
		}

		void DropChainCast(std::uint32_t a_id)
		{
			if (auto* cast = chainCasts.Find(a_id); cast && cast->art) {
				chainFx.ClearChain();
			}
			chainCasts.Remove(a_id);
			std::scoped_lock guard(lock);
			chainOpen.erase(std::remove(chainOpen.begin(), chainOpen.end(), a_id), chainOpen.end());
			chainAsked.Forget(a_id);
		}

		// The arcs, the impacts and their sounds of the cast that owns the art.
		void DrawChain(Player* a_player, Chain::Cast& a_cast, float a_t)
		{
			if (!a_player->Is3DLoaded() || !chainFx.Bind(a_player)) {
				return;
			}
			const std::vector<std::uint32_t> none;
			const auto& targets = a_cast.adopted ? a_cast.run.Targets() : none;
			auto standing = [](std::uint32_t a_id) -> Actor* {
				auto* actor = ActorOf(a_id);
				return actor && actor->Is3DLoaded() ? actor : nullptr;
			};
			// The arc from the hand to the ally of a directed cast.
			if (a_cast.aimed && a_t >= Chain::kBeatAlly - 14.f / 30.f) {
				const float age = a_t - (Chain::kBeatAlly - 14.f / 30.f);
				Actor* to = standing(targets.empty() ? a_cast.asked : targets[0]);
				const Point hand = Bone(a_player, "NPC R Hand [RHnd]", 84);
				if (!a_cast.sent) {
					a_cast.sent = true;
					chainFx.Sound(1, hand);
				}
				chainFx.Flow(0, hand, to ? Chest(to) : hand, 1.f + age / (14.f / 30.f), false);
			}
			for (std::size_t i = 1; i < targets.size() && i < 4; ++i) {
				const float age = a_t - Chain::HitTime(a_cast.aimed, static_cast<int>(i) - 1);
				if (age < 0.f) {
					continue;
				}
				auto* from = standing(targets[i - 1]);
				auto* to = standing(targets[i]);
				if (!from || !to) {
					chainFx.Flow(static_cast<unsigned>(i), {}, {}, -1.f, false);
					continue;
				}
				if (!a_cast.departed[i]) {
					a_cast.departed[i] = true;
					chainFx.Sound(1, Chest(from));
				}
				chainFx.Flow(static_cast<unsigned>(i), Chest(from), Chest(to), 1.f + age / Chain::kHopInterval,
					a_cast.aimed && i == 1 && targets[i] == a_player->GetFormID());
			}
			for (std::size_t i = 0; i < targets.size() && i < 4; ++i) {
				if (!a_cast.landed[i]) {
					continue;
				}
				const float age = a_t - Chain::HitTime(a_cast.aimed, static_cast<int>(i));
				auto* actor = standing(targets[i]);
				if (!actor) {
					chainFx.Impact(static_cast<unsigned>(i), {}, -1.f, 1.f);
					continue;
				}
				if (!a_cast.sounded[i]) {
					a_cast.sounded[i] = true;
					chainFx.Sound(static_cast<unsigned>(i) + 2, Chest(actor));
				}
				chainFx.Impact(static_cast<unsigned>(i), actor->GetPosition(), age, actor->GetScale());
			}
		}

		void DriveChain(Player* a_player, double a_now)
		{
			if (!chainReady) {
				return;
			}
			std::vector<ChainPending> answers;
			{
				std::scoped_lock guard(lock);
				answers.swap(chainPendings);
			}
			if (a_player->IsDead() && !chainCasts.Empty()) {
				SKSE::log::info("Chain ends: the player is dead");
				ChainReset();
				return;
			}
			for (auto& a : answers) {
				if (chainCasts.Adopt(a.id, a.params, a.first, a_player->GetFormID(), std::move(a.members))) {
					{
						std::scoped_lock guard(lock);
						chainOpen.erase(std::remove(chainOpen.begin(), chainOpen.end(), a.id), chainOpen.end());
					}
					SKSE::log::info("Chain id={} begin first={:08X} radius={:.0f} jumps={} loss={:.2f} magnitude={:.2f}", a.id,
						a.first, a.params.radius, a.params.jumps, a.params.loss, a.params.magnitude);
				} else {
					SKSE::log::warn("Chain id={} answer dropped: that cast is gone", a.id);
				}
			}
			auto& all = chainCasts.All();
			for (auto it = all.begin(); it != all.end();) {
				auto& cast = *it;
				if (cast.adopted && cast.run.Active()) {
					GamePorts ports(cast.members, a_player);
					LogSteps(cast, cast.run.Advance(a_now, ports));
				}
				const float t = static_cast<float>(a_now - cast.start);
				if (cast.adopted && !cast.run.Active() && cast.ended < 0.) {
					cast.ended = a_now;
				}
				int answered{};
				{
					std::scoped_lock guard(lock);
					for (const auto& a : chainAnswered) {
						if (a.first == cast.id) {
							answered = a.second;
						}
					}
				}
				if (Chain::CanClose(cast.adopted, cast.run.Active(), cast.hops, answered, t, cast.ended < 0. ? 0. : a_now - cast.ended)) {
					const auto id = cast.id;
					if (cast.adopted && answered < cast.hops) {
						SKSE::log::warn("Chain id={} ends: {} of {} impacts never answered", id, cast.hops - answered, cast.hops);
					}
					if (!cast.adopted) {
						SKSE::log::warn("Chain id={} ends: the script never answered", id);
					}
					if (!ChainPaid(id)) {
						SKSE::log::info("Chain id={} ends: nobody received the cure", id);
						CallThread("OnEnd", static_cast<std::int32_t>(id));
					} else {
						ChainBook book;
						{
							std::scoped_lock guard(lock);
							book = chainBooks[id];
							chainBooks.erase(id);
						}
						SKSE::log::info("Chain id={} xp healed={:.1f} of {:.1f} (one target)", id, book.healed, book.mag);
						PayXp(0x812, Xp::Part(book.healed, book.mag));
					}
					SKSE::log::info("Chain id={} end", id);
					if (cast.art) {
						chainFx.ClearChain();
					}
					it = all.erase(it);
					std::scoped_lock guard(lock);
					chainOpen.erase(std::remove(chainOpen.begin(), chainOpen.end(), id), chainOpen.end());
					chainPaid.erase(std::remove(chainPaid.begin(), chainPaid.end(), id), chainPaid.end());
					chainAnswered.erase(std::remove_if(chainAnswered.begin(), chainAnswered.end(),
											[id](const auto& a) { return a.first == id; }),
						chainAnswered.end());
					continue;
				}
				if (cast.art) {
					DrawChain(a_player, cast, t);
				}
				++it;
			}
		}

		// ---- Mara's Blessing: the circle ----

		void BlessingReset()
		{
			if (blessingReady) {
				blessingFx.ClearAll(true);
			}
			blessBook.Clear();
			std::scoped_lock guard(lock);
			blessPendings.clear();
			blessOpen.clear();
		}

		// A cast that will not reach its cure instant (cut, or never presented): the rule state goes, the
		// list it may have received goes, and the art too when it was the one showing.
		void DropBlessCast(std::uint32_t a_id)
		{
			if (auto* c = blessBook.Find(a_id); c && c->art && blessingReady) {
				blessingFx.ClearArt();
			}
			blessBook.Remove(a_id);
			std::scoped_lock guard(lock);
			blessOpen.erase(std::remove(blessOpen.begin(), blessOpen.end(), a_id), blessOpen.end());
			blessPendings.erase(std::remove_if(blessPendings.begin(), blessPendings.end(),
									[a_id](const auto& p) { return p.id == a_id; }),
				blessPendings.end());
		}

		// The state of the rule is born with the gesture, whether or not there is art: the circle is where
		// the player stood when it began, in the space they stood in.
		void OpenBlessCast(Player* a_player, std::uint32_t a_id, double a_start)
		{
			const bool female = a_player->GetActorBase() && static_cast<int>(a_player->GetActorBase()->GetSex()) == 1;
			const auto at = a_player->GetPosition();
			blessBook.Open(a_id, a_start, BeatOf(kBlessingRow, female), { at.x, at.y, at.z }, SpaceOf(a_player));
		}

		template <class... Args>
		void CallBlessing(const char* a_function, Args... a_args)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			bool sent = false;
			if (vm) {
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new BeatDone() };
				sent = vm->DispatchStaticCall(RE::BSFixedString("LFW_Blessing"), RE::BSFixedString(a_function),
					RE::MakeFunctionArguments(std::move(a_args)...), done);
			}
			if (!sent) {
				SKSE::log::error("Blessing: the VM refused LFW_Blessing.{} (vm={})", a_function, vm != nullptr);
			}
		}

		// The cure instant. Whatever list the script handed over by now is taken (a later one is refused),
		// the facts of every ally are read now, and the answer goes to the script: OnGive with the allies
		// inside the circle, or OnNobody (a list that did not come, or nobody inside). Once per cast.
		void AnswerBlessing(Player* a_player, std::uint32_t a_id, double a_now)
		{
			auto* cast = blessBook.Find(a_id);
			if (!cast || cast->answered) {
				return;
			}
			{
				std::scoped_lock guard(lock);
				for (auto it = blessPendings.begin(); it != blessPendings.end();) {
					if (it->id == a_id) {
						blessBook.Arrive(a_id, std::move(it->members));
						it = blessPendings.erase(it);
					} else {
						++it;
					}
				}
				blessOpen.erase(std::remove(blessOpen.begin(), blessOpen.end(), a_id), blessOpen.end());
			}
			std::vector<Blessing::Ally> allies;
			std::vector<std::uint32_t> ids{ a_player->GetFormID() };
			ids.insert(ids.end(), cast->members.begin(), cast->members.end());
			for (const auto id : ids) {
				auto* actor = ActorOf(id);
				if (!actor) {
					continue;
				}
				const auto at = actor->GetPosition();
				Blessing::Ally a;
				a.id = id;
				a.feet = { at.x, at.y, at.z };
				a.space = SpaceOf(actor);
				a.alive = !actor->IsDead() && Downed::CanReceiveOurCure(IsDownedActor(actor));  // a downed ally is out of the circle (D045)
				a.loaded = actor->Is3DLoaded() && actor->GetParentCell();
				allies.push_back(a);
			}
			const auto verdict = blessBook.Answer(a_id, SpaceOf(a_player), allies, a_now);
			SKSE::log::info("Blessing id={} instant: list {} , {} of {} allies inside the circle (radius {:.0f}, vertical {:.0f})", a_id,
				verdict.arrived ? "arrived" : "did NOT arrive", verdict.who.size(), allies.size(), Blessing::kRadius, Blessing::kVertical);
			if (verdict.who.empty()) {
				CallBlessing("OnNobody", static_cast<std::int32_t>(a_id));
				return;
			}
			std::vector<RE::Actor*> who;
			for (const auto id : verdict.who) {
				who.push_back(ActorOf(id));
			}
			CallBlessing("OnGive", static_cast<std::int32_t>(a_id), std::move(who));
		}

		// The casts live from the start of the gesture; the art of the one that owns it lives to 5.22 s, and a
		// cast without art ends when it is answered.
		void DriveBlessing(Player* a_player, double a_now)
		{
			auto& all = blessBook.All();
			for (std::size_t n = 0; n < all.size();) {
				auto& cast = all[n];
				const float clock = static_cast<float>(a_now - cast.start);
				const float age = clock - cast.beat;
				const auto id = cast.id;
				if (!cast.answered && age > 2.f) {
					SKSE::log::warn("Blessing id={} dropped: its cure instant never came", id);
					DropBlessCast(id);
					continue;
				}
				if (cast.answered && (!cast.art || clock >= Blessing::kFinish || !blessingReady)) {
					SKSE::log::info("Blessing id={} end", id);
					DropBlessCast(id);
					continue;
				}
				if (cast.art && a_player->Is3DLoaded() && blessingFx.Bind(a_player)) {
					if (SpaceOf(a_player) == cast.born) {
						const RE::NiPoint3 center{ cast.center.x, cast.center.y, cast.center.z };
						blessingFx.Circle(center, clock, age);
						const float since = cast.answered ? static_cast<float>(a_now - cast.answeredAt) : -1.f;
						for (std::size_t i = 0; i < cast.recipients.size(); ++i) {
							auto* actor = ActorOf(cast.recipients[i]);
							if (!actor || actor->IsDead() || !actor->Is3DLoaded()) {
								blessingFx.ClearAura(i);
								continue;
							}
							blessingFx.Impact(i, actor->GetPosition(), Chest(actor), since, actor->GetScale(),
								actor == static_cast<Actor*>(a_player));
						}
					} else {
						blessingFx.ClearArt();  // the player left the space the circle was born in
					}
				}
				++n;
			}
		}

		// Where the last blow came from, flat; the camera when nobody is known.
		Point BlowDirection(const Point& a_center, unsigned a_slot)
		{
			Point dir{ .87f, -.72f, .35f };
			if (auto* cause = a_slot < WardSlots::kCount ? RE::TESForm::LookupByID<Actor>(blowSource[a_slot].load()) : nullptr; cause && cause->Is3DLoaded()) {
				dir = cause->GetPosition() - a_center;
				dir.z = 0;
			} else {
				dir = dir + (RE::PlayerCamera::GetActiveCameraPosition() - a_center);
			}
			if (dir.Unitize() < .01f) {
				dir = { 0, 1, 0 };
			}
			return dir;
		}

		// Effects on targets: ask the engine about every entry (each kind by its own spell), drop
		// what is gone or done, keep the books of the shield and put the art of each survivor on
		// its target. Game thread only.
		// The life Renewal gave back: each tick adds what the target's life rose by, no more than the effect can give in
		// that time; the pay comes when the effect is no longer in the list (done, gone, replaced or evicted).
		void TickRenewalXp(const std::vector<Entry>& a_seen, const std::vector<Probe>& a_probes, const std::vector<float>& a_magnitudes,
			const std::function<bool(const Entry&)>& a_gone, double a_now)
		{
			std::vector<std::uint32_t> alive;
			for (std::size_t i = 0; i < a_seen.size(); ++i) {
				const auto& e = a_seen[i];
				if (e.kind != Kind::Renewal || a_gone(e)) {
					continue;
				}
				alive.push_back(e.seq);
				if (!a_probes[i].exists) {
					continue;
				}
				auto* actor = RE::TESForm::LookupByID<Actor>(e.target);
				if (!actor || actor->IsDead()) {
					continue;
				}
				const float life = actor->AsActorValueOwner()->GetActorValue(kHealth);
				auto& b = renewalBooks[e.seq];
				b.mag = std::abs(a_magnitudes[i]);
				b.ally = actor != RE::PlayerCharacter::GetSingleton();
				b.dur = a_probes[i].duration;
				if (b.t > 0.) {
					const float rise = life - b.life;
					if (rise > 0.f) {
						b.healed += std::min(rise, b.mag * static_cast<float>(a_now - b.t + .05));
					}
				}
				b.life = life;
				b.t = a_now;
			}
			for (auto it = renewalBooks.begin(); it != renewalBooks.end();) {
				if (std::find(alive.begin(), alive.end(), it->first) == alive.end()) {
					const auto& b = it->second;
					SKSE::log::info("Renewal xp seq={} healed={:.1f} of {:.1f}", it->first, b.healed, b.mag * b.dur);
					PayXp(0x806, Xp::Part(b.healed, b.mag * b.dur));
					if (b.ally && b.healed > 0.f) {
						SelflessGive(b.healed);
					}
					it = renewalBooks.erase(it);
				} else {
					++it;
				}
			}
		}

		void TickEffects(Player* a_player, double a_now)
		{
			// A load or a revert replaced the list: what this thread remembers about it goes.
			if (epochSeen != listEpoch.load()) {
				epochSeen = listEpoch.load();
				effectsLogged.clear();
				renewalBooks.clear();
				shieldBooks.clear();
				for (auto& w : wards) {
					w = {};
				}
				wardSlots.Clear();
				for (auto& t : wardTarget) {
					t = 0;
				}
				for (auto& l : wardLeft) {
					l = 0.f;
				}
				for (unsigned i = 0; i < WardSlots::kCount; ++i) {
					wardPending[i] = 0.f;
					++wardGen[i];
				}
				if (aegisReady) {
					aegisFx.ClearWard();
				}
				art = {};
				if (mercyReady) {
					mercyFx.ClearAlly();
				}
				ChainReset();
				BlessingReset();
			}
			// 1. The shields the Papyrus thread took out (a new cast replaced or evicted them).
			std::vector<Removed> pending;
			{
				std::scoped_lock guard(lock);
				pending.swap(pendingEnds);
			}
			for (const auto& r : pending) {
				EndShield(r.entry, true);
			}

			std::vector<Entry> seen;
			{
				std::scoped_lock guard(lock);
				seen = list.Snapshot();
			}
			std::vector<Probe> probes;
			std::vector<float> magnitudes;
			for (const auto& e : seen) {
				float magnitude{};
				probes.push_back(ProbeEffect(e.kind, e.target, magnitude));
				magnitudes.push_back(magnitude);
			}
			std::vector<Removed> removed;
			std::vector<Probe> judged;
			{
				std::scoped_lock guard(lock);
				removed = list.Reconcile(seen, probes, a_now, &judged);
			}
			probes = judged;
			for (const auto& r : removed) {
				LogEnd(r.entry, r.why);
				if (r.entry.kind == Kind::Shield) {
					EndShield(r.entry, r.why == Why::Done);
				}
			}
			const auto gone = [&](const Entry& e) {
				return std::any_of(removed.begin(), removed.end(),
					[&](const Removed& r) { return r.entry.seq == e.seq && r.entry.target == e.target && r.entry.kind == e.kind; });
			};
			TickRenewalXp(seen, probes, magnitudes, gone, a_now);
			// Once per delivery, never per target; what is no longer in the list is forgotten.
			effectsLogged.erase(std::remove_if(effectsLogged.begin(), effectsLogged.end(),
									[&](std::uint32_t q) {
										return std::none_of(seen.begin(), seen.end(),
											[&](const Entry& e) { return e.seq == q && !gone(e); });
									}),
				effectsLogged.end());
			std::vector<std::uint32_t> live;  // Renewal targets
			// The shields alive this frame: the books run for every one of them, the slot is only for what is on the screen.
			std::set<std::uint32_t> aliveShields;
			for (std::size_t i = 0; i < seen.size(); ++i) {
				if (seen[i].kind == Kind::Shield && !gone(seen[i]) && probes[i].exists) {
					aliveShields.insert(seen[i].seq);
				}
			}
			std::optional<Entry> wardEntry[WardSlots::kCount];
			Probe wardProbe[WardSlots::kCount]{};
			for (std::size_t i = 0; i < seen.size(); ++i) {
				const auto& e = seen[i];
				if (gone(e)) {
					continue;
				}
				if (e.kind == Kind::Renewal) {
					live.push_back(e.target);
				}
				if (probes[i].exists && std::find(effectsLogged.begin(), effectsLogged.end(), e.seq) == effectsLogged.end()) {
					effectsLogged.push_back(e.seq);
					SKSE::log::info("Effect seen kind={} seq={} target={:08X} magnitude={:.2f} elapsed={:.2f}", NameOf(e.kind),
						e.seq, e.target, magnitudes[i], probes[i].elapsed);
				}
				if (e.kind != Kind::Shield || !probes[i].exists) {
					continue;
				}
				// The books of the shield.
				if (e.loaded && e.a <= 0.f) {
					// Saved without S: nothing is known to give back; it ends with C = 0.
					std::optional<Entry> taken;
					{
						std::scoped_lock guard(lock);
						taken = list.Take(e.kind, e.target, e.seq);
					}
					if (taken) {
						LogEnd(*taken, Why::Done);
						EndShield(*taken, true);
					}
					continue;
				}
				if (!shieldBooks.count(e.seq)) {
					shieldBooks[e.seq] = Shield{ e.a, e.b, 0.f, false };
				}
				Shield& book = shieldBooks[e.seq];
				if (book.s <= 0.f && magnitudes[i] > 0.f) {
					book.s = magnitudes[i];  // what the engine applied, not what the record says
				}
				auto* actor = RE::TESForm::LookupByID<Actor>(e.target);
				if (!actor || actor->IsDead()) {
					continue;
				}
				bool fresh = false;
				const unsigned slot = wardSlots.Of(e.seq, [&](std::uint32_t q) { return aliveShields.count(q) > 0; }, &fresh);
				const bool placed = slot < WardSlots::kCount;
				Ward unplaced;  // a shield with no slot is counted all the same; only its art waits
				Ward& ward = placed ? wards[slot] : unplaced;
				if (placed && fresh) {
					ward = {};  // the slot changed hands: nothing of the last owner stays (direction, blow, author, break, sprites)
					blowSource[slot] = 0;
					wardPending[slot] = 0.f;
					++wardGen[slot];
					if (aegisReady) {
						aegisFx.ClearWard(slot);
					}
				}
				if (placed) {
					wardTarget[slot] = e.target;
				}
				const float before = book.c;
				const bool spent = book.Observe(actor->AsActorValueOwner()->GetActorValue(kHealth), actor->GetActorValueMax(kHealth));
				if (placed) {
					// A shield whose size is not read yet holds every blow (the hook only looks at it while the shield is on).
					wardLeft[slot] = book.s > 0.f ? HitSpare::LeftWithPending(book.s, book.c, wardPending[slot].load()) : 1.0e9f;
				}
				if (book.c != e.b || book.s != e.a) {
					std::scoped_lock guard(lock);
					list.Update(e.kind, e.target, e.seq, book.s, book.c);
				}
				const auto center = actor->GetPosition() + Point{ 0, 0, kBarrierHeight * std::clamp(actor->GetScale(), .55f, 1.55f) };
				if (book.c > before) {
					ward.direction = BlowDirection(center, placed ? slot : WardSlots::kCount);
					if (spent || a_now - ward.lastImpact > .22) {
						ward.lastImpact = a_now;
						if (aegisReady) {
							const auto left = book.Left100();
							aegisFx.Sound(spent || left <= 0 ? 3 : (left <= 45 ? 2 : 1), center);
						}
					}
				}
				if (spent) {
					std::optional<Entry> taken;
					{
						std::scoped_lock guard(lock);
						taken = list.Take(e.kind, e.target, e.seq);
					}
					if (taken) {
						taken->a = book.s;
						taken->b = book.c;
						LogEnd(*taken, Why::Spent);
						EndShield(*taken, true);
						ward.broken = true;
						ward.brokenAt = a_now;
						ward.lastImpact = a_now;
						ward.anchor = center;
						ward.scale = std::clamp(actor->GetScale(), .55f, 1.55f);
					}
					aliveShields.erase(e.seq);  // its slot may go to a shield that comes in the same frame
					continue;
				}
				if (placed) {
					wardEntry[slot] = e;
					wardProbe[slot] = probes[i];
				}
			}
			for (unsigned slot = 0; slot < WardSlots::kCount; ++slot) {
				if (!wardEntry[slot]) {
					wardTarget[slot] = 0;
					wardLeft[slot] = 0.f;
					wardPending[slot] = 0.f;
					++wardGen[slot];
				}
				DriveWard(slot, a_player, a_now, wardEntry[slot] ? &*wardEntry[slot] : nullptr, wardEntry[slot] ? &wardProbe[slot] : nullptr);
				if (!wardEntry[slot] && !wards[slot].broken && !wards[slot].shown) {
					wardSlots.Release(slot);  // its owner is gone and the break is over
				}
			}
			DriveMercy(a_player, a_now);
			DriveBlessing(a_player, a_now);
			DriveChain(a_player, a_now);

			if (!renewalReady) {
				return;
			}
			// The art follows the live list: an entry the Papyrus thread dropped (the oldest
			// of four, a renewed one) loses its aura here.
			if (!a_player->Is3DLoaded() || !renewalFx.Bind(a_player)) {
				return;
			}
			renewalFx.Keep(live);
			for (std::size_t i = 0; i < seen.size(); ++i) {
				const auto& e = seen[i];
				if (e.kind != Kind::Renewal || gone(e) || !probes[i].exists) {
					continue;
				}
				auto* actor = RE::TESForm::LookupByID<Actor>(e.target);
				if (!actor || !actor->Is3DLoaded()) {
					renewalFx.HideAura(e.target);  // no 3D (door, travel): the art goes, the effect stays
					continue;
				}
				renewalFx.Impact(e.target, actor->GetPosition(), Chest(actor), probes[i].elapsed, actor->GetScale());
			}
		}

		namespace HitHook
		{
			void Flush();  // each frame: what the doors left unsettled
		}

		// With the shield on the player, a line when the experience of Light Armor, Heavy Armor or Block rises: a blow the barrier
		// held should not teach the armor anything (D085, D087). Read on the game thread, once per Tick.
		void SkillWatch(Player* a_player)
		{
			static float last[3]{};
			static bool have{};
			static constexpr const char* names[3] = { "Light Armor", "Heavy Armor", "Block" };
			auto* skills = a_player->GetInfoRuntimeData().skills;
			if (!skills || !skills->data) {
				have = false;
				return;
			}
			using Skill = RE::PlayerCharacter::PlayerSkills::Data::Skills::Skill;
			const Skill ids[3] = { Skill::kLightArmor, Skill::kHeavyArmor, Skill::kBlock };
			bool shielded = false;
			const auto id = a_player->GetFormID();
			for (auto& t : wardTarget) {
				shielded = shielded || t.load() == id;
			}
			for (int i = 0; i < 3; ++i) {
				const float now = skills->data->skills[ids[i]].xp;
				if (have && shielded && now > last[i]) {
					SKSE::log::info("Aegis up: {} experience {:.3f} -> {:.3f}", names[i], last[i], now);
				}
				last[i] = now;
			}
			have = true;
		}

		void Tick()
		{
			auto* player = Player::GetSingleton();
			auto* ui = RE::UI::GetSingleton();
			if (!player || !ui) {
				return;
			}
			const bool paused = ui->GameIsPaused();
			SkillWatch(player);
			gameThreadId = ::GetCurrentThreadId();
			HitHook::Flush();
			std::vector<Event> events;
			std::uint32_t active{};
			Gesture running{};
			float t{};
			double now{};
			{
				std::scoped_lock guard(lock);
				pacer.Advance(RealSeconds(), paused);
				if (paused) {
					return;  // the clock of the cast stands still with the game
				}
				if (player->IsDead()) {
					launcher.Cancel(0);
				}
				launcher.Tick(pacer.Game());
				events = launcher.Drain();
				active = launcher.Id();
				running = launcher.Running();
				t = launcher.Elapsed(pacer.Game());
				now = pacer.Game();
			}
			gestureStart = now - t;
			StepTurn(player, now);
			if (active && (running == Gesture::ChainSelf || running == Gesture::ChainAlly) && chainReady &&
				!chainCasts.Find(active)) {
				OpenChainCast(active, running, gestureStart);
			}
			if (active && running == Gesture::Blessing && !blessBook.Find(active)) {
				OpenBlessCast(player, active, gestureStart);
			}
			for (const auto& e : events) {
				if (e.kind == Event::Kind::Beat && e.gesture == Gesture::Blessing) {
					if (!blessBook.Find(e.id)) {
						const bool female = player->GetActorBase() && static_cast<int>(player->GetActorBase()->GetSex()) == 1;
						OpenBlessCast(player, e.id, now - BeatOf(RowOf(e.gesture), female));  // the cast ended inside one frame
					}
					AnswerBlessing(player, e.id, now);
					if (e.id == shown.id) {
						shown.landed = true;
					}
				} else if (e.kind == Event::Kind::Beat) {
					if ((e.gesture == Gesture::ChainSelf || e.gesture == Gesture::ChainAlly) && chainReady && !chainCasts.Find(e.id)) {
						// the cast ended inside one frame (a long stall): open it at the time its impact was due
						const bool female = player->GetActorBase() && static_cast<int>(player->GetActorBase()->GetSex()) == 1;
						OpenChainCast(e.id, e.gesture, now - BeatOf(RowOf(e.gesture), female));
					}
					SendBeat(e.id, e.gesture, player);
					if (e.id == shown.id) {
						shown.landed = true;
					}
				} else if (e.id == shown.id) {
					Teardown(e.id == active ? "complete" : "complete or cut", active != 0 && e.id != active);
				}
			}
			if (shown.id && shown.id != active) {
				Teardown("cancelled", active != 0);
			}
			// Without a 3D model (door, travel) the presentation waits; the clock and
			// the Beat do not (D015).
			if (player->Is3DLoaded()) {
				if (active && !shown.id) {
					Present(player, active, running);
				}
				if (shown.id) {
					Update(player, t);
				}
			}
			TickTail();
			if (retained.valid && !shown.id) {
				Pose::Reset();  // nothing took the pose of the cut gesture this tick
				retained = {};
			}
			TickEffects(player, now);
			std::scoped_lock guard(lock);
			recharge.Cut(now, Tuning::MercyRecharge());
			pacer.SetPresenting(shown.id != 0 || !list.Empty() || wards[0].broken || wards[1].broken || art.active || !blessBook.Empty() || !chainCasts.Empty() || recharge.Active(now));
		}

		void Pump(std::stop_token a_token)
		{
			while (!a_token.stop_requested()) {
				{
					std::unique_lock guard(lock);
					wake.wait(guard, a_token, [] { return pacer.Awake(launcher); });
				}
				if (a_token.stop_requested()) {
					break;
				}
				const auto requestedGeneration = generation.load();
				SKSE::GetTaskInterface()->AddTask([requestedGeneration] {
					if (requestedGeneration == generation) {
						Tick();
					}
				});
				std::this_thread::sleep_for(std::chrono::milliseconds(8));
			}
		}

		bool LoadBank(int a_resource, const Pose::GestureDef& a_def, BankHolder& a_holder)
		{
			const auto bytes = Pose::Embedded(a_resource);
			const auto expected = 2 * a_def.frames * Pose::kBones * sizeof(Pose::Joint);
			if (bytes.size() != expected) {
				SKSE::log::error("Pose bank {} has {} bytes, expected {}", a_def.name, bytes.size(), expected);
				return false;
			}
			a_holder.storage.resize(expected / sizeof(Pose::Joint));
			std::memcpy(a_holder.storage.data(), bytes.data(), expected);
			a_holder.bank = { a_holder.storage.data(), a_def.frames, a_def.hz };
			return true;
		}

		// Kynareth's Thread has one file of four sequences (self male, self female, ally male, ally female):
		// each gesture gets its own half, as a bank of two sexes.
		bool LoadChainBanks()
		{
			const auto bytes = Pose::Embedded(Pose::kChainBank);
			const std::size_t half = static_cast<std::size_t>(2) * Pose::kChain.frames * Pose::kBones * sizeof(Pose::Joint);
			if (bytes.size() != 2 * half) {
				SKSE::log::error("Pose bank {} has {} bytes, expected {}", Pose::kChain.name, bytes.size(), 2 * half);
				return false;
			}
			BankHolder* holders[2] = { &chainSelfBank, &chainAllyBank };
			for (std::size_t k = 0; k < 2; ++k) {
				holders[k]->storage.resize(half / sizeof(Pose::Joint));
				std::memcpy(holders[k]->storage.data(), bytes.data() + k * half, half);
				holders[k]->bank = { holders[k]->storage.data(), Pose::kChain.frames, Pose::kChain.hz };
			}
			return true;
		}
	}

	namespace
	{
		// ---- Mercy of Arkay: the engine's own check of the cast, and the selected member ----

		// Bumped by a load or a new game: an answer asked before it does not count after it.
		std::atomic_uint pollEpoch{};

		struct SelectedDone : RE::BSScript::IStackCallbackFunctor
		{
			explicit SelectedDone(unsigned a_epoch) : epoch(a_epoch) {}
			void operator()(RE::BSScript::Variable a_result) override
			{
				if (epoch != pollEpoch.load()) {
					return;
				}
				auto* actor = a_result.Unpack<RE::Actor*>();
				const auto now = actor ? actor->GetFormID() : 0u;
				selectedId = now;
			}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
			unsigned epoch;
		};

		std::atomic_bool pollFailing{};

		// The poll only has something to learn with the player loaded and the hand spell in a hand.
		bool PollWanted()
		{
			auto* player = Player::GetSingleton();
			if (!player || !player->Is3DLoaded() || !mercySpell) {
				return false;
			}
			auto* spell = static_cast<RE::TESForm*>(mercySpell);
			return player->GetEquippedObject(true) == spell || player->GetEquippedObject(false) == spell;
		}

		// Asks Lodestone who is selected; the answer lands in `selectedId` on its own. Game thread.
		void PollSelected()
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!LodestoneGuard::Present() || !vm || !PollWanted()) {
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new SelectedDone(pollEpoch.load()) };
			if (!vm->DispatchStaticCall(RE::BSFixedString("Lodestone"), RE::BSFixedString("GroupGetSelected"),
					RE::MakeFunctionArguments(), done)) {
				if (!pollFailing.exchange(true)) {
					SKSE::log::error("Mercy: the VM refused Lodestone.GroupGetSelected; trying again every poll");
				}
			} else if (pollFailing.exchange(false)) {
				SKSE::log::info("Mercy: Lodestone.GroupGetSelected answers again");
			}
		}

		void PollLoop(std::stop_token a_token)
		{
			while (!a_token.stop_requested()) {
				std::this_thread::sleep_for(std::chrono::milliseconds(250));
				if (mercyReady && LodestoneGuard::Present() && !a_token.stop_requested()) {
					SKSE::GetTaskInterface()->AddTask([] { PollSelected(); });
				}
			}
		}

		// The facts about a_actor (the selected one for the check, the one the script passed for the start).
		MercyFacts ReadFacts(RE::Actor* a_actor)
		{
			MercyFacts f;
			f.distance = std::numeric_limits<float>::quiet_NaN();
			auto* player = Player::GetSingleton();
			auto* sel = a_actor;
			f.hasTarget = sel != nullptr;
			f.isPlayer = sel && sel == player;
			if (sel) {
				f.dead = sel->IsDead();
				f.loaded = sel->Is3DLoaded();
				const auto* state = sel->AsActorState();
				f.bleeding = state && state->IsBleedingOut();  // not Actor::IsInBleedout: no AE relocation in 1.6.1170
				if (player) {
					f.distance = sel->GetPosition().GetDistance(player->GetPosition());
				}
			}
			return f;
		}

		// ---- the buttons of the hands ---------------------------------------------------------------------------

		// The attack buttons of the player (left, right): the events say it and the devices say it; either is enough.
		// The check of the cast must not read an old answer, and the event may come after the check that it caused.
		class ButtonSink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			std::atomic_bool down[2]{};

			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_events, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				const auto* names = RE::UserEvents::GetSingleton();
				if (!a_events || !names) {
					return RE::BSEventNotifyControl::kContinue;
				}
				for (auto* e = *a_events; e; e = e->next) {
					if (e->GetEventType() != RE::INPUT_EVENT_TYPE::kButton) {
						continue;
					}
					const auto* button = e->AsButtonEvent();
					if (!button) {
						continue;
					}
					if (button->QUserEvent() == names->leftAttack) {
						down[0] = button->IsPressed();
					} else if (button->QUserEvent() == names->rightAttack) {
						down[1] = button->IsPressed();
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		} buttons;

		bool ButtonDown(bool a_left)
		{
			if (buttons.down[a_left ? 0 : 1].load()) {
				return true;
			}
			auto* map = RE::ControlMap::GetSingleton();
			auto* devices = RE::BSInputDeviceManager::GetSingleton();
			if (!map || !devices) {
				return false;
			}
			const std::string_view name = a_left ? "Left Attack/Block" : "Right Attack/Block";
			RE::BSInputDevice* list[3] = { devices->GetKeyboard(), devices->GetMouse(), devices->GetGamepad() };
			constexpr RE::INPUT_DEVICE kinds[3] = { RE::INPUT_DEVICE::kKeyboard, RE::INPUT_DEVICE::kMouse, RE::INPUT_DEVICE::kGamepad };
			for (int i = 0; i < 3; ++i) {
				if (!list[i]) {
					continue;
				}
				const auto key = map->GetMappedKey(name, kinds[i]);
				if (key != RE::ControlMap::kInvalid && list[i]->IsPressed(key)) {
					return true;
				}
			}
			return false;
		}

		void InstallButtons()
		{
			if (auto* devices = RE::BSInputDeviceManager::GetSingleton()) {
				devices->AddEventSink(&buttons);
			}
		}

		// The line to the player, from any thread: it goes to the game thread and speaks once per attempt.
		void ShowMercyNotice(MercyVerdict a_verdict, float a_remaining)
		{
			auto text = MercyNotice(a_verdict, a_remaining);
			if (auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([text = std::move(text)] {
					if (notice.Allow(RealSeconds())) {
						RE::SendHUDMessage::ShowHUDMessage(text.c_str());
					}
				});
			}
		}

		using CheckCastFn = bool (*)(RE::ActorMagicCaster*, RE::MagicItem*, bool, float*, RE::MagicSystem::CannotCastReason*, bool);
		CheckCastFn originalCheckCast{};

		// The bar plays its own animation for about this long before the cast leaves (D084): a spell asked at the press is
		// refused only when the gesture in the air would still be there at the end of it.
		constexpr float kBarLead = 0.4f;

		bool MenuOfSpellsOpen()
		{
			auto* ui = RE::UI::GetSingleton();
			return ui && (ui->IsMenuOpen(RE::MagicMenu::MENU_NAME) || ui->IsMenuOpen(RE::FavoritesMenu::MENU_NAME));
		}

		// One line per change of answer for a source and a spell, and again after a pause (a refusal that repeats each frame
		// of a held button is one line).
		bool LogAnswerChanged(unsigned a_source, std::uint32_t a_spell, HandAsk::Why a_why)
		{
			static std::atomic<std::uint64_t> lastKey[3]{};
			static std::atomic<double> lastAt[3]{};
			const std::uint64_t key = (static_cast<std::uint64_t>(a_spell) << 8) | (static_cast<std::uint64_t>(a_why) + 1);
			const double now = RealSeconds();
			if (lastKey[a_source].load() == key && now - lastAt[a_source].load() < 2.0) {
				return false;
			}
			lastKey[a_source] = key;
			lastAt[a_source] = now;
			return true;
		}

		// Replaces ActorMagicCaster::CheckCast (virtual 0x0A). Only the player's, and only the six hand spells, are touched.
		// In the hand the refusal is the rule: Mercy of Arkay with nobody to raise does not start, with the button or
		// not, and any spell waits for the gesture in the air; the open list of spells or favorites is the exception
		// and gets the game's answer. The bar asks through the instant source and is refused only for the gesture.
		// Everything else goes to the original.
		bool CheckCastHook(RE::ActorMagicCaster* a_self, RE::MagicItem* a_spell, bool a_dual, float* a_strength,
			RE::MagicSystem::CannotCastReason* a_reason, bool a_base)
		{
			const bool ofPlayer = a_self && a_spell && a_self->GetCasterAsActor() == Player::GetSingleton();
			if (ofPlayer) {
				const auto source = a_self->castingSource;
				const bool left = source == RE::MagicSystem::CastingSource::kLeftHand;
				const bool right = source == RE::MagicSystem::CastingSource::kRightHand;
				const bool instant = source == RE::MagicSystem::CastingSource::kInstant;
				RE::SpellItem* ours = nullptr;
				for (auto* candidate : handSpells) {
					if (candidate && a_spell == static_cast<RE::MagicItem*>(candidate)) {
						ours = candidate;
						break;
					}
				}
				if (ours && (left || right || instant)) {
					HandAsk::Facts facts;
					facts.source = (left || right) ? HandAsk::Source::Hand : HandAsk::Source::Instant;
					// The engine may ask before it has filled currentSpell for the first press: the spell equipped in that hand counts too.
					const auto* player = Player::GetSingleton();
					facts.inThatHand = a_self->currentSpell == a_spell || ((left || right) && player && player->GetEquippedObject(left) == a_spell);
					facts.menuOpen = MenuOfSpellsOpen();
					facts.mercy = mercySpell && a_spell == static_cast<RE::MagicItem*>(mercySpell);
					facts.lead = facts.source == HandAsk::Source::Hand ? ours->GetChargeTime() : kBarLead;
					const bool button = (left || right) && ButtonDown(left);
					// The pose clock wakes only for a real try of the hand (the spell in that hand, its own button down).
					if (RealHandAttempt(left || right, facts.inThatHand, button)) {
						const int hand = left ? 0 : 1;
						const double now = RealSeconds();
						if (now - attemptLast[hand].load() > 0.6) {
							attemptFirst[hand] = now;
						}
						attemptLast[hand] = now;
					}
					float remaining{};
					float elapsed{};
					Gesture running{ Gesture::MarasTouch };
					{
						std::scoped_lock guard(lock);
						const double game = pacer.Game();
						remaining = recharge.Remaining(game);
						facts.wait = launcher.Wait(game);
						elapsed = launcher.Elapsed(game);
						running = launcher.Running();
					}
					MercyVerdict verdict = MercyVerdict::Ok;
					if (facts.mercy) {
						verdict = MercyJudge(ReadFacts(RE::TESForm::LookupByID<Actor>(selectedId.load())), remaining);
						facts.mercyBlocked = verdict != MercyVerdict::Ok;
					}
					const auto why = HandAsk::Decide(facts);
					const unsigned slot = left ? 0u : (right ? 1u : 2u);
					if (why != HandAsk::Why::Pass && LogAnswerChanged(slot, ours->GetFormID(), why)) {
						const char* name = why == HandAsk::Why::Menu ? "menu open, the game answers" : (why == HandAsk::Why::Verdict ? "refused" : "refused (gesture)");
						SKSE::log::info("Cast check {:08X} source={} button={} menu={} answer={} mercy-verdict={} gesture={} elapsed={:.2f} wait={:.2f} lead={:.2f}",
							ours->GetFormID(), left ? "left" : (right ? "right" : "bar"), button, facts.menuOpen, name,
							facts.mercy ? static_cast<int>(verdict) : -1, why == HandAsk::Why::Gesture ? RowOf(running).name : "-", elapsed, facts.wait, facts.lead);
					}
					if (HandAsk::Refuses(why)) {
						if (a_reason) {
							*a_reason = RE::MagicSystem::CannotCastReason::kCustomReasonNoStart;
						}
						// The line on the screen is for a button held down, and for Mercy only: the gesture speaks through the hand itself.
						if (why == HandAsk::Why::Verdict && button && notice.Allow(RealSeconds())) {
							RE::SendHUDMessage::ShowHUDMessage(MercyNotice(verdict, remaining).c_str());
						}
						return false;
					}
				}
			}
			return originalCheckCast(a_self, a_spell, a_dual, a_strength, a_reason, a_base);
		}

		// The blow on the wearer of the shield (D081, D085, D087). A blow the barrier holds must not reach the body at all: three
		// doors, one rule (HitSpare). Each door either ends the blow (it is not passed on) or passes it on with nothing spent, so a
		// blow spends the shield once even when two doors would see it: the door that holds it is the last one it reaches.
		//   P - the call Precision makes before a blow lands (its API), when that mod is loaded;
		//   M - the call of the game that starts a melee blow, when Precision is not loaded;
		//   H - the call that applies a hit (D081): what the other two do not see (arrows, bolts) and what escapes them.
		// Deciding and spending the shield use only atomics and the game's own calculation. Only the loss of health depends on the
		// thread: on the thread of the last frame update it is taken at once, anywhere else it is queued for the next frame and counted
		// as owed. That thread is not always the same one (the frame is a task of the game), so it is read again each frame. No lock, no
		// allocation and no log for anybody without the shield.
		namespace HitHook
		{
			using HitFunc = void(RE::Actor*, RE::HitData&);
			using MeleeFunc = void(RE::Actor*, RE::Actor*, std::int64_t, bool, void*);
			using AddTargetFunc = bool(RE::MagicTarget*, RE::MagicTarget::AddTargetData*);
			inline std::uintptr_t originalHit{}, originalMelee{}, originalAddTarget{};
			inline std::atomic<std::uint64_t> barredAt[WardSlots::kCount]{};  // when the last blow of each shield was held (ms)
			inline std::atomic<RE::FormID> barredBy[WardSlots::kCount]{};     // and who struck it

			enum class Door { kHit, kMelee, kPrecision };
			const char* DoorName(Door a_door)
			{
				switch (a_door) {
				case Door::kHit: return "hit";
				case Door::kMelee: return "melee";
				case Door::kPrecision: return "precision";
				}
				return "?";
			}

			std::uint64_t NowMs()
			{
				return static_cast<std::uint64_t>(
					std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
			}

			// The slot of the shield this victim wears, or kCount.
			unsigned SlotOf(const RE::Actor* a_victim)
			{
				const auto id = a_victim->GetFormID();
				for (unsigned i = 0; i < WardSlots::kCount; ++i) {
					if (wardTarget[i].load() == id) {
						return i;
					}
				}
				return WardSlots::kCount;
			}

			// What the game multiplies the damage of a blow by on this difficulty: the setting for what the player side deals, or
			// the one for what it takes (an ally of the player counts as the player side).
			float DifficultyMult(RE::Actor* a_victim, RE::Actor* a_aggressor)
			{
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* settings = RE::GameSettingCollection::GetSingleton();
				if (!player || !settings) {
					return 1.f;
				}
				const bool byPlayerSide = a_aggressor && (a_aggressor->IsPlayerRef() || a_aggressor->IsPlayerTeammate());
				const bool toPlayerSide = a_victim && (a_victim->IsPlayerRef() || a_victim->IsPlayerTeammate());
				const char* family = byPlayerSide ? "fDiffMultHPByPC" : toPlayerSide ? "fDiffMultHPToPC" : nullptr;
				if (!family) {
					return 1.f;
				}
				const auto name = std::string(family) + HitSpare::DifficultySuffix(player->GetGameStatsData().difficulty);
				auto* setting = settings->GetSetting(name.c_str());
				return setting ? setting->GetFloat() : 1.f;
			}

			// What the door did to the arrow of a held blow, for the log and for the look 150 ms later.
			struct ArrowOutcome
			{
				const char*      what{ "no projectile" };
				int              impactBefore{ -1 }, impactAfter{ -1 };    // the result of the impact (ImpactData)
				int              missileBefore{ -1 }, missileAfter{ -1 };  // the result of the whole projectile: what the engine sticks it by
				RE::ObjectRefHandle handle;
			};

			// The arrow (or bolt) of this blow is gone after it, only for this victim. The engine decides to stick an arrow by
			// the result of the projectile (MissileProjectile), read after the damage returns, and not by the one of the impact: both
			// are written. Only the first impact of the list, not yet processed, and only when it is the victim's.
			ArrowOutcome DestroyArrow(RE::Actor* a_victim, RE::HitData& a_hit)
			{
				ArrowOutcome out;
				auto projectileRef = RE::TESObjectREFR::LookupByHandle(a_hit.sourceRef.native_handle());
				auto* arrow = projectileRef ? projectileRef->As<RE::ArrowProjectile>() : nullptr;
				if (!arrow) {
					out.what = projectileRef ? "not an arrow" : "no projectile";
					return out;
				}
				out.handle = arrow->GetHandle();
				RE::Projectile::ImpactData* mine = nullptr;
				bool first = true, front = false;
				for (auto* impact : arrow->GetProjectileRuntimeData().impacts) {
					if (impact && impact->collidee.get().get() == a_victim) {
						mine = impact;
						front = first && impact->unk48 == 0;
						break;
					}
					first = false;
				}
				if (!mine) {
					out.what = "no impact on the victim";
					return out;
				}
				auto& missile = arrow->GetMissileRuntimeData();
				out.impactBefore = static_cast<int>(mine->impactResult);
				out.missileBefore = static_cast<int>(missile.impactResult);
				mine->impactResult = RE::ImpactResult::kDestroy;
				missile.impactResult = RE::ImpactResult::kDestroy;
				out.impactAfter = static_cast<int>(mine->impactResult);
				out.missileAfter = static_cast<int>(missile.impactResult);
				out.what = front ? "destroyed (front impact)" : "destroyed (not the front impact, or already processed)";
				return out;
			}

			// About 150 ms after a held arrow, the game thread says whether it is gone. The reference is kept by handle, never by pointer.
			struct ArrowWatch
			{
				RE::ObjectRefHandle handle;
				std::uint64_t       due{};
				RE::FormID          victim{};
			};
			inline std::mutex arrowLock;
			inline std::vector<ArrowWatch> arrowWatches;

			void WatchArrow(const ArrowOutcome& a_outcome, RE::FormID a_victim)
			{
				if (!a_outcome.handle) {
					return;
				}
				std::lock_guard guard(arrowLock);
				if (arrowWatches.size() < 64) {
					arrowWatches.push_back({ a_outcome.handle, NowMs() + 150, a_victim });
				}
			}

			// Game thread. The arrow that is still there after its result was written is killed (outside the damage call), and the log
			// says so: that is what tells which of the two things made it go.
			void LookAtArrow(const ArrowWatch& a_watch)
			{
				auto ref = a_watch.handle.get();
				auto* arrow = ref ? ref->As<RE::Projectile>() : nullptr;
				if (!arrow) {
					SKSE::log::info("Aegis arrow +150 ms (victim {:08X}): gone, the reference is released", a_watch.victim);
					return;
				}
				const bool destroyed = arrow->GetProjectileRuntimeData().flags.all(RE::Projectile::Flags::kDestroyed);
				auto* model = arrow->Get3D();
				const char* node = model && model->parent ? model->parent->name.c_str() : "none";
				const bool deleted = arrow->IsDeleted() || arrow->IsDisabled();
				int result = -1;
				if (auto* missile = arrow->As<RE::MissileProjectile>()) {
					result = static_cast<int>(missile->GetMissileRuntimeData().impactResult);
				}
				const bool there = model && !destroyed && !deleted;
				SKSE::log::info("Aegis arrow +150 ms (victim {:08X}): {}, destroyed flag {}, deleted {}, 3D {}, parent node '{}', projectile result {}",
					a_watch.victim, there ? "STILL THERE" : "gone", destroyed, deleted, model ? "loaded" : "none", node, result);
				if (there) {
					arrow->Kill();
					SKSE::log::info("Aegis arrow: still there, Kill() called outside the damage call");
				}
			}

			// The experience of armor the game gives before the blow, kept by the doors until they decide. The call is the
			// virtual UseSkill of the player, made by the function that applies a blow just before the call the hit door takes.
			using UseSkillFunc = void(RE::PlayerCharacter*, RE::ActorValue, float, RE::TESForm*);
			inline std::uintptr_t originalUseSkill{};
			inline std::mutex xpLock;
			inline HitSpare::Ledger xpLedger;
			constexpr std::uint64_t kXpWindowMs = 30;   // a grant and the door of its blow are microseconds apart
			constexpr std::uint64_t kXpStaleMs = 100;   // what no door settled goes back to the player

			bool IsArmorSkill(RE::ActorValue a_av)
			{
				return a_av == RE::ActorValue::kLightArmor || a_av == RE::ActorValue::kHeavyArmor || a_av == RE::ActorValue::kBlock;
			}

			const char* SkillName(int a_av)
			{
				return a_av == static_cast<int>(RE::ActorValue::kLightArmor)   ? "Light Armor" :
				       a_av == static_cast<int>(RE::ActorValue::kHeavyArmor) ? "Heavy Armor" :
				       a_av == static_cast<int>(RE::ActorValue::kBlock)      ? "Block" : "?";
			}

			void Give(const HitSpare::Owed& a_owed)
			{
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player || !originalUseSkill) {
					return;
				}
				auto* form = a_owed.form ? RE::TESForm::LookupByID(a_owed.form) : nullptr;
				reinterpret_cast<UseSkillFunc*>(originalUseSkill)(player, static_cast<RE::ActorValue>(a_owed.skill), a_owed.points, form);
			}

			// Only for the player wearing the shield; everyone else goes straight to the game.
			void UseSkillThunk(RE::PlayerCharacter* a_self, RE::ActorValue a_av, float a_points, RE::TESForm* a_form)
			{
				if (a_self && IsArmorSkill(a_av) && SlotOf(a_self) != WardSlots::kCount) {
					const HitSpare::Owed owed{ ::GetCurrentThreadId(), a_self->GetFormID(), static_cast<int>(a_av), a_points,
						a_form ? a_form->GetFormID() : 0u, NowMs() };
					std::lock_guard guard(xpLock);
					xpLedger.Hold(owed);
					return;
				}
				reinterpret_cast<UseSkillFunc*>(originalUseSkill)(a_self, a_av, a_points, a_form);
			}

			// The hit door reached the blow: held, the grants of this blow are dropped; passed on, they are given as the game would have.
			void SettleXp(RE::FormID a_victim, bool a_held)
			{
				HitSpare::Settled settled;
				{
					std::lock_guard guard(xpLock);
					settled = xpLedger.Resolve(::GetCurrentThreadId(), a_victim, a_held, NowMs(), kXpWindowMs);
				}
				for (const auto& e : settled.drop) {
					SKSE::log::info("Aegis door hit: {} experience {:.3f} withheld for the held blow", SkillName(e.skill), e.points);
				}
				for (const auto& e : settled.give) {
					Give(e);
				}
			}

			// Once per frame, on the game thread.
			void Flush()
			{
				std::vector<HitSpare::Owed> stale;
				{
					std::lock_guard guard(xpLock);
					if (xpLedger.Size() > 0) {
						stale = xpLedger.Stale(NowMs(), kXpStaleMs);
					}
				}
				for (const auto& e : stale) {
					Give(e);
				}
				std::vector<ArrowWatch> due;
				{
					std::lock_guard guard(arrowLock);
					const auto now = NowMs();
					for (auto it = arrowWatches.begin(); it != arrowWatches.end();) {
						if (it->due <= now) {
							due.push_back(*it);
							it = arrowWatches.erase(it);
						} else {
							++it;
						}
					}
				}
				for (const auto& w : due) {
					LookAtArrow(w);
				}
			}

			// Which of the mods that move a body on a blow are loaded (D084): read once, at the first blow, when every
			// plugin has been loaded.
			const char* LoadedMods()
			{
				static const std::string text = std::string("precision=") + (::GetModuleHandleW(L"Precision.dll") ? "loaded" : "absent") +
				                                " valhalla=" + (::GetModuleHandleW(L"valhallaCombat.dll") ? "loaded" : "absent");
				return text.c_str();
			}

			// About 150 ms after a held blow, the game thread says whether the body is staggering: true points to a stagger of
			// another mod, false with the body still bending points to the physical push. One look per window, no more.
			std::atomic_bool lookPending{};
			void LookLater(std::uint32_t a_victim)
			{
				bool expected = false;
				if (!lookPending.compare_exchange_strong(expected, true)) {
					return;
				}
				std::thread([a_victim] {
					std::this_thread::sleep_for(std::chrono::milliseconds(150));
					auto* tasks = SKSE::GetTaskInterface();
					if (!tasks) {
						lookPending = false;
						return;
					}
					tasks->AddTask([a_victim] {
						if (auto* victim = RE::TESForm::LookupByID<RE::Actor>(a_victim)) {
							SKSE::log::info("Aegis body +150 ms on {:08X}: IsStaggering={} health {:.1f}", a_victim, victim->IsStaggering(),
								victim->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth));
						}
						lookPending = false;
					});
				}).detach();
			}

			// The weapon the attacker swings now, the way the game picks it for a blow.
			RE::InventoryEntryData* WeaponOf(RE::Actor* a_aggressor)
			{
				if (!a_aggressor) {
					return nullptr;
				}
				if (auto* weapon = a_aggressor->GetAttackingWeapon()) {
					return weapon;
				}
				return a_aggressor->GetEquippedEntryData(false);
			}

			// A hit the game computes for this pair and does not apply: only its damage is read. It lives in the game's own memory.
			struct HitFree
			{
				void operator()(RE::HitData* a_hit) const
				{
					a_hit->~HitData();  // lets go of what the hit holds (the attack data), then the memory goes back
					RE::free(a_hit);
				}
			};
			using HitPtr = std::unique_ptr<RE::HitData, HitFree>;
			HitPtr Computed(RE::Actor* a_aggressor, RE::Actor* a_victim)
			{
				return HitPtr(RE::HitData::Create(a_aggressor, a_victim, WeaponOf(a_aggressor)));
			}

			// Once per door: the thread it ran on and whether that is the game's.
			void LogThreadOnce(Door a_door)
			{
				static std::atomic_bool said[3]{};
				if (!said[static_cast<int>(a_door)].exchange(true)) {
					const auto id = ::GetCurrentThreadId();
					SKSE::log::info("Aegis door {}: first blow on thread {}, the last frame update ran on {} ({})", DoorName(a_door), id, gameThreadId.load(),
						id == gameThreadId.load() ? "the same" : "another");
				}
			}

			// A loss of health taken later, on the game thread. It is owed meanwhile: the frame takes it off the shield, and a blow
			// that would kill counts it. When it runs it checks the victim is alive and the shield is the same; the loss never kills.
			void Owe(unsigned a_slot, RE::FormID a_victim, float a_real)
			{
				const auto gen = wardGen[a_slot].load();
				float expected = wardPending[a_slot].load();
				while (!wardPending[a_slot].compare_exchange_weak(expected, expected + a_real)) {
				}
				auto* tasks = SKSE::GetTaskInterface();
				if (!tasks) {
					return;
				}
				tasks->AddTask([a_slot, a_victim, a_real, gen] {
					if (wardGen[a_slot].load() != gen) {
						return;  // the shield is another one or gone: what was owed went with it
					}
					float owed = wardPending[a_slot].load();
					while (!wardPending[a_slot].compare_exchange_weak(owed, HitSpare::Settle(owed, a_real))) {
					}
					auto* victim = RE::TESForm::LookupByID<RE::Actor>(a_victim);
					if (!victim || victim->IsDead() || wardTarget[a_slot].load() != a_victim) {
						return;
					}
					auto* owner = victim->AsActorValueOwner();
					const float health = owner->GetActorValue(RE::ActorValue::kHealth);
					const float loss = HitSpare::SafeLoss(health, a_real);
					if (loss > 0.f) {
						owner->DamageActorValue(RE::ActorValue::kHealth, loss);
					}
					SKSE::log::info("Aegis queued loss on {:08X}: {:.1f} taken, health {:.1f} -> {:.1f}", a_victim, loss, health,
						owner->GetActorValue(RE::ActorValue::kHealth));
				});
			}

			// The rule of the three doors. The victim wears a shield (a_slot is its own). True: the barrier holds this blow, the body
			// is spared, and the real damage was taken from its health here (the game never applies this blow); the books of the
			// shield (Shield.h) see the drop of health as they always did. False: nothing was spent and the caller passes the blow on.
			bool Hold(Door a_door, unsigned a_slot, RE::Actor* a_victim, RE::Actor* a_aggressor, const RE::HitData& a_hit)
			{
				auto* owner = a_victim->AsActorValueOwner();
				const float pending = wardPending[a_slot].load();
				const float healthBefore = HitSpare::HealthAfterOwed(owner->GetActorValue(RE::ActorValue::kHealth), pending);
				const float damage = a_hit.totalDamage;
				const float mult = DifficultyMult(a_victim, a_aggressor);
				const float real = HitSpare::RealDamage(damage, mult);
				const float left = wardLeft[a_slot].load();
				const auto outcome = HitSpare::Strike({ true, real, left, healthBefore });
				const auto weaponId = a_hit.weapon ? a_hit.weapon->GetFormID() : 0u;
				const auto aggressorId = a_aggressor ? a_aggressor->GetFormID() : 0u;
				if (outcome.verdict != HitSpare::Verdict::Spared) {
					SKSE::log::info("Aegis door {}: blow on {:08X} by {:08X} weapon {:08X}, damage {:.1f} x {:.2f} = {:.1f}, shield left {:.1f}, "
									"health {:.1f}: passed on to the game ({}), {}",
						DoorName(a_door), a_victim->GetFormID(), aggressorId, weaponId, damage, mult, real, left, healthBefore,
						HitSpare::Name(outcome.verdict), LoadedMods());
					return false;
				}
				// The shield goes down at the door: a second blow before the next frame sees what is left. The frame corrects it.
				wardLeft[a_slot] = outcome.left;
				const bool atOnce = ::GetCurrentThreadId() == gameThreadId.load();
				if (atOnce) {
					owner->DamageActorValue(RE::ActorValue::kHealth, real);
				} else {
					Owe(a_slot, a_victim->GetFormID(), real);
				}
				LogThreadOnce(a_door);
				if (aggressorId) {
					blowSource[a_slot] = aggressorId;  // the barrier keeps facing who struck, as the hit event used to say
				}
				barredBy[a_slot] = aggressorId;
				barredAt[a_slot] = NowMs();
				SKSE::log::info("Aegis door {}: blow on {:08X} by {:08X} weapon {:08X}, damage {:.1f} x {:.2f} = {:.1f}, health {:.1f} -> {:.1f}, "
								"shield left {:.1f} -> {:.1f}: held, never applied by the game, {}",
					DoorName(a_door), a_victim->GetFormID(), aggressorId, weaponId, damage, mult, real, healthBefore,
					healthBefore - real, left, outcome.left, LoadedMods());
				if (!atOnce) {
					SKSE::log::info("Aegis door {}: the loss of {:.1f} health is queued for the next frame", DoorName(a_door), real);
				}
				LookLater(a_victim->GetFormID());
				return true;
			}

			// Door H: the call that applies a hit.
			void HitThunk(RE::Actor* a_victim, RE::HitData& a_hit)
			{
				const auto call = reinterpret_cast<HitFunc*>(originalHit);
				const unsigned slot = a_victim ? SlotOf(a_victim) : WardSlots::kCount;
				if (slot == WardSlots::kCount) {
					call(a_victim, a_hit);
					return;
				}
				auto* aggressor = a_hit.aggressor.get().get();
				const bool held = Hold(Door::kHit, slot, a_victim, aggressor, a_hit);
				SettleXp(a_victim->GetFormID(), held);
				if (!held) {
					call(a_victim, a_hit);
					return;
				}
				const auto outcome = DestroyArrow(a_victim, a_hit);
				SKSE::log::info("Aegis door hit: arrow {} (impact result {} -> {}, projectile result {} -> {})", outcome.what, outcome.impactBefore,
					outcome.impactAfter, outcome.missileBefore, outcome.missileAfter);
				WatchArrow(outcome, a_victim->GetFormID());
			}

			// Door M: the call that starts a melee blow. The damage comes from a hit computed here and thrown away (the game
			// computes it again when the blow is passed on).
			void MeleeThunk(RE::Actor* a_aggressor, RE::Actor* a_victim, std::int64_t a_int, bool a_bool, void* a_ptr)
			{
				const auto call = reinterpret_cast<MeleeFunc*>(originalMelee);
				const unsigned slot = a_victim ? SlotOf(a_victim) : WardSlots::kCount;
				if (slot == WardSlots::kCount || !a_aggressor) {
					call(a_aggressor, a_victim, a_int, a_bool, a_ptr);
					return;
				}
				const HitPtr hit = Computed(a_aggressor, a_victim);
				if (!hit || !Hold(Door::kMelee, slot, a_victim, a_aggressor, *hit)) {
					call(a_aggressor, a_victim, a_int, a_bool, a_ptr);
				}
			}

			// Door P: the answer to Precision before its blow. true drops the blow, and Precision stops before damage and impulse.
			PrecisionApi::PreHitCallbackReturn PrecisionPreHit(const PrecisionApi::PrecisionHitData& a_data)
			{
				PrecisionApi::PreHitCallbackReturn answer;
				auto* victim = a_data.target ? a_data.target->As<RE::Actor>() : nullptr;
				const unsigned slot = victim ? SlotOf(victim) : WardSlots::kCount;
				if (slot == WardSlots::kCount || !a_data.attacker) {
					return answer;
				}
				const HitPtr hit = Computed(a_data.attacker, victim);
				answer.bIgnoreHit = hit && Hold(Door::kPrecision, slot, victim, a_data.attacker, *hit);
				return answer;
			}

			// The magic that enters a body. With the shield up the body takes no disease; another magic of whoever just struck the
			// wearer is only logged (an enchant or a poison that escaped the barrier). Everything else goes on as it was.
			bool AddTargetThunk(RE::MagicTarget* a_this, RE::MagicTarget::AddTargetData* a_data)
			{
				const auto call = reinterpret_cast<AddTargetFunc*>(originalAddTarget);
				if (!a_this || !a_data || !a_data->magicItem) {
					return call(a_this, a_data);
				}
				auto* stats = a_this->GetTargetStatsObject();
				auto* actor = stats ? stats->As<RE::Actor>() : nullptr;
				const unsigned slot = actor ? SlotOf(actor) : WardSlots::kCount;
				if (slot == WardSlots::kCount) {
					return call(a_this, a_data);
				}
				const char* name = a_data->magicItem->GetName();
				if (a_data->magicItem->GetSpellType() == RE::MagicSystem::SpellType::kDisease) {
					SKSE::log::info("Aegis door disease: {:08X} ({}) refused on {:08X}", a_data->magicItem->GetFormID(), name ? name : "", actor->GetFormID());
					return false;
				}
				const auto caster = a_data->caster ? a_data->caster->GetFormID() : 0u;
				if (caster && caster == barredBy[slot].load() && NowMs() - barredAt[slot].load() < 3000 && a_data->effect && a_data->effect->IsHostile()) {
					SKSE::log::info("Aegis escaped magic: {:08X} ({}) from {:08X} on {:08X} after a blow of theirs was held",
						a_data->magicItem->GetFormID(), name ? name : "", caster, actor->GetFormID());
				}
				return call(a_this, a_data);
			}

			// A call is found at a fixed place of a function; it is only taken when the byte there is a near call (E8). Where the
			// call goes is not checked: another mod may have been there first, and its target is the one kept.
			bool Place(const char* a_name, REL::RelocationID a_function, std::ptrdiff_t a_se, std::ptrdiff_t a_ae, void* a_thunk,
				std::uintptr_t& a_original)
			{
				const REL::Relocation<std::uintptr_t> function{ a_function };
				const std::uintptr_t at = function.address() + REL::Relocate(a_se, a_ae);
				const auto byte = *reinterpret_cast<const std::uint8_t*>(at);
				if (byte != 0xE8) {
					SKSE::log::warn("Aegis door {}: not installed, the byte at {:X} is {:02X}, not E8", a_name, at, byte);
					return false;
				}
				a_original = SKSE::GetTrampoline().write_call<5>(at, reinterpret_cast<std::uintptr_t>(a_thunk));
				SKSE::log::info("Aegis door {}: installed at {:X} (byte {:02X}), kept target {:X}", a_name, at, byte, a_original);
				return true;
			}

			void Install()
			{
				if (REL::Module::IsVR()) {
					SKSE::log::info("Aegis doors: none installed (VR)");
					return;
				}
				SKSE::AllocTrampoline(96);
				Place("hit", REL::RelocationID(37673, 38627), 0x3C0, 0x4A8, reinterpret_cast<void*>(HitThunk), originalHit);
				{
					REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerCharacter[0] };
					originalUseSkill = vtbl.write_vfunc(0xF7, reinterpret_cast<std::uintptr_t>(&UseSkillThunk));
					SKSE::log::info("Aegis door experience: installed on the player (UseSkill), kept target {:X}", originalUseSkill);
				}
				Place("disease", REL::RelocationID(33742, 34526), 0x1E8, 0x20B, reinterpret_cast<void*>(AddTargetThunk), originalAddTarget);
				if (::GetModuleHandleW(L"Precision.dll")) {
					auto* api = PrecisionApi::Request();
					if (!api) {
						SKSE::log::info("Aegis door precision: not installed, Precision is loaded but gave no interface");
					} else if (api->AddPreHitCallback(SKSE::GetPluginHandle(), PrecisionApi::PreHitCallback(PrecisionPreHit)) != 0) {
						SKSE::log::info("Aegis door precision: not installed, the callback was refused");
					} else {
						SKSE::log::info("Aegis door precision: installed");
					}
					SKSE::log::info("Aegis door melee: not installed, Precision is loaded and takes its place");
				} else {
					Place("melee", REL::RelocationID(37650, 38603), 0x38B, 0x45A, reinterpret_cast<void*>(MeleeThunk), originalMelee);
					SKSE::log::info("Aegis door precision: not installed, Precision is not loaded");
				}
			}
		}

		void InstallMercy()
		{
			mercyReady = mercyFx.Load();
			if (auto* handler = RE::TESDataHandler::GetSingleton()) {
				mercySpell = handler->LookupForm<RE::SpellItem>(kMercyId, kPluginName);
			}
			if (mercyReady && mercySpell) {
				REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_ActorMagicCaster[0] };
				originalCheckCast = reinterpret_cast<CheckCastFn>(vtable.write_vfunc(0x0A, CheckCastHook));
				poller = std::jthread(PollLoop);
			}
			SKSE::log::info("Mercy resources={} spell={:08X} hook={}", mercyReady.load(), mercySpell ? mercySpell->GetFormID() : 0u,
				originalCheckCast != nullptr);
		}
	}

	void Install()
	{
		maraReady = LoadBank(Pose::kMaraTouchBank, Pose::kMaraTouch, maraBank) && effects.Load();
		renewalReady = LoadBank(Pose::kRenewalBank, Pose::kRenewal, renewalBank) && renewalFx.Load();
		if (auto* handler = RE::TESDataHandler::GetSingleton()) {
			renewalCure = handler->LookupForm<RE::SpellItem>(kRenewalCureId, kPluginName);
			for (std::size_t k = 0; k < std::size(kHandSpellIds); ++k) {
				handSpells[k] = handler->LookupForm<RE::SpellItem>(kHandSpellIds[k], kPluginName);
			}
		}
		aegisReady = LoadBank(Pose::kAegisBank, Pose::kAegis, aegisBank) && aegisFx.Load();
		chainReady = LoadChainBanks() && chainFx.Load();
		blessingReady = blessingFx.Load();
		if (auto* handler = RE::TESDataHandler::GetSingleton()) {
			shieldSpell = handler->LookupForm<RE::SpellItem>(kShieldId, kPluginName);
		}
		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESHitEvent>(&hits);
		}
		SKSE::log::info("Touch resources mara={} renewal={} aegis={} chain={} blessing={} renewal-cure={:08X} shield={:08X}", maraReady.load(),
			renewalReady.load(), aegisReady.load(), chainReady.load(), blessingReady.load(), renewalCure ? renewalCure->GetFormID() : 0u,
			shieldSpell ? shieldSpell->GetFormID() : 0u);
		InstallMercy();
		HitHook::Install();
		InstallButtons();
		Shadow::Install();
		Downed::Install();
		Pose::Install();
		timer = std::jthread(Pump);
	}

	void OnLifecycle()
	{
		// The effect list is not touched here: the save callbacks own it.
		++generation;
		Tuning::Reset();  // the talent script writes its values again after the load
		{
			std::scoped_lock guard(lock);
			launcher.Cancel(0);
			requested = {};
		}
		if (auto* tasks = SKSE::GetTaskInterface()) {
			const auto g = generation.load();
			tasks->AddTask([g] {
				if (g == generation) {
					Teardown("load or new game");
					if (retained.valid) {
						Pose::Reset();
						retained = {};
					}
					EndTail();
					art = {};
					if (mercyReady) {
						mercyFx.ClearAlly();
					}
					ChainReset();
					BlessingReset();
					Shadow::OnLifecycle();
					Downed::OnLifecycle();
					CostLedger::Instance().Clear();
				}
			});
		}
		SKSE::log::info("Lifecycle: casts cancelled");
	}

	namespace
	{
		std::int32_t StartGesture(Gesture a_gesture, RE::Actor* a_target)
		{
			const auto& row = RowOf(a_gesture);
			if (!ReadyOf(a_gesture)) {
				SKSE::log::warn("Start {} refused: resources not loaded", row.name);
				return 0;
			}
			auto* player = Player::GetSingleton();
			const bool female = player && player->GetActorBase() && static_cast<int>(player->GetActorBase()->GetSex()) == 1;
			std::uint32_t id{};
			float wait{};
			float elapsed{};
			const char* running = "-";
			{
				std::scoped_lock guard(lock);
				if (launcher.Active()) {
					wait = launcher.Wait(pacer.Game());
					elapsed = launcher.Elapsed(pacer.Game());
					running = RowOf(launcher.Running()).name;
				}
				id = pacer.Start(launcher, RealSeconds(), a_gesture, female);
				if (id) {
					requested = a_target ? a_target->GetHandle() : Handle{};
					// Blessing has no ally, and a cast on oneself has nobody to face.
					turnAsk = (a_target && a_gesture != Gesture::Blessing && (!player || a_target != player)) ? a_target->GetFormID() : 0u;
					chainAsked.Remember(id, a_target ? a_target->GetFormID() : 0u);
				}
			}
			if (!id) {
				SKSE::log::info("Start {} refused: gesture {} in the air, elapsed {:.2f} s, {:.2f} s before a new one enters", row.name, running, elapsed, wait);
				return 0;
			}
			SKSE::log::info("Start id={} {} target={:08X}", id, row.name, a_target ? a_target->GetFormID() : 0u);
			wake.notify_one();
			return static_cast<std::int32_t>(id);
		}
	}

	std::int32_t Start(RE::Actor* a_target) { return StartGesture(Gesture::MarasTouch, a_target); }
	std::int32_t StartRenewal(RE::Actor* a_target) { return StartGesture(Gesture::Renewal, a_target); }
	std::int32_t StartAegis(RE::Actor* a_target) { return StartGesture(Gesture::Aegis, a_target); }
	// The net of D021: the actor the script hands over is judged again, with the facts of this instant and
	// the recharge, before any gesture starts. A refusal returns 0; the script returns the cost.
	std::int32_t StartMercy(RE::Actor* a_target)
	{
		float remaining{};
		{
			std::scoped_lock guard(lock);
			remaining = recharge.Remaining(pacer.Game());
		}
		const auto verdict = MercyJudge(ReadFacts(a_target), remaining);
		if (verdict != MercyVerdict::Ok) {
			SKSE::log::info("Mercy start refused: verdict={} recharge-left={:.1f}", static_cast<int>(verdict), remaining);
			// The bar does not pass through the check of the cast, so this is the only place that tells the player why.
			// A hand cast was already refused at the check and never gets here.
			ShowMercyNotice(verdict, remaining);
			return 0;
		}
		return StartGesture(Gesture::Mercy, a_target);
	}

	void MercyResult(std::int32_t a_id, bool a_cured)
	{
		if (a_cured) {
			{
				std::scoped_lock guard(lock);
				recharge.Start(pacer.Game());
				pacer.SetPresenting(true);  // the recharge runs on the game clock: it must not sleep
			}
			wake.notify_one();
			SKSE::log::info("Mercy cure id={} delivered; recharge {:.0f} s starts", a_id, Tuning::MercyRecharge());
		} else {
			mercyDrop = static_cast<std::uint32_t>(a_id);
			SKSE::log::info("Mercy cure id={} refused; no recharge", a_id);
		}
	}

	std::int32_t StartBlessing()
	{
		const auto id = StartGesture(Gesture::Blessing, nullptr);
		if (id > 0) {
			std::scoped_lock guard(lock);
			blessOpen.push_back(static_cast<std::uint32_t>(id));
			if (blessOpen.size() > 8) {
				blessOpen.erase(blessOpen.begin());
			}
		}
		return id;
	}

	bool BlessingBegin(std::int32_t a_id, const std::vector<RE::Actor*>& a_members)
	{
		BlessingPending answer;
		answer.id = a_id > 0 ? static_cast<std::uint32_t>(a_id) : 0u;
		for (auto* member : a_members) {
			if (member && std::find(answer.members.begin(), answer.members.end(), member->GetFormID()) == answer.members.end()) {
				answer.members.push_back(member->GetFormID());
			}
		}
		std::scoped_lock guard(lock);
		if (!answer.id || std::find(blessOpen.begin(), blessOpen.end(), answer.id) == blessOpen.end()) {
			SKSE::log::warn("BlessingBegin id={} refused: the cure instant of that cast has passed", a_id);
			return false;
		}
		blessPendings.push_back(std::move(answer));
		return true;
	}

	std::int32_t StartChain(RE::Actor* a_target)
	{
		auto* player = Player::GetSingleton();
		const bool aimed = a_target && static_cast<RE::Actor*>(player) != a_target;
		return StartGesture(aimed ? Gesture::ChainAlly : Gesture::ChainSelf, aimed ? a_target : nullptr);
	}

	bool ChainBegin(std::int32_t a_id, RE::Actor* a_first, const std::vector<RE::Actor*>& a_members, float a_radius,
		std::int32_t a_jumps, float a_loss, float a_magnitude)
	{
		auto* player = Player::GetSingleton();
		if (!player) {
			return false;
		}
		ChainPending answer;
		answer.id = a_id > 0 ? static_cast<std::uint32_t>(a_id) : 0u;
		answer.first = a_first ? a_first->GetFormID() : player->GetFormID();
		for (auto* member : a_members) {
			if (member && member->GetFormID() != player->GetFormID() &&
				std::find(answer.members.begin(), answer.members.end(), member->GetFormID()) == answer.members.end()) {
				answer.members.push_back(member->GetFormID());
			}
		}
		answer.params.radius = a_radius > 0.f ? a_radius : Chain::Params{}.radius;
		answer.params.jumps = std::clamp(static_cast<int>(a_jumps), 0, Chain::kMaxJumps);
		answer.params.loss = std::clamp(a_loss, 0.f, 1.f);
		answer.params.magnitude = a_magnitude;
		std::scoped_lock guard(lock);
		if (!answer.id || std::find(chainOpen.begin(), chainOpen.end(), answer.id) == chainOpen.end()) {
			SKSE::log::warn("ChainBegin id={} refused: that cast is not waiting for its answer", a_id);
			return false;
		}
		chainPendings.push_back(std::move(answer));
		return true;
	}

	bool ChainResult(std::int32_t a_id, std::int32_t a_hop, bool a_applied)
	{
		SKSE::log::info("Chain id={} hop {} {}", a_id, a_hop, a_applied ? "applied" : "NOT applied");
		if (a_id <= 0) {
			return false;
		}
		const auto id = static_cast<std::uint32_t>(a_id);
		std::scoped_lock guard(lock);
		{
			auto it = std::find_if(chainAnswered.begin(), chainAnswered.end(), [id](const auto& a) { return a.first == id; });
			if (it == chainAnswered.end()) {
				chainAnswered.emplace_back(id, 1);
			} else {
				++it->second;
			}
		}
		if (!a_applied) {
			return false;
		}
		if (std::find(chainPaid.begin(), chainPaid.end(), id) != chainPaid.end()) {
			return false;
		}
		chainPaid.push_back(id);
		return true;
	}

	void ChainHealed(std::int32_t a_id, float a_healed, float a_magnitude)
	{
		if (a_id <= 0) {
			return;
		}
		std::scoped_lock guard(lock);
		auto& b = chainBooks[static_cast<std::uint32_t>(a_id)];
		b.healed += std::max(0.f, a_healed);
		b.mag = std::max(b.mag, a_magnitude);
	}

	RE::Actor* ApplyRenewal(std::int32_t a_id, RE::Actor* a_target)
	{
		if (!a_target) {
			SKSE::log::warn("Apply id={} refused: no target", a_id);
			return nullptr;
		}
		ApplyResult result;
		{
			std::scoped_lock guard(lock);
			result = list.Apply(Kind::Renewal, a_target->GetFormID(), pacer.Game(), true);
			pacer.SetPresenting(true);  // an effect lives on a target: the clock must not sleep
		}
		wake.notify_one();
		SKSE::log::info("Apply id={} Renewal target={:08X} replaced={} evicted={:08X}", a_id, a_target->GetFormID(),
			result.replaced.has_value(), result.evicted ? result.evicted->entry.target : 0u);
		if (result.replaced) {
			LogEnd(result.replaced->entry, Why::Replaced);
		}
		if (result.evicted) {
			LogEnd(result.evicted->entry, Why::Evicted);
		}
		// The script ends the effect it is told about (DispelSpell) before it delivers the new one.
		return result.evicted ? RE::TESForm::LookupByID<RE::Actor>(result.evicted->entry.target) : nullptr;
	}

	// The script ended what had to end and is about to cast the new effect: the arrival term runs from now.
	void RenewalDelivered(std::int32_t a_id, RE::Actor* a_target)
	{
		if (!a_target) {
			return;
		}
		bool known{};
		{
			std::scoped_lock guard(lock);
			known = list.Delivered(Kind::Renewal, a_target->GetFormID(), pacer.Game());
		}
		SKSE::log::info("Delivered id={} Renewal target={:08X} known={}", a_id, a_target->GetFormID(), known);
	}

	// Registers the shield about to be delivered. A shield it replaces or evicts (one at a time:
	// a cast ends the previous, on the same or another target) is handed to the game thread, which
	// ends it by the same rule as any end. Returns how many ends are waiting.
	std::int32_t ApplyShield(std::int32_t a_id, RE::Actor* a_target)
	{
		if (!a_target) {
			SKSE::log::warn("Apply id={} Shield refused: no target", a_id);
			return 0;
		}
		ApplyResult result;
		std::int32_t waiting{};
		{
			std::scoped_lock guard(lock);
			result = list.Apply(Kind::Shield, a_target->GetFormID(), pacer.Game());
			if (result.replaced) {
				pendingEnds.push_back(*result.replaced);
			}
			if (result.evicted) {
				pendingEnds.push_back(*result.evicted);
			}
			waiting = static_cast<std::int32_t>(pendingEnds.size());
			pacer.SetPresenting(true);
		}
		wake.notify_one();
		SKSE::log::info("Apply id={} Shield target={:08X} replaced={} evicted={:08X}", a_id, a_target->GetFormID(),
			result.replaced.has_value(), result.evicted ? result.evicted->entry.target : 0u);
		if (result.replaced) {
			LogEnd(result.replaced->entry, Why::Replaced);
		}
		if (result.evicted) {
			LogEnd(result.evicted->entry, Why::Evicted);
		}
		return waiting;
	}

	bool ShieldEndsPending()
	{
		std::scoped_lock guard(lock);
		return !pendingEnds.empty();
	}

	void SaveEffects(SKSE::SerializationInterface* a_intfc)
	{
		std::vector<std::byte> bytes;
		{
			std::scoped_lock guard(lock);
			bytes = list.Serialize();
		}
		if (!a_intfc->OpenRecord(kEffectsRecord, EffectList::kVersion) ||
			!a_intfc->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
			SKSE::log::error("Save: could not write the effect list");
			return;
		}
		SKSE::log::info("Save: {} effects", (bytes.size() - 8) / EffectList::kEntryBytes);
		float left{};
		{
			std::scoped_lock guard(lock);
			left = recharge.ToSave(pacer.Game());
		}
		if (!a_intfc->OpenRecord(kRechargeRecord, kRechargeVersion) || !a_intfc->WriteRecordData(&left, sizeof(left))) {
			SKSE::log::error("Save: could not write the recharge");
			return;
		}
		SKSE::log::info("Save: recharge {:.1f} s left", left);
	}

	void LoadEffects(SKSE::SerializationInterface* a_intfc)
	{
		std::uint32_t type{}, version{}, length{};
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			if (type == kRechargeRecord && version == kRechargeVersion && length == sizeof(float)) {
				float left{};
				a_intfc->ReadRecordData(&left, sizeof(left));
				std::scoped_lock guard(lock);
				recharge.FromSave(left, pacer.Game());
				pacer.SetPresenting(!list.Empty() || recharge.Active(pacer.Game()));
				SKSE::log::info("Load: recharge {:.1f} s left", recharge.Remaining(pacer.Game()));
				continue;
			}
			if (type == kBarKeysRecord) {
				// The key map of the hotbar of the 0.19 line is gone (D079): a save that carries it is read past, in silence.
				std::vector<std::byte> skip(length);
				a_intfc->ReadRecordData(skip.data(), length);
				continue;
			}
			if (type != kEffectsRecord || version != EffectList::kVersion || length > 4096) {
				SKSE::log::warn("Load: record {:08X} v{} ({} bytes) skipped", type, version, length);
				std::vector<std::byte> skip(length);
				a_intfc->ReadRecordData(skip.data(), length);
				continue;
			}
			std::vector<std::byte> bytes(length);
			a_intfc->ReadRecordData(bytes.data(), length);
			std::scoped_lock guard(lock);
			if (!list.Deserialize(bytes, pacer.Game())) {
				SKSE::log::warn("Load: the effect list is malformed and was dropped");
				list.Clear();
				continue;
			}
			// All the ids are read first and changed in one pass: the new id of one entry is
			// never taken for the old id of another.
			std::vector<std::uint32_t> resolved;
			for (const auto& e : list.Snapshot()) {
				RE::FormID now{};
				resolved.push_back(a_intfc->ResolveFormID(e.target, now) ? now : 0u);
			}
			list.RemapAll(resolved);
			pendingEnds.clear();
			++listEpoch;
			pacer.SetPresenting(!list.Empty() || recharge.Active(pacer.Game()));
			SKSE::log::info("Load: {} effects", list.Size());
		}
		wake.notify_one();
	}

	void RevertEffects()
	{
		std::scoped_lock guard(lock);
		list.Clear();
		pendingEnds.clear();
		recharge.Clear();
		selectedId = 0u;
		++pollEpoch;
		++listEpoch;
	}

	void SetTarget(std::int32_t a_id, RE::Actor* a_target)
	{
		std::scoped_lock guard(lock);
		if (a_id > 0 && launcher.Id() == static_cast<std::uint32_t>(a_id)) {
			requested = a_target ? a_target->GetHandle() : Handle{};
			chainAsked.Remember(static_cast<std::uint32_t>(a_id), a_target ? a_target->GetFormID() : 0u);
		}
	}

	void Cancel(std::int32_t a_id)
	{
		bool ended{};
		{
			std::scoped_lock guard(lock);
			ended = launcher.Cancel(a_id > 0 ? static_cast<std::uint32_t>(a_id) : 0u);
		}
		if (ended) {
			SKSE::log::info("Cancel id={}", a_id);
		}
	}
}
