#pragma once

#include <cstdint>
#include <vector>

// The live part of the downed-ally rule (rules in Touch/Downed.h): the copy of the group, and the hooks on the
// value-modifier effects that ignore a life gain on a group member who is bleeding out.
namespace LFW::Touch::Downed
{
	// DataLoaded: look up the delivery spell of Mercy of Arkay, install the hooks, start the group poll.
	void Install();
	// PreLoadGame, NewGame: the group copy and the ledger are dropped; the poll refills the group.
	void OnLifecycle();
	// A list of the group handed over by a script or the Lodestone: it replaces the copy.
	void NoteGroup(const std::vector<std::uint32_t>& a_ids);
}
