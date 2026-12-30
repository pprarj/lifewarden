#pragma once

#include <cctype>
#include <string>

// The numbers the talents of the oath and cure branches change in the DLL, as the talent script last wrote them. The
// script sends the final value of each (never a sum), the DLL does not ask the Lodestone, and a load puts every value
// back to the one of the plugin before the first reading. Engine-free, tested on the host.

#include <algorithm>
#include <atomic>
#include <string_view>

namespace LFW::Touch::Tuning
{
	inline constexpr float kReachBase = 1100.f;      // how far the cures reach the selected ally
	inline constexpr float kReachFar = 1375.f;       // far_reach: 25% more
	inline constexpr float kMercyRechargeBase = 60.f;
	inline constexpr float kMercyRechargeMin = 30.f;
	inline constexpr int kRenewalBase = 3;           // allies at once under Renewal
	inline constexpr int kRenewalMax = 5;            // the most any save may hold
	inline constexpr float kEmbraceBase = .5f;       // the part of the life Shadow Embrace takes that comes back
	inline constexpr float kEmbraceMax = .7f;
	inline constexpr float kSiphonShare = .15f;      // the part of what a Blade takes that heals (Siphon)
	inline constexpr int kShieldBase = 1;            // Aegis of Stendarr at once
	inline constexpr int kShieldMax = 2;             // the most any save may hold

	struct State
	{
		std::atomic<float> reach{ kReachBase };
		std::atomic<float> mercy{ kMercyRechargeBase };
		std::atomic<int> renewal{ kRenewalBase };
		std::atomic<int> withers{ 1 };       // Wither effects at once on one enemy: 2 with the Tormentor
		std::atomic<bool> graveTithe{ false };
		std::atomic<bool> spreadingRot{ false };
		std::atomic<float> embrace{ kEmbraceBase };
		std::atomic<float> siphon{ 0.f };
		std::atomic<bool> oath{ false };
		std::atomic<int> shields{ kShieldBase };
		std::atomic<bool> turn{ true };      // the caster turns toward the ally (menu option, on by default)
	};

	inline State& Now()
	{
		static State s;
		return s;
	}

	inline void Reset()
	{
		auto& s = Now();
		s.reach = kReachBase;
		s.mercy = kMercyRechargeBase;
		s.renewal = kRenewalBase;
		s.withers = 1;
		s.graveTithe = false;
		s.spreadingRot = false;
		s.embrace = kEmbraceBase;
		s.siphon = 0.f;
		s.oath = false;
		s.shields = kShieldBase;
		s.turn = true;
	}

	inline float Reach() { return Now().reach.load(); }
	inline float MercyRecharge() { return Now().mercy.load(); }
	inline int RenewalTargets() { return Now().renewal.load(); }
	inline int WitherMax() { return Now().withers.load(); }
	inline bool GraveTithe() { return Now().graveTithe.load(); }
	inline bool SpreadingRot() { return Now().spreadingRot.load(); }
	inline float EmbraceShare() { return Now().embrace.load(); }
	inline float SiphonShare() { return Now().siphon.load(); }
	inline bool OathOfShadow() { return Now().oath.load(); }
	inline int ShieldTargets() { return Now().shields.load(); }
	inline bool TurnToTarget() { return Now().turn.load(); }

	// One value by key, clamped to what the talent can give; false for a key nobody knows.
	// The keys carry a prefix that is nobody's screen text: Papyrus keeps one casing per string, so a bare "renewal" turned the
	// name of the spell in the MCM into lowercase.
	// The key is compared without regard to case: Papyrus keeps the case of the name it was written with.
	inline bool Set(std::string_view a_name, float a_value)
	{
		std::string a_key(a_name);
		for (char& c : a_key) {
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		auto& s = Now();
		if (a_key == "lfw_t_reach") {
			s.reach = std::clamp(a_value, kReachBase, kReachFar);
		} else if (a_key == "lfw_t_mercy") {
			s.mercy = std::clamp(a_value, kMercyRechargeMin, kMercyRechargeBase);
		} else if (a_key == "lfw_t_renewal") {
			s.renewal = std::clamp(static_cast<int>(a_value + .5f), kRenewalBase, kRenewalMax);
		} else if (a_key == "lfw_t_tormentor") {
			s.withers = a_value >= 1.f ? 2 : 1;
		} else if (a_key == "lfw_t_grave") {
			s.graveTithe = a_value >= 1.f;
		} else if (a_key == "lfw_t_rot") {
			s.spreadingRot = a_value >= 1.f;
		} else if (a_key == "lfw_t_embrace") {
			s.embrace = std::clamp(a_value, kEmbraceBase, kEmbraceMax);
		} else if (a_key == "lfw_t_siphon") {
			s.siphon = a_value >= 1.f ? kSiphonShare : 0.f;
		} else if (a_key == "lfw_t_oath") {
			s.oath = a_value >= 1.f;
		} else if (a_key == "lfw_t_shield") {
			s.shields = std::clamp(static_cast<int>(a_value + .5f), kShieldBase, kShieldMax);
		} else if (a_key == "lfw_o_turn") {
			s.turn = a_value >= 1.f;
		} else {
			return false;
		}
		return true;
	}
}
