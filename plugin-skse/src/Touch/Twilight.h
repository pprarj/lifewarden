#pragma once

// The cost arithmetic of Twilight, without the game. A discount adds to the one the talents already gave, over the base
// cost of the table, and the result is rounded once.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace LFW::Touch::Twilight
{
	// current / base is 1 minus the talents' discount; the discount of Twilight comes off that, and the result is rounded once.
	inline std::uint32_t Discounted(std::uint32_t a_base, std::uint32_t a_current, float a_discount)
	{
		if (a_base == 0) {
			return a_current;
		}
		const float have = static_cast<float>(a_current) / static_cast<float>(a_base);
		const float cost = std::round(static_cast<float>(a_base) * std::max(0.f, have - a_discount));
		return static_cast<std::uint32_t>(std::max(1.f, cost));
	}

	// The cost one spell had before the discount, kept while the discount is on.
	struct Slot
	{
		std::uint32_t saved{};
		bool changed{};

		// The cost to write while the discount is on.
		std::uint32_t Arm(std::uint32_t a_current, std::uint32_t a_base, float a_discount)
		{
			if (a_current == 0) {
				return a_current;
			}
			if (changed) {
				a_current = saved;
			}
			saved = a_current;
			changed = true;
			return Discounted(a_base, a_current, a_discount);
		}

		// The cost to write when the discount ends: the one kept, or the one there if no discount was on (a talent that
		// wrote its own cost after the discount was taken off is not undone).
		std::uint32_t Restore(std::uint32_t a_current)
		{
			const auto out = changed ? saved : a_current;
			changed = false;
			return out;
		}
	};
}
