# Research: partners as real player peds (GTAIV.exe 1.2.0.59)

Static analysis of the Steam `GTAIV.exe` 1.2.0.59 (Complete Edition, image base `0x400000`, not packed),
done 2026-12-22 with capstone, guided by IV-Network (`GTA-Network/IV-Network`, targets 1.0.7.0 and
EFLC 1.1.2.0: its absolute addresses do **not** apply here). Addresses below are for orientation only:
code must resolve them at runtime from native handlers with byte checks, like `ResolvePhysicsAddresses`
(AGENTS.md rule 3). Nothing here has been run in game yet.

## Why `CREATE_PLAYER` crashed (0x335E3951)

Handler `0xBB1C80` → implementation `0xBB53B0(const Vector3* pos)`. The player index argument is **ignored**.
It calls `FindPlayerPed()` (`0x93F050`); only when **no** local player ped exists does it create one through
`CreatePlayer` below (with `data = 0x0100`, i.e. the local player). When a player ped already exists the
pointer stays `NULL` and the next call (`mov ecx, ebx; call 0x9F19C0`) dereferences it: access violation.
So in CE `CREATE_PLAYER` is only the game-start "create the local player" command. It is not a dead end.

## The engine still has the multiplayer machinery

| What | Address (1.2.0.59) | Notes |
|---|---|---|
| `CPlayerInfo* g_players[32]` | `0x11A8808` | `GetPlayerInfo(i)` = `0x93FBE0` (`i <= 0x1F`), reached from the `CHANGE_PLAYER_MODEL` impl `0xBB3130` |
| local player index | `0x1036F14` (int, -1 = none) | read by `FindPlayerPed` `0x93F050` |
| `CPlayerInfo` | size `0x5D0`, ctor `0x8D12A0` | `+0x4E6` byte index, `+0x4E8` state (2 = playing), `+0x598` `CPlayerPed*`, `SetPed` = `0x8D3530` |
| `CreatePlayer(WORD* data, int index, int model, bool)` | `0x93E960` | deletes an existing player in that slot (`0x93EB70`), allocates the `CPlayerInfo`, asks the ped factory for a player ped, sets state 2. `data[0] == 0 && data[1] != 0` makes this index the **local** player (writes `0x1036F14`); IV-Network used `MAKEWORD(playerNumber, 1)` for remotes |
| ped factory | `CPedFactory* [0x166D9F4]`, vtable `0xFE0AC4` | `+0x1C` = `CreatePlayerPed(data, model, index, matrix, flag)` `0x5C3A90` → pool alloc + ctor |
| `CPlayerPed::CPlayerPed(data, model, index)` | `0xA298D0` | vtable **`0xE9BBCC`** (parent `CPed` `0xE985EC`); stores `data` at `+0x218/+0x219`, `CPlayerInfo*` at `+0x228` |
| `CPlayerPed::ProcessInput` | vtable `+0x74` → `0xA2BCD0` | **same slot as IV-Network's 1.0.7.0 hook**. Skips all input when `+0x218 != 0 && +0x219 != 0` (network clone) |
| player pad | `CPad` array at `0x117E700`, stride **`0x3A84`**, 2 pads | `GetPad()` `0x8F69D0` returns pad 0; `0x8F69E0` picks pad 0 or 1 by the local player state. Control `i` values at `+0x269C + i*16` (`IS_CONTROL_PRESSED` impl `0xB98BE0`) |

Native registration in the exe: `push <handler>; push <hash>; call 0x86E820` (one per native), which is how
the handlers above were found.

## How IV-Network makes a remote player move like a player (to port)

1. Free `CPlayerInfo` slot, player ped created through the game's own path (here: `CreatePlayer` with a
   non-local `data`), then the "network clone" byte cleared so `ProcessInput` runs.
2. Hook `CPlayerPed::ProcessInput` (vtable `+0x74`) and the vehicle `ProcessInput`s (`CAutomobile`, `CBike`,
   `CBoat`, `CHeli`, `CPlane`, `CTrain`, also vtable `+0x74` there). Before the call, when the ped is a remote
   player: save the global pad and the local slot of `g_players`, copy the remote player's pad into the global
   pad and put the remote `CPlayerInfo` in the local slot ("context switch"); after the call, restore both.
3. Each remote player's pad is filled from the network (the partner's real inputs), plus position/rotation
   correction for drift. The game itself then plays every animation: climbing, melee, cover, vehicles.

## Prototype plan

- **Stage A (local, no network):** dev key creates player slot 1 next to the local player; context-switch hook
  on `+0x74`; a scripted pad (walk, sprint, jump at a wall, punch). Success = the second ped climbs and
  fights with the game's own animations and the local player is unaffected.
- **Stage B:** the partner's real pad state over the network (inputs at ~30 Hz + position correction), in place
  of the NPC replica on foot; then vehicles.
- **Known risks:** what else reads `+0x218/+0x219`; code that calls `FindPlayerPed`/local index during the
  switched call (camera, HUD, wanted level); mission scripts that iterate players; **saving with extra
  `CPlayerInfo` slots** (remove them before any save: AGENTS.md rule 6); death/respawn flow for non-local players.

## Stage A status (2026-12-22): tested in game (rev. 54), the test player ignores its input

- `src/game/player_peds.{hpp,cpp}`: creates game player 1 through the game's own `CreatePlayer` (data `{1,1}` =
  a network player, as IV-Network did), `SetupIntelligence(2)`, `PlacePlayer`; clears the first clone byte
  (`+0x218`) so `ProcessInput` reads input; removes it with `RemovePlayer`. All engine calls are SEH-guarded;
  a fault turns the prototype off for the rest of the game.
- The pad is not scripted: the test player repeats the **local player's own controls one second later**
  (`DelayedPadStream` in `src/game/player_pad.hpp`, frame by frame), the same path network input will take.
- The `+0x74` vtable slot of `CPlayerPed` is patched once (it is shared by every player ped): the local player's
  calls go straight to the original; the test player's run with the global pad holding its controls and
  `g_players[local]` holding its `CPlayerInfo`, both restored afterwards.
- Addresses come from `ResolvePlayerAddresses` / `ResolvePlayerInput` (byte patterns above, every target
  range-checked). `ivcoop_tests` checks them against a real `GTAIV.exe` when `IVCOOP_GTAIV_EXE` names one.
- Watch in game (the second-by-second `ivcoop-timeline.log` records it): does the test player climb, fight,
  take cover, enter cars; does the local camera/HUD/wanted level misbehave while its input runs.

### Rev. 54 test result

- Creation, removal and the input hook work without faults; `ProcessInput` ran ~60 times/s with the right
  controls, yet the ped only stood still.
- Likely cause (static analysis, to be confirmed in game): `Create` stops after `PlacePlayer`, but the game's
  `CREATE_PLAYER` implementation goes on at `0xBB548E`:
  1. `task = [ped+0xA80]->vtable[+0x1C]()` (the default task);
  2. `0xB81480(this = [ped+0x224]+0x44, task, 4, 0)`: assigns it at default priority (`__thiscall`, `ret 0xC`);
  3. `ped->vtable[+0xF4](200.0f, 0)` (health).
  Without that task nothing turns the pad into movement. IV-Network assigned `CTaskComplexPlayerOnFoot` here too.
- `GetPad(ped)` is `0xA2B350`: null when `+0x218` is set or `+0x219` is clear, else `0x8F69E0`, which returns an
  empty pad when the local slot's `CPlayerInfo+0x4C8` (control-disabled flags) is non-zero or `ped+0xA70 == 1`.
  Check these if the ped still ignores input once it has the task.
- With data `{1,1}` the ped setup also skips `0xA2D490` (creates the player's group; only caller `0xA29A0A`).
- The test player fell through the ground in a loop once the local player was ~268 m away, probably because
  collision is only streamed near the local player.

### Fix (not yet tested in game)

- `Create` now runs steps 1 and 2 after `PlacePlayer`. For any ped with `+0x219` set, the game gets the default
  task the same way (`0x9E4F74`); the factory at `[ped+0xA80]` (vtable `0xED90C4`, slot `+0x1C` = `0xCBFF30`)
  always builds the task class with vtable `0xE9EE14`, whose code region reads the player's pad.
- Step 3 (health) is left out: the created ped already had 200.
- The test player is removed beyond 150 m from the local player.

### Rev. 55 test result

- With the default task the test player walked, ran and jumped from its delayed controls. Climbing was not seen
  (it was not facing the same walls); melee was not tried.
- It faulted around the first frame of ENTER near a car (contained), and the game crashed at `0xAB6DCC` right after
  the ped was deleted (component drawing, object at `ped+0xE98`).
- `Create` now also calls `0xA2D490` (player group). The enter-vehicle task reads the group unchecked through
  `FindPlayerPed` (`0xD8C091`), but this is not proven to be the fault. `fault_info.hpp` logs the exact place next time.

### Rev. 56 test result and interiors

- No fault: the test player climbed, fought, entered, left and drove cars. The user saw it vanish in a building.
- Room tracker at `ped+0x80` (interior `+0x30`, room index `+0x38`); `GET_KEY_FOR_CHAR_IN_ROOM` (`0xBA7270`) reads it.
- `SET_ROOM_FOR_CHAR_BY_KEY` (`0xBADD40` -> `0xA0B580`) applies the room at once when `ped+0x219` is set (our test
  player, through `0xA0B4B0`); for other peds it takes another path (`0x9E5520`, not analysed).

### Rev. 57 test result: rooms

- Created indoors, the test player was visible and the game itself moved it between rooms of the same interior.
- `GET_INTERIOR_AT_COORDS` also returns the interior on the pavement outside (bounding box): do not derive a room from it.
- It fails to follow through doors because its path is offset, not because of rooms: position correction is needed.

### Walking stick (used by `path_follower.hpp`)

- `MOVE_LEFT/RIGHT/UP/DOWN` (12-15) are separate controls, 128 = off to 255 = full (keyboard, from the recorded timelines).
- Character heading = camera yaw (`GET_CAM_ROT`) + stick angle, counter-clockwise: up 0, left +90 (left+up seen as +45).
- `SET_CHAR_COORDINATES_NO_OFFSET` (`0xBAB730` -> `0x94E830`) places the ped through its vtable slot `+0x7C`.

### Rev. 58 test result and stage B

- The test player followed the path through doors and stairs. A jump played 2.7 m before the wall left it hanging.
- `CPlayerPed::GetPad` (`0xA2B350`, 105 callers, among them vehicles) returns the LOCAL player's pad for our players
  (`+0x218` clear, `+0x219` set). About two thirds of the callers do not check for null, so setting `+0x218` outside
  `ProcessInput` is not an option: `GetPad` is hooked and answers with each slot's own pad.
- `CHANGE_PLAYER_MODEL` (`0xBB3130` -> `0x941A90`) recreates the ped with the ped's own two flags as `data`. Ours are
  `{0, 1}`, and `CreatePlayer` then makes that slot the local player: never call it on them. The skin is chosen at creation.
- `SET_POLICE_IGNORE_PLAYER`, `CLEAR_WANTED_LEVEL` and `SET_PLAYER_INVINCIBLE` do use the player index (`0x93FBE0`).
- `WARP_CHAR_FROM_CAR_TO_COORD` (`0xBAE5C0`) takes a character out of a car at once: used before a car is deleted.

### Walking camera (after the first two-player test, rev. 59)

- The on-foot move task (`0xCD4B00`, `0xCD4E60`) adds the stick angle to `0x9B6370(camera 0x128E310, ped, 1)` (radians):
  the follow camera's heading for the ped that camera follows, else `[0x128E3A0]`, the final camera's heading, written
  once a frame at `0xA88336`. Other tasks (`0xCFE6E0`, `0xBE59D0`, ...) read `[0x128E3A0]` directly.
- `GET_GAME_CAM` + `GET_CAM_ROT` read another camera object; suspected to differ during transitions such as jacking a
  car, when a copy ran the wrong way. Not confirmed in game: the timeline now logs the difference.
- `UNLOCK_RAGDOLL(ped, false)` (`0xBAE3D0`): ragdoll state `[ped+0x7B8]` to 0, after standing up a ped above state 2;
  `true` moves state 0 to 2.
- Open: what makes a driver's copy leave its seat when the local player gets in or out (3 of 3). No reader of the local
  pad was found for it.

### What drives a partner's car (after the first two-player test, rev. 59)

- Vehicle fields: gas `+0x1078`, brake `+0x107C`, steer `+0x1080` (left positive), wheel angle `+0x1088` (= steer *
  `[handling +0x84]`, handling at `+0xDC8`), flags `+0xF14` (0x80 handbrake, 0x08 engine on), driver `+0xF50`,
  status `+0x28` bits 10-14.
- `CAutomobile` control update `0xC341F0` switches on the status (table `0xC34760`). Status 0 (player): `GetPad(driver)`,
  then only if `0x48FA50(driver)` is true the input function `0xC34AF0` runs (vtable `+0x158`; pedals in `0xA4B360`).
  Otherwise the fields keep their last values. `0x48FA50` is encrypted in the file and was not read.
- Other statuses write brakes themselves (3, 4: up to full brake and handbrake; 5: autopilot).
- So the mod writes the fields each script tick, before the vehicle update. If the input function does run, it
  overwrites them from the same pad.

### Sprinting (rev. 63 test: copies ran at 3.4-5.5 m/s next to a partner sprinting at 7.0-7.4)

- `0xA2A180` (`__thiscall(ped, group, tap)`, reads `GetPad(ped)`) turns SPRINT into energy at `[ped+0x228]+0x70+0x3B8`:
  a new press (now > 127, last frame <= 127) adds 4, at most 10; holding drains 35/s down to 1; released drains 10/s to 0.
  Constants per group at `0x103C7C8` (stride 32). Above 5 the ped sprints (up to x1.3); holding alone gives 1 = run.
- With `tap` = 0 holding fills the energy at once; on foot (`0xA743E0`) that depends on the pad's `+0x328A/+0x328E`.
- So `path_follower.hpp` presses SPRINT every other frame when the partner goes faster than a run, and holds it
  briefly afterwards to burn the rest.
