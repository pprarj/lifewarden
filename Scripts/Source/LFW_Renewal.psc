Scriptname LFW_Renewal Hidden
{Renewal helpers: the two spells and the function the DLL calls at the instant the effect is applied.}

Spell Function HandSpell() global
    return Game.GetFormFromFile(0x806, "Lifewarden.esl") as Spell
EndFunction

; The effect the DLL watches on each target: a native heal per second for 12 s.
Spell Function CureSpell() global
    return Game.GetFormFromFile(0x807, "Lifewarden.esl") as Spell
EndFunction

; The effect of the cure, which the target carries while the cure runs.
MagicEffect Function CureEffect() global
    return Game.GetFormFromFile(0x805, "Lifewarden.esl") as MagicEffect
EndFunction

; Called by the DLL at 0.90 s of the gesture, on its own stack. akAsked is the target the
; cast was asked for. The target rule is the one of Mara's Touch (the selected group member,
; or the player). The DLL registers the effect and names the target that loses its effect to
; make room (the oldest of three). The script ends that one, and the one the new target already
; has, ONLY when the actor carries the effect, and delivers the new one only after the old one is
; gone from the actor's list (bounded wait, logged when it runs out): a dispel pasted before the
; cast takes the new effect down with it. The cure is cast by the player, so the school
; experience is the player's.
Function OnBeat(int aiId, Actor akAsked) global
    Actor player = Game.GetPlayer()
    String[] why = new String[1]
    Actor tgt = LFW_Mara.Resolve(player, why)
    Spell cure = CureSpell()
    MagicEffect cureFx = CureEffect()
    float before = tgt.GetActorValue("Health")
    LFW_Native.SetTouchTarget(aiId, tgt)
    Actor evicted = LFW_Native.RenewalApply(aiId, tgt)
    if evicted != None && evicted.HasMagicEffect(cureFx)
        evicted.DispelSpell(cure)
    endIf
    bool had = tgt.HasMagicEffect(cureFx)
    if had
        tgt.DispelSpell(cure)
    endIf
    int guard = 0
    while tgt.HasMagicEffect(cureFx) && guard < 20
        Utility.Wait(0.05)
        guard += 1
    endWhile
    bool stuck = tgt.HasMagicEffect(cureFx)
    LFW_Native.RenewalDelivered(aiId, tgt)
    bool ok = LFW_Mara.Give(player, cure, tgt, LFW_Mara.GuardBonus(false))
    ; The experience is paid by the DLL when the effect ends, by the life it gave back.
    if !ok
        LFW_Mara.ReturnCostOf(aiId, player, HandSpell(), "the Lodestone applied nothing")
    endIf
    LFW_Mara.Log("renewal id=" + aiId + " asked=" + akAsked.GetDisplayName() + " used=" + tgt.GetDisplayName() + " (" + why[0] + ") applied=" + ok + " hp before=" + before + " evicted=" + evicted + " had=" + had + " waited=" + guard + " stuck=" + stuck)
EndFunction
