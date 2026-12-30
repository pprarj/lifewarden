#pragma once

// Mara's Touch, engine-free: the clock of the gesture and the rule of one
// cast at a time. The clock belongs to the DLL and does not depend on the
// pose: the cure instant is reported whether or not the body is still posed.
#include <algorithm>
#include <cstdint>
#include <vector>

namespace LFW::Touch
{
	// The quick gesture, shared by both sexes.
	inline constexpr float kCure = 1.40f;
	inline constexpr float kEnd = 2.75f;
	// The bank holds the full interpretation; the quick one plays it faster
	// until the cure and slower after it.
	inline constexpr float kFullCureFemale = 3.10f;
	inline constexpr float kFullCureMale = 2.92f;
	inline constexpr float kRecoveryRate = 1.28f;

	inline float Ease(float a_t)
	{
		a_t = a_t < 0.f ? 0.f : (a_t > 1.f ? 1.f : a_t);
		return a_t * a_t * (3 - 2 * a_t);
	}

	// One row per spell: when the cure is due, when the gesture ends, how the
	// clock of the gesture maps to the bank, how the pose fades in and out, and
	// which global function of which script is told at the cure instant. The
	// gesture before the cure is the same for both sexes unless the two beats
	// differ (Mercy of Arkay).
	enum class Gesture : std::uint8_t
	{
		MarasTouch,
		Renewal,
		Aegis,
		Mercy,
		ChainSelf,  // Kynareth's Thread on oneself: the first impact falls on the player at 1.60 s
		ChainAlly,  // Kynareth's Thread on an ally: the arc flies 14 frames more, the first impact at 2.03 s
		Blessing,   // Mara's Blessing: the circle; the cure is the bank's own beat (3.10 s female, 2.92 s male)
		Count
	};

	struct Row
	{
		const char* name;
		float beatFemale, beatMale;  // cure instant, seconds from the start
		float end;                   // the gesture is over
		float bankBeatFemale, bankBeatMale;  // time in the bank at the beat
		float recoveryRate;          // bank seconds per gesture second after the beat
		float poseIn, poseOut;       // fade of the pose, seconds
		bool walks;                  // the pose survives walking (otherwise it asks for standing still)
		const char* script;          // global function called at the beat: script.function(id, asked)
		const char* function;
		float bankDelay{};           // the bank starts this many seconds into the gesture (0: at once)
	};

	// Mara's Touch: the quick gesture plays the full interpretation faster until the
	// cure and slower after it.
	inline constexpr Row kMaraRow{ "MarasTouch", kCure, kCure, kEnd, kFullCureFemale, kFullCureMale, kRecoveryRate,
		.105f, .23f, false, "LFW_Mara", "OnBeat" };
	// Renewal: the bank plays at its own speed; 15 frames in, 22 out at 60 Hz.
	inline constexpr Row kRenewalRow{ "Renewal", .90f, .90f, 1.60f, .90f, .90f, 1.0f, 15.f / 60.f, 22.f / 60.f, true,
		"LFW_Renewal", "OnBeat" };

	// Aegis of Stendarr: applies at 2.00 s; the bank starts at 22 frames (0.367 s), comes in over
	// 14 frames and goes out over the last 23, and the pose is over at 142 frames (2.367 s).
	inline constexpr Row kAegisRow{ "Aegis", 2.00f, 2.00f, 142.f / 60.f, 2.00f, 2.00f, 1.0f, 14.f / 60.f, 23.f / 60.f, true,
		"LFW_Aegis", "OnBeat", 22.f / 60.f };

	// Mercy of Arkay: the bank is the full interpretation (the same two tracks as Mara's Touch) played
	// at its own speed, so the cure is at the bank's own beat (3.10 s female, 2.92 s male) and the
	// pose is over at 4.50 s. The body must stand still.
	inline constexpr Row kMercyRow{ "Mercy", 3.10f, 2.92f, 4.50f, 3.10f, 2.92f, 1.0f, .19f, .23f, false,
		"LFW_Mercy", "OnBeat" };

	// Kynareth's Thread: the bank is read at its own speed (30 Hz). The pose comes in over 0.34 s and goes
	// out from 2.38 s to 3.03 s; the player walks. The first impact is the cure instant of the row; the
	// jumps after it belong to the chain (Touch/Chain.h), not to the gesture.
	inline constexpr Row kChainSelfRow{ "ChainSelf", 48.f / 30.f, 48.f / 30.f, 3.03f, 48.f / 30.f, 48.f / 30.f, 1.0f,
		.34f, 3.03f - 2.38f, true, "LFW_Thread", "OnBeat" };
	inline constexpr Row kChainAllyRow{ "ChainAlly", 61.f / 30.f, 61.f / 30.f, 3.03f, 61.f / 30.f, 61.f / 30.f, 1.0f,
		.34f, 3.03f - 2.38f, true, "LFW_Thread", "OnBeat" };

	// Mara's Blessing: the same two tracks and the same numbers as Mercy of Arkay (the bank shared with
	// Mara's Touch, played at its own speed). The body must stand still; the circle outlives the gesture.
	inline constexpr Row kBlessingRow{ "Blessing", 3.10f, 2.92f, 4.50f, 3.10f, 2.92f, 1.0f, .19f, .23f, false,
		"", "" };  // no script call at the beat: the DLL picks the allies and calls LFW_Blessing itself

	// One case per gesture and no default: a gesture added to the enum and forgotten in a switch like this
	// one is a compile error (C4062 is turned into one for this target: MSVC's /W4 does not report it), not
	// a spell that silently plays as Mara's Touch.
	inline constexpr const Row& RowOf(Gesture a_gesture)
	{
		switch (a_gesture) {
		case Gesture::MarasTouch:
			return kMaraRow;
		case Gesture::Renewal:
			return kRenewalRow;
		case Gesture::Aegis:
			return kAegisRow;
		case Gesture::Mercy:
			return kMercyRow;
		case Gesture::ChainSelf:
			return kChainSelfRow;
		case Gesture::ChainAlly:
			return kChainAllyRow;
		case Gesture::Blessing:
			return kBlessingRow;
		case Gesture::Count:
			break;
		}
		return kMaraRow;  // Count is not a gesture
	}

	inline float BeatOf(const Row& a_row, bool a_female) { return a_female ? a_row.beatFemale : a_row.beatMale; }

	// Time in the bank for a time t on the gesture of a row.
	inline float BankTime(float a_t, bool a_female, const Row& a_row)
	{
		if (a_row.bankDelay > 0.f) {
			return a_t > a_row.bankDelay ? (a_t - a_row.bankDelay) * a_row.recoveryRate : 0.f;
		}
		const float beat = BeatOf(a_row, a_female);
		const float full = a_female ? a_row.bankBeatFemale : a_row.bankBeatMale;
		const float age = a_t - beat;
		return age < 0.f ? a_t * full / beat : full + age * a_row.recoveryRate;
	}

	// How much of the pose is applied: in over poseIn, out over the last poseOut seconds.
	inline float PoseWeight(float a_t, const Row& a_row)
	{
		return Ease((a_t - a_row.bankDelay) / a_row.poseIn) * Ease((a_row.end - a_t) / a_row.poseOut);
	}

	// Time in the bank for a time t on the quick gesture.
	inline float BankTime(float a_t, bool a_female) { return BankTime(a_t, a_female, kMaraRow); }

	// How much of the pose is applied: in over 0.105 s, out over the last 0.23 s.
	inline float PoseWeight(float a_t) { return PoseWeight(a_t, kMaraRow); }

	// Strength of the hand light, from the bank time and the time since the cure.
	inline float Charge(float a_bank, float a_age)
	{
		return Ease((a_bank - .21f) / .73f) *
		       (.41f + .53f * Ease((a_bank - 1.27f) / .87f) + .35f * Ease((a_bank - 2.49f) / .4f)) *
		       (1 - Ease(a_age / .32f));
	}

	struct Event
	{
		enum class Kind
		{
			Beat,  // the cure instant: the script delivers the cure
			Ended  // the session is over (full time, or cut by a new cast)
		};
		Kind kind;
		std::uint32_t id;
		Gesture gesture{ Gesture::MarasTouch };
	};

	// One cast at a time. Times are in seconds of a clock the caller owns
	// (game time: it stands still while the game is paused).
	class Launcher
	{
	public:
		// Returns the id of the new cast, or 0 when refused (Wait > 0). A gesture that holds the body (the pose is still on)
		// is not cut: a new cast enters from its exit (end minus the fade-out of the pose), and never before its cure. A
		// gesture the player broke (the body is free: walked, changed weapon, changed camera) holds nobody: from its cure on a
		// new cast cuts the recovery, and the running one still owes (and gets) its Beat. This is for every pair of spells.
		std::uint32_t Start(double a_now, Gesture a_gesture = Gesture::MarasTouch, bool a_female = false)
		{
			if (_active) {
				if (Wait(a_now) > 0.f) {
					return 0;
				}
				if (!_beatSent) {
					_events.push_back({ Event::Kind::Beat, _id, _gesture });
				}
				_events.push_back({ Event::Kind::Ended, _id, _gesture });
				_active = false;
			}
			const auto& row = RowOf(a_gesture);
			_id = ++_last;
			_start = a_now;
			_gesture = a_gesture;
			_beat = BeatOf(row, a_female);
			_end = row.end;
			_out = row.poseOut;
			_beatSent = false;
			_pose = true;
			_active = true;
			return _id;
		}

		void Tick(double a_now)
		{
			if (!_active) {
				return;
			}
			const auto t = static_cast<float>(a_now - _start);
			if (!_beatSent && t >= _beat) {
				_beatSent = true;
				_events.push_back({ Event::Kind::Beat, _id, _gesture });
			}
			if (t >= _end) {
				_events.push_back({ Event::Kind::Ended, _id, _gesture });
				_active = false;
			}
		}

		// Cancels one cast (id 0: whatever runs) with no Beat: death, load, new
		// game and the script's own cancel. Returns whether something ended.
		bool Cancel(std::uint32_t a_id)
		{
			if (!_active || (a_id != 0 && a_id != _id)) {
				return false;
			}
			_active = false;
			return true;
		}

		// The body is free (walked, changed camera, ...). The clock goes on.
		bool ReleasePose()
		{
			const bool was = _active && _pose;
			_pose = false;
			return was;
		}

		std::vector<Event> Drain()
		{
			std::vector<Event> out;
			out.swap(_events);
			return out;
		}

		// Seconds until a new cast would be accepted (0: now). The body held by the gesture asks for the exit of it; a body the
		// player freed asks for the cure only.
		float Wait(double a_now) const
		{
			if (!_active) {
				return 0.f;
			}
			const auto t = static_cast<float>(a_now - _start);
			const float gate = _pose ? std::max(_end - _out, _beat) : _beat;
			return t >= gate ? 0.f : gate - t;
		}

		bool Active() const { return _active; }
		bool PoseHeld() const { return _active && _pose; }
		std::uint32_t Id() const { return _active ? _id : 0; }
		Gesture Running() const { return _gesture; }
		float Elapsed(double a_now) const { return _active ? static_cast<float>(a_now - _start) : 0.f; }

	private:
		std::vector<Event> _events;
		double _start{};
		float _beat{ kCure }, _end{ kEnd }, _out{};
		std::uint32_t _id{}, _last{};
		Gesture _gesture{ Gesture::MarasTouch };
		bool _active{}, _beatSent{}, _pose{};
	};

	// The clock and the sleep decision, derived from the launcher state. The
	// caller keeps launcher and pacer under ONE lock, so a Start can never fall
	// between "nothing is active" and "go to sleep".
	class Pacer
	{
	public:
		// True while the timer must keep ticking: a cast runs, its presentation
		// still has to be torn down, or an effect still lives on a target.
		bool Awake(const Launcher& a_launcher) const { return a_launcher.Active() || _presenting; }

		// Start a cast; a pacer that was asleep restarts its real-time reference.
		std::uint32_t Start(Launcher& a_launcher, double a_real, Gesture a_gesture = Gesture::MarasTouch,
			bool a_female = false)
		{
			if (!Awake(a_launcher)) {
				_lastReal = a_real;
			}
			return a_launcher.Start(_game, a_gesture, a_female);
		}

		// One tick of the timer. a_real: steady clock seconds. A paused game
		// does not advance the cast clock.
		void Advance(double a_real, bool a_paused)
		{
			double dt = a_real - _lastReal;
			dt = dt < 0 ? 0 : (dt > .1 ? .1 : dt);
			_lastReal = a_real;
			if (!a_paused) {
				_game += dt;
			}
		}

		void SetPresenting(bool a_presenting) { _presenting = a_presenting; }
		double Game() const { return _game; }

	private:
		double _game{}, _lastReal{};
		bool _presenting{};
	};
}
