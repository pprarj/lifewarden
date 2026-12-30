#pragma once

// Shadow Embrace, the rules (D003): the spell is launched by the engine; the DLL watches the life each
// launch takes from the victim and, 2.33 s after the hit, gives half of it back to one ally. This header is
// the pure part: the ledger of a launch, the clock, who receives, and when a launch pays. Standard library
// only; the live part (hits, actors, art, the delivery) is Touch/EmbraceArt.cpp.
//
// What a launch is: one application of the damage effect on one target. The game gives every active effect
// the same unique id, so a launch is told from another one by the effect object itself, never by that id.
#include "Touch/Tuning.h"

#include <algorithm>
#include <cstdint>

namespace LFW::Touch::Embrace
{
	// Object ids in Lifewarden.esl.
	inline constexpr std::uint32_t kSpellId = 0x83A;
	inline constexpr std::uint32_t kDamageId = 0x83B;
	inline constexpr std::uint32_t kCureId = 0x84D;

	// Seconds after the hit: the threads leave the victim, the life arrives, the art ends.
	inline constexpr float kLaunch = .91f;
	inline constexpr float kArrival = 2.33f;
	inline constexpr float kFinish = 4.83f;
	// A launch is watched for its damage for as long as its effect is alive (1 s without the Intelligence Matters,
	// longer with it), and never past this age: the cure waits for the effect, at most until here, and the art ends later.
	inline constexpr float kWatchMax = 4.5f;
	// The part of the lost life that comes back, and how close the chosen ally has to stand (the D015 rule).
	inline constexpr float kShare = .5f;
	inline constexpr float kRange = 1100.f;
	inline constexpr float kEpsilon = .001f;
	inline constexpr int kSlots = 12;

	// The life one launch took from its victim. `cap` is the whole damage the effect can do (magnitude times
	// duration, as the game computed it with the perks), so neither a stray blow nor a regeneration tick can
	// make the launch take more than it carries.
	struct Ledger
	{
		float before{};
		float lost{};
		float cap{};
		bool paid{};

		// One frame. `a_now` is the life of the victim now, `a_rate` the damage per second of this launch,
		// `a_sum` the sum of that rate over every launch still watched on the same victim: the loss of the
		// frame is shared between them by rate. A frame can only be blamed on the launch up to what the effect
		// does in a frame, so a death by another hand is not counted here.
		void Sample(float a_now, float a_dt, float a_rate, float a_sum)
		{
			a_now = std::max(0.f, a_now);
			const float bound = a_rate * std::min(a_dt + .003f, .20f);
			const float share = a_sum > 0.f ? a_rate / a_sum : 0.f;
			lost = std::min(cap, lost + std::clamp((before - a_now) * share, 0.f, bound));
			before = a_now;
		}

		// What this launch heals, once: half of what it took, never more than the recipient is missing and never
		// more than the effect carries. A second call gives nothing.
		float Pay(float a_missing)
		{
			if (paid) {
				return 0.f;
			}
			paid = true;
			return std::min({ Tuning::EmbraceShare() * lost, std::max(0.f, a_missing), cap });
		}
	};

	// The whole damage an effect can do: magnitude per second for its duration; an instant effect, the magnitude.
	constexpr float Capacity(float a_magnitude, float a_duration)
	{
		return a_duration > 0.f ? a_magnitude * a_duration : a_magnitude;
	}

	// ---- who receives -------------------------------------------------------------------------------

	struct Person
	{
		bool exists{};
		bool dead{};
		bool loaded{};
		bool hostile{};        // hostile to the player or the player to it
		bool isVictim{};
		bool isPlayer{};
		float distance{};      // from the player
		bool downed{};         // bleeding out: only Mercy of Arkay raises it (D045)
	};

	// An ally can receive when it is alive, loaded, not the victim, not hostile, and within reach of the player
	// (the player always is).
	constexpr bool Usable(const Person& a_who)
	{
		return a_who.exists && !a_who.dead && !a_who.downed && a_who.loaded && !a_who.isVictim && !a_who.hostile &&
			(a_who.isPlayer || a_who.distance <= Tuning::Reach());
	}

	enum class Who { Chosen, Player, Nobody };

	// The chosen ally when it is usable; otherwise the player; otherwise nobody. Used twice: when the hit lands
	// (the one that is selected then) and when the life arrives (the same one again, or the player).
	constexpr Who Resolve(const Person& a_chosen, const Person& a_player)
	{
		if (Usable(a_chosen)) {
			return Who::Chosen;
		}
		return Usable(a_player) ? Who::Player : Who::Nobody;
	}

	// ---- one launch ---------------------------------------------------------------------------------

	struct Job
	{
		bool used{};
		float age{};         // seconds since the hit was seen
		float rate{};        // damage per second of this launch
		bool dual{};
		bool watch{ true };  // still being blamed for the victim's life
		bool sent{};         // the threads left the victim
		bool cured{};        // the life was handled (given, refused or found nothing to give)
		bool owns{ true };   // the effect object of this launch is still its own (see KeepOwning)
		float lastElapsed{}; // elapsed seconds of that effect the last time it was seen
		Ledger ledger;
	};

	// What the live part has to do after one frame.
	struct Plan
	{
		bool showGrip{};     // the capture art on the victim (only while the launch took life)
		bool startFlight{};  // the threads leave the victim now
		bool cure{};         // pay now
		bool noDrain{};      // the launch took nothing: end, no threads, no cure
		bool end{};          // the job is over
	};

	struct Frame
	{
		float dt{};
		float sum{};            // rate of every watched launch on the victim, this one included
		bool victimPresent{};
		bool victimDead{};
		float victimLife{};
		bool effectLive{};      // the active effect of this launch is still on the victim
	};

	constexpr bool Drained(const Job& a_job) { return a_job.ledger.lost > kEpsilon; }

	// One frame of a launch. The rule never looks at the art: a failed binding of the threads does not touch it.
	inline Plan Advance(Job& a_job, const Frame& a_frame)
	{
		Plan plan{};
		if (a_job.watch) {
			if (a_frame.victimPresent) {
				a_job.ledger.Sample(a_frame.victimLife, a_frame.dt, a_job.rate, a_frame.sum);
				if (a_frame.victimDead || a_job.age >= kWatchMax || !a_frame.effectLive) {
					a_job.watch = false;
				}
			} else {
				a_job.watch = false;
			}
		}
		plan.showGrip = Drained(a_job);

		if (a_job.age >= kLaunch && !a_job.sent) {
			if (!Drained(a_job)) {
				if (a_job.watch) {
					a_job.age += a_frame.dt;  // the effect may still be working: wait
					return plan;
				}
				plan.noDrain = true;
				plan.end = true;
				return plan;
			}
			a_job.sent = true;
			plan.startFlight = true;
		}
		// The life arrives at its instant, or at the first frame after it: a long frame never loses it. While the
		// effect still takes life, the cure waits for it to end (at most until kWatchMax) and pays what was counted.
		if (a_job.age >= kArrival && !a_job.cured && a_job.sent && !a_job.watch) {
			a_job.cured = true;
			plan.cure = true;
		}
		a_job.age += a_frame.dt;
		plan.end = a_job.age >= kFinish && (a_job.cured || !a_job.sent);
		return plan;
	}

	// ---- who owns an effect -------------------------------------------------------------------------

	// What one look at the victim's effect list says about the effect a job holds.
	struct Seen
	{
		bool inList{};
		float elapsed{};
	};

	// The job stays the owner of its effect for as long as that effect is on the victim, even after the
	// life is no longer read (a victim that dies with the effect still listed must not give a second
	// launch). An effect whose elapsed time went DOWN is another effect that took the same address.
	inline bool KeepOwning(Job& a_job, const Seen& a_seen)
	{
		if (!a_job.owns) {
			return false;
		}
		if (!a_seen.inList || a_seen.elapsed + kEpsilon < a_job.lastElapsed) {
			a_job.owns = false;
			return false;
		}
		a_job.lastElapsed = a_seen.elapsed;
		return true;
	}

	// Is an effect seen at this address, with this elapsed time, the one the job already holds?
	constexpr bool Holds(const Job& a_job, float a_elapsed)
	{
		return a_job.used && a_job.owns && a_elapsed + kEpsilon >= a_job.lastElapsed;
	}

	// A victim that is dead or gone opens no launch.
	constexpr bool MayOpen(bool a_victimDead, bool a_victimPresent) { return a_victimPresent && !a_victimDead; }

	// The selected ally is judged when the answer arrives; one that fails stays out for this launch, even if
	// it becomes valid again before the cure, and the player receives.
	constexpr bool FixChosen(const Person& a_chosen) { return Usable(a_chosen); }

	// A free slot, or -1. A job that still owes its life is never taken over by a new launch.
	template <class Slots>
	int FreeSlot(const Slots& a_slots)
	{
		int i = 0;
		for (const auto& slot : a_slots) {
			if (!slot.used) {
				return i;
			}
			++i;
		}
		return -1;
	}

	// The sum of the rates over the launches still watched on one victim (id of the victim per launch is the
	// caller's; the jobs and their victims run in the same order).
	template <class Jobs, class Ids>
	float RateSum(const Jobs& a_jobs, const Ids& a_victims, std::uint32_t a_victim)
	{
		float sum = 0.f;
		for (std::size_t i = 0; i < a_jobs.size(); ++i) {
			if (a_jobs[i].used && a_jobs[i].watch && a_victims[i] == a_victim) {
				sum += a_jobs[i].rate;
			}
		}
		return sum;
	}

	// Index of the frame of the art, 24 per second from the hit, or -1 before it starts or after it ends.
	constexpr int FrameIndex(float a_age, int a_variant, int a_start, int a_length)
	{
		const int frame = static_cast<int>(a_age * 24.f);
		return a_age < 0.f || frame >= a_length ? -1 : a_variant * 142 + a_start + frame;
	}
}
