Scriptname LFW_ThreadCastEffect extends ActiveMagicEffect
{Effect of the Kynareth's Thread hand spell. It lasts zero seconds and keeps nothing: it picks the
target, asks the DLL for the gesture, and returns the cost when the DLL refuses (a gesture of
any spell is still before its cure). The DLL calls LFW_Thread.OnBeat at the first impact.}

Event OnEffectStart(Actor akTarget, Actor akCaster)
    String[] why = new String[1]
    Actor tgt = LFW_Mara.Resolve(akCaster, why)
    int id = LFW_Native.StartChain(tgt)
    if id == 0
        int cost = LFW_Thread.HandSpell().GetEffectiveMagickaCost(akCaster)
        akCaster.RestoreActorValue("Magicka", cost)
        LFW_Mara.Log("chain cast refused: requested=" + tgt.GetDisplayName() + " reason=" + why[0] + " cost returned=" + cost)
        return
    endIf
    LFW_Native.NoteCost(id, LFW_Thread.HandSpell().GetEffectiveMagickaCost(akCaster))
    LFW_Mara.Log("chain cast id=" + id + " requested=" + tgt.GetDisplayName() + " (" + why[0] + ") hp=" + tgt.GetActorValue("Health"))
EndEvent
