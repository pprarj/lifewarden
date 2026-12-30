#pragma once

// The turn of the caster toward the ally of a cast (D079): the shortest way round, in about a fifth of a second, from where
// the body faced at the start. Pure arithmetic, tested on the host; the game side lives in TouchSession.cpp.

#include <algorithm>
#include <cmath>

namespace LFW::Touch::Turn
{
	inline constexpr float kPi = 3.14159265358979f;
	inline constexpr float kTime = 0.2f;  // seconds to reach the ally

	// Any angle to (-pi, pi].
	inline float Wrap(float a_angle)
	{
		a_angle = std::fmod(a_angle, 2.f * kPi);
		if (a_angle > kPi) {
			a_angle -= 2.f * kPi;
		} else if (a_angle <= -kPi) {
			a_angle += 2.f * kPi;
		}
		return a_angle;
	}

	// The heading (from +Y, clockwise) of an offset on the ground, as the game counts a heading.
	inline float Heading(float a_dx, float a_dy) { return std::atan2(a_dx, a_dy); }

	inline float Ease(float a_u)
	{
		a_u = std::clamp(a_u, 0.f, 1.f);
		return a_u * a_u * (3.f - 2.f * a_u);
	}

	// The heading a_t seconds after the turn began. The goal is read again each frame, so an ally who moves is followed.
	inline float At(float a_from, float a_goal, float a_t) { return a_from + Wrap(a_goal - a_from) * Ease(a_t / kTime); }

	// Into [0, 2pi), where the game keeps an angle.
	inline float Game(float a_angle)
	{
		a_angle = std::fmod(a_angle, 2.f * kPi);
		return a_angle < 0.f ? a_angle + 2.f * kPi : a_angle;
	}
}
