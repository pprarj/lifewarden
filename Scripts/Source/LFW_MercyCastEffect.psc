Scriptname LFW_MercyCastEffect extends ActiveMagicEffect
{Effect of the Mercy of Arkay hand spell. It lasts zero seconds and keeps nothing: it takes the
selected group member, asks the DLL for the gesture and returns the cost when the DLL refuses.
The engine check of the cast already stopped the spell when no ally was down, so a refusal here
is the rare case (another gesture in the air). The DLL calls LFW_Mercy.OnBeat at the pulse.}

Event OnEffectStart(Actor akTarget, Actor akCaster)
    Actor sel = Lodestone.GroupGetSelected()
    int id = 0
    if sel != None && sel != akCaster
        id = LFW_Native.StartMercy(sel)
    endIf
    if id == 0
        int cost = LFW_Mercy.HandSpell().GetEffectiveMagickaCost(akCaster)
        akCaster.RestoreActorValue("Magicka", cost)
        LFW_Mara.Log("mercy cast refused: selected=" + sel + " cost returned=" + cost)
        return
    endIf
    LFW_Native.NoteCost(id, LFW_Mercy.HandSpell().GetEffectiveMagickaCost(akCaster))
    LFW_Mara.Log("mercy cast id=" + id + " requested=" + sel.GetDisplayName())
EndEvent
