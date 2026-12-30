Scriptname LFW_Aegis Hidden
{Aegis of Stendarr helpers: the two spells and the function the DLL calls at the instant the shield is applied.}

Spell Function HandSpell() global
    return Game.GetFormFromFile(0x80A, "Lifewarden.esl") as Spell
EndFunction

; The effect the DLL keeps the books of: temporary health, magnitude 100, longer than the 30 s the DLL allows.
Spell Function ShieldSpell() global
    return Game.GetFormFromFile(0x80B, "Lifewarden.esl") as Spell
EndFunction

; Called by the DLL at 2.00 s of the gesture, on its own stack. akAsked is the target the cast was
; asked for. The target rule is the one of Mara's Touch (the selected group member, or the player).
; One shield lives at a time: the DLL registers the new one and hands the previous one (same target
; or another) to the game thread, which gives back what the blows took and only then takes the
; temporary health away. The script waits for that to finish, bounded, BEFORE it delivers the new
; shield, so the new temporary health is never counted in the refund of the old one. The shield is
; cast by the player, so the school experience is the player's.
Function OnBeat(int aiId, Actor akAsked) global
    Actor player = Game.GetPlayer()
    String[] why = new String[1]
    Actor tgt = LFW_Mara.Resolve(player, why)
    Spell shield = ShieldSpell()
    float before = tgt.GetActorValue("Health")
    LFW_Native.SetTouchTarget(aiId, tgt)
    int waiting = LFW_Native.ShieldApply(aiId, tgt)
    int guard = 0
    while LFW_Native.ShieldEndsPending() && guard < 20
        Utility.Wait(0.05)
        guard += 1
    endWhile
    bool ok = LFW_Mara.Give(player, shield, tgt, LFW_Mara.GuardBonus(false))
    ; The experience is paid by the DLL when the shield ends, by the damage it took.
    if !ok
        LFW_Mara.ReturnCostOf(aiId, player, HandSpell(), "the Lodestone applied nothing")
    endIf
    LFW_Mara.Log("aegis id=" + aiId + " asked=" + akAsked.GetDisplayName() + " used=" + tgt.GetDisplayName() + " (" + why[0] + ") applied=" + ok + " hp before=" + before + " ends waiting=" + waiting + " waited=" + guard)
EndFunction
