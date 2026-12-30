Scriptname LFW_Thread Hidden
{Kynareth's Thread helpers: the two spells, the function the DLL calls at the first impact and the one it calls at every impact. The DLL counts the time and chooses who is hit next; this script only delivers.}

Spell Function HandSpell() global
    return Game.GetFormFromFile(0x812, "Lifewarden.esl") as Spell
EndFunction

; The delivery spell: one native heal, applied to each target of the chain with its own magnitude.
Spell Function CureSpell() global
    return Game.GetFormFromFile(0x813, "Lifewarden.esl") as Spell
EndFunction

; Called by the DLL at the first impact, on its own stack. akAsked is the target the cast was asked for
; (the player for the cast on oneself). The script hands the DLL the group the quadro lists; the DLL
; adds the player, picks every next target and calls OnHop at each impact.
Function OnBeat(int aiId, Actor akAsked) global
    Actor player = Game.GetPlayer()
    Spell cure = CureSpell()
    Actor[] members = Lodestone.GroupGetMembers()
    float mag = cure.GetNthEffectMagnitude(0) * (1.0 + LFW_Mara.GuardBonus(true))
    ; Long Thread: one more jump (3, the limit of the DLL). Unbroken Thread: each jump keeps 85% or 95%, and not 75%.
    int jumps = 2 + LFW_Mara.Rank("long_thread")
    float keep = 0.75 + 0.10 * LFW_Mara.Rank("unbroken_thread")
    bool ok = LFW_Native.ChainBegin(aiId, akAsked, members, 600.0, jumps, keep, mag)
    LFW_Mara.Log("chain id=" + aiId + " asked=" + akAsked.GetDisplayName() + " magnitude=" + mag + " jumps=" + jumps + " keep=" + keep + " accepted=" + ok)
EndFunction

; Called by the DLL when a cast ended and no impact of it landed (nobody received the cure): the
; magicka of the hand spell is returned once, with no experience.
Function OnEnd(int aiId) global
    LFW_Mara.ReturnCostOf(aiId, Game.GetPlayer(), HandSpell(), "chain id=" + aiId + " reached nobody")
EndFunction

; Called by the DLL at each impact that still has a target standing. aiHop is 0 for the first.
; The cure is cast by the player, so the school experience is the player's; it is granted once
; per cast, at the first hit that lands.
Function OnHop(int aiId, Actor akTarget, int aiHop, float afMagnitude) global
    Actor player = Game.GetPlayer()
    Spell cure = CureSpell()
    float before = akTarget.GetActorValue("Health")
    bool ok = False
    if akTarget == player || !LFW_Native.IsDowned(akTarget)
        ok = Lodestone.ApplySpellTo(cure, akTarget, player, afMagnitude, false)
    else
        LFW_Mara.Log("chain id=" + aiId + " hop=" + aiHop + ": " + akTarget.GetDisplayName() + " fell before the impact (downed); nothing applied")
    endIf
    if ok
        float got = LFW_Mara.Healed(akTarget, before)
        LFW_Native.ChainHealed(aiId, got, afMagnitude)
        LFW_Mara.Selfless(player, akTarget, got)
        LFW_Native.TwilightCure()
    endIf
    ; The experience is paid by the DLL when the cast ends: the life of every hop over the magnitude of one.
    LFW_Native.ChainResult(aiId, aiHop, ok)
    LFW_Mara.Log("chain id=" + aiId + " hop=" + aiHop + " target=" + akTarget.GetDisplayName() + " magnitude=" + afMagnitude + " applied=" + ok + " hp before=" + before)
EndFunction
