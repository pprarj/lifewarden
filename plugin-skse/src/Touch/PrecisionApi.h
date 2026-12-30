#pragma once

// The one door of the Precision mod that the Aegis uses: the call it makes before a blow lands, whose answer can drop the blow.
// This mirrors the layout of the structures that the mod publishes for other mods (its API header invites this); only the first
// function of its interface is declared, and the interface is taken by version 1, which every later version extends.
#include <cstdint>
#include <functional>
#include <vector>

#include "RE/Skyrim.h"

namespace LFW::Touch::PrecisionApi
{
	struct PreHitModifier
	{
		std::uint8_t modifierType{};
		std::uint8_t modifierOperation{};
		float        modifierValue{};
	};

	struct PreHitCallbackReturn
	{
		bool                        bIgnoreHit{ false };  // true: the blow does not happen
		std::vector<PreHitModifier> modifiers;
	};

	struct PrecisionHitData
	{
		RE::Actor*         attacker;
		RE::TESObjectREFR* target;
		void*              hitRigidBody;
		void*              hittingRigidBody;
		RE::NiPoint3       hitPos;
		RE::NiPoint3       separatingNormal;
		RE::NiPoint3       hitPointVelocity;
		std::uint32_t      hitBodyShapeKey;
		std::uint32_t      hittingBodyShapeKey;
	};
	static_assert(sizeof(PrecisionHitData) == 0x50);

	using PreHitCallback = std::function<PreHitCallbackReturn(const PrecisionHitData&)>;

	class IVPrecision1
	{
	public:
		virtual std::uint8_t AddPreHitCallback(std::uint32_t a_pluginHandle, PreHitCallback&& a_callback) noexcept = 0;
	};

	// The interface, or null when the mod is not loaded or does not answer.
	inline IVPrecision1* Request()
	{
		const auto module = ::GetModuleHandleW(L"Precision.dll");
		if (!module) {
			return nullptr;
		}
		using Fn = void* (*)(std::uint8_t);
		const auto function = reinterpret_cast<Fn>(::GetProcAddress(module, "RequestPluginAPI"));
		return function ? static_cast<IVPrecision1*>(function(0)) : nullptr;
	}
}
