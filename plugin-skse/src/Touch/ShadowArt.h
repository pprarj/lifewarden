#pragma once

// The live part of the shadow arm: the charge art in the hands, the edge of the blade per hand and the
// probe that reports a shadow spell reaching an ally. Rules live in Touch/Shadow.h.
namespace LFW::Touch::Shadow
{
	// DataLoaded: look up the spells and models, hook the projectile update, start the per-frame update.
	void Install();
	// PreLoadGame, NewGame: drop every piece of art and every watch.
	void OnLifecycle();
	// Index in kSpells of the shadow spell a hand is charging right now, or -1. Any thread.
	int Charging();
	// Twilight. Enable: the talent is bought (set on every load by the talent script). Cure: a cure reached someone, so
	// the next shadow spell costs less for a while; a shadow hit does the opposite (the live part sees the hit by itself).
	void TwilightEnable(bool a_on);
	void TwilightCure();
}
