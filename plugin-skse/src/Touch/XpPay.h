#pragma once

// The one place that turns a part of a spell into skill experience. Points() is the number to hand to the game
// (the table value divided by the use multiplier of Restoration read from its record) and it writes the one log
// line of the payment; Pay() asks the script LFW_Mara.PayXPId to do the handing, for the code that has no script
// to call from (the end of an effect, the end of a shield, a shadow spell).
#include <cstdint>

namespace LFW::Touch
{
	// a_spell is the HAND spell. Returns the points for Game.AdvanceSkill (0 when the part is 0, or the spell is not
	// in the table: the second is an error line).
	float XpPoints(RE::SpellItem* a_spell, float a_part, std::int32_t a_devotion);

	// a_hand is the object id of the hand spell in the plugin (0x802...). Game thread only.
	void PayXp(std::uint32_t a_hand, float a_part);

	// Selfless, for the cure that ends in the DLL (Renewal): asks LFW_Mara.SelflessGive to hand back its share of a_healed.
	void SelflessGive(float a_healed);
}
