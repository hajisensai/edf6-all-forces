# EDF6 All Forces

**English** · [日本語](README.ja.md) · [简体中文](README.zh-CN.md)

A mod for the Steam version of *EARTH DEFENSE FORCE 6* that puts NPCs in the fight. They board vehicles on their own, fly helicopters and jets, and man the gunner seats. You can take over any seat at any time, or open the map and command them like an RTS.

**[Download the installer](https://edf6.fushi.moe/download/installer.exe)** · [Download page (ZIPs, co-op bundle)](https://edf6.fushi.moe/download) · [GitHub mirror](https://github.com/hajisensai/edf6-all-forces/releases/latest) · [Manual (Chinese)](docs/manual/README.md)

## Features

- **NPC crews**: when you get out, nearby NPCs take over the empty vehicle and keep fighting. When you get back in, they give up the seat.
- **Air force**: NPC-flown fighters, attack aircraft, gunships, helicopters and a helicarrier. You can fly most of them yourself.
- **Map command**: press `M` to see the whole battlefield, box-select squads and vehicles, order them to move, focus fire, board or hold, and spend pt to call in support.
- **New vehicles**: Katyusha, self-propelled howitzer, Drill Tank, Quad Vulcan AA vehicle, Sazabi, a 500 m Dreadnought and more.
- **Reworked stock vehicles**: anti-air vehicles and the Bohr aim themselves, NPC gunners fire the tanks' side guns, and Proteus and Nix have new controls.
- **Content from older games**: the EDF5 campaign (main story and both DLCs), plus EDF5 and EDF4.1 weapons missing from EDF6.
- **Camera and HUD**: first person on foot, a War Thunder-style turret camera, a high camera, vehicle status and damage statistics.

In-game text follows the game's language: English, Japanese, Simplified Chinese or Traditional Chinese.

Some features have only passed offline checks and have not been fully tested in the game. The manual marks them.

## Installation

You need the Steam version of EDF6, with [EDFModLoader](https://github.com/BlueAmulet/EDFModLoader) already installed in the game folder. Python is not required.

1. Quit the game, run the [installer](https://edf6.fushi.moe/download/installer.exe) and click "Install All Forces".
2. Wait for it to finish. Vehicle models, weapon tables and maps are built from your own game files, so the first install is slow. Later updates rebuild only what changed.
3. Start the game from Steam as usual.

If you enable the EDF5 campaign and EDF4.1 is not installed on your PC, the installer downloads about 3.5 GB of extra assets. Keep 8 GB free on the system drive.

- **Update**: quit the game and run the new installer. Your settings are kept.
- **Uninstall**: choose "Uninstall mod" in the installer.
- **Play vanilla for a while**: double-click `原版启动.cmd` ("vanilla launch") in the game folder. Vanilla and the mod use separate saves.

The [installation manual (Chinese)](docs/manual/install.md) covers every option.

## Main controls

The table uses keyboard and mouse controls unless a gamepad button is shown. To drive the OBJ279 with a gamepad, take the driver’s seat and push the left stick forward.

| Key | Action |
|---|---|
| `M` (gamepad `Back`) | Open the map to command NPCs and call support |
| `Q` | Mark an enemy or a place; hold to clear |
| `U` | Change squad formation |
| `V` | First person |
| `F` | Change seats in a vehicle |
| `C` (hold) | Look around freely in a vehicle |
| `L` | High vehicle camera |
| `F2` (gamepad `L3+R3`) | Open the loadout screen at base or in an online room |

Rebind keyboard keys in the game's own key settings, on the last pages, titled "Plugin: …". Everything else is in `Mods/Plugins/EDF6VehicleCrew.ini`. Its comments are in Chinese, and most changes apply about a second after you save.

## Online co-op

Everyone in the room needs the **same version** of this mod and of the co-op plugin [EDF6Coop](https://github.com/hajisensai/edf-coop-stable). Players with a different version cannot join. The easiest way is for everyone to use the co-op bundle from the [download page](https://edf6.fushi.moe/download).

## Troubleshooting

- **A feature does not work**: run "Check installation" in the installer. The plugins support only the current Steam `EDF.dll`, so a game update can disable them. The log then contains a `REFUSED` line.
- **Report a problem**: use "Report a problem" in the installer, which attaches your logs and version, or open an [issue](https://github.com/hajisensai/edf6-all-forces/issues).
- **Using another first-person mod**: read the [known limits (Chinese)](docs/manual/camera.md) first.

## Building from source

You need Windows, the Visual Studio C++ toolchain (with CMake and Ninja), Python 3.12 and stable Rust (x64 MSVC).

```bat
build.cmd
python tools\installer.py install
```

The first command builds both plugins into `build/Mods/Plugins/`. The second installs them into your game. To check only the install chain, run `python tools/selftest.py`.

| Folder | Contents |
|---|---|
| `src/` | Main plugin, `EDF6VehicleCrew` |
| `autoturret/` | Auto-aim plugin, `EDF6AutoTurret` ([details](autoturret/README.md)) |
| `common/`, `native/` | Library shared by both plugins; native helper library for the installer |
| `tools/`, `pylib/` | Installer, asset generators and offline checks; shared Python library |
| `edf5campaign/`, `edf5port/`, `edf41port/` | Data for the campaign and weapons ported from older games |
| `models/`, `assets/`, `data/`, `worldmap/`, `i18n/` | Models, sounds, data lists, world map, translations |
| `tests/`, `guards/`, `testrange/`, `sim/` | Tests, source guards, in-game test range, balance simulation |
| `testhub/` | Test site, [edf6.fushi.moe](https://edf6.fushi.moe) |
| `docs/` | [Index (Chinese)](docs/README.md): manual, reverse-engineering notes, plans, feedback |

Before changing code, read the conventions in [CLAUDE.md](CLAUDE.md) and the [source guide](docs/manual/source-map.md). Both are in Chinese.

## License and credits

The source code is released under the [GNU General Public License, version 3 or any later version (GPL-3.0-or-later)](LICENSE), Copyright (C) 2026 hajisensai. The same applies to `autoturret/` ([autoturret/LICENSE](autoturret/LICENSE)). You may use, modify and redistribute it, but if you distribute a modified version or a compiled build, you must also publish its complete source code under the GPL. There is no warranty of any kind. Versions released before 2026-12-16 were under the MIT license, and copies already released remain under MIT. The GPL covers only the code and documentation written by this project's authors. The third-party content below is used under its own licenses and belongs to its respective owners:

| Content | Location | License |
|---|---|---|
| EDFModLoader plugin interface, `PluginAPI.h` | `third_party/EDFModLoader/` | MIT |
| Recast (navigation meshes) | `third_party/recastnavigation/` | zlib |
| EDF6 WeaponLimit v1.0 (AnonymousHello; its method for raising the weapon record limit, reimplemented without the original code) | `third_party/EDF6WeaponLimit/LICENSE` | MIT |
| edf6-cpk (reads Root.cpk) | `pylib/LICENSE.edf6-cpk` | Unlicense (public domain) |
| EDF6 SHKT Editor (Ktaro; ported to Python) | `pylib/LICENSE.edf6-shkt-editor` | MIT |
| EfsBufferPool (Ktaro) | `pylib/LICENSE.EfsBufferPool` | MIT |
| Air Raider vehicle and turret models (Sketchfab) | `models/<folder>/LICENSE.txt` | CC BY 4.0 and others; authors and links are in each file |
| Cockpit models and photo textures (Sketchfab, Poly Pizza, Wikimedia Commons) | `models/cockpits/CREDITS_*.txt` | CC BY / CC BY-SA / CC0 / public domain, itemized in each file |
| Python libraries bundled with the installer | `THIRD-PARTY-NOTICES.txt` in the release package (generated by `tools/build_release.py`) | Each library's own license |

Model assets that are generated during installation and are not in this repository (such as FlightGear's C-130, GPL v2) are used under their original licenses. Their sources are given in the matching documents and generator scripts.

The EARTH DEFENSE FORCE name, game program and game assets belong to D3 PUBLISHER and SANDLOT. This is an unofficial fan-made mod, neither affiliated with nor endorsed by those companies. This repository does not distribute the game itself; you need your own purchased copy (Steam version). Content from the original games in the porting folders, such as `edf5port/` and `edf41port/`, is not covered by the GPL and belongs to its original owners.

Thanks to inbeida for clearing every EDF4.1 offline mission and writing up detailed problem reports in English.
