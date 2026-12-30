#pragma once

// Skill experience of the healer, engine-free. One formula for every spell:
//   points = 1.2 x base cost x part used x (1 + 0.10 x devotion rank) / use multiplier of the skill
// The game multiplies the points handed to it by the use multiplier of Restoration, so the table value is what
// the player should see and the number handed over is that divided by the multiplier read from the record.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace LFW::Touch::Xp
{
	struct Row
	{
		std::uint32_t hand;  // object id of the hand spell in the plugin
		float baseCost;      // the cost on the record, before talents, perks and the Intelligence Matters
		const char* name;
	};

	inline constexpr Row kRows[] = {
		{ 0x802, 90.f, "Mara's Touch" },
		{ 0x806, 60.f, "Renewal" },
		{ 0x80A, 150.f, "Aegis of Stendarr" },
		{ 0x80E, 250.f, "Mercy of Arkay" },
		{ 0x812, 170.f, "Kynareth's Thread" },
		{ 0x816, 260.f, "Mara's Blessing" },
		{ 0x819, 45.f, "Shadow Blade" },
		{ 0x828, 120.f, "Wither" },
		{ 0x83A, 230.f, "Shadow Embrace" },
	};
	inline constexpr int kRowCount = static_cast<int>(sizeof(kRows) / sizeof(kRows[0]));

	inline constexpr float kCostFactor = 1.2f;
	inline constexpr float kDevotionStep = 0.10f;

	inline const Row* Find(std::uint32_t a_hand)
	{
		for (const auto& r : kRows) {
			if (r.hand == a_hand) {
				return &r;
			}
		}
		return nullptr;
	}

	// The share of the spell that was used, in [0, 1]: what came back over what the spell could give.
	constexpr float Part(float a_amount, float a_whole)
	{
		if (!(a_whole > 0.f) || !(a_amount > 0.f)) {
			return 0.f;
		}
		return a_amount >= a_whole ? 1.f : a_amount / a_whole;
	}

	// What the table says the cast is worth at full use, before devotion.
	constexpr float Full(const Row& a_row) { return kCostFactor * a_row.baseCost; }

	// The experience the player should see, and the points to hand to the game for it (which multiplies by a_useMult).
	constexpr float Worth(const Row& a_row, float a_part, int a_devotion)
	{
		const float rank = a_devotion < 0 ? 0.f : static_cast<float>(a_devotion);
		return Full(a_row) * (a_part < 0.f ? 0.f : (a_part > 1.f ? 1.f : a_part)) * (1.f + kDevotionStep * rank);
	}
	constexpr float Points(const Row& a_row, float a_part, int a_devotion, float a_useMult)
	{
		return a_useMult > 0.f ? Worth(a_row, a_part, a_devotion) / a_useMult : 0.f;
	}
}
