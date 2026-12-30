Scriptname LFW_MaraCastEffect extends ActiveMagicEffect
{Effect of the Mara's Touch hand spell. It lasts zero seconds and keeps nothing: it
picks the target, asks the DLL for the gesture, and returns the cost when the DLL
refuses. The DLL calls LFW_Mara.OnBeat at the cure instant.}

Event OnEffectStart(Actor akTarget, Actor akCaster)
    String[] why = new String[1]
    Actor tgt = LFW_Mara.Resolve(akCaster, why)
    int id = LFW_Native.StartTouch(tgt)
    if id == 0
        int cost = LFW_Mara.TouchSpell().GetEffectiveMagickaCost(akCaster)
        akCaster.RestoreActorValue("Magicka", cost)
        LFW_Mara.Log("cast refused: requested=" + tgt.GetDisplayName() + " reason=" + why[0] + " cost returned=" + cost)
        return
    endIf
    LFW_Native.NoteCost(id, LFW_Mara.TouchSpell().GetEffectiveMagickaCost(akCaster))
    LFW_Mara.Log("cast id=" + id + " requested=" + tgt.GetDisplayName() + " (" + why[0] + ") hp=" + tgt.GetActorValue("Health"))
EndEvent
