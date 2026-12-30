#pragma once

// Effects that live on a target after the gesture is over (Renewal now; the
// shield and others later), engine-free. The list only keeps WHO has an
// effect and in which order they arrived; the effect itself, which the engine
// owns, is the truth: every tick the caller probes it and the list drops what
// is gone or done. The list is saved with the game and read back.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

#include "Touch/Tuning.h"

namespace LFW::Touch
{
	enum class Kind : std::uint8_t
	{
		Renewal = 1,
		Shield = 2  // Aegis of Stendarr: one at a time, 30 s; a = S (capacity), b = C (damage seen)
	};

	// How many targets at once, how long the effect lives, how long the engine may take to
	// show an effect that was just delivered (arrival: until its first sighting) and how long
	// it may be missing once it has been seen (grace). The shield has the longer arrival: its
	// script can wait for the end of the previous one before it delivers.
	struct Limits
	{
		Kind kind;
		unsigned capacity;
		float duration;
		float grace;
		float arrival;
	};

	inline constexpr Limits kRenewalLimits{ Kind::Renewal, 3, 12.f, .75f, .75f };
	inline constexpr Limits kShieldLimits{ Kind::Shield, 1, 30.f, .75f, 3.0f };

	inline constexpr const Limits* LimitsOf(Kind a_kind)
	{
		return a_kind == Kind::Renewal ? &kRenewalLimits : (a_kind == Kind::Shield ? &kShieldLimits : nullptr);
	}

	// How many targets at once, now: Renewal reaches more allies with Shared Renewal. A save may hold the most any talent allows, so it
	// opens before the talent is read.
	inline unsigned CapacityOf(Kind a_kind)
	{
		if (a_kind == Kind::Renewal) {
			return static_cast<unsigned>(Tuning::RenewalTargets());
		}
		return a_kind == Kind::Shield ? static_cast<unsigned>(Tuning::ShieldTargets()) : LimitsOf(a_kind)->capacity;
	}

	inline unsigned MostSaved(Kind a_kind)
	{
		if (a_kind == Kind::Renewal) {
			return static_cast<unsigned>(Tuning::kRenewalMax);
		}
		return a_kind == Kind::Shield ? static_cast<unsigned>(Tuning::kShieldMax) : LimitsOf(a_kind)->capacity;
	}

	inline constexpr const char* NameOf(Kind a_kind)
	{
		return a_kind == Kind::Renewal ? "Renewal" : (a_kind == Kind::Shield ? "Shield" : "?");
	}

	// An effect the engine shows can be older than the entry that probes it (the same
	// spell was cast again and the old one is still there for a moment). One that
	// claims to have run for longer than the entry has existed, by more than this
	// slack, is the old one.
	inline constexpr float kPredateSlack = 1.0f;

	struct Entry
	{
		Kind kind{};
		std::uint32_t target{};  // form id of the actor
		std::uint32_t seq{};     // arrival order, kept across saves
		float a{}, b{};          // owned by the kind (the shield: S and C)
		double since{};          // clock of the caller when it was registered or loaded
		bool loaded{};           // read from a save (the engine effect may be older than `since`); not saved
		bool engaged{};          // the engine effect of THIS delivery was seen; not saved
		bool delivered{ true };  // the script delivered the effect (see Delivered); false only while it is still preparing; not saved
	};

	// An entry whose script never says it delivered (it died, the target went away) is dropped after this.
	inline constexpr double kDeliveryLimit = 3.0;

	struct Probe
	{
		bool exists{};
		float elapsed{};
		float duration{};  // the duration the engine gives this effect (0: it did not say)
	};

	// When an effect ends. Renewal: the duration the engine informs (the Intelligence Matters lengthens or shortens
	// it), the table value only when it does not inform. The shield is fixed at its table value, with or without
	// that mod; an engine that ends it sooner shows up as the effect being gone.
	constexpr float EndOf(const Limits& a_limits, const Probe& a_probe)
	{
		return a_limits.kind == Kind::Renewal && a_probe.duration > 0.f ? a_probe.duration : a_limits.duration;
	}

	enum class Why : std::uint8_t
	{
		Replaced,  // the same target got the effect again
		Evicted,   // the list was full and this was the oldest
		Gone,      // the engine no longer has the effect (dispelled, dead, never arrived)
		Done,      // the effect reached its duration
		Spent      // the shield took all it could (the caller decides this, from the health it sees)
	};

	struct Removed
	{
		Entry entry;
		Why why;
	};

	struct ApplyResult
	{
		std::optional<Removed> replaced;  // the caller must end this effect BEFORE delivering the new one
		std::optional<Removed> evicted;
	};

	class EffectList
	{
	public:
		// Registers the effect about to be delivered to a_target. The same target
		// keeps one entry (the old one is returned as replaced); a full list drops
		// its oldest.
		// a_awaitDelivery: the script still has to end the old effect and will say when it delivers the new one
		// (Delivered); until then nothing the engine shows counts as this delivery's effect and the arrival
		// term does not run.
		ApplyResult Apply(Kind a_kind, std::uint32_t a_target, double a_now, bool a_awaitDelivery = false)
		{
			ApplyResult result;
			const auto* limits = LimitsOf(a_kind);
			if (!limits || !a_target) {
				return result;
			}
			for (auto it = _entries.begin(); it != _entries.end(); ++it) {
				if (it->kind == a_kind && it->target == a_target) {
					result.replaced = Removed{ *it, Why::Replaced };
					_entries.erase(it);
					break;
				}
			}
			// One out for one in, the oldest; a list a saved game left above the capacity runs down as its effects end.
			if (Count(a_kind) >= CapacityOf(a_kind)) {
				auto oldest = _entries.end();
				for (auto it = _entries.begin(); it != _entries.end(); ++it) {
					if (it->kind == a_kind && (oldest == _entries.end() || it->seq < oldest->seq)) {
						oldest = it;
					}
				}
				result.evicted = Removed{ *oldest, Why::Evicted };
				_entries.erase(oldest);
			}
			_entries.push_back({ a_kind, a_target, ++_seq, 0.f, 0.f, a_now, false, false, !a_awaitDelivery });
			return result;
		}

		// The script is about to deliver the effect of the entry (the newest one of the target): the arrival term
		// counts from here, not from the registration. False when there is no such entry or it was delivered.
		bool Delivered(Kind a_kind, std::uint32_t a_target, double a_now)
		{
			for (auto it = _entries.rbegin(); it != _entries.rend(); ++it) {
				if (it->kind == a_kind && it->target == a_target) {
					if (it->delivered) {
						return false;
					}
					it->delivered = true;
					it->since = a_now;
					return true;
				}
			}
			return false;
		}

		// What the engine says about one entry, judged against the entry itself: an effect
		// older than the delivery (the previous one, not yet dispelled) is not this
		// entry's effect, and counts as "not there yet". Once the effect of the delivery
		// has been seen, or when the entry was read from a save, the engine is trusted.
		Probe Judge(const Entry& a_seen, Probe a_probe, double a_now)
		{
			const auto it = Find(a_seen.kind, a_seen.target, a_seen.seq);
			if (it == _entries.end() || !a_probe.exists || it->loaded || it->engaged) {
				return a_probe;
			}
			if (!it->delivered) {
				a_probe.exists = false;  // the old effect is still being ended: it is not this delivery's
				return a_probe;
			}
			if (static_cast<double>(a_probe.elapsed) > (a_now - it->since) + kPredateSlack) {
				a_probe.exists = false;
			} else {
				it->engaged = true;
			}
			return a_probe;
		}

		// What the engine says about every entry; `a_probes` runs in the order of
		// Snapshot(). An effect that never showed up within the grace, one that is gone,
		// and one at its duration are dropped. a_judged, when given, receives the probes
		// as judged (see Judge).
		std::vector<Removed> Reconcile(const std::vector<Entry>& a_seen, const std::vector<Probe>& a_probes, double a_now,
			std::vector<Probe>* a_judged = nullptr)
		{
			std::vector<Removed> out;
			if (a_judged) {
				a_judged->clear();
			}
			for (std::size_t i = 0; i < a_seen.size() && i < a_probes.size(); ++i) {
				const auto probe = Judge(a_seen[i], a_probes[i], a_now);
				if (a_judged) {
					a_judged->push_back(probe);
				}
				const auto it = Find(a_seen[i].kind, a_seen[i].target, a_seen[i].seq);
				if (it == _entries.end()) {
					continue;  // replaced or cancelled while the engine was being asked
				}
				const auto* limits = LimitsOf(it->kind);
				// Until the effect of this delivery is first seen the longer arrival term applies; an
				// entry read from a save already had its effect, so only the grace does.
				float wait = (it->engaged || it->loaded) ? limits->grace : limits->arrival;
				if (!it->delivered) {
					wait = static_cast<float>(kDeliveryLimit);
				}
				if (!probe.exists && a_now - it->since > wait) {
					out.push_back({ *it, Why::Gone });
					_entries.erase(it);
				} else if (probe.exists && probe.elapsed >= EndOf(*limits, probe)) {
					out.push_back({ *it, Why::Done });
					_entries.erase(it);
				}
			}
			return out;
		}

		// The caller reads or changes the values owned by the kind (the shield: S and C).
		bool Update(Kind a_kind, std::uint32_t a_target, std::uint32_t a_seq, float a_a, float a_b)
		{
			const auto it = Find(a_kind, a_target, a_seq);
			if (it == _entries.end()) {
				return false;
			}
			it->a = a_a;
			it->b = a_b;
			return true;
		}

		// Takes one entry out by its identity (not by target): nothing when it was already gone.
		std::optional<Entry> Take(Kind a_kind, std::uint32_t a_target, std::uint32_t a_seq)
		{
			const auto it = Find(a_kind, a_target, a_seq);
			if (it == _entries.end()) {
				return std::nullopt;
			}
			const auto entry = *it;
			_entries.erase(it);
			return entry;
		}

		bool Remove(Kind a_kind, std::uint32_t a_target)
		{
			for (auto it = _entries.begin(); it != _entries.end(); ++it) {
				if (it->kind == a_kind && it->target == a_target) {
					_entries.erase(it);
					return true;
				}
			}
			return false;
		}

		void Clear() { _entries.clear(); }

		std::vector<Entry> Snapshot() const { return _entries; }
		bool Empty() const { return _entries.empty(); }
		std::size_t Size() const { return _entries.size(); }

		unsigned Count(Kind a_kind) const
		{
			unsigned n = 0;
			for (const auto& e : _entries) {
				n += e.kind == a_kind;
			}
			return n;
		}

		// Save format, little endian as the host: u32 version, u32 count, then per
		// entry u8 kind, 3 pad bytes, u32 seq, u32 target, f32 a, f32 b.
		static constexpr std::uint32_t kVersion = 1;
		static constexpr std::size_t kEntryBytes = 20;

		std::vector<std::byte> Serialize() const
		{
			std::vector<std::byte> out(8 + _entries.size() * kEntryBytes);
			Put(out, 0, kVersion);
			Put(out, 4, static_cast<std::uint32_t>(_entries.size()));
			std::size_t at = 8;
			for (const auto& e : _entries) {
				std::memset(out.data() + at, 0, kEntryBytes);
				out[at] = static_cast<std::byte>(e.kind);
				Put(out, at + 4, e.seq);
				Put(out, at + 8, e.target);
				Put(out, at + 12, e.a);
				Put(out, at + 16, e.b);
				at += kEntryBytes;
			}
			return out;
		}

		// Replaces the list with the saved one; a_now becomes the `since` of every
		// entry (the engine's own elapsed time is the truth, the grace starts anew).
		// Anything malformed, from an unknown version to a kind the code no longer
		// has, leaves the list empty and returns false.
		bool Deserialize(std::span<const std::byte> a_bytes, double a_now)
		{
			_entries.clear();
			if (a_bytes.size() < 8 || Get<std::uint32_t>(a_bytes, 0) != kVersion) {
				return false;
			}
			const auto count = Get<std::uint32_t>(a_bytes, 4);
			if (a_bytes.size() != 8 + static_cast<std::size_t>(count) * kEntryBytes) {
				return false;
			}
			std::vector<Entry> read;
			std::size_t at = 8;
			for (std::uint32_t i = 0; i < count; ++i, at += kEntryBytes) {
				Entry e;
				e.kind = static_cast<Kind>(a_bytes[at]);
				e.seq = Get<std::uint32_t>(a_bytes, at + 4);
				e.target = Get<std::uint32_t>(a_bytes, at + 8);
				e.a = Get<float>(a_bytes, at + 12);
				e.b = Get<float>(a_bytes, at + 16);
				e.since = a_now;
				e.loaded = true;
				if (!LimitsOf(e.kind) || !e.target) {
					return false;
				}
				read.push_back(e);
			}
			for (const auto& e : read) {
				if (std::count_if(read.begin(), read.end(), [&](const Entry& o) { return o.kind == e.kind; }) >
					static_cast<std::ptrdiff_t>(MostSaved(e.kind))) {
					return false;
				}
			}
			_entries = std::move(read);
			_seq = 0;
			for (const auto& e : _entries) {
				_seq = std::max(_seq, e.seq);
			}
			return true;
		}

		// The form ids the save was written with, resolved against the load order of this
		// game: a_new[i] is the new id of the i-th entry of Snapshot() (0: the target no
		// longer exists, its entry goes). ALL ids change in ONE pass from the ids read, so
		// the new id of one entry is never taken for the old id of another. Returns false,
		// leaving the list as it was, when the sizes disagree.
		bool RemapAll(std::span<const std::uint32_t> a_new)
		{
			if (a_new.size() != _entries.size()) {
				return false;
			}
			for (std::size_t i = 0; i < _entries.size(); ++i) {
				_entries[i].target = a_new[i];
			}
			_entries.erase(std::remove_if(_entries.begin(), _entries.end(), [](const Entry& e) { return !e.target; }),
				_entries.end());
			// two saved ids that now name the same actor: the later delivery stays
			for (auto it = _entries.begin(); it != _entries.end();) {
				const auto self = it;
				const bool older = std::any_of(_entries.begin(), _entries.end(), [&](const Entry& o) {
					return &o != &*self && o.kind == self->kind && o.target == self->target && o.seq > self->seq;
				});
				it = older ? _entries.erase(it) : it + 1;
			}
			return true;
		}

	private:
		template <class T>
		static void Put(std::vector<std::byte>& a_out, std::size_t a_at, T a_value)
		{
			std::memcpy(a_out.data() + a_at, &a_value, sizeof(T));
		}
		template <class T>
		static T Get(std::span<const std::byte> a_in, std::size_t a_at)
		{
			T value;
			std::memcpy(&value, a_in.data() + a_at, sizeof(T));
			return value;
		}

		std::vector<Entry>::iterator Find(Kind a_kind, std::uint32_t a_target, std::uint32_t a_seq)
		{
			return std::find_if(_entries.begin(), _entries.end(),
				[&](const Entry& e) { return e.kind == a_kind && e.target == a_target && e.seq == a_seq; });
		}

		std::vector<Entry> _entries;
		std::uint32_t _seq{};
	};
}
