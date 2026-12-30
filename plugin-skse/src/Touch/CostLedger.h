#pragma once

// The magicka each gesture was charged, kept per gesture (the cast id the DLL hands out) so a refusal after
// the gesture returns what THAT cast cost, not what the spell costs now: fatigue and the peak of the
// Transcendence can change the cost while the gesture runs, and two gestures can be in the air at once.
// Standard library only.
#include <array>
#include <cstdint>
#include <mutex>

namespace LFW::Touch
{
	class CostLedger
	{
	public:
		static constexpr int kNone = -1;  // the id is unknown, already taken, or evicted

		// Records what the cast `a_id` was charged. A second note for the same id replaces the first.
		void Note(std::int32_t a_id, float a_cost)
		{
			if (a_id <= 0) {
				return;
			}
			std::scoped_lock guard(_lock);
			for (auto& slot : _slots) {
				if (slot.id == a_id) {
					slot.cost = a_cost;
					return;
				}
			}
			// a free slot, else the oldest note
			Slot* pick = nullptr;
			for (auto& slot : _slots) {
				if (slot.id == 0) {
					pick = &slot;
					break;
				}
				if (!pick || slot.order < pick->order) {
					pick = &slot;
				}
			}
			*pick = { a_id, a_cost, ++_order };
		}

		// What the cast was charged, once: the note is gone after this. Negative (kNone) when there is none.
		float Take(std::int32_t a_id)
		{
			std::scoped_lock guard(_lock);
			for (auto& slot : _slots) {
				if (slot.id == a_id && a_id > 0) {
					const float cost = slot.cost;
					slot = {};
					return cost;
				}
			}
			return static_cast<float>(kNone);
		}

		void Clear()
		{
			std::scoped_lock guard(_lock);
			_slots = {};
		}

		static CostLedger& Instance()
		{
			static CostLedger ledger;
			return ledger;
		}

	private:
		struct Slot
		{
			std::int32_t id{};
			float cost{};
			std::uint32_t order{};
		};
		std::array<Slot, 8> _slots{};
		std::uint32_t _order{};
		std::mutex _lock;
	};
}
