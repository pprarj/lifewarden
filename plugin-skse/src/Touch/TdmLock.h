#pragma once

// Asks True Directional Movement, when it is installed, whether the player has a target locked. Only the first three slots of
// its first interface are declared, in the order the mod publishes them; nothing else of it is touched. With no answer
// (the mod is absent, or it does not give the interface) there is no lock.

#include <windows.h>

namespace LFW::Touch::TdmLock
{
	class Interface1
	{
	public:
		virtual unsigned long GetThreadId() const noexcept = 0;
		virtual bool GetDirectionalMovementState() const noexcept = 0;
		virtual bool GetTargetLockState() const noexcept = 0;
	};

	// Game thread, any time after every plugin has loaded.
	inline bool Locked()
	{
		static bool asked = false;
		static Interface1* api = nullptr;
		if (!asked) {
			asked = true;
			if (const auto module = ::GetModuleHandleW(L"TrueDirectionalMovement.dll")) {
				using Request = void* (*)(unsigned char);
				if (const auto request = reinterpret_cast<Request>(::GetProcAddress(module, "RequestPluginAPI"))) {
					api = static_cast<Interface1*>(request(0));  // InterfaceVersion::V1
				}
			}
		}
		return api && api->GetTargetLockState();
	}
}
