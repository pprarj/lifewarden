Scriptname LFW_Blessing Hidden
{Mara's Blessing helpers: the two spells and the functions the DLL calls. The DLL counts the time and picks who stands inside the circle at the cure instant; this script only delivers.}

Spell Function HandSpell() global
    return Game.GetFormFromFile(0x816, "Lifewarden.esl") as Spell
EndFunction

; The delivery spell: one native heal of the same magnitude on every ally in the circle.
Spell Function CureSpell() global
    return Game.GetFormFromFile(0x817, "Lifewarden.esl") as Spell
EndFunction

; Called by the DLL at the cure instant, on its own stack, with the allies inside the circle at the instant, each once, the player among them
; when inside. Every one gets the same magnitude, not divided; the experience is granted once.
Function OnGive(int aiId, Actor[] akWho) global
    Actor player = Game.GetPlayer()
    Spell cure = CureSpell()
    int given = 0
    int hurt = 0
    float healedSum = 0.0
    float bonus = LFW_Mara.GuardBonus(true)
    int i = 0
    ; The cure goes to everyone first and the lives are read after, so that one ally who was full does not hold the next one back.
    float[] befores = new float[128]
    bool[] woundeds = new bool[128]
    bool[] applieds = new bool[128]
    ; No None test on the array: comparing an array with None is itself what raises "Cannot cast from None to Actor[]". The DLL calls this only with a non-empty list.
    while i < akWho.Length && i < 128
        Actor who = akWho[i]
        if who != None
            befores[i] = who.GetActorValue("Health")
            woundeds[i] = who.GetActorValuePercentage("Health") < 0.999
            applieds[i] = LFW_Mara.Give(player, cure, who, bonus)
            LFW_Mara.Log("blessing id=" + aiId + " ally=" + who.GetDisplayName() + " applied=" + applieds[i] + " hp before=" + befores[i])
        endIf
        i += 1
    endWhile
    i = 0
    while i < akWho.Length && i < 128
        Actor who = akWho[i]
        if who != None && applieds[i]
            float got = LFW_Mara.Healed(who, befores[i])
            healedSum += got
            LFW_Mara.Selfless(player, who, got)
            given += 1
            if woundeds[i]
                hurt += 1
            endIf
        endIf
        i += 1
    endWhile
    if given > 0
        LFW_Mara.Pay(HandSpell(), healedSum / (cure.GetNthEffectMagnitude(0) * (1.0 + bonus)))
        ; Gathered Blessing: 10% of the cost charged back for each wounded ally healed beyond the first.
        if LFW_Mara.Rank("gathered_blessing") > 0 && hurt > 1
            float charged = LFW_Native.TakeCost(aiId)
            if charged < 0.0
                charged = HandSpell().GetEffectiveMagickaCost(player)
            endIf
            float back = charged * 0.10 * (hurt - 1)
            player.RestoreActorValue("Magicka", back)
            LFW_Mara.Log("blessing id=" + aiId + " gathered: " + hurt + " wounded, magicka returned=" + back)
        endIf
    else
        LFW_Mara.ReturnCostOf(aiId, player, HandSpell(), "blessing id=" + aiId + ": the Lodestone applied nothing")
    endIf
EndFunction

; Called by the DLL when nobody stood inside the circle at the instant (or the list of the group did not arrive in time):
; the magicka of the hand spell is returned once, with no experience.
Function OnNobody(int aiId) global
    LFW_Mara.ReturnCostOf(aiId, Game.GetPlayer(), HandSpell(), "blessing id=" + aiId + ": nobody inside the circle")
EndFunction
