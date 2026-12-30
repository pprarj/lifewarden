#pragma once

// The live part of Shadow Embrace: it sees each hit of the damage effect, watches the life that launch takes
// from the victim and, at the instant of the arrival, hands half of it to one ally through the Lodestone.
// The rules live in Touch/Embrace.h.
namespace LFW::Touch::Embrace
{
	// DataLoaded: look up the records and the art, listen to the applications of the damage effect.
	void Install();
	// PreLoadGame, NewGame: every launch and every pending life is dropped; nothing goes into the save.
	void OnLifecycle();
	// One frame, from the per-frame update of the shadow arm. Game thread. `a_charging` is true while a hand
	// charges this spell.
	void Tick(bool a_charging);
	// Heals the ally the Embrace would heal (the one selected, else the player) by a_amount of life, through the Lodestone, as soon
	// as the group answers. The victim is the one the life came from; it never receives. Game thread.
	void GiveLife(std::uint32_t a_victim, float a_amount);
}
