#pragma once

// The question the engine asks the check of a cast, engine-free: may a spell of ours leave now? Only the answer of the
// hand and of the bar is ours to give; every other asker (the lists, the menus, the powers) gets the game's own answer.
namespace LFW::Touch::HandAsk
{
	// Where the question comes from.
	enum class Source
	{
		Other,    // not the player's hand and not the instant source: the game answers
		Hand,     // the left or the right hand
		Instant   // the bar casts through the instant source
	};

	enum class Why
	{
		Pass,     // the game answers
		Menu,     // the list of spells or the favorites is open: the game answers, so the spell stays lit
		Verdict,  // Mercy of Arkay with nobody to raise
		Gesture   // a gesture is still in the air and would not have ended by the time the spell leaves
	};

	struct Facts
	{
		Source source{ Source::Other };
		bool inThatHand{};    // the spell is the one in that hand (hand source only)
		bool menuOpen{};      // the list of spells or the favorites is open
		bool mercy{};         // the spell is Mercy of Arkay
		bool mercyBlocked{};  // its judge says no (nobody fallen in reach, or it recharges)
		float wait{};         // seconds until the launcher accepts a new gesture
		float lead{};         // seconds between the question and the start: the charge of the hand, the animation of the bar
	};

	constexpr bool Refuses(Why a_why) { return a_why == Why::Verdict || a_why == Why::Gesture; }

	// In the hand the refusal comes always, with or without the button: the list is the exception, not the rule. A new
	// gesture waits for the one in the air: it is refused before the charge when it would still have to wait at the end of the
	// charge, so the player never charges for nothing.
	constexpr Why Decide(const Facts& a_facts)
	{
		if (a_facts.source == Source::Other) {
			return Why::Pass;
		}
		if (a_facts.menuOpen) {
			return Why::Menu;
		}
		if (a_facts.source == Source::Hand && !a_facts.inThatHand) {
			return Why::Pass;
		}
		if (a_facts.source == Source::Hand && a_facts.mercy && a_facts.mercyBlocked) {
			return Why::Verdict;
		}
		if (a_facts.wait > a_facts.lead) {
			return Why::Gesture;
		}
		return Why::Pass;
	}
}
