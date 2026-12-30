Scriptname LFW_MCM extends SKI_ConfigBase
{Lifewarden: the settings menu. One page. It shows and changes only what the script that owns it keeps: the key and the
points belong to LFW_TalentsPlayer (on the alias of the talent quest), the spells are the ones of the plugin.}

; The talent quest: its alias 0 carries LFW_TalentsPlayer.
Quest Property Talents Auto

Int OptionKey
Int OptionMods
Int OptionTurn
Int OptionOpen
Int OptionPoints
Int OptionSpent
Int[] SpellOptions

Int Function GetVersion()
    Return 1
EndFunction

Event OnConfigInit()
    ModName = "Lifewarden"
EndEvent

LFW_TalentsPlayer Function Owner()
    If Talents == None
        Return None
    EndIf
    Return Talents.GetAlias(0) as LFW_TalentsPlayer
EndFunction

; The nine hand spells, in the order of the price table: object id in Lifewarden.esl, and the tier of their tome (0, 1, 2).
Int Function SpellId(Int aiIndex)
    Int[] ids = new Int[9]
    ids[0] = 0x802
    ids[1] = 0x806
    ids[2] = 0x819
    ids[3] = 0x80A
    ids[4] = 0x812
    ids[5] = 0x828
    ids[6] = 0x80E
    ids[7] = 0x816
    ids[8] = 0x83A
    Return ids[aiIndex]
EndFunction

Int Function TierOf(Int aiIndex)
    Return aiIndex / 3
EndFunction

String Function TierName(Int aiTier)
    If aiTier == 0
        Return "$LFW_TierApprentice"
    ElseIf aiTier == 1
        Return "$LFW_TierAdept"
    EndIf
    Return "$LFW_TierExpert"
EndFunction

Spell Function SpellAt(Int aiIndex)
    Return Game.GetFormFromFile(SpellId(aiIndex), "Lifewarden.esl") as Spell
EndFunction

Event OnPageReset(String asPage)
    SetCursorFillMode(TOP_TO_BOTTOM)
    SpellOptions = new Int[9]
    OptionKey = -1
    OptionMods = -1
    OptionTurn = -1
    OptionOpen = -1
    OptionPoints = -1
    OptionSpent = -1
    LFW_TalentsPlayer owner = Owner()
    Bool ready = owner != None && owner.PanelReady()
    ; Without the optional talents package the tree is not registered: the talents and their key are not shown.
    Bool showTalents = owner == None || !owner.TreeMissing()
    ; Left: the talents. Right: the nine spells (on the left when there are no talents).
    SetCursorPosition(0)
    If showTalents
        AddHeaderOption("$LFW_HeaderTalents")
    EndIf
    If owner == None
        AddTextOption("$LFW_NoOwner", "", OPTION_FLAG_DISABLED)
    ElseIf !showTalents
        ; nothing
    ElseIf !LFW_Native.LodestoneLoaded()
        AddTextOption("$LFW_NeedLodestone", "", OPTION_FLAG_DISABLED)
    ElseIf !ready
        AddTextOption("$LFW_LodestoneNotReady", "", OPTION_FLAG_DISABLED)
    EndIf
    If owner != None && showTalents
        OptionKey = AddKeyMapOption("$LFW_Key", KeyShown(owner.GetKey()), OPTION_FLAG_WITH_UNMAP)
        ; The modifier is always on: it is kept by itself and can be chosen before the key. Without a key nothing is bound.
        OptionMods = AddMenuOption("$LFW_Modifier", ModifierLabel(owner.GetModifiers()), OPTION_FLAG_NONE)
        OptionOpen = AddTextOption("$LFW_OpenPanel", "", FlagFor(ready))
        If ready
            OptionPoints = AddTextOption("$LFW_PointsFree", owner.FreePoints(), OPTION_FLAG_DISABLED)
            OptionSpent = AddTextOption("$LFW_PointsSpent", owner.SpentPoints(), OPTION_FLAG_DISABLED)
        Else
            OptionPoints = AddTextOption("$LFW_PointsFree", "-", OPTION_FLAG_DISABLED)
            OptionSpent = AddTextOption("$LFW_PointsSpent", "-", OPTION_FLAG_DISABLED)
        EndIf
    EndIf
    ; The option of the turn closes the left column, after the talents; the right column holds only the nine spells.
    If owner != None
        If showTalents
            AddEmptyOption()
        EndIf
        OptionTurn = AddToggleOption("$LFW_TurnToTarget", owner.GetTurn())
    EndIf
    SetCursorPosition(1)
    AddHeaderOption("$LFW_HeaderSpells")
    Actor player = Game.GetPlayer()
    Int i = 0
    While i < 9
        Spell hand = SpellAt(i)
        If hand == None
            SpellOptions[i] = AddTextOption("$LFW_SpellMissing", "", OPTION_FLAG_DISABLED)
        ElseIf player.HasSpell(hand)
            SpellOptions[i] = AddTextOption(hand.GetName(), "$LFW_Known", OPTION_FLAG_DISABLED)
        Else
            SpellOptions[i] = AddTextOption(hand.GetName(), TierName(TierOf(i)), OPTION_FLAG_DISABLED)
        EndIf
        i += 1
    EndWhile
EndEvent

Int Function FlagFor(Bool abAvailable)
    If abAvailable
        Return OPTION_FLAG_NONE
    EndIf
    Return OPTION_FLAG_DISABLED
EndFunction

Event OnOptionSelect(Int aiOption)
    If aiOption == OptionTurn
        LFW_TalentsPlayer turner = Owner()
        If turner != None
            turner.SetTurn(!turner.GetTurn())
            SetToggleOptionValue(OptionTurn, turner.GetTurn())
        EndIf
        Return
    EndIf
    If aiOption == OptionOpen
        LFW_TalentsPlayer owner = Owner()
        If owner != None && owner.PanelReady()
            owner.OpenWhenFree()
            ShowMessage("$LFW_MsgOpenLater", False)
        EndIf
    EndIf
EndEvent

Event OnOptionKeyMapChange(Int aiOption, Int aiKeyCode, String asConflictControl, String asConflictName)
    If aiOption != OptionKey
        Return
    EndIf
    String holder = asConflictControl
    If holder != "" && asConflictName != ""
        holder += " (" + asConflictName + ")"
    EndIf
    LFW_TalentsPlayer owner = Owner()
    If owner != None
        SetKey(aiKeyCode, owner.GetModifiers(), holder)
    EndIf
EndEvent

; The key option shows nothing for no key: a stored 0 is shown as -1, which SkyUI draws as an empty slot.
Int Function KeyShown(Int aiKey)
    If aiKey <= 0
        Return -1
    EndIf
    Return aiKey
EndFunction

; The choices in the order they are listed, as the Lodestone counts them: 1 Shift, 2 Ctrl and 4 Alt, added together.
Int[] Function ModifierChoices()
    Int[] choices = new Int[7]
    choices[0] = 0
    choices[1] = 1
    choices[2] = 2
    choices[3] = 4
    choices[4] = 3
    choices[5] = 5
    choices[6] = 6
    Return choices
EndFunction

String Function ModifierLabel(Int aiMods)
    If aiMods == 1
        Return "$LFW_ModShift"
    ElseIf aiMods == 2
        Return "$LFW_ModCtrl"
    ElseIf aiMods == 4
        Return "$LFW_ModAlt"
    ElseIf aiMods == 3
        Return "$LFW_ModShiftCtrl"
    ElseIf aiMods == 5
        Return "$LFW_ModShiftAlt"
    ElseIf aiMods == 6
        Return "$LFW_ModCtrlAlt"
    EndIf
    Return "$LFW_ModNone"
EndFunction

Event OnOptionMenuOpen(Int aiOption)
    If aiOption != OptionMods
        Return
    EndIf
    LFW_TalentsPlayer owner = Owner()
    Int[] choices = ModifierChoices()
    String[] labels = new String[7]
    Int i = 0
    While i < 7
        labels[i] = ModifierLabel(choices[i])
        i += 1
    EndWhile
    SetMenuDialogOptions(labels)
    If owner != None
        SetMenuDialogStartIndex(choices.Find(owner.GetModifiers()))
    EndIf
    SetMenuDialogDefaultIndex(0)
EndEvent

Event OnOptionMenuAccept(Int aiOption, Int aiIndex)
    If aiOption == OptionMods && aiIndex >= 0
        SetModifiers(ModifierChoices()[aiIndex])
    EndIf
EndEvent

Function SetModifiers(Int aiMods)
    LFW_TalentsPlayer owner = Owner()
    If owner == None
        Return
    EndIf
    Int scanCode = owner.GetKey()
    String holder = ""
    If scanCode > 0
        holder = Input.GetMappedControl(scanCode)
    EndIf
    SetKey(scanCode, aiMods, holder)
EndFunction

; asHolder is who else answers to the bare key, and it only matters to a key used alone: a combination is claimed from everybody.
; A refused key (a mouse button, a pad button) or a refused claim leaves the old combination.
Function SetKey(Int aiKey, Int aiMods, String asHolder)
    LFW_TalentsPlayer owner = Owner()
    If owner == None
        Return
    EndIf
    If aiKey < 0
        aiKey = 0
    EndIf
    If aiKey == owner.GetKey() && aiMods == owner.GetModifiers()
        Return
    EndIf
    ; Esc, Shift, Ctrl and Alt cannot be the key: Esc closes the menu and the other three are the modifiers.
    If aiKey > 255 || aiKey == 1 || aiKey == 29 || aiKey == 42 || aiKey == 54 || aiKey == 56 || aiKey == 157 || aiKey == 184
        ShowMessage("$LFW_MsgKeyUnusable", False)
        Return
    EndIf
    If aiKey > 0 && aiMods == 0 && asHolder != ""
        ; The key was somebody else's: ask first, and a No keeps the old key.
        If !ShowMessage("$LFW_MsgKeyShared{" + asHolder + "}", True, "$Yes", "$No")
            Return
        EndIf
    EndIf
    Int result = owner.ChangeKey(aiKey, aiMods)
    If result == -4
        ShowMessage("$LFW_MsgKeyOwned{" + Lodestone.GetChordOwner(aiKey, aiMods) + "}", False)
    ElseIf result == -1
        ShowMessage("$LFW_MsgKeyUnusable", False)
    ElseIf result < 0
        ShowMessage("$LFW_MsgKeyRefused{" + result + "}", False)
    Else
        SetKeyMapOptionValue(OptionKey, KeyShown(aiKey), True)
        SetMenuOptionValue(OptionMods, ModifierLabel(aiMods))
    EndIf
EndFunction

; Other menus ask who holds a key: ours tells them.
String Function GetCustomControl(Int aiKeyCode)
    LFW_TalentsPlayer owner = Owner()
    If owner != None && aiKeyCode > 0 && aiKeyCode == owner.GetKey() && owner.GetModifiers() == 0
        Return "Open the Lifewarden talent panel"
    EndIf
    Return ""
EndFunction

Event OnOptionDefault(Int aiOption)
    If aiOption == OptionTurn
        LFW_TalentsPlayer turner = Owner()
        If turner != None
            turner.SetTurn(True)
            SetToggleOptionValue(OptionTurn, True)
        EndIf
    ElseIf aiOption == OptionKey
        ; Clearing the key leaves the modifier as it is.
        LFW_TalentsPlayer keyOwner = Owner()
        If keyOwner != None
            SetKey(0, keyOwner.GetModifiers(), "")
        EndIf
    ElseIf aiOption == OptionMods
        SetModifiers(0)
    EndIf
EndEvent

Event OnOptionHighlight(Int aiOption)
    If aiOption == OptionKey
        SetInfoText("$LFW_HintKey")
    ElseIf aiOption == OptionMods
        SetInfoText("$LFW_HintModifier")
    ElseIf aiOption == OptionTurn
        SetInfoText("$LFW_HintTurn")
    ElseIf aiOption == OptionOpen
        SetInfoText("$LFW_HintOpen")
    ElseIf aiOption == OptionPoints
        SetInfoText("$LFW_HintPoints")
    ElseIf aiOption == OptionSpent
        SetInfoText("$LFW_HintSpent")
    ElseIf SpellOptions.Find(aiOption) >= 0
        SetInfoText(SpellHint(SpellOptions.Find(aiOption)))
    EndIf
EndEvent

; Who sells the tome of each tier. The text of a spell the player knows says so.
String Function SpellHint(Int aiIndex)
    Spell hand = SpellAt(aiIndex)
    If hand != None && Game.GetPlayer().HasSpell(hand)
        Return "$LFW_HintKnown"
    EndIf
    Int tier = TierOf(aiIndex)
    If tier == 0
        Return "$LFW_HintSoldApprentice"
    ElseIf tier == 1
        Return "$LFW_HintSoldAdept"
    EndIf
    Return "$LFW_HintSoldExpert"
EndFunction
