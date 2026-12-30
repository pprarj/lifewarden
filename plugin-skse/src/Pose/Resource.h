#pragma once

// Pose banks embedded in this DLL as RCDATA (src/resources.rc).
#include <Windows.h>
#include <cstddef>
#include <span>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace LFW::Pose
{
	inline std::span<const std::byte> Embedded(int a_id)
	{
		const auto module = reinterpret_cast<HMODULE>(&__ImageBase);
		const auto resource = FindResourceW(module, MAKEINTRESOURCEW(a_id), MAKEINTRESOURCEW(10));
		if (!resource) {
			return {};
		}
		const auto size = SizeofResource(module, resource);
		const auto* data = static_cast<const std::byte*>(LockResource(LoadResource(module, resource)));
		return data ? std::span<const std::byte>(data, size) : std::span<const std::byte>{};
	}

	// Resource ids: 100 * gesture + bank.
	inline constexpr int kMaraTouchBank = 101;
	inline constexpr int kRenewalBank = 201;
	inline constexpr int kAegisBank = 301;
	inline constexpr int kChainBank = 401;
}
