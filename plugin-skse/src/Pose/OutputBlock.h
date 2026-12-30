#pragma once

// Writes a sampled pose into the output block of the character's root
// generator. Skyrim's output-track layout, described from the public RE
// headers; the block belongs to the current generator invocation.
#include "Pose/PoseBank.h"

#include <cstdint>
#include <cstring>
#include <span>

namespace LFW::Pose
{
	struct Track
	{
		std::int16_t capacity, count, offset, stride;
		float weight;
		std::uint8_t flags, type, pad[2];
	};
	struct Master
	{
		std::int32_t bytes, count;
		std::uint8_t pad[8];
	};
	static_assert(sizeof(Track) == 16 && sizeof(Master) == 16);

	enum class WriteResult
	{
		ok,
		nullData,
		badMaster,
		badPose,
		shortPose,
		badMapping,
		badWeight
	};

	inline WriteResult Write(std::span<std::byte> a_memory, const std::array<int, kBones>& a_map,
		const std::array<Transform, kBones>& a_pose, const GestureDef& a_def, float a_weight)
	{
		if (!std::isfinite(a_weight) || a_weight < 0 || a_weight > 1) {
			return WriteResult::badWeight;
		}
		if (a_memory.size() < sizeof(Master)) {
			return WriteResult::badMaster;
		}
		auto* master = reinterpret_cast<Master*>(a_memory.data());
		if (master->bytes < 16 || static_cast<std::size_t>(master->bytes) > a_memory.size() || master->count < 3 ||
			master->count > 64 || 16u + static_cast<unsigned>(master->count) * 16u > static_cast<unsigned>(master->bytes)) {
			return WriteResult::badMaster;
		}
		auto* tracks = reinterpret_cast<Track*>(a_memory.data() + 16);
		auto& p = tracks[2];
		if (p.type != 1 || p.stride != 48 || (p.flags & 6) || p.count <= 0 || p.count > 512 || p.capacity < p.count ||
			p.offset < 16 + master->count * 16 ||
			static_cast<std::size_t>(p.offset) + static_cast<std::size_t>(p.count) * 48 > static_cast<std::size_t>(master->bytes)) {
			return WriteResult::badPose;
		}
		if (p.count < static_cast<int>(kBones)) {
			return WriteResult::shortPose;
		}
		for (int i = 0; i < static_cast<int>(a_map.size()); ++i) {
			if (a_map[static_cast<std::size_t>(i)] < 0 || a_map[static_cast<std::size_t>(i)] >= p.count) {
				return WriteResult::badMapping;
			}
		}
		for (std::size_t i = 0; i < a_map.size(); ++i) {
			if (!a_def.rotate[i]) {
				continue;
			}
			auto* destination = a_memory.data() + p.offset + a_map[i] * 48;
			Transform base;
			std::memcpy(&base, destination, 48);
			auto final = base;
			const auto q = Blend(base, a_pose[i], a_weight);
			std::memcpy(final.q, q.q, sizeof(q.q));
			if (static_cast<int>(i) == a_def.translateBone) {
				std::memcpy(final.t, q.t, 3 * sizeof(float));
			}
			if (a_weight > 0) {
				std::memcpy(destination, &final, 48);
			}
		}
		// Weight zero preserves the live graph byte-for-byte, including IK controls.
		if (a_weight == 0) {
			return WriteResult::ok;
		}
		p.weight = 1.f;
		p.flags &= static_cast<std::uint8_t>(~1u);
		return WriteResult::ok;
	}

	// Bones the pose holds still while the game's graph moves them (the legs, for a gesture whose mask has none).
	inline constexpr BoneMask kLegBones = MaskOf({ { 4, 11 } });  // 4 is the centre of mass: rotation and translation go with the legs

	// Holds the bones of a_mask where they were: the first call copies their transforms from the block into
	// a_snapshot (and writes nothing); the next ones blend the copy over the live pose with a_weight (rotation and
	// translation; weight 0 writes nothing). The block rules are the ones of Write.
	inline WriteResult HoldBones(std::span<std::byte> a_memory, const std::array<int, kBones>& a_map, const BoneMask& a_mask,
		std::array<Transform, kBones>& a_snapshot, bool& a_captured, float a_weight = 1.f)
	{
		if (!std::isfinite(a_weight) || a_weight < 0 || a_weight > 1) {
			return WriteResult::badWeight;
		}
		if (a_memory.size() < sizeof(Master)) {
			return WriteResult::badMaster;
		}
		auto* master = reinterpret_cast<Master*>(a_memory.data());
		if (master->bytes < 16 || static_cast<std::size_t>(master->bytes) > a_memory.size() || master->count < 3 ||
			master->count > 64 || 16u + static_cast<unsigned>(master->count) * 16u > static_cast<unsigned>(master->bytes)) {
			return WriteResult::badMaster;
		}
		auto* tracks = reinterpret_cast<Track*>(a_memory.data() + 16);
		auto& p = tracks[2];
		if (p.type != 1 || p.stride != 48 || (p.flags & 6) || p.count <= 0 || p.count > 512 || p.capacity < p.count ||
			p.offset < 16 + master->count * 16 ||
			static_cast<std::size_t>(p.offset) + static_cast<std::size_t>(p.count) * 48 > static_cast<std::size_t>(master->bytes)) {
			return WriteResult::badPose;
		}
		for (std::size_t i = 0; i < a_map.size(); ++i) {
			if (a_mask[i] && (a_map[i] < 0 || a_map[i] >= p.count)) {
				return WriteResult::badMapping;
			}
		}
		for (std::size_t i = 0; i < a_map.size(); ++i) {
			if (!a_mask[i]) {
				continue;
			}
			auto* place = a_memory.data() + p.offset + a_map[i] * 48;
			if (a_captured) {
				if (a_weight > 0) {
					Transform live;
					std::memcpy(&live, place, 48);
					const auto q = Blend(live, a_snapshot[i], a_weight);
					std::memcpy(live.q, q.q, sizeof(q.q));
					std::memcpy(live.t, q.t, sizeof(q.t));
					std::memcpy(place, &live, 48);
				}
			} else {
				std::memcpy(&a_snapshot[i], place, 48);
			}
		}
		if (a_captured && a_weight > 0) {
			p.weight = 1.f;
			p.flags &= static_cast<std::uint8_t>(~1u);
		}
		a_captured = true;
		return WriteResult::ok;
	}

	// The bones of a_map as the block holds them now, and the same stored back (a_mask picks which). Same block rules as Write.
	inline std::byte* LocatePose(std::span<std::byte> a_memory, const std::array<int, kBones>& a_map)
	{
		if (a_memory.size() < sizeof(Master)) {
			return nullptr;
		}
		auto* master = reinterpret_cast<Master*>(a_memory.data());
		if (master->bytes < 16 || static_cast<std::size_t>(master->bytes) > a_memory.size() || master->count < 3 ||
			master->count > 64 || 16u + static_cast<unsigned>(master->count) * 16u > static_cast<unsigned>(master->bytes)) {
			return nullptr;
		}
		auto& p = reinterpret_cast<Track*>(a_memory.data() + 16)[2];
		if (p.type != 1 || p.stride != 48 || (p.flags & 6) || p.count < static_cast<int>(kBones) || p.count > 512 ||
			p.capacity < p.count || p.offset < 16 + master->count * 16 ||
			static_cast<std::size_t>(p.offset) + static_cast<std::size_t>(p.count) * 48 > static_cast<std::size_t>(master->bytes)) {
			return nullptr;
		}
		for (const int m : a_map) {
			if (m < 0 || m >= p.count) {
				return nullptr;
			}
		}
		return a_memory.data() + p.offset;
	}

	inline bool ReadPose(std::span<std::byte> a_memory, const std::array<int, kBones>& a_map, std::array<Transform, kBones>& a_out)
	{
		const auto* base = LocatePose(a_memory, a_map);
		if (!base) {
			return false;
		}
		for (std::size_t i = 0; i < kBones; ++i) {
			std::memcpy(&a_out[i], base + a_map[i] * 48, 48);
		}
		return true;
	}

	inline bool StorePose(std::span<std::byte> a_memory, const std::array<int, kBones>& a_map, const std::array<Transform, kBones>& a_pose,
		const BoneMask& a_mask)
	{
		auto* base = LocatePose(a_memory, a_map);
		if (!base) {
			return false;
		}
		for (std::size_t i = 0; i < kBones; ++i) {
			if (a_mask[i]) {
				std::memcpy(base + a_map[i] * 48, &a_pose[i], 48);
			}
		}
		auto& p = reinterpret_cast<Track*>(a_memory.data() + 16)[2];
		p.weight = 1.f;
		p.flags &= static_cast<std::uint8_t>(~1u);
		return true;
	}
}
