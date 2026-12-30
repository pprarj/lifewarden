#pragma once

// The accounting of the Aegis of Stendarr, engine-free. The spell adds S points of
// temporary health to the target. Temporary health does not absorb a blow when it
// goes away (the damage stays, the maximum drops), so the DLL keeps the books: C is
// every drop of health it saw on the target, and at the end it gives back
// min(C, S, what is missing to full health) BEFORE the temporary health is taken
// away. The caller reads S from the effect the engine applied, never from the record.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace LFW::Touch
{
	// Height of the centre of the barrier above the feet, times the actor's scale. The art, the beam
	// that reaches it and the place the blows are drawn at all use this one number.
	inline constexpr float kBarrierHeight = 70.f;

	struct Shield
	{
		float s{};         // the temporary health the engine applied (0: not read yet)
		float c{};         // every drop of health observed since then
		float last{};      // the last health observed; not saved
		float lastMax{};   // the last maximum health observed; not saved
		bool seen{};       // `last` holds a reading; not saved
		bool seenMax{};    // `lastMax` holds a reading; not saved

		// One reading of the target's health and, when known, its maximum. A rise (a heal,
		// the temporary health itself arriving) only moves the baseline: healing is never
		// damage. A drop of health that comes with a drop of the maximum (a Fortify Health
		// potion ending, an older shield leaving) is not damage either: the damage is the
		// drop of health minus the drop of the maximum, never below zero. Returns whether
		// the shield is spent.
		bool Observe(float a_health, float a_max = std::numeric_limits<float>::quiet_NaN())
		{
			if (!std::isfinite(a_health)) {
				return Spent();
			}
			const bool maxKnown = std::isfinite(a_max);
			if (seen && a_health < last) {
				const float maxDrop = (maxKnown && seenMax) ? std::max(0.f, lastMax - a_max) : 0.f;
				c += std::max(0.f, (last - a_health) - maxDrop);
			}
			last = a_health;
			seen = true;
			if (maxKnown) {
				lastMax = a_max;
				seenMax = true;
			}
			return Spent();
		}

		bool Spent() const { return s > 0.f && c >= s; }

		// What to give back at the end: a_missing is the maximum health minus the
		// current health, both as the engine reports them at that instant (with the
		// temporary health still on, or already gone when something else took it).
		float Refund(float a_missing) const
		{
			if (!std::isfinite(a_missing)) {
				return 0.f;
			}
			return std::max(0.f, std::min({ c, s, a_missing }));
		}

		// What is left of the shield on the scale of 100 the art was made for.
		float Left100() const { return s > 0.f ? std::clamp((s - c) / s, 0.f, 1.f) * 100.f : 100.f; }
	};

	// Which of the (up to two) barriers on screen a shield owns, by the seq of its entry: the art, the last blow and the break of
	// one never touch the other's. A slot is kept until its owner lets go (its break is over).
	class WardSlots
	{
	public:
		static constexpr unsigned kCount = 2;

		// The slot of a shield; one is given to a new owner. kCount when there is none free.
		unsigned Of(std::uint32_t a_seq)
		{
			for (unsigned i = 0; i < kCount; ++i) {
				if (seq_[i] == a_seq && a_seq != 0) {
					return i;
				}
			}
			for (unsigned i = 0; i < kCount; ++i) {
				if (seq_[i] == 0) {
					seq_[i] = a_seq;
					return i;
				}
			}
			return kCount;
		}

		// As Of, but a shield that is alive and has no slot takes the one of an owner that is not alive any more (its break is still on
		// screen: the live barrier is worth more than what is left of the break). a_fresh tells the slot changed hands, so the caller
		// starts it clean. A shield alive never loses its slot to another.
		template <class Alive>
		unsigned Of(std::uint32_t a_seq, Alive a_alive, bool* a_fresh)
		{
			*a_fresh = false;
			for (unsigned i = 0; i < kCount; ++i) {
				if (seq_[i] == a_seq && a_seq != 0) {
					return i;
				}
			}
			for (unsigned i = 0; i < kCount; ++i) {
				if (seq_[i] == 0) {
					seq_[i] = a_seq;
					*a_fresh = true;
					return i;
				}
			}
			for (unsigned i = 0; i < kCount; ++i) {
				if (!a_alive(seq_[i])) {
					seq_[i] = a_seq;
					*a_fresh = true;
					return i;
				}
			}
			return kCount;
		}

		void Release(unsigned a_slot)
		{
			if (a_slot < kCount) {
				seq_[a_slot] = 0;
			}
		}

		std::uint32_t Owner(unsigned a_slot) const { return a_slot < kCount ? seq_[a_slot] : 0; }
		void Clear() { seq_[0] = seq_[1] = 0; }

	private:
		std::uint32_t seq_[kCount]{};
	};
}
