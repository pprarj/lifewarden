#pragma once

// The experience of Shadow Blade and Wither, without the game: where the life of the victim before the blow is
// remembered, how the two events of one hit become one, and the windows that pay at their end. Pure code, tested on the
// host.

#include "Touch/Xp.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace LFW::Touch::ShadowXp
{
	inline constexpr float kKeep = 1.0f;          // how long a reading is kept
	inline constexpr float kBeforeWindow = 0.4f;  // how far back "the life before the blow" may be read
	inline constexpr float kPairGap = 0.3f;       // the second event of a hit comes this close after the first

	// The last readings of the life of the actors around the player, read every frame. The event of a hit is handled a
	// frame after the damage, so the life read at that moment is already lower; the highest reading of the last moments
	// is the life the victim had before the blow.
	class LifeRing
	{
	public:
		void Note(std::uint32_t a_id, float a_now, float a_life)
		{
			auto& readings = readings_[a_id];
			readings.emplace_back(a_now, a_life);
			while (!readings.empty() && readings.front().first < a_now - kKeep) {
				readings.pop_front();
			}
		}

		// The highest reading in [now - window, now]; -1 when there is none.
		float Before(std::uint32_t a_id, float a_now, float a_window = kBeforeWindow) const
		{
			const auto it = readings_.find(a_id);
			float best = -1.f;
			if (it != readings_.end()) {
				for (const auto& [t, life] : it->second) {
					if (t >= a_now - a_window && t <= a_now) {
						best = std::max(best, life);
					}
				}
			}
			return best;
		}

		// Forgets the actors not read for a while.
		void Sweep(float a_now)
		{
			for (auto it = readings_.begin(); it != readings_.end();) {
				if (it->second.empty() || it->second.back().first < a_now - kKeep) {
					it = readings_.erase(it);
				} else {
					++it;
				}
			}
		}

		void Clear() { readings_.clear(); }

	private:
		std::map<std::uint32_t, std::deque<std::pair<float, float>>> readings_;
	};

	// The game sends two events for each hit on an enemy (33 of 33 in the logs) and one for an ally. Events of the same
	// victim and spell are counted by pairs: the first opens a hit, the second, if it comes within the gap, closes it. Two
	// blades from two hands on the same target make four events and two hits, which a plain time window would turn into one.
	class Pairing
	{
	public:
		// True when the event starts a new hit; false when it is the second event of the hit before it.
		bool IsNew(std::uint32_t a_id, int a_spell, float a_now)
		{
			const auto key = std::make_pair(a_id, a_spell);
			const auto it = open_.find(key);
			if (it != open_.end() && a_now - it->second <= kPairGap && a_now >= it->second) {
				open_.erase(it);
				return false;
			}
			open_[key] = a_now;
			return true;
		}

		void Clear() { open_.clear(); }

	private:
		std::map<std::pair<std::uint32_t, int>, float> open_;
	};

	struct Window
	{
		std::uint32_t id{};
		int spell{};
		float life0{};  // the life before the blow; -1 when it was not known
		float total{};  // what the spell can do over the window
		float endAt{};
	};

	// The part of the spell the victim took: the life it lost over what the spell can do. A victim that died took the life
	// it had; one that died with no reading before the blow is paid whole, as the blow that killed it.
	inline float Settled(float a_life0, float a_now, bool a_dead, float a_total)
	{
		if (a_dead) {
			return a_life0 < 0.f ? 1.f : Xp::Part(a_life0, a_total);
		}
		return Xp::Part(std::max(0.f, a_life0 - a_now), a_total);
	}

	// Siphon: the part of what one Blade took that heals, as soon as the life is read. The loss is never more than the Blade carries.
	inline float Siphon(float a_life0, float a_now, bool a_dead, float a_total, float a_share)
	{
		if (a_life0 < 0.f || a_total <= 0.f || a_share <= 0.f) {
			return 0.f;
		}
		const float lost = a_dead ? a_life0 : std::max(0.f, a_life0 - std::max(0.f, a_now));
		return a_share * std::min(lost, a_total);
	}

	// Grave Tithe: a quarter of the cost of the Wither, as it was when the victim died.
	inline constexpr float kTitheShare = .25f;
	inline float Tithe(float a_cost) { return a_cost > 0.f ? a_cost * kTitheShare : 0.f; }

	// Spreading Rot: the hostile, alive, loaded actor nearest to the dead one that has no Wither of the player, within the radius of the
	// Thread's jump.
	inline constexpr float kSpreadRadius = 600.f;
	struct Candidate
	{
		std::uint32_t id{};
		float distance{};
		bool hasWither{};
	};
	inline std::optional<std::uint32_t> SpreadTarget(const std::vector<Candidate>& a_near)
	{
		std::optional<std::uint32_t> best;
		float bestDistance = kSpreadRadius;
		for (const auto& c : a_near) {
			if (!c.hasWither && c.distance <= bestDistance) {
				best = c.id;
				bestDistance = c.distance;
			}
		}
		return best;
	}

	// Up to a_max windows per victim and spell (one; two with the Tormentor). A spell cast over a full set closes the oldest
	// window (the caller pays what it caused up to then) and the new one starts. The life already paid for is kept per
	// victim and spell, so that two windows that run together never pay for the same loss twice.
	class Book
	{
	public:
		static constexpr std::size_t kMax = 16;

		std::optional<Window> Open(const Window& a_window, std::size_t a_max = 1)
		{
			std::optional<Window> closed;
			if (Count(a_window.id, a_window.spell) >= std::max<std::size_t>(a_max, 1)) {
				for (auto it = windows_.begin(); it != windows_.end(); ++it) {  // the oldest is the first one opened
					if (it->id == a_window.id && it->spell == a_window.spell) {
						closed = *it;
						windows_.erase(it);
						break;
					}
				}
			}
			if (windows_.size() < kMax) {
				windows_.push_back(a_window);
				++pending_[std::make_pair(a_window.id, a_window.spell)];
			}
			return closed;
		}

		std::vector<Window> TakeDue(float a_now)
		{
			std::vector<Window> due;
			for (auto it = windows_.begin(); it != windows_.end();) {
				if (a_now >= it->endAt) {
					due.push_back(*it);
					it = windows_.erase(it);
				} else {
					++it;
				}
			}
			return due;
		}

		// Every window of one victim and spell, taken out (the victim died).
		std::vector<Window> TakeVictim(std::uint32_t a_id, int a_spell)
		{
			std::vector<Window> out;
			for (auto it = windows_.begin(); it != windows_.end();) {
				if (it->id == a_id && it->spell == a_spell) {
					out.push_back(*it);
					it = windows_.erase(it);
				} else {
					++it;
				}
			}
			return out;
		}

		// The victims with an open window of one spell, each once.
		std::vector<std::uint32_t> Victims(int a_spell) const
		{
			std::vector<std::uint32_t> out;
			for (const auto& w : windows_) {
				if (w.spell == a_spell && std::find(out.begin(), out.end(), w.id) == out.end()) {
					out.push_back(w.id);
				}
			}
			return out;
		}

		// The part of a window that is its own, after the loss that another window of the same victim already got paid. The window
		// has been taken out of the book already.
		float Pay(const Window& a_window, float a_now, bool a_dead)
		{
			const auto key = std::make_pair(a_window.id, a_window.spell);
			auto it = paid_.find(key);
			float life0 = a_window.life0;
			if (it != paid_.end() && life0 >= 0.f) {
				life0 = std::min(life0, it->second);
			} else if (it != paid_.end()) {
				life0 = it->second;
			}
			const float part = Settled(life0, a_now, a_dead, a_window.total);
			// The life down to which loss has been paid for: what this window took, and not more than it could, off its start.
			if (life0 >= 0.f) {
				const float took = a_dead ? life0 : std::max(0.f, life0 - a_now);
				paid_[key] = life0 - std::min(took, a_window.total);
			} else if (a_dead) {
				paid_[key] = 0.f;
			}
			Finish(key);
			return part;
		}

		// A window that will not be paid (the spell it counted on never arrived): it leaves the book, and the group does not wait for it.
		bool RemoveNewest(std::uint32_t a_id, int a_spell)
		{
			for (auto it = windows_.rbegin(); it != windows_.rend(); ++it) {
				if (it->id == a_id && it->spell == a_spell) {
					windows_.erase(std::next(it).base());
					Finish(std::make_pair(a_id, a_spell));
					return true;
				}
			}
			return false;
		}

		std::size_t Count(std::uint32_t a_id, int a_spell) const
		{
			return static_cast<std::size_t>(std::count_if(windows_.begin(), windows_.end(),
				[&](const Window& w) { return w.id == a_id && w.spell == a_spell; }));
		}

		std::size_t Size() const { return windows_.size(); }
		void Clear()
		{
			windows_.clear();
			paid_.clear();
			pending_.clear();
		}

	private:
		// The floor of paid life lives until the last window of the group is paid, whether they left the book together or one by one.
		void Finish(const std::pair<std::uint32_t, int>& a_key)
		{
			auto it = pending_.find(a_key);
			if (it != pending_.end() && --it->second <= 0) {
				pending_.erase(it);
				paid_.erase(a_key);
			}
		}

		std::map<std::pair<std::uint32_t, int>, int> pending_;
		std::vector<Window> windows_;
		std::map<std::pair<std::uint32_t, int>, float> paid_;
	};

	// What a Blade can take from one victim with the player's hidden perks: Open Wound (x1.2 or x1.4, while the Wither of the player runs
	// on the victim) and Executioner (x1.5, under a quarter of the victim's health), as the plugin's perks say. The experience keeps the
	// record's number; only Siphon's ceiling uses this.
	inline float BladeFactor(int a_openWound, bool a_withering, bool a_executioner, float a_lifeFraction)
	{
		float factor = 1.f;
		if (a_withering && a_openWound >= 1) {
			factor *= a_openWound >= 2 ? 1.4f : 1.2f;
		}
		if (a_executioner && a_lifeFraction >= 0.f && a_lifeFraction < .25f) {
			factor *= 1.5f;
		}
		return factor;
	}

	// Siphon's own book. One blow of the Blade heals once, and the same loss of life heals once, whatever the order the blows are
	// opened and read in: the book keeps, per victim, the life down to which loss has already healed. The floor outlives the blow
	// by the span the life ring looks back, since a blow opened late still reads the life from before the one that came first.
	class SiphonBook
	{
	public:
		struct Blow
		{
			std::uint32_t id{};
			float life0{};  // the life before the blow; -1 when not known
			float total{};  // what the Blade can take
			float endAt{};
		};
		struct Cure
		{
			std::uint32_t id{};
			float heal{};
		};

		void Open(const Blow& a_blow)
		{
			if (a_blow.life0 >= 0.f && blows_.size() < 16) {
				blows_.push_back(a_blow);
			}
		}

		// a_read(id) -> pair(life now, dead). Heals go out as soon as a loss is read; a blow with no loss leaves when its time is over.
		template <class F>
		std::vector<Cure> Tick(float a_now, float a_share, F a_read)
		{
			std::vector<Cure> out;
			for (auto it = blows_.begin(); it != blows_.end();) {
				const auto [life, dead] = a_read(it->id);
				const auto fl = floors_.find(it->id);
				const float life0 = fl != floors_.end() ? std::min(it->life0, fl->second.first) : it->life0;
				const float lost = dead ? life0 : std::max(0.f, life0 - std::max(0.f, life));
				const float heal = Siphon(life0, life, dead, it->total, a_share);
				if (heal > 0.f) {
					floors_[it->id] = { life0 - std::min(lost, it->total), a_now + kBeforeWindow };
					out.push_back({ it->id, heal });
					it = blows_.erase(it);
				} else if (a_now >= it->endAt) {
					it = blows_.erase(it);
				} else {
					++it;
				}
			}
			for (auto it = floors_.begin(); it != floors_.end();) {
				const auto id = it->first;
				const bool waiting = std::any_of(blows_.begin(), blows_.end(), [&](const Blow& b) { return b.id == id; });
				it = (!waiting && a_now > it->second.second) ? floors_.erase(it) : std::next(it);
			}
			return out;
		}

		std::size_t Size() const { return blows_.size(); }
		void Clear()
		{
			blows_.clear();
			floors_.clear();
		}

	private:
		std::vector<Blow> blows_;
		std::map<std::uint32_t, std::pair<float, float>> floors_;  // victim -> (life healed down to, until)
	};

	// Who has the Wither of the player running, as the last reading saw it (the reading is the active effect on the victim, not a clock).
	// A victim that was read with the effect and is dead now counts once, with a window or without one.
	class Withered
	{
	public:
		void Seen(std::uint32_t a_id, int a_count, float a_now)
		{
			if (a_count > 0) {
				seen_[a_id] = { a_count, a_now };
			} else {
				seen_.erase(a_id);
			}
		}

		template <class IsDead>
		std::vector<std::uint32_t> Died(IsDead a_dead, float a_now, float a_stale = 3.f)
		{
			std::vector<std::uint32_t> out;
			for (auto it = seen_.begin(); it != seen_.end();) {
				if (a_dead(it->first)) {
					out.push_back(it->first);
					it = seen_.erase(it);
				} else if (a_now - it->second.at > a_stale) {
					it = seen_.erase(it);  // not read for a while: it left the place, and nothing says it died
				} else {
					++it;
				}
			}
			return out;
		}

		bool Has(std::uint32_t a_id) const { return seen_.count(a_id) > 0; }
		void Clear() { seen_.clear(); }

	private:
		struct Reading
		{
			int count{};
			float at{};
		};
		std::map<std::uint32_t, Reading> seen_;
	};

	// The hit events of a victim that took a spread Wither are not a blow of the player: one hit is skipped, for a short time only.
	class SpreadSkip
	{
	public:
		static constexpr float kSeconds = .5f;
		void Arm(std::uint32_t a_id, float a_now) { until_[a_id] = a_now + kSeconds; }
		bool Take(std::uint32_t a_id, float a_now)
		{
			auto it = until_.find(a_id);
			if (it == until_.end()) {
				return false;
			}
			const bool skip = a_now < it->second;
			until_.erase(it);
			return skip;
		}
		void Clear() { until_.clear(); }

	private:
		std::map<std::uint32_t, float> until_;
	};
}
