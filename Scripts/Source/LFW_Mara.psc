Scriptname LFW_Mara Hidden
{Mara's Touch helpers: the target rule and the single delivery function.}

float Function Range() global
    return LFW_Native.Reach()
EndFunction

; The target rule. Returns the selected group member when it is alive, loaded and
; within Range() of the player; otherwise the player. akWhy[0] receives the reason.
Actor Function Resolve(Actor akPlayer, String[] akWhy) global
    Actor sel = Lodestone.GroupGetSelected()
    if sel == None
        akWhy[0] = "none selected"
        return akPlayer
    endIf
    if sel == akPlayer
        akWhy[0] = "player selected"
        return akPlayer
    endIf
    if sel.IsDead()
        akWhy[0] = "selected is dead"
        return akPlayer
    endIf
    if !sel.Is3DLoaded()
        akWhy[0] = "selected not loaded"
        return akPlayer
    endIf
    if LFW_Native.IsDowned(sel)
        akWhy[0] = "selected is downed (only Mercy of Arkay raises them)"
        return akPlayer
    endIf
    float dist = akPlayer.GetDistance(sel)
    if dist > Range()
        akWhy[0] = "selected out of range (" + dist + ")"
        return akPlayer
    endIf
    akWhy[0] = "selected"
    return sel
EndFunction

Spell Function TouchSpell() global
    return Game.GetFormFromFile(0x802, "Lifewarden.esl") as Spell
EndFunction

; The one place a cure is delivered, for every Lifewarden cure (D013, D038). The Lodestone applies
; the effects of akCure to akTarget with the player as author: no cast, so no magicka, no animation
; and no experience. The magnitude is the one on the record of the spell (the number lives only
; there); abFinal is False so the perks and the magnitude channel apply to it once. Returns False
; when nothing was applied (dead target, no 3D, magnitude of zero): the caller then gives no
; experience and, where it matters, returns the cost.
bool Function Give(Actor akPlayer, Spell akCure, Actor akTarget, float afBonus = 0.0) global
    ; D045: an ally who is bleeding out receives no cure of ours; the delivery of Mercy of Arkay is the one that raises them.
    if akTarget != akPlayer && LFW_Native.IsDowned(akTarget) && akCure != (Game.GetFormFromFile(0x80F, "Lifewarden.esl") as Spell)
        Log("cure refused: " + akTarget.GetDisplayName() + " is downed (only Mercy of Arkay raises them)")
        return False
    endIf
    ; afBonus is the sum of the strength bonuses of the talents (they add up among themselves, then multiply the record's magnitude).
    float mag = akCure.GetNthEffectMagnitude(0) * (1.0 + afBonus)
    bool landed = Lodestone.ApplySpellTo(akCure, akTarget, akPlayer, mag, false)
    if landed
        LFW_Native.TwilightCure()
    endIf
    return landed
EndFunction

; Selfless: the player gets back a share of the life an ally gained (10% a rank), as a secondary cure: no perks, no
; experience, no other talent. Asked by the DLL as well, for the cure that ends there (Renewal).
Function SelflessGive(float afHealed) global
    int rank = Rank("selfless")
    if rank > 0 && afHealed > 0.0
        Actor player = Game.GetPlayer()
        float back = afHealed * 0.10 * rank
        Lodestone.ApplySpellTo(CureSpell(), player, player, back, true)
        Log("selfless: " + back + " life back to the player (ally gained " + afHealed + ")")
    endIf
EndFunction

Function Selfless(Actor akPlayer, Actor akTarget, float afHealed) global
    if akTarget != akPlayer
        SelflessGive(afHealed)
    endIf
EndFunction

; The ONE place that pays skill experience (D055). akHand is the hand spell, afPart the share of it that was used
; (0 to 1). The native works out the points (1.2 x base cost x part x devotion, over the use multiplier of Restoration) and
; writes the line; this hands them to the game. A part of 0 pays nothing.
Function Pay(Spell akHand, float afPart) global
    float points = LFW_Native.XpPoints(akHand, afPart, Rank("devotion"))
    if points > 0.0
        Game.AdvanceSkill("Restoration", points)
    endIf
EndFunction

; The same, asked by the DLL: aiHand is the object id of the hand spell in Lifewarden.esl.
Function PayXPId(int aiHand, float afPart) global
    Pay(Game.GetFormFromFile(aiHand, "Lifewarden.esl") as Spell, afPart)
EndFunction

; The life a target gained since afBefore, read after a delivery. The engine puts the life in at the start of the effect,
; but a frame can pass first: up to three short waits while nothing has changed. 0 when it did not rise.
float Function Healed(Actor akTarget, float afBefore) global
    ; A target that was full took nothing: no wait for a rise that cannot come.
    if afBefore >= akTarget.GetActorValueMax("Health") - 0.01
        return 0.0
    endIf
    float after = akTarget.GetActorValue("Health")
    int guard = 0
    while after <= afBefore && guard < 3
        Utility.Wait(0.05)
        after = akTarget.GetActorValue("Health")
        guard += 1
    endWhile
    if after > afBefore
        return after - afBefore
    endIf
    return 0.0
EndFunction

; The rank the player has bought of one talent of the healer tree (0 when none, and when the engine does not answer).
int Function Rank(String asId) global
    if !LFW_Native.LodestoneLoaded()
        return 0
    endIf
    int rank = Lodestone.TalentRank("lfw.healer", "lfw." + asId)
    if rank < 0
        return 0
    endIf
    return rank
EndFunction

; The strength bonus of the guard talents: Keeper of One (Touch, Renewal, Aegis) or Keeper of Many (Thread, Blessing).
float Function GuardBonus(bool abMany) global
    if abMany
        if Rank("keeper_of_many") > 0
            return 0.20
        endIf
    elseIf Rank("keeper_of_one") > 0
        return 0.20
    endIf
    return 0.0
EndFunction

Spell Function CureSpell() global
    return Game.GetFormFromFile(0x803, "Lifewarden.esl") as Spell
EndFunction

; Delivers Mara's cure and, when it landed, the experience. Returns whether it landed.
bool Function Deliver(Actor akPlayer, Actor akTarget) global
    Spell cure = CureSpell()
    ; Last Light: more strength on someone under 30% of their life; it adds up with Keeper of One.
    float bonus = GuardBonus(false)
    int lastLight = Rank("last_light")
    if lastLight > 0 && akTarget.GetActorValuePercentage("Health") < 0.30
        bonus += 0.25 * lastLight
    endIf
    float before = akTarget.GetActorValue("Health")
    float mag = cure.GetNthEffectMagnitude(0) * (1.0 + bonus)
    bool ok = Give(akPlayer, cure, akTarget, bonus)
    if ok
        float healed = Healed(akTarget, before)
        Pay(TouchSpell(), healed / mag)
        Selfless(akPlayer, akTarget, healed)
    endIf
    return ok
EndFunction

; Returns the magicka of a hand spell when nobody received the cure (the one place every Lifewarden
; spell does it, D039). No experience goes with it. Returns the amount given back.
float Function ReturnCost(Actor akPlayer, Spell akHand, String asWhy) global
    float cost = akHand.GetEffectiveMagickaCost(akPlayer)
    akPlayer.RestoreActorValue("Magicka", cost)
    Log("cost returned=" + cost + " spell=" + akHand.GetName() + ": " + asWhy)
    return cost
EndFunction

; The same, for a refusal after the gesture: returns what the cast aiId was charged (saved by its
; cast effect through LFW_Native.NoteCost), and the current effective cost only when none was saved.
float Function ReturnCostOf(int aiId, Actor akPlayer, Spell akHand, String asWhy) global
    float cost = LFW_Native.TakeCost(aiId)
    if cost < 0.0
        cost = akHand.GetEffectiveMagickaCost(akPlayer)
        asWhy = asWhy + " (no cost saved, used the current one)"
    endIf
    akPlayer.RestoreActorValue("Magicka", cost)
    Log("cost returned=" + cost + " spell=" + akHand.GetName() + ": " + asWhy)
    return cost
EndFunction

Function Log(String asText) global
    LFW_Native.Log(asText)
EndFunction

; Called by the DLL at the cure instant (1.40 s after StartTouch), on its own stack.
; akAsked is the target the cast was asked for. It revalidates the target, tells the
; DLL where the impact goes, delivers the cure and logs the health around it.
Function OnBeat(int aiId, Actor akAsked) global
    Actor player = Game.GetPlayer()
    String[] why = new String[1]
    Actor tgt = Resolve(player, why)
    float before = tgt.GetActorValue("Health")
    LFW_Native.SetTouchTarget(aiId, tgt)
    bool ok = Deliver(player, tgt)
    if !ok
        ReturnCostOf(aiId, player, TouchSpell(), "the Lodestone applied nothing")
    endIf
    Log("cure id=" + aiId + " asked=" + akAsked.GetDisplayName() + " used=" + tgt.GetDisplayName() + " (" + why[0] + ") applied=" + ok + " hp before=" + before)
    Utility.Wait(0.6)
    Log("cure id=" + aiId + " hp after=" + tgt.GetActorValue("Health") + " max=" + tgt.GetBaseActorValue("Health"))
EndFunction
