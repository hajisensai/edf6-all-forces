# Current-world participants and pre-creation admission

Supported EDF.dll `678CCB46`. No game or installation changes were performed.

## Actor roster, not lobby membership

`5E0C80(TeamManager*, EnumCallback*)` is the native all-team enumerator. The manager
is `*(EDF+20B2978)`. It locks the manager at `+8`, walks the seven team records from
`manager+38` with stride `38h` until offset `188h`, and invokes callback slot 1 with
each node's `+20` GameObject. No team relationship, HP, or dead-state filter is applied.
This differs from `5E11D0`, which walks only friendly teams, and `775950`, which finds
a mission-index player only in team 0.

The callback in `mission_participants.cpp` recognizes the four existing Soldier classes
and collects the bound `Soldier+1ED0` User's EOS PUID at `User+18` when `User+48>=0`.
The User shared control block at Soldier `+1ED8` must be alive. Scene-deleted actors
(`+18 bit2`) are excluded; **dead/revivable players (`+2E8`) are included**.
The result counts actors. Split-screen actors may share a PUID; the transport de-duplicates
PUIDs only after deciding whether the actor snapshot is complete. Duplicate actor visits
are ignored, duplicate mission indices with different actors invalidate the snapshot.

`ReadMissionParticipants` returns the actual actor count and the native mission-start
expected count at `*(EDF+20B2890)+14FF8`. Capacity exhaustion, unreadable bound User,
or a manager/status/count change during traversal fails with both counts cleared.
An actor whose index exceeds the expected range invalidates the entire snapshot. Together
with unique mission indices, a matching actor count then proves coverage of every index
from zero through expected count minus one; indices such as `{0,9}` cannot seal a two-player world.

## Offline players have no User

The player creation at `1DC450` takes the same session test as the plugin's `InSession`
(`GameStatus+38 != -1` and the mode byte `+68 != 0`). Online it creates through `591130`,
which binds the User to `Soldier+1ED0` / `+1ED8` at `591254`. Offline it creates through
`591410`, which binds no User: the Soldier constructor (`58D40A` / `58D411`) leaves both
fields zero, so an offline player has neither `User+48` (mission index) nor `User+18`
(PUID). Its slot is the local pad index `54ED40` writes to `Soldier+338` (the pad object
at `+340`), and the player count is `GameStatus+14FF4` (`1D95BC` / `1D95F4` choose
`14FF4` offline and `14FF8` online by the same test; the offline paths `DB713`, `70F8CB`,
`8C3FB6` write only `14FF4`). `net_object_resolve.cpp` `Player` names a player by these:
online the User's index and PUID against `14FF8`, offline the pad index against `14FF4`
with no PUID. Until 2026-12-01 it read the User offline too, so every offline player
reference failed ("no live player": the custom ground vehicle never applied).

No pointer/address serves as an epoch. The support transport must reset its frozen cohort
from the genuine MissionStart/ResetScene lifecycle and allocate its own epoch. Manager
addresses may be reused. A user joining only the lobby creates no Soldier in these trees
and therefore does not alter the current-world cohort.

## Safe admission before creation

`591130(int missionIndex,matrix*,int flags)` looks up the session User by mission index,
calls `5A3F90`, and binds User to the created Soldier at `591254`.
Returning null from this function globally is unsafe:

- Caller `1DC525` checks null at `1DC544` and has a supported empty-output branch.
- Caller `22AC2F` immediately reads `[rax+30]` at `22AC3F` without a null check.
- Replacing `5A3F90` with null is also unsafe: `591254` unconditionally writes the result.

The second path is protected one level above: `22AB90` has exactly one direct caller,
`22B626`. It takes an explicit weak-result buffer in RDX and returns that buffer address
at `22B190`. Its caller checks `out.ctrl` at `22B637`, then the locked pointer at `22B694`.
`mission_participant_gate.cpp` wraps **this call**, preserves all ten Win64 arguments for
admitted users, and rejects by zeroing the output weak pair and returning its non-null
address. No Soldier is constructed, no reference is invented, and no destructor is needed
for that empty result.

`InstallMissionParticipantGate(bool(*allowed)(int) noexcept)` receives the shared transport
admission policy. Pre-seal setup must be allowed. Once the world roster is sealed, the
policy resolves a session User by mission index and compares its PUID with the frozen
actual-world set. Looking up that User before creation may use session metadata; it must
not turn the dynamic lobby roster into the quorum. This module deliberately does not own
the transport cache, EOS resolver, or its reset semantics.

`MissionParticipantGateReady()` confirms only the unsafe caller's upper guard. The
cooperating module separately protects the safe `1DC525` path. Online support must not
advertise full admission readiness until **both** guards and the resolver are available.

The install API optionally receives a `MissionPlayerCreated(index,const ObjRef&)` observer.
It runs only after a successful online native return with a live, matching weak identity.
Denied, empty, expired, scene-deleted and offline results are not observed. The transport
can record actual actors created since its Reset and require every enumerated mission
index to match those identities before sealing; a pre-creation callback alone cannot
prove that a new-world actor replaced a previous scene's lingering actor.

## Executed evidence

- `mission_participants_test`: production visitor, 10 checks covering dead/other-team
  actors, split-screen duplicate PUIDs, lobby/unbound NPC exclusion, invalid references,
  duplicate indices, overflow and output clearing.
- `mission_participant_gate_test`: production installer and actual redirected near thunk,
  12 checks including denial before native allocation, a valid weak output address,
  successful forwarding of all ten ABI arguments, and unchanged offline behavior.
- `mission_participants_native_audit.py <EDF.dll>`: real native all-seven-team enumerator
  (mutex operations alone stubbed) and exact native weak-output consumer block under
  an ABI adapter. Empty weak and successful strong-lock paths both pass.

These are private fixtures, not a real EOS room, complete player constructor, scene
transition, death/revival game session or live multiplayer validation.

## Verified loading and return-to-room state

The actual installed `MAINSCRIPT/MAINSCRIPT.AS` has a `PlayMission_Common()` sequence:

1. `Network_SetLocation(GAME_LOADING)` before synchronization/resource loading and `Mission()`.
2. `Mission()` retry loop, then scene resource release, result processing, and `Network_Session_End()`.
3. `Network_SetLocation(MENU_ROOM)` after session end. Initial Room/Lobby routines also explicitly set
   `MENU_ROOM`/`MENU_LOBBY`; this is available before the first mission preload.

`MAINSCRIPT/COMMONTYPES.H` defines `NetworkLocation`: booting 0, boot complete 1,
lobby menu 2, room menu 3, playing 4, loading 5. The script registration at `71E0B2`
binds `void Network_SetLocation(int)` to native `70F500`. That method takes state in
EDX, obtains `*(EDF+20B2AC8)` at `70F51A`, locks `manager+1644`, writes `manager+1640`
at `70F566`, then releases the lock.

`ReadNativeMissionLocation` checks these exact load/store signatures, performs aligned
volatile reads of the global manager pointer, lock and state, and rechecks lock/pointer
before returning. A locked, unreadable or unknown value fails closed; it never calls the
setter or writes game state. It can be polled from the EOS thread without enumerating
actor registries. It supplies native location only: playing does not imply a sealed
support cohort; menu states and loading transitions must update the transport's own
admission state and invalidate old rosters/epochs appropriately.

The native audit executes `70F500` in a private mapping with an uncontended fake manager
for all six values and reads the real Root scripts to assert the enum and the load/return
ordering. Together with the previous three native checks, that is ten native/script checks.
