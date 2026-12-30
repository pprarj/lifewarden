Scriptname LFW_BlessingCastEffect extends ActiveMagicEffect
{Effect of the Mara's Blessing hand spell. It lasts zero seconds and keeps nothing: it asks the DLL for
the gesture and returns the cost when the DLL refuses (a gesture of any spell is still before its
cure). At the cure instant the DLL picks the allies inside the circle and calls LFW_Blessing.OnGive or OnNobody.}

Event OnEffectStart(Actor akTarget, Actor akCaster)
    int id = LFW_Native.StartBlessing()
    if id == 0
        int cost = LFW_Blessing.HandSpell().GetEffectiveMagickaCost(akCaster)
        akCaster.RestoreActorValue("Magicka", cost)
        LFW_Mara.Log("blessing cast refused: cost returned=" + cost)
        return
    endIf
    LFW_Native.NoteCost(id, LFW_Blessing.HandSpell().GetEffectiveMagickaCost(akCaster))
    ; The group goes to the DLL now, at the start of the gesture, so nothing waits after the cure instant.
    ; A list that comes after the instant is refused and changes nothing.
    Actor[] members = Lodestone.GroupGetMembers()
    bool ok = LFW_Native.BlessingBegin(id, members)
    LFW_Mara.Log("blessing cast id=" + id + " group handed=" + ok)
EndEvent
