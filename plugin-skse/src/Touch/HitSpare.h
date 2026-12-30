#pragma once

// Whether a blow on the wearer of the Aegis of Stendarr leaves the body alone (no stagger, no push, no blood, the arrow
// gone). Engine-free. The shield is temporary health: its barrier holds only while the blow is smaller than what is
// left of it, and a blow that breaks it, or kills, is a blow the body must feel. The decision is taken on the REAL damage: the
// damage of the blow times the difficulty multiplier, which is what the health would lose.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace LFW::Touch::HitSpare
{
	enum class Verdict
	{
		NoShield,      // the victim wears no shield: the hook only passes the call on
		NoDamage,      // nothing to hold back
		BreaksShield,  // the blow is as big as what is left (or the shield is spent): the body reacts
		Fatal,         // the blow kills: the body reacts
		Spared         // the barrier holds
	};

	struct Facts
	{
		bool  shielded{};
		float damage{};  // total damage of the blow
		float left{};    // what is left of the shield, in health points
		float health{};  // the health of the victim before the blow
	};

	inline Verdict Decide(const Facts& a_facts)
	{
		if (!a_facts.shielded) {
			return Verdict::NoShield;
		}
		if (!(a_facts.damage > 0.f)) {
			return Verdict::NoDamage;
		}
		if (!(a_facts.damage < a_facts.left)) {
			return Verdict::BreaksShield;
		}
		if (!(a_facts.damage < a_facts.health)) {
			return Verdict::Fatal;
		}
		return Verdict::Spared;
	}

	// The damage the health would really lose: the damage of the blow before difficulty times the multiplier of the difficulty
	// (the settings that scale what the player side takes). A multiplier that is not a number, or not above zero, counts as 1.
	inline float RealDamage(float a_damage, float a_mult)
	{
		if (!(a_damage > 0.f)) {
			return 0.f;
		}
		return (std::isfinite(a_mult) && a_mult > 0.f) ? a_damage * a_mult : a_damage;
	}

	// What is left of a shield after a blow it held. A size not read yet (a huge number) stays as it is.
	inline float LeftAfter(float a_left, float a_real)
	{
		return a_left >= 1.0e8f ? a_left : std::max(0.f, a_left - a_real);
	}

	// The tail of the names of the difficulty settings, by the difficulty the game keeps (0 novice ... 5 legendary).
	inline const char* DifficultySuffix(int a_difficulty)
	{
		static const char* const names[] = { "VE", "E", "N", "H", "VH", "L" };
		return (a_difficulty >= 0 && a_difficulty < 6) ? names[a_difficulty] : "N";
	}

	// One blow against the books of one shield. A blow the barrier holds spends the shield and the health once; any other verdict
	// leaves both as they were (the game gets the whole blow, and the next door looks at the same blow with nothing spent).
	struct Outcome
	{
		Verdict verdict{};
		float   left{};    // the shield after the blow
		float   health{};  // the health after the blow
	};

	inline Outcome Strike(const Facts& a_facts)
	{
		Outcome out{ Decide(a_facts), a_facts.left, a_facts.health };
		if (out.verdict == Verdict::Spared) {
			out.left = LeftAfter(a_facts.left, a_facts.damage);
			out.health = a_facts.health - a_facts.damage;
		}
		return out;
	}

	// Health the doors still owe the victim counts against it (a loss queued for the game thread).
	inline float HealthAfterOwed(float a_health, float a_owed) { return a_health - std::max(0.f, a_owed); }

	// The shield as the frame sees it, minus what is owed (the books of the shield have not seen that loss yet).
	inline float LeftWithPending(float a_size, float a_consumed, float a_owed)
	{
		return std::max(0.f, a_size - a_consumed - std::max(0.f, a_owed));
	}

	// What is still owed after one queued loss ran (or was dropped).
	inline float Settle(float a_owed, float a_real) { return std::max(0.f, a_owed - a_real); }

	// The loss that is really taken: never the last point of health.
	inline float SafeLoss(float a_health, float a_real)
	{
		return std::clamp(std::min(a_real, a_health - 1.f), 0.f, a_real > 0.f ? a_real : 0.f);
	}

	// The game gives the wearer the experience of armor (and of blocking) BEFORE it applies the blow, in the same call that goes
	// on to apply it. The Aegis keeps those grants here, on the thread of the blow, until its door has decided: the blow held
	// teaches the armor nothing, the blow passed on gives everything it was owed, in order. A grant the door never settled (the
	// game left before applying the blow) is given back by the frame. Engine-free, locked by the caller.
	struct Owed
	{
		std::uint32_t thread{};
		std::uint32_t victim{};
		int           skill{};
		float         points{};
		std::uint32_t form{};
		std::uint64_t at{};  // ms
	};

	struct Settled
	{
		std::vector<Owed> give;  // to give now
		std::vector<Owed> drop;  // withheld for good
	};

	class Ledger
	{
	public:
		void Hold(const Owed& a_owed) { entries.push_back(a_owed); }

		// The door reached the blow on this thread against this victim. Every grant of this thread is settled here, so none is
		// left to meet the next blow: those of this victim, no older than a_window ms, are dropped when the blow was held; the
		// others go back to their owner. Other threads are not touched.
		Settled Resolve(std::uint32_t a_thread, std::uint32_t a_victim, bool a_held, std::uint64_t a_now, std::uint64_t a_window)
		{
			Settled out;
			std::vector<Owed> rest;
			for (const auto& e : entries) {
				if (e.thread != a_thread) {
					rest.push_back(e);
				} else if (a_held && e.victim == a_victim && a_now - e.at <= a_window) {
					out.drop.push_back(e);
				} else {
					out.give.push_back(e);
				}
			}
			entries = std::move(rest);
			return out;
		}

		// Grants nobody settled in a_maxAge ms: they are owed to the player, whatever the thread.
		std::vector<Owed> Stale(std::uint64_t a_now, std::uint64_t a_maxAge)
		{
			std::vector<Owed> out, rest;
			for (const auto& e : entries) {
				(a_now - e.at >= a_maxAge ? out : rest).push_back(e);
			}
			entries = std::move(rest);
			return out;
		}

		std::size_t Size() const { return entries.size(); }

	private:
		std::vector<Owed> entries;
	};

	inline const char* Name(Verdict a_verdict)
	{
		switch (a_verdict) {
		case Verdict::NoShield: return "no shield";
		case Verdict::NoDamage: return "no damage";
		case Verdict::BreaksShield: return "breaks the shield";
		case Verdict::Fatal: return "fatal";
		case Verdict::Spared: return "spared";
		}
		return "?";
	}
}
