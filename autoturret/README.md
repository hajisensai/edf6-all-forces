# EDF6: Anti-Air Vehicles Must Actually Anti-Air

[简体中文](README.zh-CN.md)

The stock KG6 Kepler is EDF6's anti-air vehicle, yet it fires slow, non-exploding rounds that
mostly miss anything flying, with half the durability of a same-level tank. This mod makes it do
its job, and turns the DLC KG7 Bohr into a self-aiming ground-attack launcher.

It has two parts:

- **EDF6AutoTurret.dll**, an [EDFModLoader](https://github.com/BlueAmulet/EDFModLoader) plugin. The
  turret aims itself: it picks targets from the game's own enemy list, leads them, solves the
  round's ballistic arc and drives the turret with feed-forward so rounds stop trailing crossing
  targets. Flak rounds get a time fuse at the target's range, a proximity fuse and a contact fuse.
  Hold the aim stick to aim by hand; let go and the turret takes over again.
  It also assists the **side guns of the Titan and of the Ranger's gunner-seat tanks**: a living
  NPC soldier in the actual gunner seat aims and fires on its own machine. Empty seats and dummy
  riders never fire; a player in a gunner seat gets optional auto-aim and keeps the trigger. This part needs
  no weapon files and works on the stock vehicles.
- **Weapon data** overriding the stock vehicles' own files. No weapon rows are added. The
  vehicles' descriptions in `WEAPONTEXT` are rewritten with the new numbers; only their own rows
  change, on top of whatever tables are already in `Mods`, so mods that edit the tables keep theirs.
  The data works on its own: the guns are ordinary guns the stock game fires, carrying a mark only
  the plugin reads. Without the plugin (removed, disabled, or refused after a game update) the
  Keplers and Bohrs still fire their new rounds, just unaimed and with the flak bursting at full range.

## What changes

| Vehicle | Change |
|---|---|
| KG6 Kepler, E, F, YE, YF | Flak: exploding rounds (8 m blast), proximity / time / contact fuses, 480 m range. Half the fire rate at twice the damage per round (same damage per second on paper, half the bursts on screen). Durability x2. DLC YF-HV turret speed. Air targets first. |
| Keplers the missions place (NPC-crewed, and the boardable mission ones) | The modded KG6 Kepler: its flak guns (in place of the NPC Keplers' own 1-damage guns), durability x2 on top of the mission's own multiplier, the fast turret. |
| KG6 Kepler YF-HV (DLC) | Auto-aim only; keeps its high-velocity solid shot, durability and turret. |
| KG7 Bohr, Bohr B (DLC) | Auto-aim in ground mode: ground targets first, lobbed rounds aimed on their arc, stock impact fuse. Durability x2, blast 4 m -> 6 m, and the blasts now wreck buildings. |
| Titan (all, incl. DLC side cannons) | Plugin only: living NPC gunners aim and fire their own side cannons; human gunners keep their trigger. Empty/dummy seats stay idle. Main cannon untouched. |
| NPC Titan (e.g. mission 64) | Data: the stock NPC Titan has empty side-cannon mounts; `build.py` gives it the player Titan's two side cannons, which the plugin aims and fires only while real NPC gunners occupy them. |
| Tanks and bikes the missions place (NPC Titan, Epsilon, Blacker, Varius, Naegling; boardable Titan, Blacker, Freed bikes) | Data: the stock mission files zero the body recoil (the hull pushed back and rocked on a shot) the player's calls have; `build.py` gives every gun mount the recoil of the same gun in the player's call (`tools/npc_recoil.py`, `docs/re/recoil-re.md`). |
| Ranger tanks with gunner seats (Vehicle403) | Plugin only: both side machine guns, as above. Single-seat tanks (Air Raider's, Vehicle601) have no side guns. |
| Katyusha rocket truck (EDF6VehicleCrew's vehicle, `tools/make_katyusha.py`) | Plugin only, **NPC crews only**: its launcher carries its own lofted mark (7304): ground targets first, on the **high arc** (the root above 45 deg); the low one only when the high one is past the launcher's 80 deg elevation stop (a target too close); never an arc under the floor over its cab toward the target (`common/edf/katyusha_cab.h`). The TOS-1's rockets carry the plain lofted mark (7303): the same arcs, no cab floor. A Katyusha the player rides is left alone (`PlayerLofted`): the camera follows the seat's aim axes, so steering them turned the player's view to the sky; the player aims with the camera and EDF6VehicleCrew lifts only the launcher's bone onto the arc (`src/katyusha.cpp`). |

Why: the stock Keplers deal a third to a half of the damage per second of same-level tanks and
helicopters, with under half their durability, and the shortest range of any of them. The Bohr
already out-damages the same-level Barrias TZ4 but has well under half its durability.

## Your own turret: auto-aim, lock what you look at

In a gun position the plugin aims (the Kepler, Bohr and howitzer turrets; the Titan's and the Ranger tanks' gunner
seats; driving those tanks you get the lock too):

- **Off by default, J turns it on** (2026-10-25, the user: "why did auto-aim switch itself on, with no hint? There
  should be a HUD for the locked enemy... don't turn auto-aim on; once on, the targeted enemy should get a highlight
  ring"): ini `AutoAim=0` is the state at each mission's start (with EDF6VehicleCrew, which tells this plugin a mission
  began; alone the state lasts to the game's end), **J** (`AutoAimKey`; pad: `AutoAimButton`, none by default) flips it
  while playing, an edit of `AutoAim` sets it at once. Not V: that is EDF6VehicleCrew's first-person key in every
  vehicle seat (`FirstPersonVehicle=1`), so V in a turret seat switched both; J is bound nowhere else on foot or in a seat. **Off**: this plugin never turns your gun (turret
  camera or not, first person, a gunner seat), takes no lock and does not read Q (Q is then EDF6VehicleCrew's NPC mark
  alone). The HUD line says `AUTO-AIM: OFF   [J] turn on`; a flip shows `AUTO-AIM ON` / `AUTO-AIM OFF` large for 1.5 s
  (in the sight, the overhead view and first person too, where the line itself is not drawn).
  **On**: everything below; with nothing locked a green ring with four ticks marks the enemy the gun is turned onto,
  or (under the turret camera) the one a Q press would lock now.
- **One auto-aim**: the turret turns itself onto the target, leading it on the round's arc (with EDF6VehicleCrew's
  turret camera: onto your lock only, below). The lead-circle mode switched with **V** and its ini keys `AimMode` /
  `AimModeKey` / `AimModeButton` were removed on 2026-10-25 (the user: "is this auto-aim one version too many? remove
  one"): its "where to aim" duplicated EDF6VehicleCrew's own vehicle HUD lead mark, "the turret is yours" was what the
  turret camera already does without a lock, and its switch put "auto-aim on" and "[V] auto-aim off" on the screen
  together. Those three keys in an old ini are no longer read. The flak's time fuse still bursts at the target's range.
- **Lock by look**: **Q** (pad: X, the jets' next-target button; ini `LockKey` / `LockButton`) locks the enemy **nearest
  the screen's centre**: within `LockCone` (20 deg) of the view, within `LockRange` (0 = the gun's range), not behind
  terrain or a building (while EDF6VehicleCrew's map is open, Q turns the map: this plugin reads none of its keys then).
  Pressed again with the crosshair still on the locked one, or without moving the view: the next one out from the
  centre, round to the nearest after the last; with the crosshair moved onto another enemy, that one (since 2026-10-09;
  it used to count on from the old lock). The lock range counts from the vehicle (it counted from the camera, 37 m
  behind a Titan), and a tank driver's is the main gun's range (it was the gunners' 300 m). **Hold**
  it (`LockClearMs`, 0.6 s) to let the lock go. Locked: a yellow square closing in while it settles (~0.4 s), then the
  jets' red diamond; auto-aim fights **that target only** (it waits when the gun cannot reach it); the AI gunners of the same vehicle take it first when they can reach it. It goes when the target dies or stops
  being lockable, gets 1.5x the lock range away, or you leave the seat. Unlocked, the auto-aim picks its own targets as
  before. In a turret seat EDF6VehicleCrew's Q mark picks by the lock's rule (the first enemy in sight within
  `LockCone`), auto-aim on or off: its own pick (another ray, an 8 deg cone, no line of sight) said "aim at the enemy to
  mark it" over an enemy the 20 deg lock had just boxed. Auto-aim off: Q marks (or lets go of) that enemy, with none in
  sight it marks the ground point and sends the selected squads, as on foot. Auto-aim on with the keyboard: Q is the
  lock and the mark follows whatever the lock takes. On a pad the lock is X and the keyboard's Q stays the mark.
- One line low on the screen (EDF6VehicleCrew's `TurretAimHud=1`): `AUTO-AIM: ON   [J] turn off   [Q] lock (hold: clear)` (`next` and red while locked); `GUNNERS: AUTO-AIM` in a Titan's / Ranger tank's driver seat whose lock the gunners fight; `AUTO-AIM: OFF   [J] turn on` while off.
- **With EDF6VehicleCrew's turret camera** (its `DecoupledTurretCam=1`, the default: the mouse / right stick turns the
  camera and your turret follows the screen's centre), the gun you sit at is the camera's by default: this plugin never
  turns it onto a target of its own picking. It turns it onto **your lock** only (lock with Q / X); the
  camera stays yours meanwhile, and when the lock goes the turret follows the view again. The stick is the camera's there, so it is never read as you dragging the gun (`DragDeadzone` does
  not apply to that seat). Since 2026-10-09 this holds for the driver's seat of **every ground vehicle** (`common/edf/aimlink.h` V4): the flak,
  the Titan's / Ranger tanks' driver and every other tank share one Q, one lock rule and one lead (this
  plugin's `designate.cpp`), and EDF6VehicleCrew's turret camera turns the turret onto the lead point; a tank
  driver's main gun is auto-aimed too (it used to hand the lock to the gunners only). The flak differs only by its
  mark's row in `common/edf/weapon.h` `kGunRoles` (air targets first) and its fuses. The two plugins tell each other
  who turns which seat (`common/edf/aimlink.h` V2 / V4); without
  EDF6VehicleCrew, with its turret camera off, or with an EDF6VehicleCrew older than that link, everything here works
  as described above (auto-aim on its own pick, the stick dragging the gun). The flak's time fuse still bursts at the
  tracked target's range either way. NPC gunners are unchanged.
  EDF6VehicleCrew's gun stabilizer (its `GunStabilizer`) holds a stabilized gun on its line in the world while the hull
  bumps and turns; this plugin then steers that gun (the flak's, a gunner seat's) from where the stabilizer holds it and
  leaves the hull's turn to it (`common/edf/aimlink.h` V3), so the hull's turn is never compensated twice.

The HUD, the camera's view ray and the line-of-sight test come from EDF6VehicleCrew (ini `TurretAimHud`). With this
plugin alone the modes and the lock still work, without anything drawn; the lock then looks along the barrel and does
not test line of sight. A Katyusha the player rides stays out of it (left alone, see above).

## Install

Requires EDF6 (Steam) with [EDFModLoader](https://github.com/BlueAmulet/EDFModLoader) installed.

**Players: the EDF All Forces pack installs this too.** Its installer (`EDF6VehicleCrew-<version>.zip`, see the
[repository README](../README.md)) writes this plugin's DLL, its ini (yours kept, only new settings added) and the
weapon / vehicle data of step 2 on menu 1, puts them back on menu 2 and checks them on menu 5. The manual steps below
are for using this plugin on its own, or for development.

1. Copy `EDF6AutoTurret.dll` and `EDF6AutoTurret.ini` from a release (or a CI build artifact) into
   `<EDF6>\Mods\Plugins\`.
2. Build the weapon files from your own game data (they are derived from it, so they are not
   distributed) with Python 3.10+, straight into the game's `Mods` folder (from the repository root;
   the game is found through `EDF6_DIR`, else the Steam libraries):

   ```
   set EDF6_DIR=C:\Program Files (x86)\Steam\steamapps\common\EARTH DEFENSE FORCE 6
   python autoturret\tools\build.py install
   ```

   It writes the vehicles' own call and gun files under `Mods\WEAPON\`, the mission Keplers and
   the tanks missions place (the NPC Titan among them) under `Mods\OBJECT\`, and their eight rows of the `WEAPONTEXT.*.SGO` tables
   there; it reads the game's `Root.cpk` and never modifies it. It refuses while the game runs, and
   will not overwrite a `Mods` file another mod put there (`--force` backs it up and overwrites it).
   What it wrote and replaced is recorded in `Mods\.edf6at_data.json` (replaced files are backed up
   in `Mods\.edf6at_backup\`). Run it again after installing another mod that replaces `WEAPONTEXT`.
   `--no-text` leaves the text tables alone; `check` reports what is installed.

An interrupted install or upgrade can be rerun without `--force`, or uninstalled: the manifest records
both sides of each pending file/text replacement and retains the first backups. Subsequent edits by
other mods are still protected. `check` reports missing or pending files as incomplete.

To uninstall, run `python autoturret\tools\build.py uninstall` (game closed), then delete the plugin.
It restores the files it replaced, deletes the ones it created and puts the original text back in
its eight `WEAPONTEXT` rows; other mods' files and rows stay (anything changed since the install is
left as it is unless you add `--force`). It also cleans up an install made by the old `build.py`
(no record), removing only what matches the build byte for byte. Removing just the plugin is safe
too: the data keeps working without it. Settings are in `EDF6AutoTurret.ini` and apply while the
game runs; `Debug=1` writes what the turret is doing to `EDF6AutoTurret.log`.

## Build the plugin

Visual Studio 2022 with the C++ x64 tools (CMake and Ninja come with it):

```
build.cmd
```

The DLL lands in `build\Mods\Plugins\` (a build product, not in the repository). CI builds it on every push.

## Compatibility

Built against EDF.dll with TimeDateStamp `0x678CCB46`. The plugin checks the code it patches and
turns itself off if the game has changed (the weapon data keeps working without it). Weapon data
built by `build.py` before 0.3.0 still works with this plugin, which then patches the game's
fire check as the old one did; rerun `build.py install` to replace it.

Tank side guns require living real occupants. DummyVehicleRider is not a soldier, and the native
operator lookup no longer borrows a driver from another seat. Remote NPC/player copies are not
steered or fired locally; human aim assistance remains optional through `GunnerAssist`. This
change passed production-code offline regressions, but has not been retested in live gameplay
or on two machines. Input hooks still chain with other plugins on the same slot.

Online play is untested. The mod adds no weapon rows, so players without it never meet a row they
do not have; but each machine simulates the vehicles from its own files, so in a mixed lobby the
Keplers will not behave the same for everyone. Have every player install it. Reverse-engineering notes: [docs/re-notes.md](docs/re-notes.md).

## License

GPL-3.0-or-later, see [LICENSE](LICENSE) (releases before 2026-12-16 were MIT). Bundled: `third_party/EDFModLoader/PluginAPI.h` at the repository root (MIT) and,
in `pylib/` at the repository root, `cpk.py` / `crilayla.py` (CPK / CRILAYLA readers from EDF6MultiSlot by
momotori01, public domain, `pylib/LICENSE.edf6-cpk`).


Z is VehicleCrew's vehicle sight key (the auto-aim mode key that used to collide with it went with the lead circle). In overhead observation, its return blend, and an active physical scope, AutoTurret does not turn the player's gun (locked or unlocked). NPC gunner behavior is unchanged.
