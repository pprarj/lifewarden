#pragma once

// The pose player of the mod: one session at a time writes a banked gesture
// into the player's animation graph. The bank, the bone mask and the foot
// adjustment come from the gesture row (Pose/PoseBank.h); a new spell adds a
// row and a bank, not a player.
#include "Pose/PoseBank.h"

namespace LFW::Pose
{
	void Install();
	// Third person only. The bank must outlive the session.
	bool Begin(RE::PlayerCharacter* a_player, const GestureDef& a_def, const Bank& a_bank);
	// The session in place passes to another gesture without the graph's pose in between: the new one starts from the
	// pose the body has and is mixed in (SetBlend 0 to 1). False when no session is bound.
	bool Retarget(const GestureDef& a_def, const Bank& a_bank);
	// 1 = the gesture alone; below 1 = mixed with the pose the body had when it was retargeted.
	void SetBlend(float a_mix);
	void SetTime(float a_time, float a_weight);
	bool HasOutput();
	// A session is bound (a pose is on the player, whatever its weight).
	bool Active();
	// The legs (and the centre of mass, when the mask has it not) are held where they were when the weight first
	// went above 0, blended over the game's graph by a_weight, until the session ends. The caller owns the ramps.
	void HoldLegs(float a_weight);
	// Another bank for the same gesture row, the clock and the weight kept (Thread: the ally half at the Start).
	void SetBank(const Bank& a_bank);
	bool MatchesView(RE::PlayerCharacter* a_player, bool a_first);
	void Reset();
}
