Scriptname LFW_Native Hidden
{Natives of Lifewarden.dll. One gesture at a time among all the spells.

The DLL counts the time, plays the gesture, the sound and the effects, and
calls the global LFW_Mara.OnBeat(id, target asked for) at the cure instant (1.40 s
after StartTouch); the player is the target when none was asked for. The script
delivers the cure; the DLL never heals.}

; Starts Mara's Touch. Returns the cast id, or 0 when refused: a cast is still
; before its cure, or the DLL could not load its resources. The caller returns
; the cost it charged when it gets 0.
int Function StartTouch(Actor akTarget) global native

; Starts Renewal's gesture. Returns the cast id, or 0 when refused: a gesture of any spell is
; still before its cure, or the DLL could not load its resources. The DLL calls
; LFW_Renewal.OnBeat(id, asked) at 0.90 s.
int Function StartRenewal(Actor akTarget) global native

; Registers the Renewal effect the script is about to deliver to akTarget (one entry per
; target, up to three) and returns the actor that lost its effect to make room, or None. The
; caller ends that effect, and the one akTarget already has, before it delivers the new one.
Actor Function RenewalApply(int aiId, Actor akTarget) global native

; Says the script ended what had to end and is about to cast the Renewal effect on akTarget: the DLL
; counts the time the effect has to show up from here, not from RenewalApply.
Function RenewalDelivered(int aiId, Actor akTarget) global native

; Starts the Aegis gesture. Returns the cast id, or 0 when refused (same rule as StartRenewal).
int Function StartAegis(Actor akTarget) global native

; Starts the Mercy of Arkay gesture on the fallen ally. Returns the cast id, or 0 when refused.
int Function StartMercy(Actor akTarget) global native

; The script's answer at the pulse: abCured True when the cure was delivered (the 60 s recharge
; starts), False when it was refused (the art ends, no recharge).
Function MercyResult(int aiId, bool abCured) global native

; Registers the shield the script is about to deliver to akTarget. One shield lives at a time: the one
; it replaces (same target or another) is handed to the game thread, which gives back what the blows
; took and only then takes the temporary health away. Returns how many such ends are waiting.
int Function ShieldApply(int aiId, Actor akTarget) global native

; True while ended shields wait for the game thread. The script waits for false before it delivers the new shield.
bool Function ShieldEndsPending() global native

; Tells the DLL which actor the cure was delivered to, so the impact follows it.
; Call it from LFW_Mara.OnBeat after the target was revalidated.
Function SetTouchTarget(int aiId, Actor akTarget) global native

; Cancels a cast: pose, sound, effects and the clock, with no cure event.
; aiId 0 cancels whatever runs.
Function CancelTouch(int aiId = 0) global native

; The magicka a cast was charged, kept per cast id (the one a Start function returned) so a refusal
; after the gesture returns that amount. NoteCost saves it; TakeCost returns it once (negative when
; there is none: unknown id, already taken, or the game was loaded in between).
Function NoteCost(int aiId, float afCost) global native
float Function TakeCost(int aiId) global native

; Writes one line to Lifewarden.log, tagged as coming from a script.
Function Log(String asText) global native

; True while akActor is bleeding out (essential down or bleedout): the reading Mercy of Arkay uses. Only Mercy of Arkay raises a
; downed ally (D045); every other Lifewarden cure leaves them out.
bool Function IsDowned(Actor akActor) global native

; The points to hand to Game.AdvanceSkill for one payment of experience: 1.2 x the base cost of the hand spell x the part
; used (0 to 1) x (1 + 0.10 x devotion), divided by the use multiplier of Restoration read from its record. Writes the one line
; of the payment to the log. 0 when the part is 0 or the spell is not one of the nine of the table.
float Function XpPoints(Spell akHand, float afPart, int aiDevotion) global native

; What one hop of Kynareth's Thread gave back, and the magnitude it was applied with. The cast pays its experience at its end.
Function ChainHealed(int aiId, float afHealed, float afMagnitude) global native

; Twilight: the talent is bought or not (written on every load). TwilightCure: a cure reached someone; the shadow spells
; cost less for 8 s. The DLL sees the shadow hits by itself and makes the cures cost less in the same way.
Function TwilightEnable(bool abOn) global native

; The numbers the oath and cure talents change in the DLL, final values, never sums ("reach", "mercy", "renewal", "tormentor",
; "grave", "rot"). A load puts them all back to the plugin's before the talent pass writes them again. False for an unknown key.
bool Function SetTuning(string asKey, float afValue) global native
; How far the cures reach the selected ally (1100, or 1375 with Far Reach).
float Function Reach() global native
Function TwilightCure() global native

; major * 10000 + minor * 100 + patch
int Function GetVersion() global native

; Starts Kynareth's Thread. Returns the cast id, or 0 when refused (same rule as StartRenewal). The
; gesture is the one on an ally when akTarget is not the player, the one on oneself otherwise.
int Function StartChain(Actor akTarget) global native

; The script's answer at the first impact: the first target, the members of the group (the player is
; not in the list; the DLL adds it), the radius from the last target cured, the jumps after the first
; hit, the fraction each jump keeps and the magnitude of the first hit. False when aiId is not the
; running chain gesture.
bool Function ChainBegin(int aiId, Actor akFirst, Actor[] akMembers, float afRadius, int aiJumps, float afLoss, float afMagnitude) global native

; The answer to one impact (LFW_Thread.OnHop). Returns True once per cast, at the first one that landed:
; that one grants the experience.
bool Function ChainResult(int aiId, int aiHop, bool abApplied) global native

; Starts Mara's Blessing. Returns the cast id, or 0 when refused (a gesture of any spell is still
; before its cure).
int Function StartBlessing() global native

; The members of the group (the player is not in the list; the DLL adds it), handed over at the start
; of the gesture. At the cure instant the DLL reads positions, life and space, picks who stands inside
; the circle and calls LFW_Blessing.OnGive or LFW_Blessing.OnNobody. False when the cure instant of aiId
; has passed (the list is refused and changes nothing).
bool Function BlessingBegin(int aiId, Actor[] akMembers) global native

; Talent points. The bonus of Intelligence Matters: 1 point per 10 of permanent INT, up to 10; 0 when the mod is
; absent or its value cannot be read (one line in the log).
int Function ImBonus() global native

; Sets the magicka cost a hand spell carries on its record (the cost-override one), in memory only: a talent that
; makes a spell cheaper calls it on every load. Does nothing for a cost of zero or less.
Function SetSpellCost(Spell akSpell, int aiCost) global native

; True when Lodestone.dll is loaded. Without it no script of this mod may call the Lodestone class.
Bool Function LodestoneLoaded() global native
