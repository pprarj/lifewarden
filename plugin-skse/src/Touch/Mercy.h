#pragma once

// Mercy of Arkay, engine-free: who may be the target, the recharge, and how often the on-screen
// line may speak. The spell does not exist at all (no charge, gesture, cost or recharge) unless
// the selected group member is alive, loaded, within range and bleeding out; the DLL asks this
// at the engine's own check of the cast, with facts it reads at that instant.
#include "Touch/Tuning.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace LFW::Touch
{
	inline constexpr float kMercyRange = 1100.f;
	inline constexpr float kMercyRecharge = 60.f;  // seconds, from the cure
	inline constexpr float kMercyArtEnd = 4.60f;   // the art on the ally ends this long after the cure
	inline constexpr float kMercyArtStart = -2.70f;  // and begins this long before it

	struct MercyFacts
	{
		bool hasTarget{};   // a selected member is known
		bool isPlayer{};    // the selected one is the player (never a target of this spell)
		bool dead{};
		bool loaded{};      // the target has a 3D model
		bool bleeding{};    // ActorState::IsBleedingOut
		float distance{};   // to the player; NaN when unknown
	};

	enum class MercyVerdict : std::uint8_t
	{
		Ok,
		NoTarget,
		NotDowned,
		Dead,
		OutOfRange,
		Recharging
	};

	// The target rule, then the recharge. a_remaining: seconds of recharge left (0: none).
	inline MercyVerdict MercyJudge(const MercyFacts& a_f, float a_remaining)
	{
		if (!a_f.hasTarget || a_f.isPlayer) {
			return MercyVerdict::NoTarget;
		}
		if (a_f.dead) {
			return MercyVerdict::Dead;
		}
		if (!a_f.loaded || !std::isfinite(a_f.distance) || a_f.distance > Tuning::Reach()) {
			return MercyVerdict::OutOfRange;
		}
		if (!a_f.bleeding) {
			return MercyVerdict::NotDowned;
		}
		return a_remaining > 0.f ? MercyVerdict::Recharging : MercyVerdict::Ok;
	}

	inline const char* MercyMessage(MercyVerdict a_v)
	{
		switch (a_v) {
		case MercyVerdict::NoTarget: return "Mercy of Arkay: select a fallen ally.";
		case MercyVerdict::NotDowned: return "Mercy of Arkay: that ally is not fallen.";
		case MercyVerdict::Dead: return "Mercy of Arkay: that ally is beyond help.";
		case MercyVerdict::OutOfRange: return "Mercy of Arkay: that ally is too far.";
		case MercyVerdict::Recharging: return "Mercy of Arkay: not ready yet.";
		default: return "";
		}
	}

	// The line the player reads. The recharge says how many seconds are left: the engine's cast pose and the bar
	// show nothing of it, and "not ready yet" alone sent the player to try again at once.
	inline std::string MercyNotice(MercyVerdict a_v, float a_remaining)
	{
		if (a_v == MercyVerdict::Recharging) {
			const int left = std::max(1, static_cast<int>(std::ceil(a_remaining)));
			return "Mercy of Arkay: ready in " + std::to_string(left) + " s.";
		}
		return MercyMessage(a_v);
	}

	// The engine asks the check of the cast for more than a cast: the list of spells, the open menu, a power. Only a
	// hand that holds the spell with its own button down is an attempt of the player, and only that one may speak, wake
	// the pose clock or refuse a pose.
	constexpr bool RealHandAttempt(bool a_handSource, bool a_inThatHand, bool a_buttonDown)
	{
		return a_handSource && a_inThatHand && a_buttonDown;
	}

	// The recharge runs on the game clock of the caller (it stands still with the game) and
	// starts at the cure. It is saved as the time left, since the clock restarts at every boot.
	class MercyRecharge
	{
	public:
		void Start(double a_now) { _until = a_now + Tuning::MercyRecharge(); }
		void Clear() { _until = 0.; }
		float Remaining(double a_now) const
		{
			return _until > a_now ? static_cast<float>(_until - a_now) : 0.f;
		}
		// The value of the talent arrived and is shorter than what was saved: the wait ends there, not only the reading.
		void Cut(double a_now, float a_limit)
		{
			if (_until > a_now + a_limit) {
				_until = a_now + a_limit;
			}
		}
		bool Active(double a_now) const { return Remaining(a_now) > 0.f; }
		// What goes in the save; what a load puts back (anything not a finite 0..recharge is dropped).
		float ToSave(double a_now) const { return Remaining(a_now); }
		// A save may hold up to 60 s whatever the talent says; the reading cuts it to the value of the talent.
		void FromSave(float a_remaining, double a_now)
		{
			_until = (std::isfinite(a_remaining) && a_remaining > 0.f && a_remaining <= kMercyRecharge) ? a_now + a_remaining : 0.;
		}

	private:
		double _until{};
	};

	// The line on the screen speaks once per attempt: the engine asks the same question again and again
	// while the button is held. The gate remembers the last QUESTION, not the last line: a held button
	// gives one line, and letting go for more than a_gap seconds frees the next one.
	class NoticeGate
	{
	public:
		explicit NoticeGate(double a_gap = 1.2) : _gap(a_gap) {}
		bool Allow(double a_now)
		{
			const bool quiet = !_has || a_now - _last >= _gap;
			_has = true;
			_last = a_now;
			return quiet;
		}

	private:
		double _gap, _last{};
		bool _has{};
	};

	// The art on the ally: where it is in its own time, measured from the cure (negative before).
	inline bool MercyArtLive(float a_age) { return a_age >= kMercyArtStart && a_age < kMercyArtEnd; }
}
