Scriptname LFW_TalentsPlayer extends ReferenceAlias
{The player alias of the talent quest. It publishes the Restoration readings to the Lodestone talent engine, credits the
points, reads the rank of each of the 26 talents and opens the panel from the key set in the menu (LFW_MCM).
The state that must survive a save lives in this script: the highest base Restoration seen (the peak, which the thresholds
read, so becoming Legendary takes nothing away), the way the first credit was made and the key of the panel.}

Int Property MinVersion = 1066000 AutoReadOnly
Int Property InitialCap = 25 AutoReadOnly

String tree = "lfw.healer"
String source = "lfw.restoration"
; The highest base Restoration seen. Never goes down.
Float peak = -1.0
; "" until the first credit succeeds, then "start" (a character who begins within the cap) or "migrate" (a save that
; already had skill). The motor treats both as once-only and idempotent.
String creditMode = ""
Float origin = -1.0
Int boundKey = 0
; The modifiers (1 Shift, 2 Ctrl, 4 Alt, added) the key is bound with. 0 is the key alone.
Int boundMods = 0
; Whether the caster turns toward the ally of a cast. The menu sets it, the DLL keeps it.
Bool turnOn = True
; True while the tree is not registered and the effects sit at their factory values.
Bool noTree = False
; The key of the panel, as the menu sets it. 0 means no key.
Int keyCode = 0
; The modifiers of the key, as the menu sets them. A save of 0.19.5 has none.
Int modCode = 0
; Counts the tries left to open the panel once the menu that asked for it is closed.
Int openTries = 0
Int[] ranks

Event OnInit()
    Arm()
EndEvent

Event OnPlayerLoadGame()
    Arm()
EndEvent

; Every load: the three engine events, the key and a first synchronization.
Function Arm()
    ; The DLL forgets the option at a load: it is sent again, with or without Lodestone.
    PushTurn()
    ; A pending request to open the panel is not carried across a load: it was made in a menu of the session before.
    openTries = 0
    If !LFW_Native.LodestoneLoaded()
        ; No Lodestone: the talents have nothing to run on, and nothing here may call it. The DLL has already told the player.
        Return
    EndIf
    RegisterForModEvent("LodestoneTalentsReady", "Refresh")
    RegisterForModEvent("LodestoneTalentsChanged", "Refresh")
    RegisterForModEvent("LodestoneTalentsDormancy", "Notice")
    ; The DLL sends this when the player's Restoration rises, so the point arrives at once and not at the next load.
    RegisterForModEvent("LFW_RestorationUp", "Refresh")
    ; One event name per combination of modifiers: the event only brings the key.
    Int mods = 1
    While mods < 8
        RegisterForModEvent(ChordEvent(mods), "OnChord")
        mods += 1
    EndWhile
    ; A chord claim does not survive a load: it is made again here, and a key used alone is registered again.
    boundKey = 0
    boundMods = 0
    Rebind()
    RegisterForSingleUpdate(0.5)
EndFunction

String Function ChordEvent(Int aiMods)
    Return "LFW_Chord" + aiMods
EndFunction

; Gives the bound combination back and takes the one of the menu. Negative: the claim was refused (-4 is a chord somebody
; else holds, -1 a key that cannot be claimed) and nothing is bound.
Int Function Rebind()
    If boundKey > 0
        If boundMods == 0
            UnregisterForKey(boundKey)
        Else
            Lodestone.ReleaseChord(boundKey, boundMods, ChordEvent(boundMods))
        EndIf
    EndIf
    boundKey = 0
    boundMods = 0
    If keyCode <= 0
        Return 0
    EndIf
    If modCode == 0
        RegisterForKey(keyCode)
    Else
        Int result = Lodestone.ClaimChord(keyCode, modCode, ChordEvent(modCode))
        If result < 0
            LFW_Native.Log("Talents: claim key=" + keyCode + " modifiers=" + modCode + " refused result=" + result + " owner=" + Lodestone.GetChordOwner(keyCode, modCode))
            Return result
        EndIf
    EndIf
    boundKey = keyCode
    boundMods = modCode
    Return 0
EndFunction

Event Refresh(String evt, String data, Float num, Form sender)
    RegisterForSingleUpdate(0.2)
EndEvent

Event Notice(String evt, String data, Float num, Form sender)
    ; Dormancy notices are not requested (TalentNotices stays off); nothing to show.
EndEvent

Bool Function Ready()
    If Lodestone.GetVersion() < MinVersion
        Return False
    EndIf
    Return Lodestone.TalentApiVersion() >= 1 && Lodestone.TalentHasCapability("talents-v1") && Lodestone.TalentReady()
EndFunction

Event OnUpdate()
    If openTries > 0
        If Utility.IsInMenuMode()
            openTries -= 1
            RegisterForSingleUpdate(1.0)
            Return
        EndIf
        openTries = 0
        OpenPanel()
    EndIf
    If !Ready()
        If Lodestone.GetVersion() >= MinVersion
            RegisterForSingleUpdate(3.0)
        EndIf
        Return
    EndIf
    If !TreeRegistered()
        ; The engine is up and the tree is not there (the optional talents package is not installed): no retry, every effect at
        ; its factory value and the hidden perks off.
        GoFactory()
        Return
    EndIf
    noTree = False
    If !Sync(GetOwningQuest(), Lodestone.TalentSession())
        RegisterForSingleUpdate(5.0)
    EndIf
EndEvent

; True when the engine lists the tree of this mod. Only meaningful once Ready() answers.
Bool Function TreeRegistered()
    Return Lodestone.TalentTrees("lfw").Find(tree) >= 0
EndFunction

; The talents are not there: nothing is bought, so every number is the one of the plugin.
Function GoFactory()
    If !noTree
        LFW_Native.Log("Talents: the tree " + tree + " is not registered; effects at factory values, the talents are off")
    EndIf
    noTree = True
    String[] names = TalentNames()
    Int[] zeros = Utility.CreateIntArray(names.Length, 0)
    ranks = zeros
    Reconcile(names, zeros)
EndFunction

; True when the engine answers and the tree is missing: the menu hides the talents and their key.
Bool Function TreeMissing()
    Return LFW_Native.LodestoneLoaded() && Ready() && !TreeRegistered()
EndFunction

; One pass: publish, credit, read the ranks, reconcile. Every step writes the total, never a sum, so a second pass
; changes nothing. False when the engine moved under it (a new session, a stale quote): the caller tries again.
Bool Function Sync(Quest owner, String session)
    If session == ""
        Return False
    EndIf
    Float base = Game.GetPlayer().GetBaseActorValue("Restoration")
    If base > peak
        peak = base
    EndIf
    String[] ids = new String[2]
    ids[0] = "lfw.peak"
    ids[1] = "lfw.base"
    Float[] values = new Float[2]
    values[0] = peak
    values[1] = base
    If Lodestone.TalentPublish(owner, session, "lfw", ids, values) != "ok"
        Return False
    EndIf
    ; The source of the points: the peak plus the Intelligence Matters bonus (0 without the mod; the DLL reads it).
    Float total = peak + LFW_Native.ImBonus() as Float
    String mode = creditMode
    Float first = origin
    If mode == ""
        first = total
        mode = "migrate"
        If total <= InitialCap as Float
            mode = "start"
        EndIf
    EndIf
    String result = Lodestone.TalentPeak(owner, session, tree, source, mode, first)
    If result != "ok" && result != "duplicate"
        LFW_Native.Log("Talents: credit " + mode + " refused: " + result)
        Return False
    EndIf
    creditMode = mode
    origin = first
    result = Lodestone.TalentPeak(owner, session, tree, source, "advance", total)
    If result != "ok" && result != "duplicate"
        LFW_Native.Log("Talents: credit advance refused: " + result)
        Return False
    EndIf
    String quote = Lodestone.TalentToken(tree)
    String[] names = TalentNames()
    ; -1 is a talent the engine did not answer for: it is not zero, and its effect is left as the last pass set it.
    Int[] now = Utility.CreateIntArray(names.Length, -1)
    Int bought = 0
    Int i = 0
    While i < names.Length
        Int rank = Lodestone.TalentRank(tree, "lfw." + names[i])
        If rank >= 0
            now[i] = rank
            bought += rank
        EndIf
        i += 1
    EndWhile
    If session != Lodestone.TalentSession() || quote == "" || quote != Lodestone.TalentToken(tree)
        Return False
    EndIf
    ranks = now
    LFW_Native.Log("Talents synced: mode=" + mode + " peak=" + peak + " source=" + total + " balance=" + Lodestone.TalentBalance(tree) + " ranks=" + bought)
    Reconcile(names, now)
    Return True
EndFunction

; The talents set what they change here, from the total of ranks and not from a delta. What a talent changes on a
; record lives in memory only, so every pass writes it again, and rank 0 puts the value of the plugin back.
; A rank of -1 (the engine did not answer) leaves that talent as the last pass set it.
Function Reconcile(String[] names, Int[] now)
    ; Twilight may have a spell cheaper in memory right now: the discount comes off before this pass writes a cost of its own,
    ; and goes on again at the end. A level the engine did not answer (-1) leaves it as it was.
    Int twilight = now[names.Find("twilight")]
    If twilight >= 0
        LFW_Native.TwilightEnable(false)
    EndIf
    Int r = now[names.Find("gentle_hands")]
    If r >= 0
        ; Renewal lasts 12 s, 14 s or 16 s.
        LFW_Renewal.CureSpell().SetNthEffectDuration(0, 12 + 2 * r)
    EndIf
    r = now[names.Find("firm_aegis")]
    If r >= 0
        ; The shield holds 100, 125 or 150.
        LFW_Aegis.ShieldSpell().SetNthEffectMagnitude(0, 100.0 + 25.0 * r)
    EndIf
    r = now[names.Find("cold_edge")]
    If r >= 0
        ; The Shadow Blade costs 45, 41 or 36.
        Int cost = 45
        If r == 1
            cost = 41
        ElseIf r >= 2
            cost = 36
        EndIf
        LFW_Native.SetSpellCost(Game.GetFormFromFile(0x819, "Lifewarden.esl") as Spell, cost)
    EndIf
    r = now[names.Find("deep_wither")]
    If r >= 0
        ; Wither deals 5, 6 or 7 a second.
        (Game.GetFormFromFile(0x828, "Lifewarden.esl") as Spell).SetNthEffectMagnitude(0, 5.0 + r)
    EndIf
    ; The numbers kept in the DLL. Each is the final value for the level; -1 (the engine did not answer) keeps the last one.
    r = now[names.Find("shared_renewal")]
    If r >= 0
        LFW_Native.SetTuning("lfw_t_renewal", 3.0 + r)
    EndIf
    r = now[names.Find("quick_mercy")]
    If r >= 0
        LFW_Native.SetTuning("lfw_t_mercy", 60.0 - 15.0 * r)
    EndIf
    r = now[names.Find("far_reach")]
    If r >= 0
        LFW_Native.SetTuning("lfw_t_reach", 1100.0 + 275.0 * r)
    EndIf
    r = now[names.Find("tormentor")]
    If r >= 0
        LFW_Native.SetTuning("lfw_t_tormentor", r)
    EndIf
    r = now[names.Find("grave_tithe")]
    If r >= 0
        LFW_Native.SetTuning("lfw_t_grave", r)
    EndIf
    r = now[names.Find("spreading_rot")]
    If r >= 0
        LFW_Native.SetTuning("lfw_t_rot", r)
    EndIf
    r = now[names.Find("siphon")]
    If r >= 0
        LFW_Native.SetTuning("lfw_t_siphon", r)
    EndIf
    r = now[names.Find("hungry_embrace")]
    If r >= 0
        LFW_Native.SetTuning("lfw_t_embrace", 0.5 + 0.1 * r)
    EndIf
    r = now[names.Find("oath_of_shadow")]
    If r >= 0
        LFW_Native.SetTuning("lfw_t_oath", r)
    EndIf
    r = now[names.Find("twin_aegis")]
    If r >= 0
        LFW_Native.SetTuning("lfw_t_shield", 1.0 + r)
    EndIf
    ; The hidden perks of the blade: Open Wound (x1.2 or x1.4 on whoever is withering) and Executioner (x1.5 under 25% of
    ; the life). They are on the player only while the rank is bought; the save keeps the perk, so rank 0 takes it off.
    If twilight >= 0
        LFW_Native.TwilightEnable(twilight >= 1)
    EndIf
    Actor player = Game.GetPlayer()
    r = now[names.Find("open_wound")]
    If r >= 0
        SetPerk(player, 0x850, r == 1)
        SetPerk(player, 0x851, r >= 2)
    EndIf
    r = now[names.Find("executioner")]
    If r >= 0
        SetPerk(player, 0x852, r >= 1)
    EndIf
EndFunction

Function SetPerk(Actor akPlayer, Int aiId, Bool abOn)
    Perk hidden = Game.GetFormFromFile(aiId, "Lifewarden.esl") as Perk
    If hidden == None
        LFW_Native.Log("Talents: perk " + aiId + " not found")
        Return
    EndIf
    If abOn && !akPlayer.HasPerk(hidden)
        akPlayer.AddPerk(hidden)
    ElseIf !abOn && akPlayer.HasPerk(hidden)
        akPlayer.RemovePerk(hidden)
    EndIf
EndFunction

; The rank of one talent as the last pass read it (0 when unknown).
Int Function RankOf(String id)
    String[] names = TalentNames()
    Int i = names.Find(id)
    If i < 0 || ranks.Length != names.Length || ranks[i] < 0
        Return 0
    EndIf
    Return ranks[i]
EndFunction

; ---- what the menu reads and changes ----

Int Function GetKey()
    Return keyCode
EndFunction

Function PushTurn()
    If turnOn
        LFW_Native.SetTuning("lfw_o_turn", 1.0)
    Else
        LFW_Native.SetTuning("lfw_o_turn", 0.0)
    EndIf
EndFunction

Bool Function GetTurn()
    Return turnOn
EndFunction

Function SetTurn(Bool abOn)
    turnOn = abOn
    PushTurn()
EndFunction

Int Function GetModifiers()
    Return modCode
EndFunction

; 0 when the combination was taken (key 0 is valid: no key, and the modifier is kept), -1 when it cannot be one (only keyboard keys 1 to 255, and a
; modifier needs the Lodestone), another negative when the claim was refused (-4: somebody else holds the chord).
; A refusal leaves the old combination as it was.
Int Function ChangeKey(Int aiKey, Int aiMods)
    If aiKey < 0 || aiKey > 255 || aiMods < 0 || aiMods > 7
        Return -1
    EndIf
    If aiKey > 0 && aiMods != 0 && !LFW_Native.LodestoneLoaded()
        Return -1
    EndIf
    Int oldKey = keyCode
    Int oldMods = modCode
    keyCode = aiKey
    modCode = aiMods
    Int result = Rebind()
    If result < 0
        keyCode = oldKey
        modCode = oldMods
        Rebind()
        Return result
    EndIf
    LFW_Native.Log("Talents: key set to " + keyCode + " modifiers=" + modCode)
    Return 0
EndFunction

; True when the Lodestone is there, new enough, and its talent engine answers.
Bool Function PanelReady()
    If !LFW_Native.LodestoneLoaded()
        Return False
    EndIf
    Return Ready()
EndFunction

Int Function FreePoints()
    If !PanelReady()
        Return -1
    EndIf
    Return Lodestone.TalentBalance(tree)
EndFunction

; The points the bought ranks cost, from the last pass. The costs are the ones of lfw.json (gen_talents.py --check compares
; them): one character per rank, '0' to '9' as the digit and ':' for ten.
Int Function SpentPoints()
    If ranks.Length != 26
        Return 0
    EndIf
    String[] costs = RankCosts()
    Int total = 0
    Int i = 0
    While i < 26
        Int r = ranks[i]
        Int k = 0
        While k < r && k < StringUtil.GetLength(costs[i])
            total += StringUtil.AsOrd(StringUtil.Substring(costs[i], k, 1)) - 48
            k += 1
        EndWhile
        i += 1
    EndWhile
    Return total
EndFunction

; The menu is open, and the panel cannot open over it: it opens as soon as the menu is closed.
Function OpenWhenFree()
    openTries = 120
    RegisterForSingleUpdate(1.0)
EndFunction

String[] Function RankCosts()
    String[] c = new String[26]
    c[0] = "22"
    c[1] = "33"
    c[2] = "33"
    c[3] = "4"
    c[4] = "33"
    c[5] = "33"
    c[6] = "4"
    c[7] = "33"
    c[8] = "6"
    c[9] = "6"
    c[10] = "6"
    c[11] = "222"
    c[12] = "4"
    c[13] = "33"
    c[14] = "4"
    c[15] = ":"
    c[16] = ":"
    c[17] = "22"
    c[18] = "33"
    c[19] = "4"
    c[20] = "33"
    c[21] = "4"
    c[22] = "33"
    c[23] = "6"
    c[24] = "6"
    c[25] = "6"
    Return c
EndFunction

; Only a key used alone comes here; a combination comes by OnChord.
Event OnKeyDown(Int code)
    If code != boundKey || boundKey <= 0 || boundMods != 0
        Return
    EndIf
    OpenPanel()
EndEvent

Event OnChord(String asEventName, String asPhase, Float afKey, Form akSender)
    If asPhase != "down"
        Return
    EndIf
    ; What follows "LFW_Chord" is the modifiers.
    Int mods = StringUtil.Substring(asEventName, 9) as Int
    If boundMods == 0 || mods != boundMods || (afKey as Int) != boundKey
        Return
    EndIf
    OpenPanel()
EndEvent

Function OpenPanel()
    If Utility.IsInMenuMode()
        Return
    EndIf
    ; Every way in comes here (the key, the combination, the button of the menu). In a fight the panel stays shut, and a request
    ; made from the menu ends here too: it is not kept for after the fight. A panel already open is not touched.
    If Game.GetPlayer().IsInCombat()
        LFW_Native.Log("Talents panel refused: in combat")
        Debug.Notification("You cannot open the talent tree in combat.")
        Return
    EndIf
    ; Opening the panel reads the sources first, which covers what no event announces (the Intelligence Matters bonus).
    If PanelReady()
        Sync(GetOwningQuest(), Lodestone.TalentSession())
    EndIf
    If !PanelReady()
        LFW_Native.Log("Talents panel refused: the engine is not ready")
    ElseIf !Lodestone.TalentHasCapability("talents-panel")
        LFW_Native.Log("Talents panel refused: capability talents-panel missing")
    Else
        String result = Lodestone.TalentOpen(tree)
        If result == "ok" || result == "opening"
            Return
        EndIf
        LFW_Native.Log("Talents panel refused: " + result)
    EndIf
    Debug.Notification("Talent panel unavailable. Check Lodestone, Magelight or Prisma UI.")
EndFunction

String[] Function TalentNames()
    String[] names = new String[26]
    names[0] = "gentle_hands"
    names[1] = "last_light"
    names[2] = "firm_aegis"
    names[3] = "long_thread"
    names[4] = "unbroken_thread"
    names[5] = "shared_renewal"
    names[6] = "gathered_blessing"
    names[7] = "quick_mercy"
    names[8] = "twin_aegis"
    names[9] = "keeper_of_one"
    names[10] = "keeper_of_many"
    names[11] = "devotion"
    names[12] = "far_reach"
    names[13] = "selfless"
    names[14] = "twilight"
    names[15] = "oath_of_light"
    names[16] = "oath_of_shadow"
    names[17] = "cold_edge"
    names[18] = "deep_wither"
    names[19] = "grave_tithe"
    names[20] = "open_wound"
    names[21] = "siphon"
    names[22] = "hungry_embrace"
    names[23] = "spreading_rot"
    names[24] = "executioner"
    names[25] = "tormentor"
    Return names
EndFunction
