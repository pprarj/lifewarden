#pragma once

// Mara's Blessing, engine-free: the circle, the space it was born in and who stands inside it at the
// instant. The DLL gathers the facts (positions, cells, who is alive); the rule is here and is tested
// on the host.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

namespace LFW::Touch::Blessing
{
	// The circle stays at the point where the cast began. The art and the rule use these two numbers.
	inline constexpr float kRadius = 219.f;
	inline constexpr float kVertical = 96.f;
	inline constexpr float kRecovery = 4.50f;  // the pose is released
	inline constexpr float kFinish = 5.22f;    // the sound and the art are over

	// Where a point lives: one interior cell, or one exterior world (crossing the border of a cell on
	// foot changes nothing). cell and world are form ids.
	struct Space
	{
		bool interior{};
		std::uint32_t cell{}, world{};
		bool operator==(const Space& o) const
		{
			return interior == o.interior && (interior ? cell == o.cell : world == o.world);
		}
	};

	struct Point
	{
		float x{}, y{}, z{};
	};

	// Limits are inclusive: planar distance up to the radius, vertical difference up to kVertical.
	inline bool Inside(float a_dx, float a_dy, float a_dz)
	{
		return a_dx * a_dx + a_dy * a_dy <= kRadius * kRadius && std::fabs(a_dz) <= kVertical;
	}

	struct Ally
	{
		std::uint32_t id{};
		Point feet;
		Space space;
		bool alive{ true };   // alive and standing for this rule: the dead, the unloaded and the downed (D045) are out
		bool loaded{ true };
	};

	// Who receives the cure. The caster must still be in the space the circle was born in: otherwise
	// nobody does. Each ally counts once; the order of the input is kept.
	inline std::vector<std::uint32_t> Select(const Point& a_center, const Space& a_born, const Space& a_caster,
		const std::vector<Ally>& a_allies)
	{
		std::vector<std::uint32_t> out;
		if (!(a_caster == a_born)) {
			return out;
		}
		for (const auto& a : a_allies) {
			if (!a.alive || !a.loaded || !(a.space == a_born) || !a.id) {
				continue;
			}
			if (!Inside(a.feet.x - a_center.x, a.feet.y - a_center.y, a.feet.z - a_center.z)) {
				continue;
			}
			if (std::find(out.begin(), out.end(), a.id) == out.end()) {
				out.push_back(a.id);
			}
		}
		return out;
	}

	// One cast of the Blessing, from the start of the gesture to the end of its art. The state of the rule
	// (center, space, group) is born with the cast, with or without art, and a later cast never touches it.
	struct Cast
	{
		std::uint32_t id{};
		double start{}, answeredAt{};
		float beat{};
		Point center;
		Space born;
		std::vector<std::uint32_t> members;  // the group the script handed over before the cure instant
		bool arrived{}, answered{}, art{};
		std::vector<std::uint32_t> recipients;
	};

	// What the cure instant decided. done is False when the cast is unknown or was already answered: the
	// caller then does nothing, so each cast gives back its cost (or pays) at most once.
	struct Verdict
	{
		bool done{}, arrived{};
		std::vector<std::uint32_t> who;  // empty: nobody receives, the cost goes back
	};

	// The casts in the air. Game thread only. The art belongs to one cast (the newest to take it); the
	// rule belongs to every cast.
	class Book
	{
	public:
		Cast& Open(std::uint32_t a_id, double a_start, float a_beat, const Point& a_center, const Space& a_born)
		{
			Cast c;
			c.id = a_id;
			c.start = a_start;
			c.beat = a_beat;
			c.center = a_center;
			c.born = a_born;
			_casts.push_back(std::move(c));
			return _casts.back();
		}
		Cast* Find(std::uint32_t a_id)
		{
			for (auto& c : _casts) {
				if (c.id == a_id) {
					return &c;
				}
			}
			return nullptr;
		}
		// The list of the script. Refused after the cure instant (a late list changes nothing).
		bool Arrive(std::uint32_t a_id, std::vector<std::uint32_t> a_members)
		{
			auto* c = Find(a_id);
			if (!c || c->answered) {
				return false;
			}
			c->members = std::move(a_members);
			c->arrived = true;
			return true;
		}
		// The cure instant: a_facts holds the allies as the game shows them now (the player and the group).
		Verdict Answer(std::uint32_t a_id, const Space& a_caster, const std::vector<Ally>& a_facts, double a_now)
		{
			Verdict v;
			auto* c = Find(a_id);
			if (!c || c->answered) {
				return v;
			}
			v.done = true;
			c->answered = true;
			c->answeredAt = a_now;
			v.arrived = c->arrived;
			if (c->arrived) {
				v.who = Select(c->center, c->born, a_caster, a_facts);
			}
			c->recipients = v.who;
			return v;
		}
		// The art goes to a_id and to nobody else.
		void GiveArt(std::uint32_t a_id)
		{
			for (auto& c : _casts) {
				c.art = c.id == a_id;
			}
		}
		void Remove(std::uint32_t a_id)
		{
			for (auto it = _casts.begin(); it != _casts.end(); ++it) {
				if (it->id == a_id) {
					_casts.erase(it);
					return;
				}
			}
		}
		std::deque<Cast>& All() { return _casts; }
		bool Empty() const { return _casts.empty(); }
		void Clear() { _casts.clear(); }

	private:
		std::deque<Cast> _casts;  // references stay valid when a cast is added
	};

	inline float Ease(float v)
	{
		v = std::clamp(v, 0.f, 1.f);
		return v * v * (3 - 2 * v);
	}
	// The frame of each layer of the art, from the clock t of the gesture and the age since the cure
	// (negative: not yet). A negative result means the layer is not shown.
	inline int Rim(float t, float age)
	{
		const float a = Ease((t - .23f) / .61f) * (.39f + .61f * Ease((age + .11f) / .31f)) * (1 - Ease((age - .55f) / 1.13f));
		return a > .015f ? 135 + static_cast<int>(15 * a + .5f) : -1;
	}
	inline int Wave(float age) { return age >= -.09f && age < 1.74f ? 151 + std::min(43, static_cast<int>((age + .09f) * 24)) : -1; }
	inline int Pillar(float age) { return age >= 0 && age < 2.05f ? 62 + std::min(40, static_cast<int>(age * 20)) : -1; }
}
