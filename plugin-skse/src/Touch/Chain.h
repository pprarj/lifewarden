#pragma once

// Kynareth's Thread, engine-free: the rule of the chain (who is hit next), the schedule of the
// hits and the magnitude of each. The DLL counts the time and chooses; the script only delivers
// (it is told each hit through a global function). Nothing here includes the game headers, so
// the whole rule is tested on the host.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace LFW::Touch::Chain
{
	// The first impact, in seconds from the start of the gesture: the arc takes 14 frames of flight
	// to an ally (61 frames at 30 Hz), the cure on oneself falls at frame 48.
	inline constexpr float kBeatSelf = 48.f / 30.f;
	inline constexpr float kBeatAlly = 61.f / 30.f;
	// Seconds from one impact to the next.
	inline constexpr float kHopInterval = .5f;
	// The art of an impact lasts this long after it.
	inline constexpr float kImpactTail = 2.2f;
	// The arc between two targets is shown for this fraction of its own time (1.875 of its length).
	inline constexpr float kArcEnd = 1.875f;
	// A hard ceiling on the jumps a script can ask for (the art holds four arcs and four impacts).
	inline constexpr int kMaxJumps = 3;

	// The parameters of one cast. The talent tree changes them.
	struct Params
	{
		float magnitude{ 60.f };  // the magnitude of the first hit, from the record of the cure
		float radius{ 600.f };    // from the last target cured to the next
		int jumps{ 2 };           // hits after the first one
		float loss{ .75f };       // each jump keeps this fraction of the one before
	};

	constexpr float BeatOf(bool a_aimed) { return a_aimed ? kBeatAlly : kBeatSelf; }

	// The magnitude of hit n (n = 0 is the first target), not rounded: the native takes it as it comes.
	inline float HopMagnitude(const Params& a_params, int a_hop)
	{
		return a_params.magnitude * std::pow(a_params.loss, static_cast<float>(a_hop));
	}

	// Seconds from the start of the gesture to the impact n.
	constexpr float HitTime(bool a_aimed, int a_hop) { return BeatOf(a_aimed) + kHopInterval * static_cast<float>(a_hop); }

	// One ally the chain may reach, as the DLL read it at the moment of the choice.
	struct Candidate
	{
		std::uint32_t id{};
		float ratio{ 1.f };    // health over maximum health, 0 to 1
		float distance{};      // from the last target cured
		bool valid{};          // alive and with a 3D model
	};

	// Who is hit next: among the valid ones inside the radius, not cured yet and not at full health,
	// the one with the lowest ratio; a tie goes to the nearest. Returns the index, or -1 when nobody.
	inline int PickNext(const std::vector<Candidate>& a_candidates, const std::vector<std::uint32_t>& a_cured, float a_radius)
	{
		int best = -1;
		for (std::size_t i = 0; i < a_candidates.size(); ++i) {
			const auto& c = a_candidates[i];
			if (!c.valid || c.distance > a_radius || c.ratio >= 1.f ||
				std::find(a_cured.begin(), a_cured.end(), c.id) != a_cured.end()) {
				continue;
			}
			if (best < 0 || c.ratio < a_candidates[static_cast<std::size_t>(best)].ratio ||
				(c.ratio == a_candidates[static_cast<std::size_t>(best)].ratio &&
					c.distance < a_candidates[static_cast<std::size_t>(best)].distance)) {
				best = static_cast<int>(i);
			}
		}
		return best;
	}

	// What the run reports to the DLL, in order.
	struct Step
	{
		enum class Kind
		{
			Hit,     // the impact n on the target: the DLL tells the script to deliver the cure
			Lost,    // the target of the impact n was gone at the impact: no cure, the chain goes on
			Chosen,  // the target of the impact n+1 was picked as the arc to it leaves
			Ended    // nobody left to reach: the chain stops (the art of the impacts finishes alone)
		};
		Kind kind{};
		int hop{};
		std::uint32_t target{};
		float magnitude{};
		bool fell{};  // a Hit of the first impact that fell on the player because the asked ally was gone
	};

	// The ports the run uses to ask the game, so the host test can answer for it.
	struct Ports
	{
		virtual ~Ports() = default;
		// The allies as the quadro lists them plus the player, measured from a_from (0: the player).
		virtual std::vector<Candidate> Candidates(std::uint32_t a_from) = 0;
		// Alive and loaded at this instant.
		virtual bool Valid(std::uint32_t a_id) = 0;
	};

	// One chain. Times are in seconds of the clock the caller owns (game time). The impacts count
	// from the START of the gesture, never from when the script answered.
	class Run
	{
	public:
		// a_player: who receives the first impact when the target asked for is gone before it (0: nobody).
		void Begin(std::uint32_t a_castId, double a_start, bool a_aimed, const Params& a_params, std::uint32_t a_first,
			std::uint32_t a_player = 0)
		{
			_player = a_player;
			_params = a_params;
			_params.jumps = std::clamp(_params.jumps, 0, kMaxJumps);
			_id = a_castId;
			_start = a_start;
			_aimed = a_aimed;
			_next = 0;
			_cured.clear();
			_last = 0;
			_targets.assign(1, a_first);
			_active = true;
			_end = -1.0;
		}

		// The steps due at a_now. The run ends one tail after its last impact.
		std::vector<Step> Advance(double a_now, Ports& a_ports)
		{
			std::vector<Step> out;
			while (_active && _next <= _params.jumps && a_now - _start >= HitTime(_aimed, _next)) {
				const int n = _next++;
				auto target = _targets[static_cast<std::size_t>(n)];
				bool fell = false;
				if (n == 0 && !a_ports.Valid(target) && _player != 0 && _player != target && a_ports.Valid(_player)) {
					// The ally was lost before the first impact: the cure falls on the player, at full magnitude,
					// and the chain goes on from there.
					target = _player;
					_targets[0] = _player;
					fell = true;
				}
				if (a_ports.Valid(target)) {
					out.push_back({ Step::Kind::Hit, n, target, HopMagnitude(_params, n), fell });
					_cured.push_back(target);
					_last = target;
				} else {
					out.push_back({ Step::Kind::Lost, n, target, 0.f });
				}
				if (n >= _params.jumps) {
					_end = _start + HitTime(_aimed, n) + kImpactTail;
					break;
				}
				const auto candidates = a_ports.Candidates(_last);
				const int pick = PickNext(candidates, _cured, _params.radius);
				if (pick < 0) {
					out.push_back({ Step::Kind::Ended, n, 0, 0.f });
					_end = _start + HitTime(_aimed, n) + kImpactTail;
					_next = _params.jumps + 1;
					break;
				}
				const auto id = candidates[static_cast<std::size_t>(pick)].id;
				_targets.push_back(id);
				out.push_back({ Step::Kind::Chosen, n + 1, id, 0.f });
			}
			if (_active && _end >= 0 && a_now >= _end) {
				_active = false;
			}
			return out;
		}

		// A new cast cuts the art of the old one, never a cure: every impact already left.
		void Stop() { _active = false; }

		bool Active() const { return _active; }
		std::uint32_t Id() const { return _id; }
		double Start() const { return _start; }
		bool Aimed() const { return _aimed; }
		const Params& Parameters() const { return _params; }
		// The targets chosen so far, in the order of the impacts.
		const std::vector<std::uint32_t>& Targets() const { return _targets; }
		// How many impacts have been handled (hits or losses).
		int Handled() const { return _next; }

	private:
		Params _params;
		std::uint32_t _id{}, _last{}, _player{};
		double _start{}, _end{ -1.0 };
		bool _aimed{}, _active{};
		int _next{};
		std::vector<std::uint32_t> _cured, _targets;
	};

	// The directed target of each gesture, by cast: the cast that starts next must never change the target
	// of one that is still owed its first impact. Written when the gesture starts, taken at its first impact.
	class AskedBook
	{
	public:
		void Remember(std::uint32_t a_id, std::uint32_t a_target)
		{
			Forget(a_id);
			_items.push_back({ a_id, a_target });
			if (_items.size() > 8) {
				_items.erase(_items.begin());
			}
		}
		// The target asked for by that cast (0: none), and forgets it.
		std::uint32_t Take(std::uint32_t a_id)
		{
			for (auto it = _items.begin(); it != _items.end(); ++it) {
				if (it->first == a_id) {
					const auto target = it->second;
					_items.erase(it);
					return target;
				}
			}
			return 0;
		}
		std::uint32_t Peek(std::uint32_t a_id) const
		{
			for (const auto& item : _items) {
				if (item.first == a_id) {
					return item.second;
				}
			}
			return 0;
		}
		void Forget(std::uint32_t a_id) { Take(a_id); }
		void Clear() { _items.clear(); }

	private:
		std::vector<std::pair<std::uint32_t, std::uint32_t>> _items;
	};

	// How long a cast whose script never answered a hop stays open after its last impact, and the
	// longest a cast lives at all.
	inline constexpr double kAnswerGrace = 3.0;
	inline constexpr double kScriptSilent = 6.5;
	inline constexpr double kHardEnd = 12.0;

	// May a cast be closed now? The cure is owed until the script has answered every impact that was
	// sent (a slow script answers long after the run ended); a script that never answers is waited for
	// a_grace seconds after the run ended, and never past kHardEnd.
	inline bool CanClose(bool a_adopted, bool a_runActive, int a_sent, int a_answered, double a_age, double a_sinceRunEnd)
	{
		if (a_age > kHardEnd) {
			return true;
		}
		if (!a_adopted) {
			return a_age > kScriptSilent;
		}
		if (a_runActive) {
			return false;
		}
		return a_answered >= a_sent || a_sinceRunEnd >= kAnswerGrace;
	}

	// One chain cast as the game thread keeps it: its run, its group and what its art already did.
	struct Cast
	{
		std::uint32_t id{};
		bool aimed{}, adopted{}, art{ true }, sent{};
		int hops{};          // impacts sent to the script
		double ended{ -1. };  // when its run ended (negative: it has not)
		double start{};
		std::uint32_t asked{};
		std::vector<std::uint32_t> members;
		std::array<bool, 4> departed{}, sounded{}, landed{};
		Run run;
	};

	// The casts that still owe something. Each runs by itself, with its own target and its own times; only the
	// newest one has art (a new cast cuts the art of the old ones, never a cure).
	class Roster
	{
	public:
		Cast& Open(std::uint32_t a_id, double a_start, bool a_aimed, std::uint32_t a_asked)
		{
			// The art belongs to the newest cast by START: one that opens late (a long stall) and is older
			// than a cast already open does not take it, and does not take it from the newer one.
			bool newest = true;
			for (const auto& c : _casts) {
				if (c.start > a_start) {
					newest = false;
				}
			}
			if (newest) {
				for (auto& c : _casts) {
					c.art = false;
				}
			}
			Cast c;
			c.art = newest;
			c.id = a_id;
			c.start = a_start;
			c.aimed = a_aimed;
			c.asked = a_asked;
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
		// The script's answer: starts the run of that cast, whatever came after it. False when it is not an open one.
		bool Adopt(std::uint32_t a_id, const Params& a_params, std::uint32_t a_first, std::uint32_t a_player,
			std::vector<std::uint32_t> a_members)
		{
			auto* c = Find(a_id);
			if (!c || c->adopted) {
				return false;
			}
			c->run.Begin(a_id, c->start, c->aimed, a_params, a_first, a_player);
			c->members = std::move(a_members);
			c->adopted = true;
			return true;
		}
		void Remove(std::uint32_t a_id)
		{
			_casts.erase(std::remove_if(_casts.begin(), _casts.end(), [a_id](const Cast& c) { return c.id == a_id; }),
				_casts.end());
		}
		std::deque<Cast>& All() { return _casts; }
		bool Empty() const { return _casts.empty(); }
		void Clear() { _casts.clear(); }

	private:
		std::deque<Cast> _casts;  // references to a cast stay valid when another opens
	};
}
