#pragma once

// Engine-free pose data: the bank layout, the gesture table, sampling and
// blending. Nothing here includes the game headers, so it also builds in the
// host test.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <utility>

namespace LFW::Pose
{
	inline constexpr std::size_t kBones = 99;

	struct Joint
	{
		float t[3];
		float q[4];
	};

	struct alignas(16) Transform
	{
		float t[4];
		float q[4];
		float s[4];
	};
	static_assert(sizeof(Transform) == 48);

	// A bank is [sex][frame][bone] of Joint, sex 0 male, 1 female, sampled at hz.
	struct Bank
	{
		const Joint* data{};
		std::size_t frames{};
		float hz{ 60.f };
	};

	using BoneMask = std::array<bool, kBones>;

	constexpr BoneMask MaskOf(std::initializer_list<std::pair<int, int>> a_ranges)
	{
		BoneMask mask{};
		for (const auto& [first, last] : a_ranges) {
			for (int i = first; i <= last; ++i) {
				mask[static_cast<std::size_t>(i)] = true;
			}
		}
		return mask;
	}

	// One row per gesture: the bank, the rotation mask, the only bone whose
	// translation is written (the centre of mass), and whether the automatic
	// foot adjustment is held off for the session.
	struct GestureDef
	{
		const char* name;
		float hz;
		std::size_t frames;
		BoneMask rotate;
		int translateBone;
		bool holdFootIK;
	};

	// Mara's Touch: whole body but the controller, camera, scale and accessory
	// bones; indices follow Skeleton.cpp.
	inline constexpr GestureDef kMaraTouch{
		"MaraTouch", 60.f, 270,
		MaskOf({ { 4, 11 }, { 24, 32 }, { 35, 36 }, { 38, 39 }, { 50, 59 }, { 67, 96 } }),
		4, true
	};

	// Renewal: the arms, hands, fingers and the upper body; no bone is translated
	// and the game's foot adjustment stays on, so the player can walk.
	inline constexpr GestureDef kRenewal{
		"Renewal", 60.f, 97,
		MaskOf({ { 24, 32 }, { 35, 36 }, { 38, 39 }, { 52, 59 }, { 67, 96 } }),
		-1, false
	};

	// Aegis of Stendarr: the same mask and the same rules as Renewal (the player walks
	// while casting); 121 frames.
	inline constexpr GestureDef kAegis{
		"Aegis", 60.f, 121,
		MaskOf({ { 24, 32 }, { 35, 36 }, { 38, 39 }, { 52, 59 }, { 67, 96 } }),
		-1, false
	};

	// Kynareth's Thread: the arms, hands, fingers and upper body (the mask of Renewal); the player walks.
	// The bank file holds four sequences of 105 frames at 30 Hz: on oneself (male, female) and on an ally
	// (male, female). Each gesture reads its own half as a bank of two sexes.
	inline constexpr GestureDef kChain{
		"Chain", 30.f, 105,
		MaskOf({ { 24, 32 }, { 35, 36 }, { 38, 39 }, { 52, 59 }, { 67, 96 } }),
		-1, false
	};

	extern const char* const names[kBones];
	extern const int parents[kBones];

	inline void Sample(const Bank& a_bank, bool a_female, float a_time, std::array<Transform, kBones>& a_out)
	{
		const float last = static_cast<float>(a_bank.frames - 1);
		const float frame = std::clamp(a_time * a_bank.hz, 0.f, last);
		const auto frameA = static_cast<std::size_t>(frame);
		const auto frameB = std::min(frameA + 1, a_bank.frames - 1);
		const float f = frame - static_cast<float>(frameA);
		const Joint* sex = a_bank.data + (a_female ? a_bank.frames * kBones : 0);
		for (std::size_t i = 0; i < kBones; ++i) {
			const auto& x = sex[frameA * kBones + i];
			const auto& y = sex[frameB * kBones + i];
			auto& dest = a_out[i];
			for (int j = 0; j < 3; ++j) {
				dest.t[j] = std::lerp(x.t[j], y.t[j], f);
				dest.s[j] = 1.f;
			}
			dest.t[3] = dest.s[3] = 0.f;
			float dot = 0;
			for (int j = 0; j < 4; ++j) {
				dot += x.q[j] * y.q[j];
			}
			const float sign = dot < 0.f ? -1.f : 1.f;
			dot = std::clamp(std::abs(dot), 0.f, 1.f);
			float wa = 1.f - f, wb = f;
			if (dot < .999999f) {
				const float angle = std::acos(dot), inv = 1.f / std::sin(angle);
				wa = std::sin((1.f - f) * angle) * inv;
				wb = std::sin(f * angle) * inv;
			}
			float length = 0;
			for (int j = 0; j < 4; ++j) {
				dest.q[j] = wa * x.q[j] + wb * sign * y.q[j];
				length += dest.q[j] * dest.q[j];
			}
			const float inv = 1.f / std::sqrt(length);
			for (float& v : dest.q) {
				v *= inv;
			}
		}
	}

	inline Transform Blend(const Transform& a_base, const Transform& a_target, float a_weight)
	{
		const float f = std::clamp(a_weight, 0.f, 1.f);
		if (f <= 0) {
			return a_base;
		}
		if (f >= 1) {
			return a_target;
		}
		Transform out;
		for (int j = 0; j < 4; ++j) {
			out.t[j] = std::lerp(a_base.t[j], a_target.t[j], f);
			out.s[j] = std::lerp(a_base.s[j], a_target.s[j], f);
		}
		float dot = 0;
		for (int j = 0; j < 4; ++j) {
			dot += a_base.q[j] * a_target.q[j];
		}
		const float sign = dot < 0 ? -1.f : 1.f;
		dot = std::clamp(std::abs(dot), 0.f, 1.f);
		float a = 1 - f, b = f;
		if (dot < .999999f) {
			const float angle = std::acos(dot), inverse = 1 / std::sin(angle);
			a = std::sin((1 - f) * angle) * inverse;
			b = std::sin(f * angle) * inverse;
		}
		float length = 0;
		for (int j = 0; j < 4; ++j) {
			out.q[j] = a * a_base.q[j] + b * sign * a_target.q[j];
			length += out.q[j] * out.q[j];
		}
		const float inverse = 1 / std::sqrt(length);
		for (float& v : out.q) {
			v *= inverse;
		}
		return out;
	}

	// A new gesture that takes the body from one it cut: for kChainBlend seconds the bones of both masks go from
	// the pose the body had (a_from) to what the new gesture writes (a_io), eased, so the weight never falls to the
	// game's pose and no bone jumps between two frames.
	inline constexpr float kChainBlend = 0.30f;

	inline float ChainMix(float a_time)
	{
		const float x = std::clamp(a_time / kChainBlend, 0.f, 1.f);
		return x * x * (3.f - 2.f * x);
	}

	// Rotation of every bone of either mask; translation only of the bone a mask names. Bones of neither are untouched.
	inline void ChainBlend(std::array<Transform, kBones>& a_io, const std::array<Transform, kBones>& a_from, const BoneMask& a_old,
		int a_oldTranslate, const BoneMask& a_new, int a_newTranslate, float a_mix)
	{
		if (a_mix >= 1.f) {
			return;
		}
		for (std::size_t i = 0; i < kBones; ++i) {
			if (!a_old[i] && !a_new[i]) {
				continue;
			}
			auto out = Blend(a_from[i], a_io[i], a_mix);
			const int bone = static_cast<int>(i);
			if (bone != a_oldTranslate && bone != a_newTranslate) {
				for (int j = 0; j < 4; ++j) {
					out.t[j] = a_io[i].t[j];
				}
			}
			a_io[i] = out;
		}
	}
}
