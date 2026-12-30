Scriptname LFW_Mercy Hidden
{Mercy of Arkay helpers: the two spells and the function the DLL calls at the pulse.}

Spell Function HandSpell() global
    return Game.GetFormFromFile(0x80E, "Lifewarden.esl") as Spell
EndFunction

; The instant cure, magnitude 100, cast by the player on the fallen ally.
Spell Function CureSpell() global
    return Game.GetFormFromFile(0x80F, "Lifewarden.esl") as Spell
EndFunction

; Why the cure must not go out, or "" when it may. Unlike the cast check, it does not ask whether the
; ally still bleeds out: the pulse is 3 s after the cast and the cure is the same stroke that raises them.
String Function Refusal(Actor akPlayer, Actor akAsked) global
    if akAsked == None
        return "no target"
    endIf
    if akAsked == akPlayer
        return "target is the player"
    endIf
    if akAsked.IsDead()
        return "target is dead"
    endIf
    if !akAsked.Is3DLoaded()
        return "target not loaded"
    endIf
    float dist = akPlayer.GetDistance(akAsked)
    if dist > LFW_Mara.Range() + 100.0
        return "target out of range (" + dist + ")"
    endIf
    return ""
EndFunction

; The cure did not go out: the magicka is returned and the DLL is told, so no recharge starts.
Function Refuse(int aiId, Actor akPlayer, String asWhy) global
    float cost = LFW_Mara.ReturnCostOf(aiId, akPlayer, HandSpell(), asWhy)
    LFW_Native.MercyResult(aiId, false)
    LFW_Mara.Log("mercy id=" + aiId + " refused at the pulse: " + asWhy + " cost returned=" + cost)
EndFunction

; Called by the DLL at the pulse of the gesture, on its own stack. akAsked is the fallen ally the
; cast was asked for; it is never replaced by the player. On refusal the magicka is returned and the
; DLL is told, so no recharge starts. On delivery the DLL starts the 60 s recharge.
Function OnBeat(int aiId, Actor akAsked) global
    Actor player = Game.GetPlayer()
    String why = Refusal(player, akAsked)
    if why != ""
        Refuse(aiId, player, why)
        return
    endIf
    float before = akAsked.GetActorValue("Health")
    Spell cure = CureSpell()
    if !LFW_Mara.Give(player, cure, akAsked)
        Refuse(aiId, player, "the Lodestone applied nothing")
        return
    endIf
    LFW_Mara.Pay(HandSpell(), 1.0)
    LFW_Mara.Selfless(player, akAsked, LFW_Mara.Healed(akAsked, before))
    LFW_Native.MercyResult(aiId, true)
    LFW_Mara.Log("mercy id=" + aiId + " cure delivered to " + akAsked.GetDisplayName() + " hp before=" + before)
    if LFW_Mara.Rank("oath_of_light") > 0
        RaiseTheOthers(player, akAsked, cure)
    endIf
EndFunction

; Oath of Light: every other fallen ally of the group within reach is raised too, from the same cast (one cost, one
; recharge, one experience: the art stays on the chosen ally). Reach is measured from the player, as in Refusal.
Function RaiseTheOthers(Actor akPlayer, Actor akAsked, Spell akCure) global
    Actor[] members = Lodestone.GroupGetMembers()
    int i = 0
    int raised = 0
    while i < members.Length
        Actor who = members[i]
        if who != None && who != akPlayer && who != akAsked && !who.IsDead() && who.Is3DLoaded() && LFW_Native.IsDowned(who)
            if akPlayer.GetDistance(who) <= LFW_Mara.Range() + 100.0
                if LFW_Mara.Give(akPlayer, akCure, who)
                    raised += 1
                    LFW_Mara.Log("mercy oath: raised " + who.GetDisplayName())
                endIf
            endIf
        endIf
        i += 1
    endWhile
    LFW_Mara.Log("mercy oath: " + raised + " more raised")
EndFunction
