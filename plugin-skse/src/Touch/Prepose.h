#pragma once

// What the gesture of a hand spell uses to keep the player's body: the slide limit, the weight it carries from a
// gesture it cut, and the legs held still. (The pose that waited for the Start, and the hotbar's key map, are gone:
// the gesture enters from the game's own pose at the Start.) Standard library only.
#include "Touch/Timeline.h"

#include <algorithm>
#include <cstdint>

namespace LFW::Touch::Prepose
{
	// The legs go back to the game within this once the player walks.
	inline constexpr float kLegOut = 0.10f;

	// The player slides or is pushed a little during a still gesture: the pose is kept up to this far from where the
	// gesture began (units). Walking on purpose releases by the movement flags, not by this.
	inline constexpr float kSlideLimit = 45.f;
	constexpr bool Displaced(float a_distance) { return a_distance > kSlideLimit; }

	// The weight of the gesture once it started, carrying what the body had when it took over (a gesture it cut): it never goes
	// down and up again (the floor is the carried weight until the gesture's own fade-in passes it), and the way out is the row's.
	inline float HandoffWeight(float a_carry, float a_t, const Row& a_row)
	{
		const float in = Ease((a_t - a_row.bankDelay) / std::max(a_row.poseIn, 0.001f));
		return std::max(a_carry, in) * Ease((a_row.end - a_t) / std::max(a_row.poseOut, 0.001f));
	}

	// The weight of the held legs. Walking latches the legs lost: they leave the hold within kLegOut, and they are
	// not held again. Otherwise they follow a_follow (1 while waiting and in the gesture, the weight of the pose
	// when it leaves). Returns the weight to write.
	struct Legs
	{
		float w{ 1.f };
		bool lost{};
	};
	inline float LegStep(Legs& a_legs, float a_dt, bool a_walking, float a_follow)
	{
		if (a_walking) {
			a_legs.lost = true;
		}
		if (a_legs.lost) {
			a_legs.w = std::max(0.f, a_legs.w - std::max(a_dt, 0.f) / kLegOut);
		}
		return std::clamp(std::min(a_legs.w, a_follow), 0.f, 1.f);
	}
}
