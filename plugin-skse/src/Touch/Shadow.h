#pragma once

// The shadow arm (D003): Shadow Blade and Wither are launched by the engine (aimed spells, no gesture of
// ours), so the DLL only dresses the hands while they charge and picks the edge of the blade per hand.
// This header is the pure part: which hand shows art, which style, which edge, when the pose of a heal
// gesture gives way. Standard library only; the live part is Touch/ShadowArt.cpp.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace LFW::Touch::Shadow
{
	struct Spell
	{
		const char* name;
		const char* folder;                 // folder under meshes/Lifewarden
		std::uint32_t id;                   // object id in Lifewarden.esl
		std::uint32_t projectiles[2];       // violet and crimson projectile bases, 0 when the spell has none to dress
	};

	// The spells that carry the charge art.
	inline constexpr Spell kSpells[] = {
		{ "Shadow Blade", "Blade01", 0x819, { 0x822, 0x826 } },
		{ "Wither", "Wither01", 0x828, { 0x833, 0x838 } },
		{ "Shadow Embrace", "Embrace01", 0x83A, { 0, 0 } },
	};
	inline constexpr int kSpellCount = static_cast<int>(sizeof(kSpells) / sizeof(kSpells[0]));

	// The text the log gives when a shadow spell takes the hand of a heal gesture (one per spell, same order).
	inline constexpr const char* kYieldReason[] = {
		"shadow spell charged: Shadow Blade",
		"shadow spell charged: Wither",
		"shadow spell charged: Shadow Embrace",
	};
	static_assert(sizeof(kYieldReason) / sizeof(kYieldReason[0]) == kSpellCount, "one reason per shadow spell");

	// Values of RE::MagicCaster::State the rule reads (the live file static_asserts them against the enum).
	inline constexpr int kStateNone = 0;
	inline constexpr int kStateUnk02 = 2;
	inline constexpr int kStateUnk04 = 4;
	inline constexpr int kStateCharging = 5;
	inline constexpr int kStateCasting = 6;
	inline constexpr int kStateUnk08 = 8;
	inline constexpr int kStateUnk09 = 9;

	struct HandFacts
	{
		int spell{ -1 };   // index in kSpells of the spell the caster of this hand carries, -1 for none
		int state{ 0 };    // MagicCaster::State
		bool dual{ false };
	};

	struct Charge
	{
		int mask{ 0 };     // bit 0 left hand, bit 1 right hand
		bool dual{ false };
		int spell[2]{ -1, -1 };
	};

	// Which hands show the charge art. A hand counts when its caster carries a shadow spell, is not idle
	// (none, unk08, unk09) and either dual casts or is in a charging or casting state. Dual casting shows both.
	constexpr Charge Judge(const HandFacts (&a_hands)[2])
	{
		Charge out{};
		for (int i = 0; i < 2; ++i) {
			const auto& h = a_hands[i];
			if (h.spell < 0 || h.spell >= kSpellCount) {
				continue;
			}
			if (h.state == kStateNone || h.state == kStateUnk08 || h.state == kStateUnk09) {
				continue;
			}
			out.dual = out.dual || h.dual;
			if (h.dual || h.state == kStateCharging || h.state == kStateCasting || h.state == kStateUnk04 || h.state == kStateUnk02) {
				out.mask |= 1 << i;
				out.spell[i] = h.spell;
			}
		}
		if (out.dual && out.mask) {
			const int lead = out.spell[0] >= 0 ? out.spell[0] : out.spell[1];
			out.mask = 3;
			out.spell[0] = out.spell[1] = lead;
		}
		return out;
	}

	// The spell that holds a hand, lowest index first, or -1 when no hand shows art.
	constexpr int Leading(const Charge& a_charge)
	{
		int best = -1;
		for (int i = 0; i < 2; ++i) {
			if ((a_charge.mask & (1 << i)) && a_charge.spell[i] >= 0 && (best < 0 || a_charge.spell[i] < best)) {
				best = a_charge.spell[i];
			}
		}
		return best;
	}

	// 0 violet (one hand), 1 crimson (both hands).
	constexpr int Style(bool a_dual) { return a_dual ? 1 : 0; }

	// The pose of a heal gesture gives way while a shadow spell is charged; the cure still falls at its instant.
	constexpr bool PoseYields(bool a_poseShown, int a_chargingSpell) { return a_poseShown && a_chargingSpell >= 0 && a_chargingSpell < kSpellCount; }

	// Rotation and size of the charge art, from the time since it appeared.
	inline float Angle(float a_dir, float a_t, float a_start) { return a_dir * (a_t - a_start) * 4.6f; }
	inline float Scale(bool a_firstPerson, float a_t, float a_start, float a_angle)
	{
		const float grow = std::clamp((a_t - a_start) * 3.f, 0.f, 1.f);
		return (a_firstPerson ? .62f : 1.f) * (.32f + .68f * grow) * (1.f + .055f * std::sin(11.f * a_angle * .22f));
	}

	// The edge of the blade per hand (one projectile, two blades in the model: the one of the hand that cast
	// it stays). Combined shows both; anything that is not a clean single hand is left as the model is.
	namespace Blade
	{
		enum class Mode { Other, Left, Right, Combined, Unknown };

		constexpr Mode Select(bool a_violet, bool a_crimson, bool a_dual, bool a_left, bool a_right)
		{
			if (a_crimson) {
				return Mode::Combined;
			}
			if (!a_violet) {
				return Mode::Other;
			}
			if (a_dual || a_left == a_right) {
				return Mode::Unknown;
			}
			return a_right ? Mode::Right : Mode::Left;
		}

		// Shows the blade of the casting hand and culls the other. False when the choice is not a single hand
		// or the two nodes are not both there.
		template <class Branch>
		bool Apply(Mode a_choice, Branch* a_left, Branch* a_right)
		{
			if (!a_left || !a_right || a_left == a_right || (a_choice != Mode::Left && a_choice != Mode::Right)) {
				return false;
			}
			const bool mirror = a_choice == Mode::Right;
			if (a_left->GetAppCulled() != mirror) {
				a_left->SetAppCulled(mirror);
			}
			if (a_right->GetAppCulled() == mirror) {
				a_right->SetAppCulled(!mirror);
			}
			return true;
		}
	}
}
