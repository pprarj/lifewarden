#pragma once

// The downed-ally rule, engine-free: a group member who is bleeding out is raised only by Mercy of Arkay.
// Every other effect that gives life to that member is held at magnitude zero, whoever its author is (this mod, the
// game, another mod). The DLL gathers the facts and the vtable hooks apply the verdict; the rule is here and is
// tested on the host.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace LFW::Touch::Downed
{
	// What is known about the actor that is about to receive life.
	struct Facts
	{
		bool inGroup{};     // member of the Shieldmates group (never the player)
		bool isPlayer{};
		bool downed{};      // bleeding out (essential down or bleedout)
		bool dead{};
		bool fromMercy{};   // the gain comes from the delivery spell of Mercy of Arkay
	};

	// Whose life gain is ignored: a downed, living group member, unless it comes from Mercy of Arkay.
	constexpr bool Blocks(const Facts& a_who)
	{
		return a_who.inGroup && !a_who.isPlayer && a_who.downed && !a_who.dead && !a_who.fromMercy;
	}

	// An ally who is bleeding out does not receive our cures (Touch, Renewal, Aegis, Thread, Blessing, Embrace):
	// the cast goes to the player or leaves the choice. Mercy of Arkay is the one exception, kept by its caller.
	constexpr bool CanReceiveOurCure(bool a_downed) { return !a_downed; }

	// Where in the life of an effect the engine called: its start, its queued start, or an update.
	enum class Point { Start, QueuedStart, Update };

	// What is known about a value-modifier effect at one of those three calls.
	struct EffectFacts
	{
		bool lifeAttribute{};  // its attribute (the second one, for a dual effect) is life
		bool detrimental{};    // the base effect carries the detrimental flag
		bool recover{};        // the engine undoes it at its end (a fortify)
		float magnitude{};
	};

	// An effect that gives life: life attribute, not detrimental, magnitude above zero. A damage never qualifies.
	constexpr bool GivesLife(const EffectFacts& a_fx)
	{
		return a_fx.lifeAttribute && !a_fx.detrimental && a_fx.magnitude > 0.f;
	}

	// What to do with the magnitude of the effect for this call.
	enum class Hold
	{
		Leave,           // touch nothing
		ZeroDuringCall,  // magnitude 0 while the original runs, the old value back on the way out
		ZeroForGood      // a fortify that starts on a downed member: 0 until the effect ends, so its end undoes nothing
	};

	constexpr Hold Decide(const EffectFacts& a_fx, const Facts& a_who, Point a_at)
	{
		if (!GivesLife(a_fx) || !Blocks(a_who)) {
			return Hold::Leave;
		}
		if (a_fx.recover) {
			// An effect that was already valid before the fall is not touched (its update).
			return a_at == Point::Update ? Hold::Leave : Hold::ZeroForGood;
		}
		return Hold::ZeroDuringCall;
	}

	// Applies a Hold to the magnitude slot of an effect. The old value comes back when the object goes out of scope,
	// also when the call throws.
	class MagnitudeHold
	{
	public:
		MagnitudeHold(float& a_slot, Hold a_hold) : slot(a_hold == Hold::Leave ? nullptr : &a_slot), saved(a_slot)
		{
			if (a_hold != Hold::Leave) {
				a_slot = 0.f;
			}
			if (a_hold != Hold::ZeroDuringCall) {
				slot = nullptr;  // nothing to give back
			}
		}
		MagnitudeHold(const MagnitudeHold&) = delete;
		MagnitudeHold& operator=(const MagnitudeHold&) = delete;
		~MagnitudeHold()
		{
			if (slot) {
				*slot = saved;
			}
		}

	private:
		float* slot;
		float  saved;
	};

	// A copy of the group the DLL keeps, so the hot path never asks Papyrus.
	class Group
	{
	public:
		// Returns true when the set of ids is not the one held before (the caller logs the change).
		bool Replace(std::vector<std::uint32_t> a_ids)
		{
			std::sort(a_ids.begin(), a_ids.end());
			a_ids.erase(std::unique(a_ids.begin(), a_ids.end()), a_ids.end());
			std::scoped_lock guard(lock);
			const bool changed = ids != a_ids;
			ids = std::move(a_ids);
			return changed;
		}

		std::vector<std::uint32_t> Snapshot() const
		{
			std::scoped_lock guard(lock);
			return ids;
		}

		bool Contains(std::uint32_t a_id) const
		{
			std::scoped_lock guard(lock);
			return std::binary_search(ids.begin(), ids.end(), a_id);
		}

		bool Empty() const
		{
			std::scoped_lock guard(lock);
			return ids.empty();
		}

		void Clear()
		{
			std::scoped_lock guard(lock);
			ids.clear();
		}

	private:
		mutable std::mutex lock;
		std::vector<std::uint32_t> ids;
	};
}
