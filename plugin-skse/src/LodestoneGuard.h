#pragma once

// Is the Lodestone in the process? Every call this mod makes into the "Lodestone" script class (the group, the
// selected ally, the delivery of a cure, the talents) is only made when it is. Without it the engine has no such
// class and a call into it can crash the game, so the VM is never the test: the answer is whether Lodestone.dll
// is loaded, checked once when the data is loaded. Standard library only, so the host tests can run it.
#include <atomic>

namespace LFW::LodestoneGuard
{
	inline std::atomic_bool g_present{ false };

	// `a_lookup` answers whether a module of that name is loaded in the process (GetModuleHandleW in the plugin).
	template <class Lookup>
	bool Detect(Lookup&& a_lookup)
	{
		const bool present = static_cast<bool>(a_lookup(L"Lodestone.dll"));
		g_present.store(present);
		return present;
	}

	// False until Detect has run: nothing may call the Lodestone before the data is loaded.
	inline bool Present() { return g_present.load(); }

	// What a load or a new game owes the player when the Lodestone is missing: one line in the log and one
	// notification, each time, and nothing at all when it is there.
	struct Owed
	{
		bool log;
		bool notify;
	};

	inline Owed OwedOnLoad(bool a_present) { return { !a_present, !a_present }; }

	// The notice is only sent once the loading is over: the HUD line is lost while the Loading Menu or the Fader
	// Menu is open, so it stays due until a try finds both closed and the player in the world.
	inline bool ShouldShowNotice(bool a_due, bool a_loadingOpen, bool a_faderOpen, bool a_player3D)
	{
		return a_due && !a_loadingOpen && !a_faderOpen && a_player3D;
	}
}
