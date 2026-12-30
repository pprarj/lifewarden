#pragma once

// The spells' gestures, engine side: the running cast, its pose, its art, and
// the moment the cure is due, plus the effects that live on targets after their
// gesture (Renewal). The script asks for a cast and the DLL calls back the global
// function of the spell's row (Touch/Timeline.h) at the cure instant; the script
// delivers the cure itself. One gesture at a time among all the spells.
#include <cstdint>
#include <vector>

namespace LFW::Touch
{
	// The function called at the cure instant is OnBeat(int id, Actor asked) of the
	// script in the row of the spell, where "asked" is the target the cast was asked
	// for (the player when there was none).

	// Record of the effect list in the SKSE co-save.
	inline constexpr std::uint32_t kEffectsRecord = 'LFWE';
	// Record of the recharge of Mercy of Arkay: one float, the seconds left.
	inline constexpr std::uint32_t kRechargeRecord = 'LFWR';
	// The record 'LFWK' of the 0.19 line (the hotbar key map) is read past and never written again (D079).
	inline constexpr std::uint32_t kBarKeysRecord = 'LFWK';
	inline constexpr std::uint32_t kRechargeVersion = 1;

	// DataLoaded: load the effects and the pose bank, start the clock thread.
	void Install();
	// PreLoadGame, NewGame: cancel everything (pose, sound, effects, clock).
	void OnLifecycle();

	// Papyrus side. Start returns the id, or 0 when refused (a gesture of any spell is
	// already before its cure, or the resources did not load).
	std::int32_t Start(RE::Actor* a_target);
	std::int32_t StartRenewal(RE::Actor* a_target);
	std::int32_t StartAegis(RE::Actor* a_target);
	// Mercy of Arkay: same rule as the others. The target is the fallen ally; the engine's own check of
	// the cast (Install) already refused the spell when there was none. MercyResult is the script's
	// answer at the cure instant: delivered (the recharge starts) or refused (the art goes, no recharge).
	std::int32_t StartMercy(RE::Actor* a_target);
	void MercyResult(std::int32_t a_id, bool a_cured);
	// Kynareth's Thread. StartChain picks the row by the target (an ally, or oneself) and returns the id or 0.
	// ChainBegin is the script's answer at the first impact: the first target (already revalidated), the
	// allies the group lists (the DLL adds the player), the radius, the jumps after the first hit and the
	// fraction each jump keeps, with the magnitude of the first hit. The DLL times every impact from the start
	// of the gesture and calls LFW_Thread.OnHop(id, target, hop, magnitude) at each one. ChainResult is the
	// script's answer to a hop; it returns True once per cast, at the first one that landed (the experience).
	std::int32_t StartChain(RE::Actor* a_target);
	bool ChainBegin(std::int32_t a_id, RE::Actor* a_first, const std::vector<RE::Actor*>& a_members, float a_radius,
		std::int32_t a_jumps, float a_loss, float a_magnitude);
	bool ChainResult(std::int32_t a_id, std::int32_t a_hop, bool a_applied);
	// What one hop gave back and the magnitude it was applied with; the cast pays its experience when it ends:
	// the sum over every target over the magnitude of the one that got the most.
	void ChainHealed(std::int32_t a_id, float a_healed, float a_magnitude);
	// Mara's Blessing. StartBlessing starts the gesture (no target) and returns the id or 0. BlessingBegin hands
	// over the members of the group at the start of the gesture (the DLL adds the player). At the cure instant
	// the game thread picks who stands inside the circle and calls LFW_Blessing.OnGive(id, allies), or
	// LFW_Blessing.OnNobody(id) when nobody is inside or the list did not come. False after the cure instant.
	std::int32_t StartBlessing();
	bool BlessingBegin(std::int32_t a_id, const std::vector<RE::Actor*>& a_members);
	// Registers the effect of Renewal the script is about to deliver to a_target and
	// returns the actor that lost its effect to make room (the oldest of three), or
	// null. The script ends that effect, and the one the target already has, before
	// it delivers the new one.
	RE::Actor* ApplyRenewal(std::int32_t a_id, RE::Actor* a_target);
	void RenewalDelivered(std::int32_t a_id, RE::Actor* a_target);
	// Registers the shield the script is about to deliver to a_target (one at a time). Returns how
	// many ended shields wait for the game thread to give back and take their temporary health
	// away; the script waits for ShieldEndsPending() to be false before it delivers the new one.
	std::int32_t ApplyShield(std::int32_t a_id, RE::Actor* a_target);
	bool ShieldEndsPending();

	// SKSE co-save: the list of effects on targets.
	void SaveEffects(SKSE::SerializationInterface* a_intfc);
	void LoadEffects(SKSE::SerializationInterface* a_intfc);
	void RevertEffects();
	// The script revalidated the target at the cure instant: the impact follows it.
	void SetTarget(std::int32_t a_id, RE::Actor* a_target);
	// id 0 cancels whatever runs.
	void Cancel(std::int32_t a_id);
}
