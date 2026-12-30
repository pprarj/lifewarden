#pragma once

// The pure part of the shadow shot trace: where a shadow bolt passed, in relation to the actor
// nearest to its line. Standard library only; the live part is ShadowArt.cpp.
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace LFW::Touch::ShotTrace
{
	struct Point
	{
		float x{}, y{}, z{};
	};

	inline Point operator-(const Point& a, const Point& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }

	inline float Dot(const Point& a, const Point& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

	inline float Length(const Point& a) { return std::sqrt(Dot(a, a)); }

	// The distance of a point to the segment a-b (to a, when the segment is a point).
	inline float SegmentDistance(const Point& p, const Point& a, const Point& b)
	{
		const Point ab = b - a;
		const float len2 = Dot(ab, ab);
		float t = 0.f;
		if (len2 > 0.f) {
			t = Dot(p - a, ab) / len2;
			t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
		}
		const Point on{ a.x + ab.x * t, a.y + ab.y * t, a.z + ab.z * t };
		return Length(p - on);
	}

	struct Candidate
	{
		std::uint32_t id{};
		Point at{};
	};

	struct Nearest
	{
		std::uint32_t id{};
		float distance{};
	};

	// The candidate nearest to the segment a-b; the first of equals. Nothing when there is no candidate.
	inline std::optional<Nearest> NearestToSegment(const std::vector<Candidate>& a_list, const Point& a, const Point& b)
	{
		std::optional<Nearest> best;
		for (const auto& c : a_list) {
			const float d = SegmentDistance(c.at, a, b);
			if (!best || d < best->distance) {
				best = Nearest{ c.id, d };
			}
		}
		return best;
	}

	// The smallest distance a bolt came to its actor, over the steps it took.
	struct Approach
	{
		float least{ std::numeric_limits<float>::infinity() };
		int steps{};

		void Add(const Point& a_actor, const Point& a_from, const Point& a_to)
		{
			const float d = SegmentDistance(a_actor, a_from, a_to);
			if (d < least) {
				least = d;
			}
			++steps;
		}
		bool Any() const { return steps > 0; }
	};

	// A cast that took the magic and has to show a bolt, one clock per hand (0 left, 1 right): armed when the hand enters the
	// casting state, cleared by a bolt of ours born from that hand (both, when it is a dual one), and expired once, a_window
	// seconds after it was armed. A bolt born a little before the arm counts for that cast: the engine may step the bolt
	// before the reading sees the hand casting.
	struct CastWatch
	{
		static constexpr double kEarly = .5;
		bool armed[2]{};
		double at[2]{};
		double bornAt[2]{ -1e9, -1e9 };

		void Arm(int a_hand, double a_now)
		{
			if (armed[a_hand] || a_now - bornAt[a_hand] <= kEarly) {
				return;
			}
			armed[a_hand] = true;
			at[a_hand] = a_now;
		}
		// a_hands: bit 0 left, bit 1 right.
		void Born(int a_hands, double a_now)
		{
			for (int i = 0; i < 2; ++i) {
				if (a_hands & (1 << i)) {
					bornAt[i] = a_now;
					armed[i] = false;
				}
			}
		}
		bool Expired(int a_hand, double a_now, double a_window)
		{
			if (armed[a_hand] && a_now - at[a_hand] >= a_window) {
				armed[a_hand] = false;
				return true;
			}
			return false;
		}
		// The game stood still (a pause, a stall): the time that passed is not the cast's.
		void Resume(double a_now)
		{
			for (int i = 0; i < 2; ++i) {
				if (armed[i]) {
					at[i] = a_now;
				}
			}
		}
	};
}
