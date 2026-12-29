"""Developer tool: EDF4.1's objects (enemies, NPCs) that the 4.1 missions name and EDF6 lacks, in the form EDF6 loads
-> edf41port/objects/<Mods path> and edf41port/objects.json (committed; plan P4, docs/plans/edf5-weapons-plan.md).

  python -B tools/make_edf41_objects.py [--edf41 DIR] [--edf6 DIR]

Runs once on a machine with both games; the install copies the files into Mods under 4.1's own names (the 4.1
missions' scripts name them so: app:/Object/AntHill301.sgo ...), so no EDF4.1 is needed on the player's machine.

Which: ROOTS, the objects of 4.1's missions whose class EDF6 still has (some EDF6 object SGO uses it), and those of
ALIASES, whose class EDF6 dropped for one that does the same job: the 4.1 object under that EDF6 class, with the SGO
keys and CAS players (cas_graft) the class looks up that 4.1's file lacks, taken from an EDF6 object of the class (plan
P4 tier 2), and those of STAND_INS, whose 4.1 file shares no key with what EDF6 does the job with: an EDF6 object
in their place, under 4.1's name (with a look of its own: a model the tools already ship, SHARED). The rest (the other
Hector variants, the UFOs, the motherships, UfoRobo, DragonBig) come later. Each root's files: every app:/ path it names, and every one those name (SGOs), that EDF6 lacks at that path
(EDF6's own copy, when it has one, is what the game loads; every archive of both games counted: Root.cpk, ChunkNN,
DX11). A path 4.1 itself does not have is not needed (4.1 runs without it: every *_LIGHT.MRAB its objects name, none
in any of its archives), nor one without an extension (a folder prefix: OBJECT/ARMYSOLDIER/APPEAL). How each comes
over:
  .SGO          4.1's file with its MAB blocks in EDF6's form (pylib/legacy_sgo.py; EDF6 reads 4.1's SGO format)
  .RAB / .MRAB  models and animations converted (pylib/legacy_assets.py), textures as they are
  .CAS          converted (pylib/cas_legacy.py through legacy_assets)
  .SHKT         4.1's Havok 2014 packfile as it is (EDF.dll keeps the old readers; real-device check in the plan)
  .ACB          a sound bank, a loose file in <game>/SOUND/PC; EDF6 ships 4.1's (TIKYUU4_*): checked, not copied
A root with a file none of these carry, or a converter refuses, is left out (listed under 'skipped' with why).

DLC_ROOTS: the objects EDF4.1's two DLC mission packs spawn (mp01:/ mp02:/, read from <EDF4.1>/DLC through pylib/
edf41dlc.py), under OBJECT/EDF41MP01/ and OBJECT/EDF41MP02/; the mounted paths their SGOs name are rewritten to those
folders, and a story file EDF6 holds as another file (shadowed: DragonSmall401.mrab is EDF5's frog dragon in EDF6) moves
into the pack's folder with them.

STORY_ROOTS: the story's objects whose own path EDF6 holds as another object (pylib/edf41dlc.py STORY_SHADOWED: the
small dragons, EDF5's frog dragons at 4.1's names in EDF6, which EDF6's own missions spawn), as OBJECT/EDF41_<name>.SGO;
their shadowed model and CAS stay under OBJECT/EDF41/. Every 4.1 script names the distinct SGO (edf41dlc.rewrite).

STOCK_OVERRIDES: objects EDF6's archives hold, left over from 4.1 (EDF6's own missions never spawn them), whose class
EDF6 has since changed: the stock file lacks keys the class reads unchecked and crashes on spawn (Transporter401_
Formation: se_preset_list, EDF+0x5E9A90, M-P003 2026-10-13). Such a root is built like any other (4.1's SGO under an
EDF6 template of the class) and shipped under the same Mods path, so it replaces the stock file.

STOCK_COMPLETIONS: stock SGOs in EDF6's own form that name a file only 4.1 ships (Monster501_King: its model archive,
the null model at EDF+0x1100303, MP004 2026-10-17). The stock SGO stays; those files come over converted, registered
under 'stock_completions'. A member of such an archive that a model archive of the class's own stock SGOs holds byte
for byte (the King's five Monster501 textures, in EDF6's OBJECT/MONSTER501.MRAB) is not shipped: the entry's
'members_from' and the manifest row say where in the player's EDF6 the install reads it (stock_member_sources,
tools/edf41_objects.py). build() checks every SGO the 4.1 missions spawn (spawned_objects) that EDF6's archives
serve: stale_stock refuses one that is neither replaced nor completed.
"""
from __future__ import annotations

import argparse
import copy
import hashlib
import json
import math
import os
import re
import shutil
import struct
import sys
from collections.abc import Callable
from dataclasses import dataclass, replace
from typing import Callable

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import acb  # noqa: E402
import edf41_sound  # noqa: E402
import edf41_sounds  # noqa: E402  (tools/: the 4.1 banks the installer ships, OBJECT_BANKS)
import edf5port  # noqa: E402
import cas_graft  # noqa: E402
import cas_pose  # noqa: E402
import dsgo  # noqa: E402
import edf41dlc  # noqa: E402
import edf41kills  # noqa: E402
import edf41friends  # noqa: E402
import edf41tank  # noqa: E402
import edf41heli  # noqa: E402
import edf41mech  # noqa: E402
import edf41bike  # noqa: E402
import legacy_assets  # noqa: E402
import legacy_sgo  # noqa: E402
import mab_legacy  # noqa: E402
import gamedir  # noqa: E402
import rootcpk  # noqa: E402
import mdb  # noqa: E402
import rabpool  # noqa: E402
import sgo  # noqa: E402

OUT = os.path.join(HERE, '..', 'edf41port', 'objects.json')
FILES = os.path.join(HERE, '..', 'edf41port', 'objects')
ARCHIVES = ('Root.cpk', 'Chunk01.cpk', 'Chunk02.cpk', 'DX11.cpk')
# The 4.1 missions' objects EDF6 lacks whose class it has, with how many of 4.1's 98 missions name each
# (2026-10-10, the missions' BVM scripts scanned; jobs/4bf89026/tmp/bvm41/assets41.json).
ROOTS: dict[str, int] = {
    'ANTHILL301.SGO': 14,
    'DEIROI401.SGO': 9, 'DEIROI401S.SGO': 6, 'DEIROI401_2.SGO': 4, 'DEIROI401L.SGO': 4, 'DEIROI401_3.SGO': 2,
    'ALIENTRAILER401.SGO': 6, 'ALIENTRAILER401_L.SGO': 4, 'ALIENTRAILER401_FIXED.SGO': 3,
    'ALIENTRAILER401_FIXEDXL.SGO': 3, 'ALIENTRAILER401_XL.SGO': 1,
    'AIARMYSOLDIER_OMG.SGO': 5, 'AIARMYSOLDIER_OMG_LEADER.SGO': 5,
    'VEHICLE501_FORTRESSROBO.SGO': 1, 'VEHICLE501_FORTRESSROBO_AI.SGO': 1,
    'UFOCARRIER301.SGO': 15, 'UFOCARRIER401.SGO': 15,
    'VEHICLE301_TANK_AI.SGO': 13,
    'UFO301.SGO': 18, 'UFO301ACE.SGO': 6, 'UFO401.SGO': 15,
    'TRANSPORTER401_FORMATION.SGO': 4,
}
# Stock SGOs the 4.1 missions name that no player reaches, with why (stale_stock would otherwise refuse them).
STOCK_EXEMPT: dict[str, str] = {
    'OBJECT/ROUTETEST.SGO': "class RouteTest is not registered in EDF.dll at all; only 4.1's developer test mission T_AIROUTE "
                            "spawns it (no story or mission-list entry)",
}
# Roots EDF6's archives also hold, as a stale 4.1 leftover its classes cannot load: root -> why the stock file is wrong.
STOCK_OVERRIDES: dict[str, str] = {
    'TRANSPORTER401_FORMATION.SGO': "no se_preset_list: Transporter_Formation's constructor passes it unchecked to the "
                                    "sound system (EDF+0x5E9A90 -> 0x5E4760 -> 0x7B3310 -> 0x240AD3, a null fault)",
}
# Stock SGOs EDF6 has already brought into its own form (keys, MAB, CAS) that name a file only 4.1 ships: the stock
# SGO stays, the files it lacks come over converted (completion). root -> what failed without them.
STOCK_COMPLETIONS: dict[str, str] = {
    'MONSTER501_KING.SGO': "names app:/object/Monster501_King.rab, which no EDF6 archive holds: Monster501's setup "
                           "(EDF+0x6BB890) finds no model (0x6BC218), passes the null to the model instance "
                           "(0x11002D0), which faults reading it (EDF+0x1100303; MP004, testhub #17, 2026-10-17)",
}

# The DLC objects EDF4.1's two mission packs spawn (pylib/edf41dlc.py: <EDF4.1>/DLC/<hash>/dlc.cpk, mounted mp01: /
# mp02:), as roots under each pack's Mods folder (mp01:/Object/GiantAnt04.sgo -> OBJECT/EDF41MP01/GIANTANT04.SGO; the
# mission converter rewrites the scripts' names to the same paths), with how many of the pack's listed missions (its
# MISSION/MISSIONLIST.SGO: 26 + 23) name each. dlc_mission_roots scans the scripts at build time and build() refuses a
# table that is not what it finds (2026-10-14: the table below is that scan). Classes: GiantAnt (GIANTANT04*), GiantBee
# (GIANTBEEQUEEN02), Nephila (NEPHILA0*L), SpiderNet (*_FIT), DragonSmall (*_HS), AntHill (ANTHILL301UG*), BigNest
# (ANTHILL301LARGEMP02), Ufo10 (UFO401ACE: under UFO401's alias). The packs ship more objects than their missions name
# (pack 2 carries pack 1's AntHill301Large, GiantAnt04SB, SpiderNet20/40 ... and the reverse): those are not roots.
DLC_ROOTS: dict[str, int] = {
    'EDF41MP01/GIANTANT04.SGO': 8, 'EDF41MP01/GIANTANT04SB.SGO': 6, 'EDF41MP01/GIANTBEEQUEEN02.SGO': 2,
    'EDF41MP01/ANTHILL301UG.SGO': 1, 'EDF41MP01/NEPHILA02L.SGO': 1, 'EDF41MP01/SPIDERNET160_FIT.SGO': 2,
    'EDF41MP01/SPIDERNET80_FIT.SGO': 1, 'EDF41MP01/DRAGONSMALL401_HS.SGO': 2, 'EDF41MP01/REDSMALLDRAGON_HS.SGO': 1,
    'EDF41MP01/YERROWSMALLDRAGON_HS.SGO': 2,
    'EDF41MP02/ANTHILL301LARGEMP02.SGO': 4, 'EDF41MP02/ANTHILL301UGMP02.SGO': 1, 'EDF41MP02/GIANTANT04.SGO': 5,
    'EDF41MP02/GIANTANT04SBMP02.SGO': 2, 'EDF41MP02/GIANTBEEQUEEN02.SGO': 3, 'EDF41MP02/NEPHILA02L.SGO': 1,
    'EDF41MP02/NEPHILA03L.SGO': 1, 'EDF41MP02/UFO401ACE.SGO': 5,
    # 4.1's 401 mothership, the plugin's class (MOTHER401_DLC_ROOTS below)
    'EDF41MP02/UFOMOTHER401_DLC_M809.SGO': 1, 'EDF41MP02/UFOMOTHER401_DLC_MP503.SGO': 1,
}
# DLC objects the missions spawn that are not ported, with why: their missions stay unplayable (the mission plan skips
# a mission whose object is not registered), as the story's mothership missions do.
DLC_EXCLUDED: dict[str, str] = {}


@dataclass(frozen=True)
class Gun:
    """One weapon of a ported robot (EDF4.1's Hector): 4.1 hangs a separate weapon object on an arm bone, and so does
    the port (hector_weapons: the weapon an object of its own, the plugin's, with its own model archive, placed on the
    arm bone every frame by src/edf41ai.cpp); the class's own gun_control entry fires from a locator at the barrel's
    end on that arm bone (docs/notes/edf41-hector-split-models.md)."""
    node: str                 # the arm bone the weapon hangs on: its +Z is the way the weapon points and fires
    mdb: str                  # 4.1's weapon model, a member of the object's model RAB (Hector301cannon.mdb)
    muzzle: str               # the MAB locator gun_control's muzzle.shape names; added at the barrel's end
    entry: int = 0            # which gun_control entry of the template it copies (its timing, effects, bullet)
    fire: 'HectorWeapon | None' = None   # what it fires (4.1's weapon, in EDF6 terms): the entry's bullet is rebuilt


@dataclass(frozen=True)
class Alias:
    cls: str                  # the EDF6 class the 4.1 object goes under
    template: str             # an EDF6 object of that class (OBJECT/<name>): the keys and CAS players 4.1 lacks
    players: tuple[str, ...]  # CAS players (anmgroups) the class resolves that 4.1's CAS lacks (crash on spawn)
    override: tuple[tuple[str, object], ...] = ()   # keys set to these values whatever 4.1's and the template's are
    stock_cas: bool = False   # its CAS is a file EDF6's archives also hold (so the closure skips it): 4.1's own, converted, is
                              # shipped under the same path with the grafts below, replacing the stock copy
    own_cas: bool = False     # 4.1's object has no CAS: the template's, every clip hollowed (cas_graft.hollow), as
                              # OBJECT/<root>.CAS: the class's players without the template's motion on its bones
    bones: tuple[tuple[str, str, str], ...] = ()   # on every MDB of its model RABs, in order: ('rename', old, new)
                              # or ('insert', name, parent): the bones the class finds by name (mdb.rename_bone /
                              # insert_bone: a transform-only bone, the indices past it renumbered)
    mab: tuple[tuple[str, str], ...] = ()   # its MAB's bone names (the locators' nodes) changed in place to these
    locator_nodes: tuple[tuple[str, str], ...] = ()   # (locator, bone): the MAB records of that name moved onto that bone
    pad: tuple[str, ...] = ()  # list keys 4.1's is shorter in: completed with the template's entries past its end
    # --- a template written in EDF6's own DSGO (every EDF6_Berserker*: named sub-dictionaries 4.1's SGO has no form
    # for): the result is a DSGO too, the template's keys with 4.1's value for each key both have (alias_dsgo)
    variables: tuple[str, ...] = ()   # CAS variables the class sets unchecked, grafted from the template's CAS
    cas_donors: tuple[tuple[str, tuple[str, ...], tuple[str, ...]], ...] = ()   # (EDF6 CAS, players, variables)
                              # grafted after the template's own: what the template's CAS lacks (its sibling has)
    state_aliases: tuple[tuple[str, str, str], ...] = ()   # (player, new state, existing state): cas_graft.alias_states
    clip_states: tuple[tuple[str, str, str, str], ...] = ()  # (player, new state, CANM clip, template state): cas_graft.clip_state
    drop: tuple[str, ...] = ()    # template keys not copied (a weak point makes the robot 5x tougher; an optional
                                  # key the template sets but 4.1's object does not, e.g. Deiroi's level_adjust 0.7;
                                  # the SGO path too: the keys of a template's look that 4.1's object does not share)
    fracture: bool = False    # a voxel-destruction body: animation_model[3] built from the model's extent and the
                              # template's tuning (fracture_block); FRACTURE_CLASSES need it
    guns: tuple[Gun, ...] = ()    # the weapons: objects of their own (hector_weapons), muzzles added, gun_control rebuilt
    shared_model: str = ''    # the model archive (Mods path) every alias naming it shares: the bodies once each, as 4.1
                              # names them, with their textures (body_archive), not an archive per root
    eye: tuple[str, tuple[float, float, float]] | None = None   # (bone, position): the locator 目の基準位置
    prune: bool = False       # ship only the files the result names (the closure holds 4.1's weapon objects)
    material_from: str = ''   # a 4.1 SGO (OBJECT/<this>) whose bare blobs are material_animation here: the object's own
                              # lights are code-driven in 4.1 and the template's blobs name materials its model lacks
    se_prefix: tuple[str, str] = ('', '')   # sound names starting with [0] are renamed to start with [1] (4.1's names that
                                            # SEPRESET.SGO lacks, EDF6's remake's for the same roles)
    inert_materials: str = ''   # why the kept material_animation binds no material of the model, on purpose (check_materials)
    material_pairs: tuple[tuple[str, tuple[tuple[int, int], ...]], ...] = ()   # (key, ((4.1 blob index, slot), ...)):
                              # 4.1's bare MTAB blobs where the class reads [blob, slot] pairs (material_pairs())
    rename_players: tuple[tuple[str, str], ...] = ()   # (4.1's player, the class's name for it): cas_graft.rename_group,
                              # before the grafts (the player keeps its clips: it animates as in 4.1)
    rename_states: tuple[tuple[str, str, str], ...] = ()   # (player, 4.1's state, the class's name): cas_graft.rename_state,
                              # in order, before the grafts and the state aliases
    add_locators: tuple['mab_legacy.Locator', ...] = ()   # MAB locators the class looks up unchecked that 4.1's MAB lacks
                              # (mab_legacy.mab_add_locators; SGO path)
    post: 'Callable[[dict], None] | None' = None   # last, on the SGO's members (SGO path): keys computed from the result
    games_post: 'Callable[[Games, dict], None] | None' = None   # after post, with the games (SGO path): keys read from 4.1's
                              # files (edf41_se: se41_table), before check_sounds
    take: tuple[str, ...] = ()   # template keys that replace 4.1's (SGO path): the look, when the class cannot drive 4.1's
                                 # model (CLASS_NAMES); with prune, the 4.1 files only that look needed are not shipped


@dataclass(frozen=True)
class HectorWeapon:
    """One kind of 4.1 Hector weapon (C cannon, G gatling, L launcher, S shield) as the EDF6 gun_control entry that
    fires it. The numbers are what EDF41.exe's weapon classes do at s = 1 (s = level / 10: jobs/4bf89026/tmp/
    behav_hector/NOTES.md and the reverse notes behind it); EDF6's bullet factories are the same ones (Plasma /
    Solid02 / Rocket01), the fields below land in the donor bullet's fields of the same name. What the weapon's own
    SGO holds (hector_weapon_range, bullet_custom_param) is read from that SGO at build time, not copied here."""
    cls: str                  # xgs_scene_object_class of the weapon's SGO (checked: the arm holds what the table says)
    sgo: str                  # the weapon's SGO, OBJECT/<this>
    mdb: str                  # its model in Hector.mrab
    bullet: str               # BULLET_DONORS key; 'none': a shield, it fires nothing
    speed: float = 0.0        # per frame
    alive: float = 1.0        # frames
    damage: float | None = 0.0   # base damage at s=1; None: the 401 cannon reads bullet_custom_param[1]
    radius: tuple[float, float] = (0.0, 0.0)   # explosion radius at level 1 and at the cap (equal: a constant)
    spread: float = 0.0       # radians, the entry's fire.accuracy
    count: float = 1.0        # bullets per attack (fire.count)
    interval: float = 1.0     # frames between them (fire.interval)
    charge: float = 1.0       # frames from the attack's start to the first shot (gun_battery.charge.time; HECTOR_CHARGE)


# The stock EDF6 bullet each factory is copied from: (OBJECT/<file>, path of the bullet node). They are the bullets of
# EDF6's own robots (Berserker Middle's plasma spread and machine gun, the Grand Mother's rocket), so every key the
# factory reads is there with a value EDF6 itself uses.
BULLET_DONORS: dict[str, tuple[str, str]] = {
    'plasma': ('E602_BERSERKER_MIDDLE_SPREAD.SGO', 'gun_battery_settings/bullet'),
    'solid': ('E602_BERSERKER_MIDDLE_MG.SGO', 'gun_battery_settings/bullet'),
    'rocket': ('E614_GRANDMOTHER_ARMPARTS_M123_GENOCIDE.SGO', 'EDF6_GranMotherParts_GunBattery/gun_battery/bullet'),
}

# (generation, letter) -> the weapon. 301: plasma cannon (PlasmaBullet01, 0.8/frame, 1800 frames, 40s, blast 8 + 0.45s
# capped at 17, spread 0.1), gatling and launcher; 401: rocket cannon (RocketBullet01, 10/frame, 120 frames, 40s, blast
# 30), gatling (spread max(0.05, 0.1 - (s-1)/30), at s = 1 0.1) and launcher; the 401 shield fires nothing.
# Gatling: SolidBullet02 every 3 frames, 2.05/frame, 60 frames, 2.5s; its bullet_custom_param is the spread shape.
# Launchers (301: 0x226D70, 401: 0x2297F0) fire for 300 frames, at speed 0.5 + 0.1s with blast 5 + 0.3s.
# At s=1 each does 20 base damage, gaining 5 per s for the 301 and 6 for the 401. The 401 cannon is a different rocket.
HECTOR_WEAPONS: dict[tuple[str, str], HectorWeapon] = {
    ('301', 'C'): HectorWeapon('Hector301_Cannon', 'HECTOR301_CANNON.SGO', 'Hector301cannon.mdb', 'plasma',
                               0.8 + 0.0225 * (1.0 + 0.1 - 0.8), 1800.0, 40.0, (8.0, 17.0), 0.1, 1.0, 1.0),
    ('301', 'G'): HectorWeapon('Hector301_Gatling', 'HECTOR301_GATLING.SGO', 'Hector301Gatling.mdb', 'solid',
                               2.05, 60.0, 2.5, (0.0, 0.0), 0.1, 100.0, 3.0),
    ('301', 'L'): HectorWeapon('Hector301_Launcher', 'HECTOR301_LAUNCHER.SGO', 'Hector301Launcher.mdb', 'rocket',
                               0.6, 300.0, 20.0, (5.3, 5.3), 0.0, 6.0, 30.0),
    ('401', 'C'): HectorWeapon('Hector401_Cannon', 'HECTOR401_CANNON.SGO', 'Hector401Cannon.mdb', 'rocket',
                               10.0, 120.0, None, (30.0, 30.0), 0.0, 1.0, 1.0),
    ('401', 'G'): HectorWeapon('Hector401_Gatling', 'HECTOR401_GATLING.SGO', 'Hector401Gatling.mdb', 'solid',
                               2.05, 60.0, 2.5, (0.0, 0.0), 0.1, 100.0, 3.0),
    ('401', 'L'): HectorWeapon('Hector401_Launcher', 'HECTOR401_LAUNCHER.SGO', 'Hector401Launcher.mdb', 'rocket',
                               0.6, 300.0, 20.0, (5.3, 5.3), 0.0, 6.0, 30.0),
    ('401', 'S'): HectorWeapon('Hector401_Shield', 'HECTOR401_SHIELD.SGO', 'Hector401shield.mdb', 'none'),
}

# What 4.1's rockets look like (size, hit_size_adjust, color), as EDF41.exe's weapon classes write them into the bullet
# parameters they fire with (speed at +0x734 / +0x744, size at speed + 0x18, hit_size_adjust + 0x1C, colour + 0x2C), at s = 1:
#   401 cannon (0x2279D7..0x227AC1): size 50 (+0x74C), hit_size_adjust 0.1 (+0x750), colour (2, 1, 4, 1) (+0x760..+0x76C)
#   launchers (301: 0x226D70..0x226F9D, 401: 0x2297F0.., the same code): size min(1 + 0.04 s, 2) x 5 = 5.2 (+0x75C), colour
#     (1, 0.25, 0.25, 1) x min(1 + 0.03 s, 3) (+0x770..+0x77C); they leave hit_size_adjust alone (the donor's stays)
# The size is the rocket's drawn size (RocketBullet01: its body and smoke), not its blast: the blast radius written as the
# size drew the launchers' rockets six times too large, and the donor's colour (Grand Mother's, green (1, 4, 1, 1)) is not
# 4.1's.
_LAUNCHER_GAIN = min(1.0 + 0.03, 3.0)
HECTOR_ROCKET_LOOK: dict[str, tuple[float, float | None, tuple[float, float, float, float]]] = {
    'cannon': (50.0, 0.1, (2.0, 1.0, 4.0, 1.0)),
    'launcher': (min(1.0 + 0.04, 2.0) * 5.0, None,
                 (1.0 * _LAUNCHER_GAIN, 0.25 * _LAUNCHER_GAIN, 0.25 * _LAUNCHER_GAIN, 1.0 * _LAUNCHER_GAIN)),
}

# The drawn size of the plasma and the gatling rounds, 4.1's: the same classes write it at speed + 0x18 (s = 1):
#   301 cannon (vtable slot 0xA98930 -> 0x225690; speed +0x734): size 3.15 (+0x74C, 0x2257CE)
#   301 gatling (0xA989B8 -> 0x226250; speed +0x734): size 0.6 (+0x74C, 0x22638E)
#   401 gatling (0xA98B50 -> 0x2289E0; speed +0x754): size 1.6 (+0x76C, 0x228B42)
#   the 401 shield has no such class (the six slots from 0xA98930 are the 301 / 401 cannon, gatling, launcher): it fires
#     nothing, so the bullet its kept entry holds draws nothing (0).
# The donors' size is an expression, lerp(0.5, 1) (plasma) / lerp(0.75, 1.5) (gatling) by variable 278, unclamped. Fired
# by a Hector that variable is not the donor's 0..1: measured in game (tests/autopilot/plasma_probe.cpp, 2026-12-02,
# heigen02 301) the plasma's size field (+0xB70) read 150.5 and 1000.5, so the PlasmaBullet01 trail (particle size
# size / 10, 0x25B650 copies +0xB70 to +0xF20) was 15..100 wide per particle and nine cannons washed the screen white /
# magenta. A constant from 4.1 cannot meet that variable.
HECTOR_BULLET_SIZE: dict[str, float] = {
    'Hector301_Cannon': 3.15,
    'Hector301_Gatling': 0.6,
    'Hector401_Gatling': 1.6,
    'Hector401_Shield': 0.0,
}

# The 301 cannon's plasma colour, 4.1's (EDF41.exe 0x2257EC..0x225822 writes it to the bullet's +0x760..+0x76C: 0.8, 0.2, 3.0,
# 1.0), not the donor's (Berserker Middle's spread, lerp up to [2, 0.5, 5] by its level). The plasma's hit lights the scene
# with this colour: EDF6 0x25C8B0 (4.1 0x18CB50, the same code) makes a PointLight (0x2E50C0) of radius 10 x blast (80..170
# here) for 42 x blast / 5 frames, coloured by the bullet; at the donor's colour nine cannons turned the Heigen02 M119 screen
# white / magenta (2026-12-02, decision pr478-e705337b).
HECTOR_PLASMA_COLOR: tuple[float, float, float, float] = (0.8, 0.2, 3.0, 1.0)

# 4.1's time from an attack's start to its first shot, per weapon class (EDF41.exe; the weapon's state machine on +0x690
# waits on its clock *(+0x6A0), in seconds: dt, the walk's x 60 at 0x221B30). 301 cannon: its charge state 0x2259A0 waits
# 3.0 s (0x225A7A) = 180 frames, playing its 120-frame charge light meanwhile; 401 cannon: `open` (60 frames, 0x227C1C waits
# for the clip's end, 0x227D75) and then its charge state 0x227DD0 waits 5.0 s (0x227E2E) = 360 frames; 401 launcher: `open`
# (120 frames, 0x229B00) and it fires. The gatlings and 301's launcher fire at once (their first state is the firing one,
# 0x2265A0 / 0x228F70 / 0x2270E0: those waits, 10 / 10 / 4 s, are how long they fire). EDF6's battery charges for
# charge.time frames (+0x140 -> +0x2E8, counted down to the first shot, 0x6D5474..0x6D556A) and plays no sound or
# effect of its own meanwhile (HECTOR_SE, HECTOR_FX).
HECTOR_CHARGE: dict[str, float] = {'Hector301_Cannon': 180.0, 'Hector401_Cannon': 360.0, 'Hector401_Launcher': 120.0}

# The weapons' look when they charge and fire, drawn by the plugin (src/edf41ai.cpp Effects), not by the battery: the battery's
# own effects are esb files from an effect_arc (EDF+0x6D49C9 effect_arc, 0x6D7783 charge.effect.esb, 0x6D832D fire.effect.esb: no
# other form), and the template's are Berserker's (e602_berserker.efarc large_gun_charge / large_gun_fire), not 4.1's (the
# planner's report #28, 2026-10-30). 4.1's weapon objects fire a MuzzleFlash01 (their muzzle_flash_class / muzzle_flash_param:
# マズルフラッシュ01.dds, life [4] frames, colour [8]: blue [1, 2, 16, 10] on the cannons and gatlings, red [16, 2, 2, 10] on the
# launchers). Per kind (edf41_hector fx [kind, glow frames, muzzle z, r, g, b, flash frames]):
#   1 cannon: a light ball grows at the muzzle through its charge state (as EDF6's Deiroi main gun's ChargeEffect_DeiroiBody:
#     Particle3_k.dds), then a flash at each shot; glow frames = 4.1's charge state (301: 180; 401: 300, after its 60-frame open)
#   2 launcher: the muzzle only lights up at each shot (a light flash, no particle, no charge look while it opens)
#   3 gatling: a muzzle-fire flash at each shot (as EDF6's E506_HA_HEAVYMACHINEGUN fires its MuzzleFlash01)
#   0 the shield: nothing
HECTOR_FX: dict[str, tuple[int, float]] = {
    'Hector301_Cannon': (1, 180.0), 'Hector401_Cannon': (1, 300.0),
    'Hector301_Launcher': (2, 0.0), 'Hector401_Launcher': (2, 0.0),
    'Hector301_Gatling': (3, 0.0), 'Hector401_Gatling': (3, 0.0),
    'Hector401_Shield': (0, 0.0),
}

# The weapons' sounds, 4.1's SEPRESET names as EDF41.exe's weapon constructors give them (301 cannon 0x225882 / 0x22589C, gatling
# 0x2260A5, launcher 0x226B4B; 401 cannon 0x2277C0 / 0x2277DD, gatling 0x22869B / 0x2286B8, launcher 0x22964B), every cue in the
# Hector's bank (tikyuu4_en_Hector.acb, HECTOR_COMMON's game_sound):
#   fire    played with each shot (301 / 401 cannon 0x225C7E, 0x227EAA, 301 launcher 0x227291; 401's launcher fires at 0x229C70 with the
#           same code but for the sound: its constructor loads the same preset and nothing plays it, a slip of 4.1's that the port
#           does not copy); the gatlings' is an unbounded cue, started when the weapon starts
#           firing and stopped when it ends (0x2265A0, 0x228F70): `loops`
#   charge  the cannons', once as their charge state begins (0x2259EE, 0x227DE1)
#   spin    the 401 gatling's drive, an unbounded cue: silent until its barrels are spun up by its first attack, then for good
#           (0x228CC9..0x228DB4)
# EDF6's SEPRESET has no entry for these cues, so no fire.se / charge.se can name them: src/edf41ai.cpp puts 4.1's entry
# (edf41_se) into the battery's own fire sound and plays the other two itself (edf41_hector se).
@dataclass(frozen=True)
class HectorSound:
    fire: str = ''
    loops: bool = False
    charge: str = ''
    spin: str = ''


HECTOR_SE: dict[str, HectorSound] = {
    'Hector301_Cannon': HectorSound('ヘクトルキャノン発射', charge='ヘクトルキャノンチャージ'),
    'Hector401_Cannon': HectorSound('ヘクトルカノン発射', charge='ヘクトルキャノンチャージ'),
    'Hector301_Launcher': HectorSound('ヘクトルビーム発射'),
    'Hector401_Launcher': HectorSound('ヘクトルビーム発射'),
    'Hector301_Gatling': HectorSound('ヘクトルマシンガン', loops=True),
    'Hector401_Gatling': HectorSound('ヘクトルガトリング発射', loops=True, spin='ヘクトルガトリング駆動'),
    'Hector401_Shield': HectorSound(),
}

# The Hector variants 4.1's missions name (root SGO -> (generation, left arm, right arm, missions)). The letters are
# what the SGO's hector_weapon holds (arms_l then arms_r), not the file name: HECTOR401SG holds the gatling on the
# left and the shield on the right. alias_dsgo checks the table against the file.
HECTOR_VARIANTS: dict[str, tuple[str, str, str, int]] = {
    'HECTOR301CC.SGO': ('301', 'C', 'C', 14), 'HECTOR301CG.SGO': ('301', 'C', 'G', 10),
    'HECTOR301CL.SGO': ('301', 'C', 'L', 4), 'HECTOR301GC.SGO': ('301', 'G', 'C', 5),
    'HECTOR301GG.SGO': ('301', 'G', 'G', 6), 'HECTOR301GL.SGO': ('301', 'G', 'L', 8),
    'HECTOR301LC.SGO': ('301', 'L', 'C', 3), 'HECTOR301LG.SGO': ('301', 'L', 'G', 4),
    'HECTOR301LL.SGO': ('301', 'L', 'L', 7),
    'HECTOR401CC.SGO': ('401', 'C', 'C', 4), 'HECTOR401CG.SGO': ('401', 'C', 'G', 1),
    'HECTOR401CS.SGO': ('401', 'C', 'S', 4), 'HECTOR401GG.SGO': ('401', 'G', 'G', 4),
    'HECTOR401GL.SGO': ('401', 'G', 'L', 1), 'HECTOR401LC.SGO': ('401', 'L', 'C', 1),
    'HECTOR401LG.SGO': ('401', 'L', 'G', 4), 'HECTOR401LL.SGO': ('401', 'L', 'L', 2),
    'HECTOR401LS.SGO': ('401', 'L', 'S', 7), 'HECTOR401SC.SGO': ('401', 'S', 'C', 2),
    'HECTOR401SG.SGO': ('401', 'G', 'S', 6),
    # both arms shields (it fires nothing; 4.1's own): the story's M202 and DLC Mission Pack 1's M203 (app:/ in both)
    'HECTOR401SS.SGO': ('401', 'S', 'S', 2),
}

ROOTS.update({root: v[3] for root, v in HECTOR_VARIANTS.items()})

# What every Hector variant shares of 4.1's behaviour that Berserker's keys can say (see the Alias comment below).
HECTOR_COMMON: tuple[tuple[str, object], ...] = (
    # 4.1's `resource` names its weapon objects (HECTOR301CC spells the key `resoruce`, which the class never reads);
    # emptied here, then hector_weapons lists the port's weapon objects and their files (preloaded with the Hector: the
    # plugin makes the objects from those SGOs when the Hector first updates)
    ('resource', []),
    ('WalkingEnemyBase/RandomAnimationTrack', []),
    ('WalkingEnemyBase/InterpolateNode', 'waist'),
    # 4.1 (EDF41.exe 0x2216F0): the local velocity eases 10 % a frame to 0.1 x the walk command (1.0), x 60 a second:
    # 6 units/s. EDF6 (0x53D7CC, 0x53DBB5): velocity = walk vector (MoveTo's speed long; src/hector_ai.h Steer gives
    # 4.1's) x MoveSpeed[0] units/s, eased MoveSpeed[1] a frame.
    ('WalkingEnemyBase/MoveSpeed', [6.0, 0.1]),
    # 4.1 turns its wanted yaw by 0.03 x clamp(10 x the angle to go, -0.85, 1) a frame and the yaw follows it 10 % a frame
    # (0x223874..0x2238A6, 0x221862..0x22198B). EDF6 turns it by TurnSpeed[0] x clamp(angle, -0.1, 0.1) (FaceTarget
    # 0x33E840 with the 0.1 both walking states pass, 0x53D5BD) and eases the yaw TurnSpeed[1] a frame (0x53D63D):
    # 0.3 gives 4.1's 0.03 rad/frame. [0.03, 0.03] (until 2026-10-17) turned 10x slower, so the Hector walked sideways
    # and backward (walk_l / _r / _b follow the walk vector against the facing) towards a target it could not face.
    ('WalkingEnemyBase/TurnSpeed', [0.3, 0.1]),
    ('BerserkerSettings/WakeupNode', ['waist', [0.0, 0.0, 1.0], [0.0, 1.0, 0.0]]),
    ('BerserkerSettings/DownRagdollBodies',
     ['RagDollProxys.waist', 'RagDollProxys.chest', 'RagDollProxys.head_1', 'RagDollProxys.head_2',
      'RagDollProxys.thigh_l', 'RagDollProxys.thigh_r', 'RagDollProxys.shin_l1', 'RagDollProxys.shin_r1']),
    ('BerserkerSettings/NoSeparationBodies', ['RagDollProxys.head_2', 'RagDollProxys.head_3']),
    ('BerserkerSettings/DamageReactionAdjust/min', 0.05),
    # no blood and no tint (test site report #47: green blood and explosions): the template is a giant android, whose hits
    # and death spray green blood (0x33EE40; 0x33F4A0 / 0x33FA40, 10 times the size) and whose explosion is blue. 4.1's
    # Hector is a robot: a hit moves it and plays a sound (EDF41.exe 0x221230), its death is small explosions and a big one
    # at three times the death scale, in no colour (0x222ACD..0x222CB9). A Hector has no fracture model, so whether a hit is
    # `spark` or `blood` is left unset by the caller (0x317458): both are 0.
    ('BerserkerSettings/DamageEffectScale', 0.0),
    ('BerserkerSettings/DamageBloodColor', [0.0, 0.0, 0.0, 0.0]),
    ('BerserkerSettings/DeadBloodScale', 0.0),
    ('BerserkerSettings/DeadBloodColor', [0.0, 0.0, 0.0, 0.0]),
    ('BerserkerSettings/DeadExplosionColor', [1.0, 1.0, 1.0]),
    # no explosion knocks it down: 4.1's Hector has no down / get-up (its CAS states, EDF41.exe 0x21E9A4: sleep, wakeup,
    # stand, walk_*, turn_*, head, open). The class knocks down on an explosion whose damage / the SGO durability (not
    # level-scaled, +0x182C = +0x2EC) passes this (0x33F068..0x33F0EE), lets the DownRagdollBodies fall, and at the get-up
    # (0x345CA0) puts the object where the WakeupNode bone (waist) lies (0x345E41..0x345E56: +0x90 and the character
    # controller) and plays wakeup_f / wakeup_b, which Hector has none of. 10 (until 2026-10-17) was reached by a high
    # level's explosion (10 x 1200): the Hector fell, and got up wherever its ragdoll's waist had been thrown.
    ('BerserkerSettings/ExplosionDownBorder', 1.0e30),
    ('BasicAnimationCharacterSettings/DamageReaction',
     [{'border': 0.0, 'user_param': ['damage', ['damageA', 'damageB', 'damageC']]}]),
    # 4.1 has no melee (no grapple / stomp / melee string in EDF41.exe)
    ('AiSettings/attack/range', 0.0),
    # weak_point kept (the class's setup 0x34C580 dereferences a missing key or member: 0x34CEFC -> {null, -1} ->
    # 0x551E0, the 2026-10-13 M153 crash) but without effect: no hit is a weak or a non-weak one any more. Its body
    # ragdoll_eye is none of Hector's (0x6EA670 gives -1, which both readers, 0x34E06F and 0x34E6C0, take as no body).
    # what it plays on first sight of a target: 4.1's Hector wakes up (its CAS states: sleep, wakeup, stand, walk,
    # turn); the template's encount_appeal_* are not Hector's, resolve to -1 and fault when played (STATE_KEYS)
    ('BerserkerSettings/EncountAnimations', ['wakeup']),
    ('weak_point/noweak_damage_multiply', 1.0),
    ('weak_point/weak_damage_multiply', 1.0),
    # hector_ai_setting [720, 1440, 540, 720, 150, 20, 80]: the stop radius is drawn from 20..80 (approach distance);
    # a weapon is picked every 300 + rand(300) frames (gun_attack interval 300..600)
    ('AiSettings/move/approach/distance', {'min': 20.0, 'max': 80.0}),
    ('AiSettings/gun_attack/interval', {'min': 300.0, 'max': 600.0}),
    ('game_sound', ['app:/sound/adx/tikyuu4_en_Hector.acb', 'app:/sound/adx/tikyuu6_en_BerserkerL.acb']),
)


# The body archive of every Hector variant: 4.1's two bodies (Hector301.mdb, Hector401.mdb, no weapon on them) once each,
# their textures and the template's debris models (body_archive). 4.1's Hector.mrab holds both bodies and every weapon; the
# weapons are objects of their own here, each with an archive of its own (hector_weapons, weapon_rel), as 4.1 loads them.
# Until 2026-11-21 every variant had its own armed body (the weapons grafted on): 21 bodies of ~0.5 MB in one archive.
HECTOR_MODEL = 'OBJECT/HECTOR_BODY.MRAB'
HECTOR_BODIES = ('Hector301.mdb', 'Hector401.mdb')


def hector_alias(generation: str, left: str, right: str) -> 'Alias':
    """The Alias of one Hector variant: the class and keys every variant shares, and its two guns from HECTOR_WEAPONS."""
    arms = ((left, 'arms_l', '砲台１', 0), (right, 'arms_r', '砲台２', 1))
    guns = tuple(Gun(node, HECTOR_WEAPONS[(generation, letter)].mdb, muzzle, entry,
                     HECTOR_WEAPONS[(generation, letter)]) for letter, node, muzzle, entry in arms)
    return Alias(
        'EDF6_Berserker_Large', 'E602_BERSERKER_LARGE.SGO', ('damage', 'random'),
        override=HECTOR_COMMON,
        variables=('v_move_angle', 'v_tilt_dir', 'v_tilt_lerp', 'v_damage_reaction_ratio', 'v_tilt_factor',
                   'v_tilt_lerp_factor'),
        cas_donors=(('OBJECT/E602_BERSERKER.CAS', ('additive_action',), ('v_move_velocity',)),),
        state_aliases=(('main', 'walk_battle_f', 'walk_f'), ('main', 'walk_battle_b', 'walk_b'),
                       ('main', 'walk_battle_l', 'walk_l'), ('main', 'walk_battle_r', 'walk_r')),
        # no climbing: 4.1's Hector climbs nothing and its CAS has no climb_over_small / _large; the template's climb
        # moves the object onto the obstacle first (check_states / CLIMB_KEY). Without the key the class's probe stops
        # at once (EDF+0x540C82 and 0x53CC00 test the node and leave).
        drop=('WalkingEnemyBase/ClimbOver',),
        guns=guns, eye=(f'Hector{generation}', (0.0, 29.0, 0.0)), prune=True, shared_model=HECTOR_MODEL)


def ufo301_bullet(cls: str, custom: list, hit: str | None) -> list:
    """UfoSmall515's bullet_object [class, [0, key/value pairs, custom]] with 4.1 UfoSmall301's shot (setup 0x281fe0 at
    level 10): speed 0.65 per frame, life 300 frames, size 0.33, tint (1.1, 0.051, 0.051, 1) multiplied into the
    bullet_custom_param colours; key 14 the hit sound."""
    kv: list = [0, 0.65, 1, 300, 8, 0.33, 10, 0.001, 11, 1.0, 12, [1.1, 0.051, 0.051, 1.0]]
    if hit:
        kv += [14, hit]
    return [cls, [0, kv, custom]]


def ufo301_battery() -> list:
    """4.1: each side fires its 3 muzzles together, 4 volleys, one every 3 frames. 515 has a slot per muzzle:
    [key, shots, 0, cooldown s, 0, 0, period frames, bullets per fire, per-shot spread rad], delay frames."""
    return [[n, ['bullet_object', 4, 0.0, 5.5, 0, 0, 3, 1, 0.0], 0]
            for n in ('muzzleL01', 'muzzleL02', 'muzzleL03', 'muzzleR01', 'muzzleR02', 'muzzleR03')]


# 515's config: [aim frames before firing, 1.0, [wander radius min, max], [wander height min, max]] (4.1's waypoint
# radius 10..130, height 10..30; jobs/4bf89026/tmp/behav_ufo301/NOTES.txt)
UFO301_CONFIG: list = [60, 1.0, [10.0, 130.0], [10.0, 30.0]]
_UFO301_BATTLE = '小型UFO戦闘モード'
UFO301_OVERRIDE: tuple[tuple[str, object], ...] = (
    ('battery_config', ufo301_battery()),
    ('bullet_object', ufo301_bullet('BeamBullet01', [0, [1.0] * 4, [1.0] * 4, 1.0, 1.0, 2.0, 16], '小型UFOビーム命中')),
    ('config', UFO301_CONFIG),
    ('ufo_se', ['小型UFO飛行音', '小型UFO発進音', '小型UFOダメージ', '小型UFO爆発１', '小型UFO爆発２', '小型UFO攻撃',
                _UFO301_BATTLE]))
# The ace: LaserBullet02 (one bullet per fire, so 515's level_adjust[4] = 0.2, which E515's ACE has to compensate its
# 16-way, is 1.0); ufo_se has the ace's hit sound as an eighth.
UFO301ACE_OVERRIDE: tuple[tuple[str, object], ...] = (
    ('battery_config', ufo301_battery()),
    ('bullet_object', ufo301_bullet('LaserBullet02', [1], None)),
    ('config', UFO301_CONFIG),
    ('level_adjust', [1.5, 0.038462, 4.5, 0.0, 1.0]),
    ('ufo_se', ['精鋭UFO飛行音', '精鋭UFO発進音', '精鋭UFOダメージ', '精鋭UFO爆発１', '精鋭UFO爆発２', '精鋭UFO攻撃',
                _UFO301_BATTLE, '精鋭UFOビーム命中']))


# UFO401 (4.1 Ufo10) on UfoSmall507: pattern 0 is 507's state that is 4.1's attack pass (fire after 1.0 s, leave after
# 5.0 s), bullet_pattern 1 its tint formula (1.25s, 0.5s, s, s) = 4.1's. Lists of [op, args...] are 507's op VM on
# the level L (0 (a*v-b)*c+b, 1 +a, 2 *a, 3 a/v, 4 min, 5 max); every formula checked against 4.1's at L = 5..280 by
# jobs/4bf89026/tmp/behav_ufo401/verify_recipe.py. bullet_class LaserBullet01 and bullet_custom_param stay E507's.
UFO401_OVERRIDE: tuple[tuple[str, object], ...] = (
    ('ai_attack_pattern', 0),
    ('bullet_pattern', 1),
    # speed v(L) = 0.00375 L + 0.2625; engage 200 m; next attack 600..1200 frames; radii 40 / 20; wobble 0.1..1.5
    ('ai_info', [[[2, 0.00375], [1, 0.2625]], 200.0, [600, 1200], [40.0, 20.0], [0.1, 1.5], [150, 210]]),
    ('bullet_info', [
        -1,                                                          # endless while firing
        [[2, 0.02], [1, 0.8], [3, 10.0], [1, 1.0], [5, 2.0]],       # frames between bolts: max(10 / (0.02 L + 0.8) + 1, 2)
        1,                                                           # one bolt per shot
        [-1, 0.0],                                                   # no fan
        0.4,                                                         # size
        1800.0,                                                      # speed: 30 per frame in 507's m/s
        [[2, 0.07142857], [5, 1.0]],                                 # damage max(1, L / 14)
        30,                                                          # lifetime, frames
        0.01,                                                        # hit_impulse_adjust
        0.5,                                                         # hit_stop
        [[2, 0.0008], [1, -0.0018], [2, 0.06], [1, 0.0018]],         # gun turn per frame
        0.0,                                                         # no auto-aim cone
        1,
        0.0]),                                                       # no aim error
)


# 4.1's shot of the Deiroi cannon in E509's bullet_object form (PlasmaBullet01 at 0.5/frame, life 1800, size 6.0, blast 10,
# colour (0.4, 0.4, 3.0, 1)): E509 has 4.0 / 7.0 / (0.8, 0.4, 2.0, 1).
DEIROI_SHOT: list = ['PlasmaBullet01', [0, [0, 0.5, 1, 1800, 8, 6.0, 2, 10.0, 12, [0.4, 0.4, 3.0, 1.0], 13, 0.5, 14,
                                            'ディロイプラズマキャノン着弾'], [0, 60]]]


# 4.1's class -> EDF6's (jobs/4bf89026/tmp/alias41: the classes EDF.dll registers, the names each resolves).
MATERIAL_KEYS = ('material_animation', 'unit_material_animation')
INERT_E515 = ("4.1's UFO301 has no material animation: E515's four entries (Metal, Translucent1) bind nothing on its "
              "model (the parse skips names it does not find, EDF+0x1104350), the slots only have to exist")
ALIASES: dict[str, Alias] = {
    # UfoCarrier301 / 401 -> UfoCarrier508 (EDF5's carrier): the same job (hover, open the hatches, drop the enemies
    # the mission names); 508 also turns two rings 4.1's carriers do not have: its players in_ring / out_ring grafted
    # with clips that move nothing; keys UfoCarrier_InRingRotationSpeed, se_fly_name, se_list,
    # game_object_destroy_score_adjust from E508_CARRIER (its sounds are in tikyuu4_en_UFOcarrier301.acb, 4.1's bank).
    'UFOCARRIER301.SGO': Alias('UfoCarrier508', 'E508_CARRIER.SGO', ('in_ring', 'out_ring'), material_pairs=(('material_animation', ((0, 0), (1, 2), (2, 2))),)),
    # 4.1's 401 animates its lights in code (flash 3.0 decaying 0.05/frame, death 20.0; 0x24d3c0) on ufosurface / ufoglass;
    # the template's blobs name E508's Metal / Weakpoint, which its model lacks: the 301's (light0_color + scroll_light0
    # on ufosurface, the same job) are its animation.
    'UFOCARRIER401.SGO': Alias('UfoCarrier508', 'E508_CARRIER.SGO', ('in_ring', 'out_ring'),
                               material_from='UFOCARRIER301.SGO',
                               # se_list names E508's cues (en_Carrier508_*, the bank of E508's game_sound = EDF6's
                               # UFOCARRIER301.ACB); 4.1's own names (E4キャリア*) are not in EDF6's SEPRESET.SGO and no
                               # name there plays a Carrier401 cue, so 508's bank joins 401's (M015: the cue's bank unloaded)
                               override=(('game_sound', ['app:/sound/adx/tikyuu4_en_UFOcarrier401.acb',
                                                         'app:/sound/adx/tikyuu4_en_UFOcarrier301.acb']),),
                               material_pairs=(('material_animation', ((0, 0), (1, 2), (2, 2))),)),
    # UFO301 (and its ace) -> UfoSmall515 (EDF5's imperial UFO): its ufo_* keys are UfoSmall301's own descendants, and
    # it finds no bone by name. It resolves player main (open / close / wakeup) unchecked, and 4.1's UFO has no CAS:
    # E515's, hollowed. material_animation, config, battery_config, bullet_object, level_adjust (its weapon and its
    # level scaling) come from E515. material_animation must not be empty: the constructor builds a slot per element
    # and enables slot 0 unchecked (EDF+0x534497 -> 0x6dc830: an empty list crashed at EDF+0x6dc844, M143 on the real
    # game, 2026-10-12); E515's entries name E515's materials, which 4.1's model lacks: looked up by name, skipped.
    'UFO301.SGO': Alias('UfoSmall515', 'E515_IMPERIALUFO.SGO', (), override=UFO301_OVERRIDE, own_cas=True,
                             inert_materials=INERT_E515),
    'UFO301ACE.SGO': Alias('UfoSmall515', 'E515_IMPERIALUFO_ACE.SGO', (), override=UFO301ACE_OVERRIDE, own_cas=True,
                                inert_materials=INERT_E515),
    # UFO401 -> UfoSmall507 (EDF5's gold UFO, its remake). 507 finds bones body (the aim's frame, never moved),
    # gun_side (yawed toward the target each frame) and gun (pitched) by name, and the MAB locator 銃口 on a bone:
    # missing, a null write at EDF+0x529067 (jobs/4bf89026/tmp/ufo401/NOTES.txt). 4.1's UFO401 keeps center (its
    # ragdoll RAGDOLL_UFO401_HAS_HKA.SHKT and its locators name it): a weightless body under it (center's frame),
    # gun_side under center and gun under gun_side, all three weightless (core stays core: 4.1's core mesh never turns
    # toward the target; 507 yaws gun_side and pitches gun, which move nothing), and the MAB locator 銃口 moved from
    # center onto gun: 507 fires along the locator's bone, so the aim shows in the shots (UFO401_OVERRIDE: 4.1's
    # Ufo10 numbers, jobs/4bf89026/tmp/behav_ufo401/RECIPE.txt).
    # Its 7 sounds completed with 507's eighth (battle mode); ai_* / aim_range_info / bullet_* / move_turn_info
    # come from E507.
    'UFO401.SGO': Alias('UfoSmall507', 'E507_GOLDUFO.SGO', (), override=UFO401_OVERRIDE,
                        bones=(('insert', 'body', 'center'), ('insert', 'gun_side', 'center'),
                               ('insert', 'gun', 'gun_side')),
                        locator_nodes=(('銃口', 'gun'),),
                        # 4.1's names (EDF4小型UFO*) are not in EDF6's SEPRESET.SGO: silent; the remake's, same roles
                        se_prefix=('EDF4小型UFO', '小型UFO507'),
                        pad=('se_table',)),
    # AntHill301 (4.1's ant nest, 14 missions) -> AntHill, the class 4.1's nest has under the same name. EDF6's class
    # breaks its body into voxels when it is hit: animation_model[3] holds the grid and the model's bounding box, and
    # the class keeps the object it builds from it in a member read unchecked on every hit (EDF+0x4EB8D7 loads this+
    # 0x848, 0x6CAF22 writes through it: a null one crashed M115 on the first damage, 2026-10-13). 4.1's SGO has no
    # such block. The grid and the tuning (the six min/max pairs the block's sub-list holds) are E517_ANTHILL's, the
    # box is Anthill301.mdb's own extent, and the debris list is empty: E517's chunks are metal (a mech nest), and an
    # empty list is the class's own early exit (this+0x5C0's member +0x310 counts them, tested before use) and what
    # E615_HORNETNEST_SMALL's 3-entry block leaves too. game_object_destroy_score_adjust (both stock nests have it)
    # comes from E517; its ant_hill_material_type 1 (mech: no dust), lighting and material_animation (the
    # mech-damage textures of E517's model) are not 4.1's dirt nest's: dropped, so a hit raises the dirt-dust effect
    # (type 0, the default; the class reads all three optionally, EDF+0x4E9EB2 / 0x4E9F4E / 0x4EA452). Ant
    # spawning is not in this object: 4.1's missions drive it from their scripts (AntHill301.sgo carries no
    # generator data, and neither class reads any).
    'ANTHILL301.SGO': Alias('AntHill', 'E517_ANTHILL.SGO', (),
                            drop=('ant_hill_material_type', 'lighting', 'material_animation'), fracture=True),
    # Hector (301, cannons on both arms) -> EDF6_Berserker_Large: a walking robot with guns (jobs/4bf89026/tmp/alias41
    # REPORT.md; jobs/4bf89026/tmp/hector41 NOTES.md lists every name the class looks up). The class's template is
    # EDF6's own DSGO, so the result is a DSGO (alias_dsgo). What the class resolves that 4.1's Hector lacks:
    #   CAS players damage and random (the constructor binds both by name and the damage reaction plays damageA..C;
    #   a missing player is a state-table index of -1 times 0x160) from the template's CAS, additive_action from
    #   E602_BERSERKER.CAS (the Large CAS has none); each with clips that move nothing. CAS variables v_move_angle, v_tilt_dir, v_tilt_lerp, v_damage_reaction_ratio (the setters
    #   write at index -1 of a missing one) from the template's CAS, v_move_velocity from E602_BERSERKER.CAS, and the
    #   tilt tunings v_tilt_factor, v_tilt_lerp_factor (a missing one reads 0: no lean).
    #   MAB locators 目の基準位置 (the eye height, read unchecked in the constructor) and one muzzle per gun
    #   (砲台１, 砲台２ on the arm bones, at the barrel's end, firing along the arm's +Z, which the stand and walk poses
    #   aim forward); the weapons are objects of their own on the arm bones (hector_weapons), as 4.1's are.
    #   The bone and ragdoll-body names the template's SGO gives in Berserker's terms: Hector's own.
    # What 4.1's Hector does that the class would otherwise do differently:
    #   weak_point is neutral (both multipliers 1.0): the template's noweak_damage_multiply 0.2 applies to every hit
    #   that is not on its body (ragdoll_eye, a body Hector's ragdoll has none of), so with it Hector takes 0.2x = 5x
    #   tougher. The key itself must stay: the setup (0x34C580) dereferences a missing one (0x34CEFC -> 0x551E0).
    #   The lean when hit: 4.1 hard-codes a spring in EDF41.exe with no cap (impulse 40 x damage / max HP, +0.06 x
    #   that to the position, pull 5%, damping 0.9), so a barrage or an explosion piles up and bends the robot over
    #   backwards. The class blends one additive reaction clip by clamp(damage / HP x scale, min, 1): DamageReaction
    #   keeps only its first entry (damageA..C; the second, at 0.3 of the HP, plays damage_large, which Hector has no
    #   clip for), DamageReactionAdjust.min 0.05 (the template's 0.01 lets a bullet's nick blend at 1%), and
    #   ExplosionDownBorder 1e30: nothing knocks it down (the get-up moves it to its ragdoll's waist and plays wakeup_f /
    #   wakeup_b, which Hector has no state for; HECTOR_COMMON). The clips are the grafted ones: they move nothing.
    #   WalkingEnemyBase.ClimbOver dropped: Hector has no climb (hector_alias).
    #   AiSettings.attack.range 0: the melee attacks play states Hector has no animation for.
    #   WalkingEnemyBase.RandomAnimationTrack empty: it names CAS variables (vt_walk_battle_f ...) and sets each to a
    #   tcontrol's index unchecked (0x116DE30 writes at -1 of a missing variable); Hector's CAS has neither, and an
    #   empty list is the loop's own early exit (0x53D184). The states walk_battle_f / b / l / r, which the class asks
    #   for in a fight and a missing state refuses, are Hector's own walks, so it does not stand still while it moves.
    # Transporter401_Formation (MP003, MP004: 4 transporters carrying the mission's vehicle) stays 4.1's file under the
    # class it has in EDF6 too. EDF6's stock copy is a leftover that the class cannot load, found one crash at a time on
    # the real game (2026-10-13), each by the same cause: the class reads keys and names unchecked.
    #  - se_preset_list (constructor, EDF+0x5E9A90, null to the sound system): EDF6's V508_TRANSPORT_FORMATION's 4 names
    #    (flight, booster on / off, container release; cues of the resident bank TIKYUUX_SE).
    #  - boosts: read for each transporter by 0x5E4830 (0x5E4AE9, unchecked), and every entry is a MAB locator looked up
    #    in animation_model[2] (0x6BADD0 reads [model+0x280], EDF+0x6BAE06 rax=0). 4.1's model has no MAB (item 0)
    #    and no booster locators; EDF6's 6 entries name locators of V508's MAB. Empty: the loop's own exit (count 0).
    #  - CAS main states hover_start, hover_end (0x5E4A6A..0x5E4AB0 look the states up by name, required): 4.1's
    #    Transporter401.CAS has only fly in main. Both are fly (aliases: the transporter flies, which is all 4.1 shows),
    #    shipped as OBJECT/TRANSPORTER401.CAS over the stock copy (stock_cas).
    'TRANSPORTER401_FORMATION.SGO': Alias('Transporter_Formation', 'V508_TRANSPORT_FORMATION.SGO', (),
                                          override=(('boosts', []),), stock_cas=True,
                                          state_aliases=(('main', 'hover_start', 'fly'), ('main', 'hover_end', 'fly'))),
    **{root: hector_alias(g, l, r) for root, (g, l, r, _n) in HECTOR_VARIANTS.items()},
    # Deiroi (5 variants): EDF6's Deiroi is 4.1's class with every constant moved into the SGO, and its constructor reads
    # deiroi_battery_config / deiroi_moving_settings / bullet_object / charge_param unchecked (EDF+0x319566, 0x31981c): 4.1's
    # file has none of them. E509_DEIROI_S supplies them; the shot is 4.1's (DEIROI_SHOT). The 0.7 level_adjust is the S
    # variant's own, so only DEIROI401S keeps it (jobs/4bf89026/tmp/behav_rest/NOTES_direct.md section 2).
    **{root: Alias('Deiroi', 'E509_DEIROI_S.SGO', (), override=(('bullet_object', DEIROI_SHOT),),
                   # E509's 4 entries are loop, loop, once, hold (slots 0, 0, 1, 2; 0x31d540): 4.1's loop blob and its other
                   material_pairs=(('material_animation', ((0, 0), (0, 0), (1, 1), (1, 2))),),
                   drop=() if root == 'DEIROI401S.SGO' else ('game_object_level_adjust',))
       for root in ROOTS if root.startswith('DEIROI401')},
    # AlienTrailer (5 variants) -> E513_SHIELDBEARER, the same object (EDF5's remake): se_list from it (the class reads it
    # unchecked, EDF+0x30a4d7; 4.1 hard-codes the same six names), and the two unit material animations as [blob, slot]
    # pairs, three of them (EDF+0x6dc6b0 / 0x312e80).
    **{root: Alias('AlienTrailer', 'E513_SHIELDBEARER.SGO', (),
                   material_pairs=tuple((k, ((0, 0), (1, 2), (1, 2))) for k in MATERIAL_KEYS))
       for root in ROOTS if root.startswith('ALIENTRAILER401')},
}

# Files that are not roots (the closure of one) but need their class swapped: 4.1's Deiroi beam foot is class
# DeiroiFootParts_Beam, which EDF6 does not register (only _Battery, _Joint, _Toe); EDF6's Battery reads the shot,
# charge and firing keys 4.1's part does not have (E509's, with 4.1's numbers: 600 bolts of LaserBullet02, 20 per frame,
# 30 frames, the range min(L + 200, 400), charge 240 frames; the +1.0 damage term needs a plugin, NOTES_direct.md 2.4).
PART_ALIASES: dict[str, Alias] = {
    'DEIROIFOOTPARTS_BEAM.SGO': Alias(
        'DeiroiFootParts_Battery', 'E509_DEIROIFOOTPARTS_BEAM.SGO', (), override=(
            ('bullet_object', ['LaserBullet02', [0, [0, 20.0, 1, 30, 8, 1.2, 10, 0.001, 11, 0.9, 12, [1.0, 1.0, 4.0, 1.0]],
                                                   [0]]]),
            ('deiroi_battery_config', ['発射口', ['bullet_object', 600, 0.0, 1.0, 0, 'ディロイレーザー照射', 1],
                                       'charge_param', 240, 0]),
            ('deiroi_fire_config', [200.0, 1.0, 400.0, 0, [600.0, 0.02]]))),
}


# ------------------------------------------------------------------------------------------------ the four-legged fortress
# Alien4LegTank301 (4.1's walking fortress, M117 M133 M134 M152) -> MovingFortress, EDF5's remake of it (E510_FORTRESS:
# its large cannon's game_sound is 4.1's tikyuu4_en_4LegTank.acb; jobs/4bf89026/tmp/fortress41/NOTES.md, NOTES_e6.md).
# What both classes share, read in both binaries: the body takes damage only through its core body while the belly hatch is
# open (4.1 slot 10 0x1ca260, EDF6 slot 16 0x4c6650); the hatch opens ahead of an ObjectGenerator's drop and closes when
# the batch is out (4.1 0x1cbc20..0x1cbe70, EDF6 0x4caa20..0x4ca8f0, driven by generators[1]); movement is the CAS root
# motion of one whole clip at a time (no speed constant in either); the wander cycle is the same code (walk timer, then a
# stop of lerp(2400, 1200, t) + rand(lerp(4500, 2400, t)) frames, t = clamp((level - 30) / 100, 0, 1): 4.1 0x1cbf50 and
# E510's ai_battle_config[1], number for number); parts ride MAB locators and are switched on and off by group.
# What the port sets (the rest is 4.1's file, the class's other keys E510's):
#   generators: 4.1 has one generator, at 発生位置; the class needs two (gen[0] drives a generator hatch 4.1's fortress does
#     not have, gen[1] the core hatch). Both at 発生位置; the plugin (src/edf41fortress.cpp) routes the mission's drop to gen[1].
#   ai_battle_config: 4.1's first walk is 3600 + rand(3600) frames ([0] = [rand, base]), then subsequent walks are
#     900 + rand(1800) frames (4.1 0x1cc749..0x1cc759; src/edf41fortress.cpp switches [0] to [1800, 900] once the first
#     walk timer is drawn); groups 0 (cannons) and 1 (gatling) start as the fight starts (4.1 0x1cc5c0: enabled on entry;
#     a threshold of 1.0 is met at full health) and group 2 (the bits) at half health (4.1: HP / HPmax <= 0.5, once).
#   ai_move_limit: [outer_curve_margin, inner_hard_turn_margin] = [320, 230]. 4.1's walk clip advances 132 m (vs E510's
#     65 m) and turn_rr shifts +30 m forward / -53 m right; at [150, 150] a fortress at 151 m walked straight out of a
#     500 m PlayArea. With [320, 230] (plus src/edf41fortress.cpp normalizing MovingFortress 0x4C2FF0's unnormalized
#     outer-margin (±1, 0, 1) vector so 0x4C4700 picks ±30 deg walk_fwd_l/r instead of straight walk_f), a step from
#     231 m lands at 99 m and a subsequent turn_rr stays >= 69 m inside the wall while leaving a 385 m inner box on
#     NW_KASENJIKI01 (half-extent 422.6 m).
#   parts_setting: 4.1's [group, locator, SGO] as the class's [mode mask 3 (standing or not), 0 (stored, unread), group,
#     locator, SGO].
#   collision_patches, moving_collision_setting_sp, orthotic: E510's name its own locators; 4.1 has none: empty (the class
#     loops over them).
#   CAS: 4.1's player hatch is the class's core_hatch; 4.1's clips under the class's state names (walk -> walk_f, turn_l /
#     turn_r (a turn while walking) -> walk_fwd_l / walk_fwd_r, turn_ll / turn_rr (a turn on the spot) -> turn_l / turn_r,
#     down -> destroy); main/walk_start binds 4.1's real 520-frame (8.67 s) walk_start CANM clip via clip_states (aliasing
#     walk_start to 20-frame stand caused MovingFortress to skip the entire leg-raising startup before walking); the
#     remaining states 4.1 has no clip for alias 4.1's stand (ground, wakeup, walk_end: stand ends in 20 frames) or walk
#     (walk_b / walk_l / walk_r, a controller's only); core_hatch open_state (held open while dropping) replays open, 4.1
#     holds the opened pose without a clip. The players generator_hatch and circle (E510's ring), which the class plays
#     unchecked, are grafted from E510 with clips that move nothing, with v_circle_animation_speed.
#   se_table / blow_se: 4.1's fortress sounds ("４足歩行メカ*") have no name in EDF6's SEPRESET.SGO: E510's (the same roles in
#     EDF5's remake: core hit, core destroyed, explosion, running; footfall), from E510's bank, which game_sound adds.
FORTRESS_BANKS = ['app:/sound/adx/tikyuu4_en_4LegTank.acb', 'app:/sound/adx/tikyuu5_en_fortress.acb']
FORTRESS_PARTS_SETTING = [[3, 0, 0, 'キャノン右', 'app:/object/Alien4LegTank301_Cannon.sgo'],
                          [3, 0, 0, 'キャノン左', 'app:/object/Alien4LegTank301_Cannon.sgo'],
                          [3, 0, 1, 'ガトリング', 'app:/object/Alien4LegTank301_Gatling.sgo'],
                          *[[3, 0, 2, f'bit0{i}', 'app:/object/Alien4LegTank301_Bit.sgo'] for i in range(1, 6)]]
FORTRESS_OVERRIDE: tuple[tuple[str, object], ...] = (
    ('generators', [['発生位置'], ['発生位置']]),
    ('ai_battle_config', [[3600, 3600], [[2400, 1200], [4500, 2400]], [[0, 1.0], [1, 1.0], [2, 0.5]]]),
    ('ai_move_limit', [320.0, 230.0]),
    ('parts_setting', FORTRESS_PARTS_SETTING),
    ('collision_patches', []), ('moving_collision_setting_sp', []), ('orthotic', []),
    ('game_sound', FORTRESS_BANKS),
    # the plugin's mark (src/edf41fortress.cpp reads it through the class's own key lookup 0x528A0; the class never asks)
    ('edf41_fortress', 1),
)
FORTRESS_ALIAS = Alias(
    'MovingFortress', 'E510_FORTRESS.SGO', ('generator_hatch', 'circle'), override=FORTRESS_OVERRIDE,
    variables=('v_circle_animation_speed',),
    rename_players=(('hatch', 'core_hatch'),),
    rename_states=(('main', 'walk', 'walk_f'), ('main', 'turn_l', 'walk_fwd_l'), ('main', 'turn_r', 'walk_fwd_r'),
                   ('main', 'turn_ll', 'turn_l'), ('main', 'turn_rr', 'turn_r'), ('main', 'down', 'destroy')),
    state_aliases=(('main', 'ground', 'stand'), ('main', 'wakeup', 'stand'),
                   ('main', 'walk_end', 'stand'), ('main', 'walk_b', 'walk_f'), ('main', 'walk_l', 'walk_f'),
                   ('main', 'walk_r', 'walk_f'), ('core_hatch', 'open_state', 'open')),
    clip_states=(('main', 'walk_start', 'walk_start', 'stand'),))
# debris (E510's rubble at the locator 瓦礫基準点, which 4.1's MAB has not) stays, though its locator is missing: the class reads
# it only for its own ObjectAction 1 (0x1000000d / 1, 0x4C37E0, which derefs the locator lookup unchecked), and every stock SGO
# of the class has it (class_keys). 4.1's missions DO send ObjectAction 1 (M117: group 0 off; 2026-10-18, EDF+0x4C3A30 crash):
# the plugin (src/edf41fortress.cpp, src/edf41fortress_action.h) runs every ObjectAction a marked fortress gets as 4.1 does
# and passes none to the class's table (tools/selftest.py edf41_fortress_object_actions).


@dataclass(frozen=True)
class FortressPart:
    """One kind of 4.1 fortress part as a MovingFortress_Battery (the class every E510 turret is). 4.1's parts follow their
    locator rigidly and fire on their own clock (NOTES.md 1.8); the Battery does the same with: battery_config [muzzle,
    fire row, charge effect, charge frames] (0x4d3cb0: a wait of rand(0..attack[0][1]) frames, the charge, then the fire
    row: [bullet key, frames of firing, a, damage, shot sound, loop sound, frames between shots, bullets per shot, spread];
    the damage the factory gets is `damage + 7 L / 100`, 0x4d3fd5), aim_config [min, max (x pitch, y yaw, in pi), turn
    speed], the muzzle and pivot locators AIM_TARGET / AIM / AIM_AXIS it looks up by name in its own MAB (0x4cf4e5..
    0x4cf51f, unchecked), and fort_parts_destroy_info, read unchecked when it dies (0x4d44e7), whose [5] names list-0
    locators of its MAB (0x6badd0)."""
    template: str                          # an EDF6 MovingFortress_Battery SGO: the keys 4.1's part lacks
    bullet: list                           # [factory, [type, [kv...], custom]]: the part's 'bullet_edf41'
    fire: list                             # battery_config[1] (its bullet key is 'bullet_edf41')
    charge: int                            # battery_config[3]
    wait: int                              # attack [[0, wait]]: rand(0..wait) frames before each charge
    aim: list                              # aim_config
    muzzle: tuple[str, tuple[float, float, float], tuple[float, float, float]]   # (bone, position, AIM pivot)
    destroy: list                          # fort_parts_destroy_info
    durability: float | None = None        # None: 4.1's
    hidden: str = ''                       # 4.1's part has no model (the cannon): a model of this name with no mesh, in
                                           # an archive of its own, carries the part (the class reads a model and a ragdoll)


FORTRESS_HIT_SE = '歩行要塞プラズマキャノン着弾'   # TIKYUUX_SE, resident
FORTRESS_PARTS: dict[str, FortressPart] = {
    # Cannon (2, group 0): 4.1's never aims and fires along its locator's +Z (the barrels gun_l / gun_r point), one huge
    # slow plasma ball every 181 + 600 frames (0x1cff60..0x1d00b0), damage 2000 whatever the level (0x1cfc79), not
    # destructible (no model, no ragdoll, no HP: +0x321 = 1). bullet_setting [PlasmaBullet01, size 30 (and blast 2 x 30),
    # speed 5, life 1800, colour, custom [1, 120]]. Here: no aim (aim_config all 0), the 780-frame period as the charge and a
    # wait of rand(0..1); the model is meshless and the HP out of reach.
    'ALIEN4LEGTANK301_CANNON.SGO': FortressPart(
        'E510_FORTRESS_PARTS_SMALLCANNON3.SGO',
        ['PlasmaBullet01', [0, [0, 5.0, 1, 1800, 8, 30.0, 2, 60.0, 12, [2.0, 2.0, 5.0, 1.0], 13, 0.0, 14, FORTRESS_HIT_SE],
                            [1, 120]]],
        ['bullet_edf41', 0, 0.0, 2000.0, '歩行要塞プラズマキャノン発射', 0, 15], 780, 1,
        [[0.0, 0.0, 0.0], [0.0, 0.0, 0.0], 0.0], ('Alien4LegTank301bit', (0.0, 0.0, 10.0), (0.0, 0.0, 0.0)),
        [180, 120, 2.0, 1.0, 2000.0, ['爆破A']], durability=1.0e8, hidden='Alien4LegTank301cannon.mdb'),
    # Gatling (group 1): BeamBullet01 every 16 frames for 600 frames (speed 3, life 180, blast 8, size 3, colour (1.5, 1,
    # 0.25)), after a 600-frame spin-up, then 600 frames of spin-down and 600 + rand(600) idle (0x1d1c10..0x1d1ff0): the
    # 1800 fixed frames between bursts are the charge and the rand(600) the wait. Damage 50 x s (0x1d0ff0; the host's
    # d + 0.07 L has another slope: the s = 1 value). HP 700 (4.1's). Its barrel 銃身 points down the model's -Z (rotated pi
    # about X), so AIM_TARGET sits there.
    'ALIEN4LEGTANK301_GATLING.SGO': FortressPart(
        'E510_FORTRESS_PARTS_SMALLCANNON1_AA.SGO',
        ['BeamBullet01', [0, [0, 3.0, 1, 180, 8, 3.0, 2, 8.0, 10, 0.001, 11, 0.5, 12, [1.5, 1.0, 0.25, 1.0], 13, 0.0, 14,
                              '歩行要塞ビーム小着弾'],
                          [0, [1.5, 1.0, 0.25, 1.0], [1.5, 1.0, 0.25, 1.0], 1.5, 3.0, 1.5, 30]]],
        ['bullet_edf41', 600, 0.0, 50.0, '歩行要塞ビーム小発射', 0, 16, 1, 0.0], 1800, 600,
        [[-1.0, -1.0, 0.0], [1.0, 1.0, 0.0], 0.01], ('aim', (0.0, 0.0, -17.35), (0.0, 0.0, 0.0)),
        [180, 120, 2.0, 1.0, 2000.0, ['爆破A']]),
    # Bit (5, group 2): a fixed laser turret on the waist (not a drone), LaserBullet02 every 16 frames for 300 frames, then
    # at once again (0x1cee70..0x1cf190): speed 15, life 30, size 1, colour (2, 0.3, 0.3); damage 2 + 4 (s - 1). Its aim
    # follows the target with inertia (an angular acceleration of 0.0005 (1 + 0.4 (s - 1)), damping ~1): a slow turn.
    'ALIEN4LEGTANK301_BIT.SGO': FortressPart(
        'E510_FORTRESS_PARTS_SMALLCANNON1_AA.SGO',
        ['LaserBullet02', [0, [0, 15.0, 1, 30, 8, 1.0, 10, 0.001, 11, 0.5, 12, [2.0, 0.3, 0.3, 1.0]], [1]]],
        ['bullet_edf41', 300, 0.0, 2.0, '歩行要塞ビーム小発射', 0, 16, 1, 0.0], 1, 1,
        [[-1.0, -1.0, 0.0], [1.0, 1.0, 0.0], 0.005], ('Alien4LegTank301bit', (0.0, 0.0, 3.45), (0.0, 0.0, 0.0)),
        [180, 120, 2.0, 1.0, 2000.0, ['爆破A']]),
}
# Template keys a part does not take: the template's pedestal sub-part and starting angle, its custom bullet tuning. (The
# other weapons' bullet_* / charge_effect_* stay: every stock Battery SGO carries the whole set, unused but for the one
# battery_config names; class_keys holds the port to the set.)
FORTRESS_PART_DROP = ('subparts', 'initial_local_angle', 'custom_bullet', 'bullet_custom_param')
ALIASES['ALIEN4LEGTANK301.SGO'] = FORTRESS_ALIAS
ROOTS['ALIEN4LEGTANK301.SGO'] = 4


# --------------------------------------------------------------------------------------------------------- the giant dragon
# DragonBig401 (4.1's giant dragon, M166) -> DragonSmall, the class EDF6 kept of the pair (jobs/4bf89026/tmp/dragon41/
# NOTES.md). 4.1's DragonBig and DragonSmall are sibling classes of one design: the same AI states (wander, circle 70 over
# the target, approach, climb away, a third of the landings stay on the ground), the same body states (take off on the MAB
# event 飛行開始, fly, glide on 滑空開始 with the timed wing beat, land, hit, blown off, get up, die), the same SGO keys and the
# same speed formulas (walk clamp(Base (1 + (s - 1) Up), 0.1, 1) x 60, fly the same within 0.2..2: 4.1 0x1efd50, EDF6
# 0x334660), and the insectbase_* keys mean the same (InsectBase 0x22b8ea / EDF6 0x4a6830). EDF6's DragonSmall IS 4.1's
# DragonSmall ported (0x334660 = 4.1 0x1fb910, 0x339180 = 0x1f7080). What differs, and how:
#   - the keys EDF6's class reads unchecked that DragonBig's file lacks (0x528A0, then a load through the node: EDF+0x32e53e,
#     0x32e556, 0x32e5df, 0x32e72e, 0x33925c, 0x339269): the blood colours 4.1 hard-codes for DragonBig ((0.5, 0.15, 0.5, 1),
#     0xab7e00), the death blood scale it uses (0.35 x 5 = 1.75, 0x1ed710), the ragdoll reaction scale that gives 4.1's
#     impulse (EDF6 min(dmg, 20) x 4 x scale against 4.1's dmg x 10: 2.5), and the small dragon's fireball and bite tunings,
#     which DragonBig has no use for: harmless values (the fireball is not fired: src/edf41dragon.cpp; the bite never closes:
#     DragonBig's MAB has none of the 捕食判定* events that open its hit box).
#   - the MAB locator 捕食判定 the constructor reads unchecked (EDF+0x32e84a) and 捕食固定位置 (used while holding a prey), on
#     head and on the jaw ago, where EDF6's small dragon has them.
#   - CAS states the class plays that DragonBig has no clip for: capture (its ground attack: EDF6 only ever enters the
#     capture state on the ground, 0x33599e) is DragonBig's ground_attack, the fire-breathing clip; glide_fly (the timed
#     wing beat over the glide, 0x33a454) is glide_wingbeat; fly_damage_large (blown off in the air) is blow_off; damage_3 /
#     fly_damage_3 (a third random hit clip) are damage_1 / fly_damage_1.
#   - the sounds (2026-11-08, docs/feedback/feedback-2026-11-08-edf41-dragon-sound.md). Every sound 4.1's giant makes is a 4.1 SEPRESET
#     name (ドラゴン大*, ドラゴン炎*) EDF6's SEPRESET lacks, so EDF6 played none of them: not the MAB's 25 se events (roars, breath,
#     steps, wing beats, landing; EDF6 resolves them by name at load, 0x6B9740) nor its se_table. They are 4.1's SEPRESET entries
#     in edf41_se (se41_table) and the plugin plays them by cue: the MAB's se / se_stop events on the clips' own clock
#     (edf41_dragon_se, edf41_sound.animation_events: 4.1's channels, bones, tracing), the se_table slots by filling the class's
#     own presets (the vector 0x7B3310 builds at +0x1B18), the flame's hit sound into each flame bullet. Half the cues (the
#     en_DragonBig_move_* and the flame hit) are in no EDF6 bank: EDF6's tikyuu4_en_Dragon was cut for its frog dragons. The
#     installer ships 4.1's bank under a name of ours (tools/edf41_sounds.py OBJECT_BANKS['dragon']) and game_sound lists it.
#   - se_table in the class's order (0 the hurt roar on entering the damage reaction, 0x335038; 1 the hit effect on a hit over
#     a damage floor, 0x332449; 2 death roar, 3 blood at the death, 0x339C34; 4 fireball shot, 5 fireball hit; 6..8 the
#     bite). 4.1's DragonBig has five (EDF41.exe, its presets 0x40 apart from [+0xF98]): [0] hit effect on a hit over a damage
#     floor (0x1EDC15), [1] death roar and [2] blood at the death (0x1EF98B), [3] the pass over the target (0x1F158D, an AI
#     state), [4] the flame's hit (into the flame bullet, 0x1ED62D). So 1 and 2 are 4.1's, 3 EDF6's own preset of 4.1's name;
#     0 none ('': the giant roars from its damage clips' MAB, not per hit; an empty name is an empty preset, as a missing one);
#     the fireball and the bite are never used (the class's fireball is not fired, the bite never closes). 4.1's pass sound
#     ([3], 通過) is not played: the AI state that plays it is not mapped to EDF6's class.
#   - the flame: 4.1 breathes FlameBullet02, one a frame, between the MAB events 火炎開始 and 火炎終了 of its three attack clips
#     (0x1ee7c0 / 0x1ee7e0, 0x1ed530); EDF6's class hard-codes FlameBullet01 fireballs (0x33ae30 -> 0x32dd60) and registers no
#     火炎* event. edf41_dragon tells the plugin each attack state's flame window (from DragonBig's MAB, read here) and the flame
#     (edf41_flame: the bullet in the form 0x329e80 reads, 4.1's numbers: speed 2 per frame, life 360 frames, size 4, hit stop
#     0.95, colour (10, 10, 10, 1) fading to (-5, -10, -10, 0), custom [0, 0.24, 0.997, 1, end colour], 0x1ed3e3..0x1ed474).
DRAGON_FLAME_STATES = (('capture', 'ground_attack'), ('fly_attack', 'fly_attack'), ('fly_glide_attack', 'fly_glide_attack'))
DRAGON_FLAME: list = ['FlameBullet02', [0, [0, 2.0, 1, 360, 8, 4.0, 11, 0.95, 12, [10.0, 10.0, 10.0, 1.0]],
                                       [0, 0.24, 0.997, 1, [-5.0, -10.0, -10.0, 0.0]]]]
DRAGON_OVERRIDE: tuple[tuple[str, object], ...] = (
    ('dragon_DeadBloodScale', 1.75),
    ('dragon_BloodColor', [0.5, 0.15, 0.5, 1.0]),
    ('dragon_DeadBloodColor', [0.5, 0.15, 0.5, 1.0]),
    ('dragon_RagdollReactionScale', 2.5),
    ('dragon_AttackBulletSetting', [4.0, 2.0, 1.0e6, 0.2, 0.0]),
    ('dragom_AttackCaptureSetting', [1.0, 0.0, 0.0, 1.0]),
    ('se_table', ['', 'ドラゴン大ヒットエフェクト', 'ドラゴン大ｖ死亡大', '敵共通血しぶき大', 'ドラゴン火炎弾発射',
                  'グレイ火炎放射命中', 'ドラゴン小噛みつき', 'ドラゴン小噛まれダメージ', 'ドラゴン小噛まれ飛行中の風']),
    ('edf41_flame', DRAGON_FLAME),
    # 4.1's collision numbers; its sound (ドラゴン大衝突) has no SEPRESET name: the small dragon's (EDF6 plays ragdoll_contact
    # itself; where the class keeps that preset is not known, so the plugin cannot fill it)
    ('ragdoll_contact', ['ドラゴン小衝突', 2000.0, 0.5, 10.0, 120]),
)
def dragon_flame_windows(mab: bytes) -> list:
    """edf41_dragon: [[CAS state, flame start, flame end], ...] for DRAGON_FLAME_STATES, the times of 火炎開始 / 火炎終了 on the
    clip's MAB track (the clip time the plugin compares with the main player's)."""
    events = mab_legacy.mab_events(mab)
    out = []
    for state, clip in DRAGON_FLAME_STATES:
        keys = dict(events.get(clip, []))
        if '火炎開始' not in keys or '火炎終了' not in keys:
            raise ValueError(f'MAB track {clip} has no 火炎開始 / 火炎終了: {events.get(clip)}')
        out.append([state, float(keys['火炎開始']), float(keys['火炎終了'])])
    return out


def dragon_marks(members: dict) -> None:
    """DragonBig's plugin key: its attack states' flame windows (dragon_flame_windows)."""
    members['edf41_dragon'] = dragon_flame_windows(members['animation_model'][2])


DRAGON_SE_PREFIXES = ('ドラゴン大', 'ドラゴン炎')   # 4.1's SEPRESET entries of the giant (se41_table)
DRAGON_FLAME_HIT = 'ドラゴン炎のブレス着弾'      # 4.1's se_table[4]: the flame bullet's hit sound (src/edf41dragon.cpp Breathe)


def dragon_sounds(games: 'Games', members: dict) -> None:
    """edf41_se: 4.1's SEPRESET entries of every 4.1 name the giant plays (its MAB se events, the se_table slots that hold
    4.1 names, the flame's hit); game_sound with 4.1's dragon bank as the installer ships it (see the giant dragon above)."""
    rel = 'OBJECT/DRAGONBIG401.SGO'
    table = se41_table(games, DRAGON_SE_PREFIXES)
    have = {e[0] for e in table}
    names = mab_sound_names(members) + [n for n in strings(members.get('se_table')) if n in have] + [DRAGON_FLAME_HIT]
    missing = sorted(set(n for n in mab_sound_names(members) if not n.startswith(DRAGON_SE_PREFIXES)))
    if missing:
        raise ValueError(f'{rel}: MAB sounds {missing} are not the giant\'s own (DRAGON_SE_PREFIXES)')
    if set(names) - have:
        raise ValueError(f'{rel}: sounds {sorted(set(names) - have)} are not in EDF4.1\'s SEPRESET.SGO')
    members['edf41_se'] = [e for e in table if e[0] in set(names)]
    bank = edf41_sounds.OBJECT_BANKS['dragon'].app_path()
    members['game_sound'] = [*[b for b in strings(members.get('game_sound')) if b != bank], bank]


def dragon_events(files: dict[str, bytes]) -> None:
    """edf41_dragon_se: the MAB's se / se_stop events per CAS state (edf41_sound.animation_events, on the CAS as the alias
    left it: capture plays ground_attack ...), which src/edf41dragon.cpp plays on the main player's clock."""
    rel = 'OBJECT/DRAGONBIG401.SGO'
    version, members = sgo.read(files[rel])
    am = members['animation_model']
    members['edf41_dragon_se'] = edf41_sound.animation_events(files[rel_of(am[1])], mab_block(am[2]))
    if not members['edf41_dragon_se']:
        raise ValueError(f'{rel}: no CAS state plays a clip with MAB sounds')
    files[rel] = sgo.write_depth_first(version, members)


DRAGON_ALIAS = Alias(
    'DragonSmall', 'DRAGONSMALL401.SGO', (), override=DRAGON_OVERRIDE,
    state_aliases=(('main', 'capture', 'ground_attack'), ('main', 'glide_fly', 'glide_wingbeat'),
                   ('main', 'fly_damage_large', 'blow_off'), ('main', 'damage_3', 'damage_1'),
                   ('main', 'fly_damage_3', 'fly_damage_1')),
    add_locators=(mab_legacy.Locator('捕食判定', 'head', 0, (0.0, 0.0, 0.5, 1.0), 2.0),
                  mab_legacy.Locator('捕食固定位置', 'ago', 2, (0.0, -0.1, 0.8, 1.0), (0.1, 0.1, 0.5, 1.0),
                                     (0.7853982, 1.5707964, 0.7853982, 1.0))),
    post=dragon_marks, games_post=dragon_sounds)


ALIASES['DRAGONBIG401.SGO'] = DRAGON_ALIAS
ROOTS['DRAGONBIG401.SGO'] = 1

# The giant's ragdoll mass. After a hit knocks it down, DragonSmall lets the dragon up once the ragdoll's sum of mass x
# (|v| + |w|) over its bodies is under 2000 (EDF.dll 0x339729..0x33977F, the sum 0x6EB150; else only at the 60 s cap):
# an absolute number the class's own ragdolls are made for (EDF6's three DragonSmall ragdolls, e518_frogDragon*: 1060,
# 2120, 3180 kg). 4.1's DragonBig ragdoll (hk_2014 tagfile, pylib/hk2014.py) weighs 361,005 kg (56 bodies, 5 to 10,000
# kg each), 114 times the heaviest, so the jitter a ragdoll keeps at rest in EDF6 (M166 2026-10-17: a sum of 5,000 to
# 18,000 for 60 s, about 0.03 m/s a body) never comes under 2000 and the dragon lies 60 s at every knock-down. 4.1's own
# DragonBig tests the same 2000 (EDF41.exe 0x1EF685..0x1EF6A9) where its bodies go to sleep. The port makes the ragdoll
# as heavy as the class's heaviest stock one: every mass and inertia, and every joint's friction torque, x the same
# factor (hk2014.scaled_masses: under gravity, contacts and joints it moves as before), and the class's hit impulse on
# the ragdoll (dragon_RagdollReactionScale, an impulse: EDF.dll 0x334C07 / 0x334CF0) x the factor too, so a hit moves it
# as much as before. The threshold and the cap stay the class's.
DRAGON_RAGDOLL_CLASS = 'DragonSmall'


def class_ragdoll_mass(games: 'Games', cls: str) -> float:
    """The total mass of the heaviest ragdoll EDF6's own objects of class `cls` use (their SHKT tagfiles)."""
    import shkt_check
    heaviest = 0.0
    for members in games.stock_by_class().get(cls, {}).values():
        rag = members.get('ragdoll')
        ref = rag[0] if isinstance(rag, list) and rag and isinstance(rag[0], str) else None
        if not ref or rel_of(ref) not in games.have6:
            continue
        data = games.read6(rel_of(ref))
        if data[:8] == shkt_check.PACKFILE_MAGIC:
            continue
        for system in shkt_check.Shkt(data).systems:
            heaviest = max(heaviest, sum(b.mass for b in system.bodies if b.motion_type != shkt_check.STATIC))
    if not heaviest > 0:
        raise ValueError(f'no stock {cls} ragdoll to take the mass scale from')
    return heaviest


def dragon_ragdoll_fix(games: 'Games', files: dict[str, bytes]) -> None:
    """DragonBig401's ragdoll as heavy as the class's heaviest stock one, its hit impulse scaled with it (see above)."""
    import hk2014
    rel = 'OBJECT/DRAGONBIG401.SGO'
    version, members = sgo.read(files[rel])
    shkt = rel_of(members['ragdoll'][0])
    have = hk2014.total_mass(files[shkt])
    limit = class_ragdoll_mass(games, DRAGON_RAGDOLL_CLASS)
    if have <= limit:
        return
    factor = limit / have
    files[shkt] = hk2014.scaled_masses(files[shkt], factor)
    members['dragon_RagdollReactionScale'] = num(members['dragon_RagdollReactionScale']) * factor
    files[rel] = sgo.write_depth_first(version, members)

# The DLC roots whose 4.1 class needs an alias: the same classes as the story's objects, so the same alias. The
# underground nests (AntHill: the voxel block, as ANTHILL301; their model is the pack's own AnthillUG.rab), and the
# ace UFO401 (4.1's Ufo10 like UFO401, the same model ufo401.mrab with the same bones inserted; its own durability 300 and
# level_adjust 5 stay; its two ace keys become UfoSmall507's own keys of the same meaning: UFO401ACE_ALIAS below).
def nest_material_slots(members: dict) -> None:
    """The underground nest's material_animation as E517_ANTHILL's three entries (modes 0, 1, 2: check_materials holds
    a list to the template's count, as a class enabling slots by number reads past a shorter one): 4.1's single entry
    (its loop on Body02 / Hole02, mode 0) first, the same animation in the other two. E615_HORNETNEST_SMALL* have no
    material_animation at all (the class reads the key optionally); the UG nest's own is kept, so it has its 4.1 look."""
    ma = members['material_animation']
    if len(ma) != 1 or not isinstance(ma[0], list) or int(ma[0][1]) != 0:
        raise ValueError(f'the nest\'s material_animation is not one [blob, 0] entry: {len(ma)} entries')
    members['material_animation'] = [ma[0], [ma[0][0], 1], [ma[0][0], 2]]


# The underground nests: ANTHILL301's alias, with their own material animation (nest_material_slots). Two keys are set
# as 4.1 has them (NEST_41_KEYS below): the score multiplier E517's template would bring in (0.5) is 1.0, what 4.1 gives a
# nest without the key and EDF6 too (the base reader EDF+0x545DB7 defaults to 1.0); the kill counter is EDF6's name for
# 4.1's own tally (kill_counters below: the port's nests category).
NEST_41_KEYS: tuple[tuple[str, object], ...] = (
    ('game_object_destroy_score_adjust', 1.0),
    # 4.1's nests count into NestKillCount (a name in EDF41.exe's counter table, 0xA36D20), which EDF6's counters
    # (APP:/ETC/Achievement.sgo) lack, and E517's template brings EDF6's AntHillKillCount (its teleportation devices):
    # the port's own counter for 4.1's nests (pylib/edf41kills.py)
    ('game_object_kill_counter', edf41kills.ported('NestKillCount')),
)
UG_NEST_ALIAS = Alias('AntHill', 'E517_ANTHILL.SGO', (),
                      drop=('ant_hill_material_type', 'lighting', 'material_animation'), fracture=True,
                      override=NEST_41_KEYS, post=nest_material_slots)
ALIASES['EDF41MP01/ANTHILL301UG.SGO'] = UG_NEST_ALIAS
ALIASES['EDF41MP02/ANTHILL301UGMP02.SGO'] = UG_NEST_ALIAS

# ------------------------------------------------------------------------------------------- the DLC's insects and nests
# The DLC's ants, queen bee, Nephilas, webs and big ant nest stay 4.1's files on EDF6's classes of the same name. EDF6's
# classes are 4.1's ported (members moved, the same readers, formulas and constants: jobs notes edf41-handoff/tmp/insects/
# *_NOTES.md), so almost every key means what it meant. Checked and the same: GiantAnt's ant_AiSetting (4.1 0x2079d0 /
# EDF+0x409F40: type, then engage distance [1] + rand [2]), ant_MoveSpeedUp (the same clamp), ant_ex_DamageScale and the
# acid / bite numbers per level (4.1 0x205840 / EDF+0x40CD80: count min(L/5+1, 16), speed L/400+0.4, damage L/2 x scale,
# bite L/2 and L/20 x scale), ant_ex_CaptureAnimationParam, ant_ex_AlwaysPartsBreak (EDF+0x40A737); the queen bee's keys
# (4.1 0x210dee.. / EDF+0x41EBDE..: GiantBee moved by +0x810); the SpiderNet's keys including
# spider_net_ex_inner_radius_adjust (EDF+0x4E41C3, used 0x4E459E as 4.1 0x24031F); the nests' (AntHill 4.1 0x244260 /
# EDF+0x4E8E50, BigNest 0x246420 / EDF+0x4ED680: damage_animation entry 0 played once at spawn, 1..3 at 25 / 50 / 75 %
# lost, generators only fed by the script). game_object_ai_route_update_distance, which the ants and the queen lack,
# defaults to 5.0 in both (4.1 0x28D0F9, EDF+0x5464A5); the queen gets 160 from GIANTBEEQUEEN's keys (EDF6's own queen02
# has 160: in EDF6's route mode, which 4.1 lacks, 5 would stall it; the DLC missions never give it a route).
# What differs:
#  - Nephila02L's thread gravity. nephila_ex_attack_param's [2] (the thread's gravity factor) and [3] (the spread, rad)
#    are read together only when the list is longer than 2 (4.1 0x23D197, EDF+0x4DF5BD); else the setup's defaults stay:
#    3.0 and 0.1 in 4.1 (0x23A589, 0x23A3FB), 0.5 and 0.1 in EDF6 (EDF+0x4E280E, 0x4E26DF). 02L sets [4, 700]: its
#    threads would fall 6x slower under EDF6. 03L sets all four (0.5, 0.025): the same in both.
#  - The Nephilas' thread scatter: bullet_custom_param[0] (4.1 random_speed, read by position) never reaches EDF6's
#    thread bullet (src/edf41insects.cpp): the plugin key edf41_random_speed carries it.
#  - The queen bee's needle speed: L/400 + 0.4 in 4.1 (0x20E85A), + 0.5 in EDF6 (EDF+0x422958): the plugin key
#    edf41_needle_base carries 4.1's 0.4 (src/edf41insects.cpp).
#  - ragdoll_contact[1], the corpse impact that plays the thud: EDF6 measures it in other units (mass x v / 3600,
#    EDF+0x6EC450, against 4.1's 0x337FE0) and its own copies of these very objects (GIANTANT04, GIANTANT04SB,
#    GIANTBEEQUEEN02) hold 8000 / 12000 / 8000 for 4.1's 4000: theirs.
#  - The big ant nest's kill counter (NEST_41_KEYS).
# Not ported: EDF6's voxel body (animation_model[3], a cosmetic debris effect EDF6 adds to its own ants; the damage path
# skips it when absent, EDF+0x4A8DDF) and the queen's needle spread (4.1 0.035..0.14 rad, EDF6 0.007..0.14, EDF+0x424999).
DLC_NEEDLE_BASE = 0.4          # EDF41 0x20E85A: addss 0.4 (0xAB6550)
DLC_NEPHILA_GRAVITY = 3.0      # EDF41 0x23A589: [+0xCA0] = 3.0
DLC_NEPHILA_SPREAD = 0.1       # EDF41 0x23A3FB / EDF+0x4E26DF: [+0xBE0] / [+0x10B0] = 0.1
DLC_CONTACT: dict[str, float] = {'GiantAnt04': 8000.0, 'GiantAnt04SB': 12000.0, 'GiantBeeQueen02': 8000.0}


def dlc_contact(kind: str) -> Callable[[dict], None]:
    """ragdoll_contact[1] as EDF6's own copy of the object holds it (4.1's is 4000: another unit)."""
    def apply(members: dict) -> None:
        rc = members['ragdoll_contact']
        if not isinstance(rc, list) or len(rc) != 5 or sgo.plain(rc[1]) != 4000.0:
            raise ValueError(f'{kind}: ragdoll_contact is not 4.1\'s [SE, 4000, ...]: {rc!r}')
        members['ragdoll_contact'] = [rc[0], DLC_CONTACT[kind], *rc[2:]]
    return apply


def dlc_queen(members: dict) -> None:
    """GiantBeeQueen02: the queen (insectbase_Type 1), its needle speed base for the plugin, its corpse thud threshold."""
    if sgo.plain(members.get('insectbase_Type')) != 1:
        raise ValueError(f'GiantBeeQueen02 is not a queen (insectbase_Type {members.get("insectbase_Type")!r})')
    members['edf41_needle_base'] = [DLC_NEEDLE_BASE]
    dlc_contact('GiantBeeQueen02')(members)


def dlc_nephila(members: dict) -> None:
    """Nephila02L / 03L: nephila_ex_attack_param with 4.1's gravity and spread when it gives only speed and range, and
    bullet_custom_param[0] (4.1's random_speed) as the plugin key."""
    ap = [sgo.plain(v) for v in members['nephila_ex_attack_param']]
    if len(ap) == 2:
        members['nephila_ex_attack_param'] = [float(ap[0]), float(ap[1]), DLC_NEPHILA_GRAVITY, DLC_NEPHILA_SPREAD]
    elif len(ap) != 4:
        raise ValueError(f'nephila_ex_attack_param has {len(ap)} entries, not 2 or 4: {ap}')
    cp = members.get('bullet_custom_param')
    if not isinstance(cp, list) or len(cp) != 1:
        raise ValueError(f'bullet_custom_param is not one value (4.1\'s random_speed): {cp!r}')
    members['edf41_random_speed'] = [float(sgo.plain(cp[0]))]


def dlc_big_nest(members: dict) -> None:
    """AntHill301LargeMP02 (BigNest): the kill counter (NEST_41_KEYS); it has no score key, 1.0 in both games as for
    EDF6's own BigNest (HORNETNEST401)."""
    members.update(dict(NEST_41_KEYS[1:]))


DLC_INSECT_PATCHES: dict[str, Callable[[dict], None]] = {
    'EDF41MP01/GIANTANT04.SGO': dlc_contact('GiantAnt04'), 'EDF41MP02/GIANTANT04.SGO': dlc_contact('GiantAnt04'),
    'EDF41MP01/GIANTANT04SB.SGO': dlc_contact('GiantAnt04SB'), 'EDF41MP02/GIANTANT04SBMP02.SGO': dlc_contact('GiantAnt04SB'),
    'EDF41MP01/GIANTBEEQUEEN02.SGO': dlc_queen, 'EDF41MP02/GIANTBEEQUEEN02.SGO': dlc_queen,
    'EDF41MP01/NEPHILA02L.SGO': dlc_nephila, 'EDF41MP02/NEPHILA02L.SGO': dlc_nephila, 'EDF41MP02/NEPHILA03L.SGO': dlc_nephila,
    'EDF41MP02/ANTHILL301LARGEMP02.SGO': dlc_big_nest,
}

# The DLC ace UFO401 (Mission Pack 2's red saucer, UFO401ACE.SGO, class Ufo10 like UFO401) differs from UFO401 by two
# keys Ufo10 reads (EDF41.exe; jobs notes in the comments below):
#  ufo401_ex_ChangeColor [[material, param, [values]], ...] -> the constructor (0x285bc0) hands it to the model's
#    material-parameter setter 0x322940 (per entry: material name or 0 = every material, the parameter name, up to 4
#    floats, the rest from 0xab7760), the ace's red: diffuse (0.8, 0.05, 0.1, 1), fall_off_scale 1, fall_off_offset 0.
#    EDF6's UfoSmall507 constructor reads animation_model_param_change_table (EDF+0x528a68) in the same form into the
#    same kind of setter on its model (0x6c26a0; E507_GOLDUFO_HI's blue is [[0, 'diffuse', ...], [0, 'metallic', ...]]):
#    the list moves over as it is. ufo401.mdb's two materials (ufosurface, ufoglass) carry all three parameters.
#  ufo401_ex_param [[a, b], [c0, c1, c2], R, [n, g, m], k] -> 0x288870 (Ufo10's setup per level L) and 0x288140; without
#    the key (the story's UFO401) the defaults below. a + b ((0.1 L - 1) / 8 + 1): the flight speed (+0xf80), which 507's
#    ai_info[0] holds as a formula of L; R: the engage distance (+0xfc0; ai_info[1]); max(n / ((0.1 L - 1) g + 1) + 1, m):
#    frames between bolts (+0xfdc; bullet_info[1]); clamp(c1 L + c0, 1, c2): the attack pass's speed factor (+0xfd0),
#    the ace's equal to the default (checked: UFO401's recipe covers it); k: the knock a hit gives the body (+0x10b8 in
#    the damage handler 0x28736e: impulse ((damage - 5) / 2 + 5) k), which 507 reads as reaction_scale (EDF+0x528f77 into
#    +0x16b8, used the same way at 0x52e90c; its second value, 0.4, is 507's default and stays). So the ace flies at
#    0.001875 L + 0.63125 per frame (UFO401: 0.00375 L + 0.2625), engages from 600 m (200), fires down to every frame
#    (every 2nd) and takes 30% of the knock.
UFO401_EX_DEFAULT: list = [[0.0, 0.3], [1.0, 0.002, 5.0], 200.0, [10.0, 0.2, 2], 1.0]


def ufo401_ex_keys(ex: list) -> tuple[list, float, list, float]:
    """UfoSmall507's (ai_info[0] speed formula, ai_info[1] engage distance, bullet_info[1] bolt interval formula,
    reaction_scale) for 4.1 Ufo10's ufo401_ex_param `ex` (see above; 507's op VM: 1 +a, 2 *a, 3 a/v, 5 max). ValueError
    for a shape Ufo10 does not read or a part no 507 key carries."""
    if not (isinstance(ex, list) and len(ex) == 5 and [len(x) if isinstance(x, list) else -1 for x in ex] == [2, 3, -1, 3, -1]):
        raise ValueError(f'ufo401_ex_param is not [[a, b], [c0, c1, c2], R, [n, g, m], k]: {ex}')
    (a, b), clamp, engage, (n, g, m_), k = [[num(y) for y in x] if isinstance(x, list) else num(x) for x in ex]
    if any(abs(x - y) > 1e-6 for x, y in zip(clamp, UFO401_EX_DEFAULT[1])):
        raise ValueError(f'ufo401_ex_param[1] (the attack pass speed factor) {clamp} is not Ufo10\'s default '
                         f'{UFO401_EX_DEFAULT[1]}: UFO401\'s recipe is that default, no other 507 key holds it')
    r = lambda x: round(x, 9)   # float32 inputs: the formula's own decimals
    speed = [[2, r(b * 0.0125)], [1, r(a + b * 0.875)]]
    interval = [[2, r(g * 0.1)], [1, r(1.0 - g)], [3, r(n)], [1, 1.0], [5, r(m_)]]
    return speed, r(engage), interval, r(k)


def ufo401_recipe_is_default() -> None:
    """ValueError unless UFO401_OVERRIDE's speed, engage distance and bolt interval are ufo401_ex_keys of Ufo10's
    defaults (the story's UFO401 has no ufo401_ex_param): the two recipes cannot drift apart."""
    over = dict(UFO401_OVERRIDE)
    speed, engage, interval, k = ufo401_ex_keys(UFO401_EX_DEFAULT)
    if (speed, engage, interval, k) != (over['ai_info'][0], over['ai_info'][1], over['bullet_info'][1], 1.0):
        raise ValueError(f'UFO401_OVERRIDE is not Ufo10 at its defaults: {(speed, engage, interval, k)}')


def ufo401_ace(members: dict) -> None:
    """UFO401's alias, then the ace's two keys as UfoSmall507's (see above): ufo401_ex_ChangeColor as
    animation_model_param_change_table, ufo401_ex_param into ai_info / bullet_info / reaction_scale. Both are removed
    (507 reads neither). ValueError when either is missing or not in Ufo10's form."""
    ufo401_recipe_is_default()
    tint = members.pop('ufo401_ex_ChangeColor', None)
    if not (isinstance(tint, list) and tint and all(
            isinstance(e, list) and len(e) == 3 and (e[0] == 0 or isinstance(e[0], str)) and isinstance(e[1], str)
            and isinstance(e[2], list) and 1 <= len(e[2]) <= 4 for e in tint)):
        raise ValueError(f'ufo401_ex_ChangeColor is not [[0 or material, param, [1..4 floats]], ...]: {tint}')
    if 'ufo401_ex_param' not in members:
        raise ValueError('the ace has no ufo401_ex_param')
    speed, engage, interval, k = ufo401_ex_keys(members.pop('ufo401_ex_param'))
    members['animation_model_param_change_table'] = tint
    members['ai_info'] = [speed, engage, *copy.deepcopy(members['ai_info'][2:])]
    members['bullet_info'] = [members['bullet_info'][0], interval, *copy.deepcopy(members['bullet_info'][2:])]
    members['reaction_scale'] = k


UFO401ACE_ALIAS = replace(ALIASES['UFO401.SGO'], post=ufo401_ace)
ALIASES['EDF41MP02/UFO401ACE.SGO'] = UFO401ACE_ALIAS
# The DLC's three small dragons (DragonSmall401_HS, Red / YerrowSmallDragon_HS: M805, M993): 4.1's own small dragons
# (models SmallDragon401Green / RedSmallDragon / YerrowSmallDragon, their CAS, MAB and ragdolls, the random reactions,
# every tuning value) on EDF6's DragonSmall, which IS 4.1's DragonSmall ported (see the giant dragon above): every CAS
# state, CAS variable, MAB locator and event, and the wakeup_node bone the class looks up by name are in 4.1's files
# (CLASS_NAMES, check_class_names). One name is not: on a hit that knocks it about, the class hands the ragdoll bodies
# koshi and mune to 0x4A8570 (EDF+0x3395E6 / 0x339601 / 0x33962C), EDF5's frog dragon's, and dereferences a miss (the
# M805 crash at EDF+0x6E42EB, 2026-10-14); 4.1's small-dragon ragdolls have koshi and the torso bodies spine1 / spine2,
# no mune. 4.1's own DragonSmall, in the same reaction, drives {koshi, spine1, spine2} (EDF41.exe 0x1fafc0: 0x1fb06b /
# 0x1fb0af / 0x1fb0eb into 0x22d7b0). edf41_ragdoll_bodies carries 4.1's list and src/edf41smalldragon.cpp hands it to
# 0x4A8570 in place of the class's (only for an object with the key); check_class_names checks every name of it against
# the ragdoll shipped, and without the key refuses the object (mune). The EDF6 objects of the same names (EDF5's frog
# dragons) are the templates: only keys 4.1's file lacks come from them (game_object_destroy_score_adjust).
SMALL_DRAGON_BODIES: tuple[str, ...] = ('koshi', 'spine1', 'spine2')
SMALL_DRAGON_MOST_BODIES = 8       # src/edf41smalldragon.cpp kMostBodies: a longer list is refused there
SMALL_DRAGON_LONGEST_BODY = 31     # src/edf41smalldragon.cpp kLongestName (characters)
for _hs in ('DRAGONSMALL401_HS.SGO', 'REDSMALLDRAGON_HS.SGO', 'YERROWSMALLDRAGON_HS.SGO'):
    ALIASES['EDF41MP01/' + _hs] = Alias('DragonSmall', _hs, (),
                                        override=(('edf41_ragdoll_bodies', list(SMALL_DRAGON_BODIES)),))
# The story's small dragons (DragonSmall401 green, RedSmallDragon, YerrowSmallDragon: M018, M162-M166, M207, M304, M417,
# M517, M518, M601 and the packs' M418, M993, DM202, M999 ...), the same 4.1 objects as the DLC's three above but for their
# own tuning: EDF6 holds each of their paths as EDF5's frog dragon (e518_frogDragon*, the same class and numbers, another
# model, CAS and ragdoll), which EDF6's own missions spawn, so the 4.1 missions got EDF5's frog in 4.1's place (2026-10-17
# 「这龙怎么还是蝌蚪的模样」). 4.1's SGOs get an EDF41_ prefix in OBJECT/ (edf41dlc.STORY_DRAGONS); their model archives
# and CAS, which EDF6 also holds as EDF5's, stay under OBJECT/EDF41/ (relocations). Every converted 4.1 script names
# the distinct SGO through edf41dlc.rewrite (including the older EDF41/ SGO references); the
# ragdoll bodies as the DLC's (their ragdolls are the same files). Templates: the EDF6 objects of the same name.
STORY_ROOTS: dict[str, int] = {   # how many of 4.1's own story missions name each (its MISSION/<id>/*.BVM, 2026-10-17)
    'DRAGONSMALL401.SGO': 14, 'REDSMALLDRAGON.SGO': 7, 'YERROWSMALLDRAGON.SGO': 3,
}
for _story, _uses in STORY_ROOTS.items():
    _root = edf41dlc.STORY_DRAGONS[_story]
    ROOTS[_root] = _uses
    ALIASES[_root] = Alias('DragonSmall', _story, (),
                           override=(('edf41_ragdoll_bodies', list(SMALL_DRAGON_BODIES)),))



def soldier_talk(members: dict) -> None:
    """AssultSoldier's game_object_talk_setting [sgo, a, b, c]: 4.1 (EDF41 0x28cbd0) c = the variant count, EDF6
    (EDF+0x545670) b = the variant count and c a bool; read as it is, the voice always plays variant 0."""
    t = members['game_object_talk_setting']
    members['game_object_talk_setting'] = [t[0], t[1], t[3], t[2], *t[4:]]


# Vehicle501_FortressRobo's keys EDF6 reads in another shape (EDF+0x6025c7: booster_setting is [[name, 0/1], ...] and,
# non-empty, needs booster_param_list; vehicle_riding_position has 7 items, EDF+0x62b430). The values are the ones EDF6's own
# object of the class (V515_RETROBALAM) holds, the 4 boosters 4.1 names kept (L1, R1 group 0; L2, R2 group 1).
V501_FIX: tuple[tuple[str, object], ...] = (
    ('booster_setting', [['ブースターL1', 0.0], ['ブースターR1', 0.0], ['ブースターL2', 1.0], ['ブースターR2', 1.0]]),
    ('booster_param_list', [[40.0, 40.0], [10.0, 10.0]]),
    ('se_damage_scaling', [0.5, 1.0, 2.0, 1.0]),
    ('vehicle_riding_position',
     [['搭乗口１', '操縦席１', ['カメラ１', 0.0, 0.0], '501_FORTRESSROBO_DRIVER', 15.0, 0.0, 3.0]]),
    ('ragdoll_contact', ['バラム衝撃', 2000.0, 0.5, 10.0, 120.0]),
    ('mission_setup', [[1.0, 1.0], [], []]),   # 4.1's [0, 0] third item is a weapon list in EDF6's reading
)


def set_keys(pairs: tuple[tuple[str, object], ...]) -> Callable[[dict], None]:
    def apply(members: dict) -> None:
        for k, v in pairs:
            members[k] = v
    return apply


# Roots kept as 4.1's own file (the class is EDF6's of the same name) with the keys whose shape or meaning differ fixed.
PATCHES: dict[str, Callable[[dict], None]] = {
    'AIARMYSOLDIER_OMG.SGO': soldier_talk, 'AIARMYSOLDIER_OMG_LEADER.SGO': soldier_talk,
    'VEHICLE501_FORTRESSROBO.SGO': set_keys(V501_FIX), 'VEHICLE501_FORTRESSROBO_AI.SGO': set_keys(V501_FIX),
}
PATCHES.update(DLC_INSECT_PATCHES)


# --- EDF4.1's own friendly soldiers (FRIEND_LOOKS; feedback 2026-10-17 「npc好像也没搬过来」, docs/feedback/feedback-2026-10-17-
# edf41-npc.md). The 4.1 missions' rangers, fencers and wing divers name story paths (OBJECT/AIARMYSOLDIER_AF.SGO ...)
# that EDF6 holds for its own soldiers and its own missions spawn: those stay EDF6's, and 4.1's file of each ships at
# OBJECT/EDF41/<name> (pylib/edf41friends.py LOOKS, look_rel), the story folder of edf41dlc.STORY_SHADOWED:
# Games.moved reads it from the story path, and edf41dlc.rewrite renames every 4.1 script's
# reference (tools/make_edf41_missions.py, story and packs). Built here, not through ROOTS / ALIASES: the template is
# EDF6's own file of the same name, kept whole but for 4.1's look and unit (alias_dsgo is the Hectors' model merge). Each is EDF6's file of that name -- the class's behaviour as EDF6 tunes it: AI, camera, climbing, soldier_config
# -- with 4.1's look and 4.1's own unit put in (FRIEND_KEYS: model, CAS, MAB, ragdoll, colours, lights, voice, its 4.1
# weapons). The class's names are checked against 4.1's files (CLASS_NAMES, friend_names).

# Keys 4.1's file gives (when it has them): the look, the voice and the 4.1 unit's weapons and the slots they go in, and
# human_direction_adjust, which names its model's spine bones and the axis they turn about (below: SPINE_AXIS_MODE).
# Not: game_object_camera_setting (4.1's one camera pair, EDF6 reads a list of four, EDF+0x54DDF0), soldier_config
# (4.1's second number is 0 / 1, EDF6's 0.35 in every stock soldier: not known to mean the same), soldier_weapon_grab_
# adjust (EDF6 only: re-expressed for 4.1's hand instead, weapon_grip_adjust), human_climb_settings (4.1 has none;
# EDF6's is then dropped, as 4.1's CAS cannot play a climb: drop_climb), human_character_control_mass, the grip offsets
# (EDF6 only). appeal_animation and the talk file's gestures go together: soldier_gestures.
FRIEND_KEYS = ('ragdoll', 'ragdoll_contact', 'soldier_color', 'soldier_spotlight', 'game_object_talk_setting',
               'human_voice', 'human_se_table', 'game_object_durability', 'soldier_load_weapon', 'soldier_weapon_slot',
               'heavy_booster_setting', 'pale_wing_streamer_setting', 'human_direction_adjust')
# The aim twist: human_direction_adjust [mode, [spine bones], ...] turns each spine bone's local matrix by the aim's yaw
# (EDF+0x5750E0; mode read into +0x12D0 by 0x56E66B): mode 2 about the bone's local X (0x575514 cmp ecx, 2: rows 1 and 2
# mixed), any other about its local Y (rows 0 and 2 mixed). EDF6's soldiers' spine bones (hara0..2) point local X up and
# all 101 stock soldiers say 2; 4.1's point local Y up and all 31 of 4.1's say 1. A 4.1 model under EDF6's 2 turns its
# spine about the body's side axis -- bends forward and back -- instead of twisting it: the key follows the model.
SPINE_AXIS_MODE = {0: 2, 1: 1}   # the local axis (row of the bind matrix) that points up -> the mode that turns about it
# The soldier's source CAS, skeleton and private source weapon model/MAB/IK are
# one visual contract (friend_weapon_contract below). Reusing EDF6's same-named
# weapons requires weapon-dependent, animated IK frames; one bind-wrist rotation
# left 8..30 degrees of residual error and did not restore the original contract.
# The native target is grab * weapon_ik * weapon_node_world (EDF+0x597F00).
GRIP_BONE = 'te_l'   # retained by the historical bind-frame diagnostic helper
# What the class reads in another shape than 4.1 wrote it, or by a name 4.1's model lacks (EDF.dll, static, 2026-10-17):
#  - soldier_sub_weapon_slot: 0 (no sub weapon; 41 / 45, 12 / 24, 34 / 38 stock soldiers of the three classes): EDF6's
#    own file may name a third weapon there (AIHEAVYARMOR_SP_LEADER: [[2, 'weapon', 'te_l']]), 4.1's units carry two;
#  - pale_wing_booster_cetner: a bone, looked up at EDF+0x57D069 (0x11002A0) and its record taken with no -1 check
#    (0x1100280 -> +0x1EF8): EDF6's booster5B_center is not in 4.1's model, 4.1's booster_center is;
#  - pale_wing_booster_core: a list of MAB locators (child count at EDF+0x57D9A9, each through FindLocator 0x6BADD0),
#    4.1 writes one string: the same name in a list;
#  - pale_wing_hair_setting: [] as every stock wing diver (4.1's names its own physics key, which EDF6 has no reader of).
FRIEND_OVERRIDE: dict[str, tuple[tuple[str, object], ...]] = {
    'AssultSoldier': (('soldier_sub_weapon_slot', 0.0),),
    'HeavyArmor': (('soldier_sub_weapon_slot', 0.0),),
    'PaleWing': (('soldier_sub_weapon_slot', 0.0), ('pale_wing_booster_cetner', 'booster_center'),
                 ('pale_wing_booster_core', ['booster_core']), ('pale_wing_hair_setting', [])),
}
# The keys naming a bone of the model (the class finds it by name; checked against 4.1's model: friend_names) and the
# ones naming MAB locators.
FRIEND_BONE_KEYS = ('human_move_node', 'human_wakeup_node', 'human_aim_target_adjust_node', 'pale_wing_booster_cetner')
FRIEND_LOCATOR_KEYS = ('heavy_booster_setting', 'pale_wing_streamer_setting', 'pale_wing_booster_core')
# The two CAS variables EDF6's soldiers have and 4.1's lack (the vehicle grips' IK targets): not grafted. The class
# looks them up once (EDF+0x56E49F / 0x56E4B8 -> +0x1440 / +0x1444) and tests each index for -1 before it sets the
# target (0x57526C / 0x575320), so a miss is no write at all. In EDF6's CAS each follows a tcontrol (cas_graft refuses
# those: the index would need renumbering) and only EDF6's own IK chain reads it; 4.1's CAS has no such chain, so a
# grafted one would be set and read by nothing. friend_cas checks the variables are still absent, not half-present.
GRIP_VARIABLES = ('v_vehicle_grip_l_ik_target', 'v_vehicle_grip_r_ik_target')
RANGER_STANCES = ('appeal', 'assault', 'shoulder', 'sniper', 'throw', 'waist')
MOVES = ('cut_back_b', 'cut_back_f', 'cut_back_l', 'cut_back_r', 'jump_fall', 'jump_fall_b', 'jump_fall_f',
         'jump_fall_l', 'jump_fall_r', 'jump_land', 'jump_land_b', 'jump_land_f', 'jump_land_l', 'jump_land_r',
         'jump_start', 'jump_start_b', 'jump_start_f', 'jump_start_l', 'jump_start_r', 'jump_up', 'jump_up_b',
         'jump_up_f', 'jump_up_l', 'jump_up_r', 'run_b', 'run_f', 'run_l', 'run_r', 'stand', 'turn_step_l',
         'turn_step_r', 'wake_up_d', 'wake_up_u', 'walk_b', 'walk_f', 'walk_l', 'walk_r')


def friend_states(unarmed: str, extra: tuple[str, ...] = (), ranger: bool = False) -> tuple[tuple[str, str, str], ...]:
    """The states EDF6's soldiers have and 4.1's lack that a 4.1 soldier reaches, each as a copy of 4.1's state for the
    same move (cas_graft.alias_states: one-shot for one-shot, loop for loop; a state the class waits to end is never
    aliased to a loop): EDF6's unarmed set (noWeapon_*) as 4.1's `unarmed` stance's, knockout as down, EDF6's bike
    seats as 4.1's bike seat, and the rangers' sprint (<stance>_dash, a run) as their run. Left out: EDF6's sprint ends
    (only a player's dash key reaches them), climbs (common_elude_*: not played at all, SOLDIER_CLIMB_STATES), sword /
    dash-lance / left-hand-throw moves and NPC talk gestures, which 4.1's units have no counterpart of (a missing state:
    the play call answers false and the soldier keeps its state, cas_graft)."""
    main = [(f'noWeapon_{mv}', f'{unarmed}_{mv}') for mv in MOVES + extra]
    main += [('knockout', 'down'), ('vehicle503_bike_driver', 'vehicle_bike_driver'),
             ('vehicle613_bike_driver', 'vehicle_bike_driver')]
    if ranger:
        main += [(f'{st}_dash', f'{st}_run_f') for st in RANGER_STANCES] + [('noWeapon_dash', f'{unarmed}_run_f')]
    return tuple(('main', new, old) for new, old in main)


# EDF6's climb over a ledge (a vault; 4.1's soldiers never climb). EDF.dll 0x678CCB46, static (2026-10-19, the user:
# 「NPC有的会立正」 -- a 4.1 friend frozen in place, rifle up, no longer moving or fighting):
#  - human_climb_settings (read at 0x56F0E3) makes the climb data the class keeps at human+0x1298 (0x56F8BF); without the
#    key it stays null and every reader checks that first (0x56FCC0, 0x56FCE0, 0x57BF9F, 0x596CCA, 0x596E4B, 0x5A0E5C,
#    0x5A0ECC, 0x5A0F3C: no climb, and the route explorer's climb height +0x84 is 0, so no route through one);
#  - the move's ledge test 0x57BF90 (called from 0x56E067 / 0x57B675) enters the climb state, the soldier classes' vtable
#    slot 72 (0x5790A0), for an NPC too: slot 49 (0x598F00) answers 1 for a soldier without a pad;
#  - that state plays one of SOLDIER_CLIMB_STATES on the main player by the indices resolved once at 0x5784D4..0x578543
#    (human+0x1530..+0x153C) and leaves only when the main player's state is done (0x5798DF -> 0x116BBE0, back to
#    0x5503FC). A CAS without them resolves -1: the play (0x116BFC0) refuses -1 and changes nothing, so the main player
#    keeps the state it was in -- a walk (end type 0, end -1: never done, 0x116C2B3) as the soldier meets the ledge --
#    and the soldier stays in the climb state for good: in place, its action limits 0x62D (0x5791DA), the plugin's moves and the stock AI's alike ignored.
# 4.1's three soldier CAS have none of the four (EDF6's have all four). A soldier whose CAS lacks them does not climb,
# as in 4.1 (drop_climb); one that has only some of them is refused (which one a ledge picks is the height's).
SOLDIER_CLIMB_KEY = 'human_climb_settings'
SOLDIER_CLIMB_STATES = ('common_elude_large_up', 'common_elude_middle_over', 'common_elude_middle_up', 'common_elude_small_up')


@dataclass(frozen=True)
class FriendCas:
    template: str                               # EDF6's CAS of the class (its players: none may be missing)
    states: tuple[tuple[str, str, str], ...]    # (player, EDF6's state, 4.1's state): cas_graft.alias_states


# 4.1's CAS of each class, as every object that names it ships it (the Omega team's soldiers share the rangers'): convert()
FRIEND_CAS: dict[str, FriendCas] = {
    'OBJECT/ARMYSOLDIER.CAS': FriendCas('OBJECT/EDF6ARMYSOLDIER.CAS', friend_states('assault', ranger=True)),
    'OBJECT/HEAVYARMOR.CAS': FriendCas('OBJECT/EDF6HEAVYARMOR.CAS', friend_states('base')),
    'OBJECT/PALEWING.CAS': FriendCas('OBJECT/EDF6_WINGDIVER.CAS', friend_states('hand', ('fly',))),
}


def friend_cas(games: 'Games', rel: str, cas: bytes) -> bytes:
    """4.1's CAS `rel` (converted) with FRIEND_CAS's states aliased. ValueError when EDF6's CAS of the class has a
    player 4.1's lacks (the class resolves players unchecked: cas_graft), or a variable 4.1's lacks other than
    GRIP_VARIABLES."""
    spec = FRIEND_CAS[rel]
    template = games.read6(spec.template)
    players = sorted(set(cas_graft.states(template)) - set(cas_graft.states(cas)))
    variables = sorted(set(cas_graft.variable_names(template)) - set(cas_graft.variable_names(cas)) - set(GRIP_VARIABLES))
    if players or variables:
        raise ValueError(f'{rel}: lacks players {players} / variables {variables} of {spec.template}')
    aliases: dict[str, list[tuple[str, str]]] = {}
    for player, new, old in spec.states:
        aliases.setdefault(player, []).append((new, old))
    return cas_graft.alias_states(cas, aliases)


def without_key(data: bytes, key: str) -> bytes:
    """The SGO / DSGO `data` without its top-level member `key` (the rest as it was)."""
    if data[:4] == b'DSGO':
        doc = dsgo.parse(data)
        root = dsgo.Node([])
        for i, v in enumerate(doc.root.items):
            name = doc.root.names.get(i)
            if name != key:
                root.set(name, v)
        return dsgo.compact(dsgo.Document(root, doc.pool))
    version, members = sgo.read(data)
    members.pop(key, None)
    return sgo.write_depth_first(version, members)


def climb_states_missing(cas: bytes | None) -> list[str]:
    """SOLDIER_CLIMB_STATES the main player of `cas` lacks."""
    have = cas_graft.states(cas).get('main', set()) if cas else set()
    return [st for st in SOLDIER_CLIMB_STATES if st not in have]


def drop_climb(games: 'Games', files: dict[str, bytes], rel: str) -> bool:
    """A soldier at `rel` (in `files`) whose CAS has none of SOLDIER_CLIMB_STATES loses SOLDIER_CLIMB_KEY: it does not
    climb (as in 4.1) instead of entering a climb it can never leave. True when dropped. ValueError when the CAS has only some of them."""
    members = sgo.load(data=files[rel])
    if SOLDIER_CLIMB_KEY not in members:
        return False
    am = members.get('animation_model')
    cas = files_reader(games, files)(am[1]) if isinstance(am, list) and len(am) > 1 else None
    missing = climb_states_missing(cas)
    if not missing:
        return False
    if len(missing) != len(SOLDIER_CLIMB_STATES):
        raise ValueError(f'{rel}: its CAS has some of the climb states but not {missing}')
    files[rel] = without_key(files[rel], SOLDIER_CLIMB_KEY)
    return True


def friend_roots(games: 'Games') -> dict[str, int]:
    """{story root (AIARMYSOLDIER_AF.SGO): how many of 4.1's missions (every MISSION/<id>/ of its Root.cpk, as ROOTS
    counts) name it} for every LOOKS soldier."""
    count = {r.split('/', 1)[1]: 0 for r in edf41friends.LOOKS}
    ids = {k.split('/')[1] for k in games.in4 if k.startswith('MISSION/') and k.endswith('.BVM') and k.count('/') == 2}
    for mid in sorted(ids):
        named = set()
        for k in (k for k in games.in4 if k.startswith(f'MISSION/{mid}/') and k.endswith('.BVM')):
            named |= script_sgos(games.read4(k))
        for r in named & set(edf41friends.LOOKS):
            count[r.split('/', 1)[1]] += 1
    return count


def euler_matrix(deg: list) -> list[float]:
    """Rx · Ry · Rz of the angles in degrees, row vectors (soldier_weapon_grab_adjust[1], EDF+0x58DD70), as a 4x4."""
    out = mdb.ident()
    for axis, a in enumerate(deg[:3]):
        c, s = math.cos(math.radians(float(a))), math.sin(math.radians(float(a)))
        i, j = [(1, 2), (2, 0), (0, 1)][axis]   # x: rows/cols 1, 2; y: 2, 0; z: 0, 1
        r = mdb.ident()
        r[i * 4 + i], r[i * 4 + j], r[j * 4 + i], r[j * 4 + j] = c, s, -s, c
        out = mdb.mmul(out, r)
    return out


def matrix_euler(m: list[float]) -> list[float]:
    """The degrees euler_matrix turns into the rotation part of `m` (ValueError at gimbal lock, where they are not one)."""
    sb = -m[2]
    if abs(sb) > 0.9999:
        raise ValueError(f'rotation {m[:11]} is at gimbal lock: no unique Rx·Ry·Rz angles')
    return [math.degrees(math.atan2(m[6], m[10])), math.degrees(math.asin(sb)), math.degrees(math.atan2(m[1], m[0]))]


def model_mdb(file: Callable[[object], bytes | None], am: object) -> mdb.Mdb | None:
    """The first MDB animation_model[0] names (its archive through `file`); None when it is not there."""
    entries = model_entries(am[0]) if isinstance(am, list) and am else []
    rab = file(entries[0][0]) if entries else None
    for f in mdb.rab_read(rab).files if rab else []:
        if f.name.lower() == str(entries[0][1]).lower():
            return mdb.mdb_read(f.data)
    return None


def bind_rotation(md: mdb.Mdb, bone: str) -> list[float]:
    """The model-space bind rotation of `bone` (translation dropped; ValueError when it is not a rotation)."""
    m = list(mdb.bind_world(md)[mdb.bone_named(md, bone)])
    m[12:15] = [0.0, 0.0, 0.0]
    rows = [m[0:3], m[4:7], m[8:11]]
    if any(abs(sum(a * b for a, b in zip(rows[i], rows[j])) - (i == j)) > 1e-3 for i in range(3) for j in range(3)):
        raise ValueError(f'bone {bone}: bind matrix {rows} is not a rotation')
    return m


def spine_mode(md: mdb.Mdb, bones: list) -> int:
    """The human_direction_adjust mode that twists `bones` about the body's up axis (SPINE_AXIS_MODE): ValueError when
    they do not all point the same local axis up, or point neither X nor Y up."""
    ups = set()
    for b in bones:
        m = bind_rotation(md, b)
        ups |= {row for row in range(3) if abs(m[row * 4 + 1]) > 0.95}
    if len(ups) != 1 or next(iter(ups)) not in SPINE_AXIS_MODE:
        raise ValueError(f'spine bones {bones} point local axes {sorted(ups)} up: no human_direction_adjust mode turns '
                         'them about the up axis')
    return SPINE_AXIS_MODE[next(iter(ups))]


def weapon_grip_adjust(model41: mdb.Mdb, model6: mdb.Mdb, adjust6: list) -> list:
    """soldier_weapon_grab_adjust for a 4.1 soldier of model `model41` that carries EDF6's weapons, from `adjust6`, the
    key of the EDF6 soldier (model `model6`) it takes its other keys from: that rotation re-expressed for 4.1's left
    wrist (GRIP_BONE above: rotation te_l_4.1 · te_l_6^-1 · adjust6's), the offset as it is. The wrist then lands in
    every weapon's IK frame as EDF6's soldier's does, the hand on the grip the same way round."""
    turn = mdb.mmul(bind_rotation(model41, GRIP_BONE), mdb.inverse_affine(bind_rotation(model6, GRIP_BONE)))
    rot = mdb.mmul(turn, euler_matrix(adjust6[1]))
    return [[float(v) for v in adjust6[0]], [round(a, 4) for a in matrix_euler(rot)]]


def soldier_grip(file41: Callable[[object], bytes | None], members: dict, template: dict,
                 rel: str) -> tuple[list, int]:
    """(soldier_weapon_grab_adjust, human_direction_adjust mode) for the 4.1 soldier `members` (its files through
    `file41`) that carries the keys of EDF6's soldier `template` (whose files are EDF6's: `file41` reads them too).
    ValueError when either model is missing or a key is not of the shape the class reads."""
    m41, m6 = model_mdb(file41, members['animation_model']), model_mdb(file41, template['animation_model'])
    if m41 is None or m6 is None:
        raise ValueError(f'{rel}: the model of the soldier or of its EDF6 template is not there')
    adjust6 = template['soldier_weapon_grab_adjust']
    if not (isinstance(adjust6, list) and len(adjust6) == 2 and all(len(v) == 3 for v in adjust6)):
        raise ValueError(f'{rel}: template soldier_weapon_grab_adjust {adjust6!r} is not [offset, rotation]')
    hda = members['human_direction_adjust']
    return weapon_grip_adjust(m41, m6, adjust6), spine_mode(m41, hda[1])


def files_reader(games: 'Games', files: dict[str, bytes]) -> Callable[[object], bytes | None]:
    """app:/... or Mods path -> the file's bytes: `files`' when it is there, else EDF6's, else None."""
    def file(ref: object) -> bytes | None:
        r = rel_of(str(ref))
        return files[r] if r in files else games.read6(r) if r in games.have6 else None
    return file


def friend_names(games: 'Games', files: dict[str, bytes], rel: str, members: dict, mab: bytes) -> None:
    """ValueError when a name the class looks up is not in 4.1's files: FRIEND_BONE_KEYS in the model, the weapon slots'
    CAS players (soldier_weapon_slot [indices, player, ...]: weapon / weapon_r / weapon_l), FRIEND_LOCATOR_KEYS and the
    spotlights in the MAB (`mab`, animation_model[2]), a weapon or talk file in neither EDF6 nor `files`, a texture the
    model would not bind (missing_textures), or the model / CAS / ragdoll not shipped."""
    am = members['animation_model']

    def file(ref: str) -> bytes | None:
        r = rel_of(ref)
        return files[r] if r in files else games.read6(r) if r in games.have6 else None

    bones = model_bones(file, am)
    locators = {loc.name for _l, loc in mab_legacy.mab_locators(mab)}
    cas = file(am[1])
    players = set(cas_graft.states(cas)) if cas else set()
    missing = [f'bone {members[k]!r} ({k})' for k in FRIEND_BONE_KEYS if k in members and members[k] not in bones]
    missing += [f'CAS player {s[1]!r} (soldier_weapon_slot)' for s in members.get('soldier_weapon_slot', [])
                if s[1] not in players]
    for k in FRIEND_LOCATOR_KEYS:
        v = members.get(k)
        missing += [f'locator {n!r} ({k})' for n in (v if isinstance(v, list) else [v] if v else []) if n not in locators]
    missing += [f'locator {s[0]!r} (soldier_spotlight)' for s in members.get('soldier_spotlight', []) if s[0] not in locators]
    refs = [w for w in members.get('soldier_load_weapon', [])] + [members['game_object_talk_setting'][0], am[1],
                                                                  members['ragdoll'][0], model_entries(am[0])[0][0]]
    missing += [f'file {r}' for r in refs if file(r) is None]
    entry = model_entries(am[0])[0]
    rab = file(entry[0])
    if rab is not None and missing_textures(rab, entry[1]):
        missing.append(f'textures {missing_textures(rab, entry[1])} of {entry[1]} (after the model or absent)')
    if missing:
        raise ValueError(f'{rel}: class {members["xgs_scene_object_class"]} looks up {missing}, which its files lack')


FRIEND_WEAPON_FOLDER = 'EDF41_NPC'
FRIEND_WEAPON_SE_FIELDS = ('FireSe', 'FireLoadSe', 'AmmoHitSe', 'ShellCaseDischargeSe')


def friend_weapon_rel(source: str) -> str:
    """Private path of a 4.1 NPC weapon or its original model/animation/physics asset."""
    folder, name = rel_of(source).split('/', 1)
    if folder != 'WEAPON' or '/' in name:
        raise ValueError(f'NPC weapon asset is not a top-level WEAPON file: {source}')
    return f'WEAPON/{FRIEND_WEAPON_FOLDER}/{name}'


def friend_weapon_cues(games: 'Games', source: str, doc: dsgo.Document) -> None:
    """Keep source playback semantics while requiring an EDF6 resident cue.

    Original AILAZR02 names a player cue that EDF6 only keeps in the optional
    imported bank; its own native AI counterpart supplies the resident AI cue.
    Only that same-field name may change, with identical native trigger mode.
    """
    _presets, banks = sound_cues(games)
    resident = set().union(*(banks[name] for name in RESIDENT_BANKS))
    native = None
    for key in FRIEND_WEAPON_SE_FIELDS:
        if key not in doc.root.names.values():
            continue
        entry = doc.root.get(key)
        if not (isinstance(entry, dsgo.Node) and len(entry.items) > 1
                and isinstance(entry.items[1], str) and entry.items[1]):
            continue
        if entry.items[1] in resident:
            continue
        if native is None:
            native = dsgo.parse(games.read6(source)).root
        fallback = native.get(key)
        if not (isinstance(fallback, dsgo.Node) and len(fallback.items) > 1
                and fallback.items[1] in resident and fallback.items[0] == entry.items[0]):
            raise ValueError(f'{source}: {key} cue {entry.items[1]!r} has no same-mode resident native AI cue')
        entry.items[1] = fallback.items[1]


def friend_weapon(games: 'Games', source: str) -> dict[str, bytes]:
    """A source NPC weapon and its original visual closure, with no EDF6 HOLD/MAB donor.

    A bind-pose wrist correction cannot reconstruct the source's per-weapon IK or
    animated attachment frames. Keep its own model, CAS, MAB and holding keys as a
    unit. Only the documented weapon41 data-format additions are applied. Every
    file is private, including same-named archives EDF6 re-exported differently.
    """
    source = rel_of(source)
    if not games.has4(source):
        raise ValueError(f'4.1 NPC weapon is absent from its source game: {source}')
    _version, own = sgo.read(games.read4(source))
    names = own.get('name')
    if not (isinstance(names, list) and len(names) >= 2 and all(isinstance(n, str) for n in names)):
        raise ValueError(f'{source}: source weapon has no localized name list')
    # Every native weapon supplies these dictionary fields. 4.1 contains Japanese
    # and English only; its Japanese display name is the other languages' fallback.
    localized = {lang: names[1] if lang == 'en' else names[0] for lang in ('ja', 'en', 'cn', 'sc', 'kr')}
    doc = edf5port.weapon41(own, localized)
    friend_weapon_cues(games, source, doc)
    output: dict[str, bytes] = {}
    moves: dict[str, str] = {}
    # HUD sights and icons are display-only. The model, its own animation and
    # shell-case physics must all come from the same source geometry.
    for path in edf5port.app_paths(doc.root):
        rel = rel_of(path)
        if not (rel.startswith('WEAPON/') and rel.endswith(('.RAB', '.MRAB', '.CAS', '.SHKT'))):
            continue
        if not games.has4(rel):
            raise ValueError(f'{source}: source visual asset is absent: {rel}')
        target = friend_weapon_rel(rel)
        moves[rel] = target
        data = games.read4(rel)
        output[target] = data if rel.endswith('.SHKT') else legacy_assets.convert(rel, data)

    def relocate(value: object) -> object:
        if isinstance(value, str) and value.lower().startswith('app:/'):
            return 'app:/' + moves[rel_of(value)].lower() if rel_of(value) in moves else value
        if isinstance(value, dsgo.Node):
            value.items = [relocate(v) for v in value.items]
        return value

    relocate(doc.root)
    target = friend_weapon_rel(source)
    output[target] = dsgo.compact(doc)
    am = dsgo.to_py(doc.root.get('animation_model'))
    md = model_mdb(lambda ref: output.get(rel_of(ref)), am)
    if md is None:
        raise ValueError(f'{source}: private weapon model cannot be resolved')
    bones = {md.name_of(b.name) for b in md.bones}
    block = doc.root.get('animation_model').items[2]
    missing = [loc.node for _kind, loc in mab_legacy.mab_locators(block.data) if loc.node not in bones]
    if missing:
        raise ValueError(f'{source}: original MAB locators name absent original bones: {missing}')
    return output


def friend_hold_missing(members: dict, cas: bytes, read: Callable[[str], bytes]) -> set[tuple[str, str, str]]:
    """Unresolved literal HOLD states, for comparing the port to its original.

    A few source Fencer keys are interpreted conditionally by its weapon class
    (waist_recoil_M, shield_bash). Do not invent aliases for keys already absent
    in 4.1. The migrated unit may not add a new unresolved state.
    """
    states = cas_graft.states(cas)
    missing: set[tuple[str, str, str]] = set()
    for index, path in enumerate(members['soldier_load_weapon']):
        weapon = sgo.load(data=read(path))
        players = [slot[1] for slot in members['soldier_weapon_slot'] if index in slot[0]]
        checks: list[tuple[str, str]] = []
        base = weapon.get('BaseAnimation')
        if isinstance(base, str) and base:
            checks.append(('main', base + '_stand'))
        for player in players:
            for key in ('AimAnimation', 'ReloadAnimation'):
                value = weapon.get(key)
                if isinstance(value, str) and value:
                    checks.append((player, value))
            change = weapon.get('ChangeAnimation')
            if isinstance(change, str) and change:
                checks.extend((player, change + suffix) for suffix in ('_up', '_down'))
            custom = weapon.get('custom_parameter')
            # These source NPC classes also name attacks inside nested lists
            # (Fencer shield guard/bash and pile swings), not only element zero.
            checks.extend((player, animation) for animation in strings(custom) if animation)
        for player, state in checks:
            if state not in states.get(player, set()):
                missing.add((rel_of(path).rsplit('/', 1)[-1], player, state))
    return missing


def friend_weapon_contract(games: 'Games', files: dict[str, bytes], rel: str) -> None:
    """Bind the soldier to private original weapons, restoring its original IK frame.

    The soldier class still receives EDF6's gameplay/control keys, while the visual
    side consists exclusively of the source soldier/CAS/weapons. No model-space
    bind correction is applied to a weapon-specific target anymore.
    """
    _version, source = sgo.read(games.read4(rel))
    doc = dsgo.parse(files[rel])
    loads = []
    for path in source['soldier_load_weapon']:
        assets = friend_weapon(games, path)
        clash = [r for r in assets if r in files and files[r] != assets[r]]
        if clash:
            raise ValueError(f'{rel}: private NPC weapon assets disagree: {clash}')
        files.update(assets)
        loads.append('app:/' + friend_weapon_rel(path).lower())
    doc.root.set('soldier_load_weapon', dsgo.Node(loads))
    # The legacy class had no grab-adjust key: its target was the original MAB
    # locator directly. Preserve an explicitly authored value if a source has one.
    grab = source.get('soldier_weapon_grab_adjust', [[0.0, 0.0, 0.0], [0.0, 0.0, 0.0]])
    doc.root.set('soldier_weapon_grab_adjust', dsgo_value(grab))
    files[rel] = dsgo.compact(doc)
    source_members = {k: sgo.plain(v) for k, v in source.items()}
    original_cas = games.read4(rel_of(source_members['animation_model'][1]))
    read = files_reader(games, files)
    current = sgo.load(data=files[rel])
    actual_cas = read(current['animation_model'][1])
    old_missing = friend_hold_missing(source_members, original_cas, lambda p: games.read4(rel_of(p)))
    new_missing = friend_hold_missing(current, actual_cas, lambda p: read(p))
    if new_missing - old_missing:
        raise ValueError(f'{rel}: migrated HOLD states missing from its actual CAS: {sorted(new_missing - old_missing)}')


# --- The gestures a soldier plays while it talks (feedback 2026-10-19 「NPC有的会立正」 left this one open). A talk row
# (game_object_talk_setting's SGO: {line: [who, .., .., .., [[cue, gesture, ...], ...]]}) names a gesture, and so do the
# mission scripts' AppealAnimation calls (message 0x1000001B -> 0x59A880). EDF6 plays it at 0x577180: a state of the CAS
# player `appeal` when there is one (0x11664F0), else the file <appeal_animation[1]><gesture>.canm (0x578850), whose
# bone rotations replace the soldier's own; a file that is not there ends the gesture at once (0x5A7900). EDF6's files are
# made for its own skeletons: 4.1's shares the bone names, but its body bones' bind frames are turned 90..120 degrees
# from EDF6's, so a 4.1 soldier playing EDF6's npc_ap029_merge (joining the player) folds up; and 4.1's scripts name
# 4.1's gestures (ap001 ..), which EDF6's folder has on EDF6's skeleton or not at all. So a 4.1 soldier keeps 4.1's
# appeal_animation and folder, and reads a copy of EDF6's talk file (the voice lines are EDF6's, whose cues its banks
# hold) that names, line by line, the gestures 4.1's talk file has there.
TALK_ENTRIES, TALK_GESTURE = 4, 1   # a talk row's list of entries; an entry's gesture
APPEAL_PLAYER = 'appeal'


def talk_entries(row: object) -> list:
    """The entries of a talk row (sgo.load form), [] for a member that is not a row."""
    return row[TALK_ENTRIES] if isinstance(row, list) and len(row) > TALK_ENTRIES and isinstance(row[TALK_ENTRIES], list) else []


def talk_with_gestures(talk6: bytes, talk41: dict) -> bytes:
    """EDF6's talk file with every entry's gesture replaced by the one 4.1's row of the same line gives: its entries in
    turn (the two games count different numbers of takes), none ('') on a line 4.1 has no row or no entry for."""
    doc = dsgo.parse(talk6)
    for i, line in doc.root.names.items():
        row = doc.root.items[i]
        if not isinstance(row, dsgo.Node) or len(row.items) <= TALK_ENTRIES or not isinstance(row.items[TALK_ENTRIES], dsgo.Node):
            continue
        own = [e[TALK_GESTURE] or '' for e in talk_entries(talk41.get(line))]
        for n, entry in enumerate(row.items[TALK_ENTRIES].items):
            if not isinstance(entry, dsgo.Node) or not isinstance(entry.items[TALK_GESTURE], str):
                raise ValueError(f'talk line {line!r}: entry {n} names no gesture')
            entry.items[TALK_GESTURE] = own[n % len(own)] if own else ''
    return dsgo.compact(doc)


def talk_rel(path: str) -> str:
    """app:/sound/ranger_talk.sgo -> OBJECT/EDF41/RANGER_TALK.SGO, the Mods path of the 4.1 soldiers' copy."""
    return f'OBJECT/{edf41friends.LOOK_FOLDER}/{rel_of(path).rsplit("/", 1)[-1]}'


def script_gestures(games: 'Games') -> set[str]:
    """Every name like a 4.1 gesture's (ap001, ap016b) in a 4.1 mission script, lower case."""
    return {m.group(1).decode('utf-16le').lower() for s in mission_scripts(games, False)
            for m in re.finditer(rb'((?:[aA]\x00[pP]\x00)(?:[0-9]\x00){3}(?:[a-zA-Z]\x00)?)\x00\x00', s)}


def soldier_gestures(games: 'Games', files: dict[str, bytes], rel: str) -> None:
    """Give the 4.1 soldier `rel` (a DSGO in `files`) 4.1's gestures (above): its appeal_animation, its talk file and the
    CANMs of its folder that file or a 4.1 script names. A name 4.1 has nowhere (the fencers' ap010b) stays one: the
    line is spoken without a gesture, as in 4.1."""
    source = sgo.read(convert(games, rel))[1]
    folder = source['appeal_animation'][1]
    talk41 = sgo.load(data=games.read4(rel_of(source['game_object_talk_setting'][0])))
    talk = talk_rel(source['game_object_talk_setting'][0])
    files[talk] = talk_with_gestures(games.read6(rel_of(source['game_object_talk_setting'][0])), talk41)
    doc = dsgo.parse(files[rel])
    doc.root.set('appeal_animation', dsgo_value(source['appeal_animation']))
    doc.root.get('game_object_talk_setting').items[0] = 'app:/' + talk.lower()
    files[rel] = dsgo.compact(doc)
    cas = files_reader(games, files)(sgo.load(data=files[rel])['animation_model'][1])
    states = {s.lower() for s in cas_graft.states(cas).get(APPEAL_PLAYER, set())}
    prefix = rel_of(folder).rstrip('/') + '/'
    said = {e[TALK_GESTURE].lower() for row in sgo.load(data=files[talk]).values() for e in talk_entries(row) if e[TALK_GESTURE]}
    for name in sorted((said | script_gestures(games)) - states):
        clip = f'{prefix}{name.upper()}.CANM'
        if games.has4(clip):
            files[clip] = convert(games, clip)


def friend_look(games: 'Games', root: str) -> dict[str, bytes]:
    """The files of 4.1's soldier `root` (AIARMYSOLDIER_AF.SGO) as it ships: its SGO at look_rel (FRIEND_LOOKS, above)
    and the files of its closure EDF6 lacks (model, CAS with FRIEND_CAS's grafts, ragdoll) at their story paths.
    ValueError when one cannot be built or a check refuses it."""
    src = 'OBJECT/' + root
    dst = edf41friends.look_rel(src)   # read from the story path through Games.moved (edf41dlc.STORY_SHADOWED)
    cls = edf41friends.LOOKS[src]
    if games.moved.get(dst) != src:
        raise ValueError(f'{dst}: not in edf41dlc.STORY_SHADOWED, so no 4.1 script names it')
    need, why = closure(games, dst)
    if why:
        raise ValueError('; '.join(why))
    out = {r: convert(games, r) for r in need}
    _version, mine = sgo.read(out.pop(dst))
    if mine.get('xgs_scene_object_class') != cls:
        raise ValueError(f'{src}: 4.1 class {mine.get("xgs_scene_object_class")}, not {cls}')
    soldier_talk(mine)
    t_data = games.read6(src)
    if t_data[:4] != b'DSGO':
        raise ValueError(f'{src}: EDF6\'s file is not a DSGO')
    doc = dsgo.parse(t_data)
    root_node = doc.root
    if root_node.get('xgs_scene_object_class') != cls:
        raise ValueError(f'{src}: EDF6 class {root_node.get("xgs_scene_object_class")}, not {cls}')
    for k in FRIEND_KEYS:
        if k in mine:
            root_node.set(k, dsgo_value(mine[k]))
    for k, v in FRIEND_OVERRIDE[cls]:
        root_node.set(k, dsgo_value(v))
    plain41 = {k: sgo.plain(v) for k, v in mine.items()}
    mode = spine_mode(model_mdb(files_reader(games, out), plain41['animation_model']), plain41['human_direction_adjust'][1])
    if plain41['human_direction_adjust'][0] != mode:
        raise ValueError(f'{src}: 4.1\'s human_direction_adjust mode {plain41["human_direction_adjust"][0]} does not '
                         f'twist its spine about the up axis ({mode} does)')
    # animation_model: 4.1's model (its first entry: the _light one names an archive 4.1 itself lacks), CAS and MAB, then
    # the template's entries past them that name nothing of EDF6's model (its scale; its effect archive, a dict); a
    # list there names EDF6's model's bones (the wing divers' skirt chain, ragdoll_skirt5B_*), which 4.1's lacks.
    am, t_am = mine['animation_model'], root_node.get('animation_model')
    entry = model_entries(am[0])[0]
    tail = [v for v in t_am.items[3:] if not (isinstance(v, dsgo.Node) and not v.names)]
    mab = mab_block(am[2])
    root_node.set('animation_model', dsgo.Node([dsgo_value(entry), am[1], dsgo_value(mab), *tail]))
    out[dst] = dsgo.compact(dsgo.Document(root_node, doc.pool))
    drop_climb(games, out, dst)
    friend_weapon_contract(games, out, dst)
    soldier_gestures(games, out, dst)
    members = sgo.load(data=out[dst])
    friend_names(games, out, dst, members, mab)
    check_class_keys(games.stock_by_class(), dst, out[dst])
    check_class_names(games, out, dst)
    check_sounds(games, out[dst], dst)
    return out


def mtab_materials(blob: bytes) -> list[str]:
    """The material names an MTAB blob animates (EDF+0x1104350: int32 count at +0xc, entries of 12 bytes at +0x18's
    offset, each with a relative offset to the material's name, UTF-16, at +4)."""
    n, base = struct.unpack_from('<ii', blob, 0xc)[0], struct.unpack_from('<i', blob, 0x18)[0]
    names = []
    for i in range(n):
        at = base + 12 * i   # EDF+0x1104408..0x110440c: the offset at +4 is relative to the entry
        p = at + struct.unpack_from('<i', blob, at + 4)[0]
        q = p
        while blob[q:q + 2] != bytes(2):
            q += 2
        names.append(blob[p:q].decode('utf-16-le'))
    return names


def material_data(data: bytes) -> tuple[dict[str, list], list[tuple[str, str]]]:
    """({MATERIAL_KEYS key: its entries}, [(RAB app path, MDB name) of the models]) of an object SGO in either form. An
    entry is [blob, slot] in a legacy SGO (bytes, int) and (blob, slot) in a DSGO (animation_model/material_animation)."""
    if data[:4] == b'DSGO':
        model = dsgo.parse(data).root.get('animation_model')
        entries = [[c.items[0].data if isinstance(c.items[0], dsgo.Blob) else None, c.items[1]]
                   for c in model.get('material_animation').items]
        return {'material_animation': entries}, [(model.items[0].items[0], model.items[0].items[1])]
    members = sgo.read(data)[1]
    refs = [tuple(e[:2]) for e in model_entries((members.get('animation_model') or [[]])[0])]   # a SpiderNet has none
    for key in ('unit_model', 'small_barrier_model', 'large_barrier_model'):
        if key in members:
            refs += [tuple(e[:2]) for e in model_entries(members[key][0])]
    return {k: members[k] for k in MATERIAL_KEYS if k in members}, refs


def model_entries(models: object) -> list[list]:
    """animation_model[0] as its list of [RAB, MDB, (LODs)] entries: 4.1 writes either one entry ([RAB, MDB, ...]: the
    DLC's GiantAnt04, its LOD list third) or a list of them ([[RAB, MDB], [light RAB, light MDB]])."""
    if not isinstance(models, list) or not models:
        return []
    return [models] if isinstance(models[0], str) else [e for e in models if isinstance(e, list)]


def model_materials(games: 'Games', files: dict[str, bytes], refs: list[tuple[str, str]]) -> set[str]:
    """Every material name of the MDBs `refs` name (4.1's own, or EDF6's when it is EDF6's)."""
    out: set[str] = set()
    for rab, name in refs:
        rel = rel_of(rab)
        if rel in files:
            data = files[rel]
        elif rel in games.have6:
            data = games.read6(rel)
        else:
            continue   # a _light.rab 4.1 does not ship either
        for f in mdb.rab_read(data).files:
            if f.name.lower() == name.lower():
                md = mdb.mdb_read(f.data)
                out |= {md.name_of(x.name) for x in md.materials}
    return out


def check_materials(games: 'Games', files: dict[str, bytes], rel: str, need: dict[str, int], inert: str = '') -> None:
    """ValueError when a material animation of `rel` cannot work (like check_states):
    - an entry is not a [MTAB blob, slot] pair: a bare blob hands EDF+0x6dc050 a null data pointer and the per-frame
      update derefs it (EDF+0x1101102, the M112 crash of UFOCARRIER301);
    - the list has fewer entries than the class indexes (`need`: the template's count): the class enables slots by
      number unchecked (EDF+0x6dc830, mov byte [rdx], 1 with rdx the missing slot's null player, the M113 crash of
      Hector: 2 entries, the class uses 4);
    - an entry animates no material its model has, unless `inert` says why that is meant (its blob then binds
      nothing: EDF+0x1104350 skips the names it does not find, the slot only has to exist)."""
    found, refs = material_data(files[rel])
    mats = model_materials(games, files, refs)
    for key, entries in found.items():
        if len(entries) < need.get(key, 0):
            raise ValueError(f'{rel}: {key} has {len(entries)} entries, the class indexes {need[key]}')
        for i, e in enumerate(entries):
            blob, slot = e[0], e[1]
            if not (isinstance(blob, bytes) and blob[16:20] == b'MTAB' and isinstance(slot, (int, float))
                    and int(slot) in (0, 1, 2)):
                raise ValueError(f'{rel}: {key}[{i}] is not a [MTAB blob, slot] pair')
            if not inert and not any(n in mats for n in mtab_materials(blob)):
                raise ValueError(f'{rel}: {key}[{i}] animates {mtab_materials(blob)}, the model has {sorted(mats)}')


SE_KEYS = ('se_list', 'se_table', 'ufo_se', 'se_preset_list')   # object keys holding SEPRESET names (docs/re/sound-re.md section 2)
RESIDENT_BANKS = ('TIKYUUX_SE.ACB',)           # loaded for every mission (docs/re/sound-re.md section 1)
# Classes the plugin implements whose se_table no EDF6 code reads (EDF6's SEPRESET has none of their names): the plugin plays
# the cues 4.1's SEPRESET gives them by cue name, from a key the build adds and checks against the banks (mother401_cues).
PLUGIN_SOUND_CLASSES = {'UfoMother401': "4.1's Earth Eater: se_table names 4.1 presets (EE...), EDF6's SEPRESET has none; "
                                        "edf41_401_se carries their cues for src/edf41mother401.cpp"}


# The sounds EDF6's own code plays by SEPRESET name besides SE_KEYS: every se event of the object's MAB (EDF6 parses them at load,
# 0x6B9740: 0x7B16F0 fills each event's preset by name, an empty one when the name is not there, and plays it on the event)
# and ragdoll_contact[0] (the collision sound). A name of these that EDF6's SEPRESET lacks is silent, as DragonBig401's 25 MAB
# sounds were (2026-11-08); the plugin can play it instead from the object's edf41_se only where it follows the object's clips
# itself (src/edf41dragon.cpp, src/edf41robo.cpp).
# Silent 4.1 sounds known and not yet given a player, per class: (the names, why). check_sounds holds an object to its class's
# set (a new silent name fails the build; one given a player must be taken out here).
KNOWN_SILENT: dict[str, tuple[frozenset[str], str]] = {
    'MovingFortress': (frozenset({'４足歩行メカダウン', '４足歩行メカハッチ停止', '４足歩行メカハッチ稼動', '４足歩行メカ旋回音',
                                  '４足歩行メカ歩行音', '４足歩行メカ破壊', '４足歩行メカ足音'}),
                       'MAB events; the cues are in tikyuu4_en_4LegTank, no EDF6 preset names them'),
    'AntHill': (frozenset({'蟻塚稼動もごもご'}), 'MAB event; its cue en_moundAnt_driveMogoMogo is in no EDF6 bank'),
    'BigNest': (frozenset({'蟻塚稼動もごもご'}), 'MAB event; its cue en_moundAnt_driveMogoMogo is in no EDF6 bank'),
    'UfoCarrier508': (frozenset({'E4キャリア301ハッチオープンド', 'E4キャリア301ハッチクローズド', 'E4キャリア301ハッチ稼働オープン',
                                 'E4キャリア301ハッチ稼働クローズ', 'E4キャリアオープン一個', 'E4キャリアクローズ一個'}),
                      "MAB hatch events; 301's cues are in no EDF6 bank, 401's in tikyuu4_en_UFOcarrier401 under no preset"),
    'Hector41_Weapon': (frozenset({'ヘクトルカノン開く', 'ヘクトルカノン閉じる', 'ヘクトルランチャ開く', 'ヘクトルランチャ閉じる'}),
                        "4.1's open / close clip events in the weapon's MAB; the weapon's CAS is still (the plugin poses its bones, "
                        'docs/notes/edf41-hector-split-models.md), so no clip that carries them plays; silent before the split as well'),
    'EDF6_Berserker_Large': (frozenset({'歩行メカ衝突', 'ヘクトル衝突'}),
                             'ragdoll_contact; its cue en_Hector_down is in tikyuu4_en_Hector, no EDF6 preset names it'),
    'UfoMother301': (frozenset({'母船UFO弱点収納', '母船UFO弱点収納完了', '母船UFOハッチ閉じる稼動', '母船UFOハッチ閉じる停止',
                                '母船UFOハッチふた閉じる', '母船UFOハッチふた開く', '母船UFOハッチ開く稼動', '母船UFOハッチ開く停止',
                                '母船UFO弱点出現', '母船UFO弱点出現完了'}),
                     "the hull's MAB events (its weak point's hatch); edf41_se has them, but the plugin plays the hull's sounds "
                     "by code and does not follow its clips"),
    'UfoSmall507': (frozenset({'EDF4小型UFO衝突'}),
                    "ragdoll_contact; the same cue (en_UFOmini_crush) as EDF6's 小型UFO衝突, not renamed yet"),
}
# Part classes the plugin builds whose MAB events it plays from their hull's edf41_se (src/edf41mother.cpp: the cannons'
# edf41_sound_events, the hatches by code): the hull's check holds those cues to its banks.
HULL_SOUND_CLASSES = {'UfoMother301_BigCannon', 'UfoMother301_Cannon', 'UfoMother301_Hatch', 'UfoMother301_Panel'}
# The keys by which the plugin plays an object's MAB se events itself (on the clip's clock, from edf41_se): a MAB name in edf41_se
# plays only where one of them is; elsewhere EDF6 alone resolves it, by SEPRESET name.
MAB_PLAYER_KEYS = ('edf41_dragon_se', 'edf41_robo_events', 'edf41_sound_events')


def sound_cues(games: 'Games') -> tuple[dict[str, str], dict[str, set[str]]]:
    """({SEPRESET name: its cue}, {bank file name: its cues}) of the EDF6 install, and the 4.1 banks the installer ships
    under names of ours (tools/edf41_sounds.py OBJECT_BANKS, read from 4.1's own file) (cached on `games`)."""
    if not hasattr(games, 'seset'):
        root = dsgo.parse(games.read6('SOUND/SEPRESET.SGO')).root
        games.seset = {n: root.items[i].items[0] for i, n in root.names.items()}
        folder = os.path.join(games.edf6_root, 'SOUND', 'PC')
        games.banks = {}
        for name in os.listdir(folder):
            if name.upper().endswith('.ACB'):
                with open(os.path.join(folder, name), 'rb') as f:
                    games.banks[name.upper()] = set(acb.cue_names(f.read()))
        for b in edf41_sounds.OBJECT_BANKS.values():
            with open(edf41_sounds.sound_path(games.edf41_root, b.source), 'rb') as f:
                games.banks[b.rel.rsplit('/', 1)[-1].upper()] = set(acb.cue_names(f.read()))
    return games.seset, games.banks


def mab_of(members: dict) -> bytes | None:
    """The object's MAB block (animation_model[2]) as bytes, from sgo.read (bytes), sgo.load ('raw:<hex>') or a DSGO."""
    am = members.get('animation_model')
    mab = am[2] if isinstance(am, list) and len(am) > 2 else None
    if isinstance(mab, str) and mab.startswith('raw:'):
        mab = bytes.fromhex(mab[4:])
    return bytes(mab) if isinstance(mab, (bytes, bytearray)) and mab[:4] == b'MAB' + bytes(1) else None


def mab_sound_names(members: dict) -> list[str]:
    """The SEPRESET names the object's MAB se events play (EDF6 resolves them itself, see KNOWN_SILENT)."""
    mab = mab_of(members)
    if mab is None:
        return []
    return [str(p.get('name', '')) for events in mab_legacy.mab_event_params(mab).values()
            for kind, _time, p in events if kind == 'se' and p.get('name')]


def check_sounds(games: 'Games', data: bytes, rel: str) -> None:
    """ValueError when a sound name of the object cannot play: SE_KEYS, its MAB se events and ragdoll_contact. A name is
    played by EDF6 from SEPRESET.SGO (not there: an empty preset, silent) or by the plugin from the object's edf41_se (a MAB
    name only where the plugin follows the clips, MAB_PLAYER_KEYS); its cue
    must be in a bank the object lists in game_sound or a resident one (else the player the cue names is null: the M015 crash
    of UFOCARRIER, the sound system derefs it at EDF+0x240AD0 via 0x7B3310 / 0x6ABF50). A MAB name the plugin plays must not
    be in SEPRESET too (EDF6 would play it as well). Silent names only as KNOWN_SILENT lists them for the class."""
    members = dsgo.to_py(dsgo.parse(data).root) if data[:4] == b'DSGO' else sgo.load(data=data)
    cls = str(members.get('xgs_scene_object_class'))
    if cls.split('_')[0] in PLUGIN_SOUND_CLASSES:
        return
    names = [n for k in SE_KEYS for n in strings(members.get(k)) if n]
    mab_names = [] if cls in HULL_SOUND_CLASSES else mab_sound_names(members)
    contact = members.get('ragdoll_contact')
    contact_names = [contact[0]] if isinstance(contact, list) and contact and isinstance(contact[0], str) and contact[0] else []
    own = {e[0]: e[1] for e in members.get('edf41_se', []) if isinstance(e, list) and len(e) >= 2}
    if not names and not mab_names and not contact_names and not own:
        return
    seset, banks = sound_cues(games)
    loaded = set(RESIDENT_BANKS) | {s.rsplit('/', 1)[-1].upper() for s in strings(members.get('game_sound'))}
    cues = set().union(*(banks.get(b, set()) for b in loaded))
    # edf41_se: 4.1 SEPRESET names a plugin class plays itself, by the cue's name (robo_fix): each cue must be in a bank
    for n, cue in own.items():
        if cue not in cues:
            raise ValueError(f'{rel}: sound {n!r} (edf41_se) plays cue {cue}, which none of {sorted(loaded)} holds')
    twice = sorted({n for n in mab_names if n in own and n in seset})
    if twice:
        raise ValueError(f"{rel}: MAB sounds {twice} are in SEPRESET.SGO and the plugin's edf41_se: they would play twice")
    known, _why = KNOWN_SILENT.get(cls, (frozenset(), ''))
    silent = []
    mab_played = any(k in members for k in MAB_PLAYER_KEYS)
    for n in dict.fromkeys(names + mab_names + contact_names):
        if n in own and (mab_played or n in names or n in contact_names):
            continue
        if n not in seset:
            silent.append(n)
        else:
            # a preset is one cue, or one per ground material ({'normal': cue, 'soil': cue, ...}: the soldiers' steps)
            preset = seset[n] if isinstance(seset[n], str) else dsgo.to_py(seset[n])
            gone = sorted(c for c in strings(preset) if c not in cues)
            if gone:
                raise ValueError(f'{rel}: sound {n!r} plays cues {gone}, which none of {sorted(loaded)} holds')
    unknown = [n for n in silent if n not in known]
    if unknown:
        raise ValueError(f"{rel}: sounds {unknown} are not in SEPRESET.SGO nor in the object's edf41_se: silent")


def check_vehicle_sounds(games: 'Games', data: bytes, rel: str) -> None:
    """Validate the special vehicle ports' class tables and MAB events against loaded banks.

    Generic SE_KEYS does not include CarBase/heli/Begaruta tables. A name existing
    in SEPRESET is insufficient: its cue must be in this vehicle's actual bank set.
    """
    members = sgo.read(data)[1]
    names = [n for key, value in members.items() if key.endswith('_se_table')
             for n in strings(value) if n]
    for key in ('ragdoll_contact', 'car_base_ragdoll_contact'):
        entry = members.get(key)
        if isinstance(entry, list) and entry and isinstance(entry[0], str) and entry[0]:
            names.append(entry[0])
    am = members.get('animation_model')
    if isinstance(am, list) and len(am) > 2 and isinstance(am[2], bytes) and am[2][:4] == b'MAB\0':
        for events in mab_legacy.mab_event_params(am[2]).values():
            for kind, _time, params in events:
                if kind == 'se':
                    name = params.get('name')
                    if not isinstance(name, str) or not name:
                        raise ValueError(f'{rel}: vehicle MAB se event has no preset name')
                    names.append(name)
    proxy = {'xgs_scene_object_class': members['xgs_scene_object_class'],
             'game_sound': members.get('game_sound', []), 'se_table': sorted(set(names))}
    check_sounds(games, sgo.write_depth_first(0x102, proxy), rel)


def strings(v: object) -> list[str]:
    if isinstance(v, str):
        return [v]
    if isinstance(v, dict):
        return [s for x in v.values() for s in strings(x)]
    if isinstance(v, list):
        return [s for x in v for s in strings(x)]
    return []


def rel_of(app: str) -> str:
    """app:/Object/AntHill301.rab -> OBJECT/ANTHILL301.RAB (the Mods path, upper case)."""
    return app.split(':/', 1)[-1].replace('\\', '/').strip('/').upper()


def is_ref(s: str) -> bool:
    """A string of a 4.1 SGO naming a file: app:/... or a DLC pack's mp01:/... / mp02:/..."""
    return s.lower().startswith('app:/') or edf41dlc.is_mounted(s)


def ref_rel(s: str) -> str:
    """The Mods path of a file reference: app:/ as rel_of, a DLC's mounted one under its pack's folder (edf41dlc)."""
    return edf41dlc.mods_rel(s) if edf41dlc.is_mounted(s) else rel_of(s)


def pack_folder(rel: str) -> str:
    """The DLC pack folder (EDF41MP01 ...) a Mods path lies in, '' for a story file."""
    parts = rel.split('/')
    folders = {f for _, f in edf41dlc.PACKS.values()}
    return parts[1] if len(parts) > 2 and parts[0] == 'OBJECT' and parts[1] in folders else ''


def own_folder(rel: str) -> str:
    """The folder under OBJECT/ an object at Mods path `rel` keeps its own files in: its DLC pack's (pack_folder), the
    story folder for a STORY_ROOTS object (edf41dlc.STORY_FOLDER), '' for any other."""
    parts = rel.split('/')
    if rel in {'OBJECT/' + name for name in edf41dlc.STORY_DRAGONS.values()}:
        return edf41dlc.STORY_FOLDER
    if len(parts) > 2 and parts[0] == 'OBJECT' and parts[1] == edf41dlc.STORY_FOLDER:
        return edf41dlc.STORY_FOLDER
    return pack_folder(rel)


def archives(root: str) -> dict[str, rootcpk.Game]:
    """{Mods-style path: the archive of the game at `root` holding it}, the first archive's copy winning (Root.cpk)."""
    out: dict[str, rootcpk.Game] = {}
    for name in ARCHIVES:
        if os.path.isfile(os.path.join(root, name)):
            game = rootcpk.Game(root, name)
            for d, n in game.cpk.index:
                out.setdefault(f'{d}/{n}'.upper(), game)
    return out


class Games:
    def __init__(self, edf41: str, edf6: str) -> None:
        self.edf6_root = edf6
        self.edf41_root = edf41
        self.in4 = archives(edf41)
        self.in6 = archives(edf6)
        self.have6 = set(self.in6)
        self._stock: dict[str, dict[str, dict]] | None = None
        self._formats: dict[str, set[bool]] = {}   # class -> {is a DSGO} over its stock SGOs
        # EDF4.1's DLC packs: {mount: Dlc}, and every OBJECT/ file they ship by its Mods path (OBJECT/EDF41MP01/X.SGO)
        self.dlc = edf41dlc.find(edf41)
        self.in4dlc: dict[str, tuple[edf41dlc.Dlc, str]] = {
            rel: (d, inner) for d in self.dlc.values() for rel, inner in d.mods_rels().items()}
        # Story files a pack's object needs in 4.1's form where EDF6 holds another file at that path (shadowed): Mods
        # path in the pack's folder -> the story path it is read from (closure fills it)
        self.moved: dict[str, str] = {}
        for name in edf41dlc.STORY_SHADOWED:   # The same canonical SGO path that every mission and object names.
            self.moved[rel_of(edf41dlc.rewrite(f'app:/Object/{name}'))] = f'OBJECT/{name}'
            if name in edf41dlc.STORY_DRAGONS:   # Historical/custom scripts may still name the old isolated SGO.
                self.moved[f'OBJECT/{edf41dlc.STORY_FOLDER}/{name}'] = f'OBJECT/{name}'

    def has4(self, rel: str) -> bool:
        """A file EDF4.1 has at Mods path `rel`: its own archives, a DLC pack's, or a shadowed story file moved."""
        return rel in self.in4 or rel in self.in4dlc or rel in self.moved

    def lacks(self, rel: str) -> bool:
        """A file `rel` (a Mods path an SGO names) the game cannot load that 4.1 has: a file (not a folder prefix),
        not a sound bank (loose files: closure checks those), not in EDF6's archives. What closure ships."""
        return (bool(os.path.splitext(rel)[1]) and not rel.endswith('.ACB') and rel not in self.have6
                and self.has4(rel))

    def stock_by_class(self) -> dict[str, dict[str, dict]]:
        """EDF6's own top-level SGOs by xgs_scene_object_class: {class: {OBJECT/<name>: members}} (read once)."""
        if self._stock is None:
            self._stock = {}
            for rel in sorted(self.have6):
                if not (rel.startswith('OBJECT/') and rel.endswith('.SGO') and rel.count('/') == 1):
                    continue
                try:
                    members = sgo.load(data=self.read6(rel))
                except Exception:   # noqa: BLE001 - an SGO this reader does not parse is no class evidence
                    continue
                cls = members.get('xgs_scene_object_class')
                if isinstance(cls, str):
                    self._stock.setdefault(cls, {})[rel] = members
                    self._formats.setdefault(cls, set()).add(self.read6(rel)[:4] == b'DSGO')
        return self._stock

    def dsgo_only_classes(self) -> set[str]:
        """The classes whose every stock SGO is a DSGO (EDF6's own form): their code reads the object through the
        dictionary API (EDF+0xD7480), which a classic SGO does not feed."""
        self.stock_by_class()
        return {c for c, f in self._formats.items() if f == {True}}

    def sound(self, rel: str) -> bool:
        return os.path.isfile(os.path.join(self.edf6_root, 'SOUND', 'PC', rel.rsplit('/', 1)[-1]))

    def read4(self, rel: str) -> bytes:
        if rel in self.moved:
            rel = self.moved[rel]
        if rel in self.in4dlc:
            d, inner = self.in4dlc[rel]
            return d.read(inner)
        return self.in4[rel].read(*rel.rsplit('/', 1))

    def read6(self, rel: str) -> bytes:
        return self.in6[rel].read(*rel.rsplit('/', 1))


def closure(games: Games, root: str) -> tuple[list[str], list[str]]:
    """(the files `root` needs that EDF6 lacks, in walk order; why it cannot come over, [] when it can)."""
    need: list[str] = []
    why: list[str] = []
    todo, seen = [root], set()
    while todo:
        rel = todo.pop(0)
        if rel in seen:
            continue
        seen.add(rel)
        if not os.path.splitext(rel)[1]:
            continue   # a folder prefix
        if rel.endswith('.ACB'):
            if not games.sound(rel):
                why.append(f'{rel}: EDF6 has no such sound bank')
            continue
        if rel in games.have6 and rel != root:
            continue
        if not games.has4(rel):
            continue   # 4.1 runs without it
        need.append(rel)
        if rel.endswith('.SGO'):
            try:
                members = sgo.load(data=games.read4(rel))
            except Exception as e:  # noqa: BLE001 - a 4.1 file sgo does not read: refused, said why
                why.append(f'{rel}: {e!r}')
                continue
            moves = relocations(games, rel, members)
            refs = [p for s in strings(members) for p in edf41dlc.rewrite(s).split(';') if is_ref(p)]
            todo += [moves.get(ref_rel(p), ref_rel(p)) for p in refs]
    return need, why


def shadowed(games: Games, members: dict) -> list[str]:
    """The story files (app:/) the object `members` (a 4.1 SGO, sgo.load) loads its model from that EDF6 holds as
    another file: a model archive at a path EDF6 has whose copy lacks a model (MDB, or one of its LODs) the object
    names, and then the object's CAS when EDF6 has that path too (it animates the 4.1 model's skeleton). EDF6 reused
    some of 4.1's paths for EDF5's remakes: DragonSmall401.mrab holds EDF5's frog dragon, not 4.1's SmallDragon401Green
    that the DLC's DragonSmall401_HS names; the game would load EDF6's archive and find no such model."""
    am = members.get('animation_model')
    if not isinstance(am, list) or not am:
        return []
    out: list[str] = []
    for e in model_entries(am[0]):
        if not (isinstance(e, list) and len(e) > 1 and isinstance(e[0], str) and is_ref(e[0])):
            continue
        rel = ref_rel(e[0])
        if rel not in games.have6 or not games.has4(rel):
            continue
        names = [e[1]] + [lod[0] for lod in (e[2] if len(e) > 2 and isinstance(e[2], list) else [])]
        have = {f.name.lower() for f in mdb.rab_read(games.read6(rel)).files}
        if any(str(n).lower() not in have for n in names):
            out.append(rel)
    cas = am[1] if len(am) > 1 and isinstance(am[1], str) and is_ref(am[1]) else None
    if out and cas and ref_rel(cas) in games.have6 and games.has4(ref_rel(cas)):
        out.append(ref_rel(cas))
    return out


def relocations(games: Games, rel: str, members: dict) -> dict[str, str]:
    """{story path: the path in the object's own folder} for the shadowed files (shadowed()) of the SGO at `rel`,
    recorded in games.moved (read from the story path, shipped at the new one). Only an object with a folder of its own
    (own_folder: a pack's, or a STORY_ROOTS one): any other story object's shadowed file has nowhere to go (ValueError)."""
    files = shadowed(games, members)
    if not files:
        return {}
    folder = own_folder(rel)
    if not folder:
        raise ValueError(f'{rel}: names {files}, which EDF6 holds as other files, and has no folder of its own to move '
                         'them to (a DLC object, or one of edf41dlc.STORY_SHADOWED)')
    out = {}
    for old in files:
        new = f'OBJECT/{folder}/{old.split("/", 1)[1]}'
        if new in games.in4dlc or games.moved.get(new, old) != old:
            raise ValueError(f'{rel}: {old} would move to {new}, which the pack already ships')
        games.moved[new] = old
        out[old] = new
    return out


def retarget(rel: str, data: bytes, moved: dict[str, str]) -> bytes:
    """A converted SGO with every DLC-mounted path it names as its Mods path's app:/ name (edf41dlc.rewrite), and every
    story path moved into its own folder (own_folder: its pack's or the story folder; `moved`, Games.moved: new Mods
    path -> story path) as that path. Unchanged bytes when it names neither (the other story objects' files stay byte
    for byte)."""
    if data[:4] != b'SGO\0':
        return data
    folder = own_folder(rel)
    version, members = sgo.read(data)
    changed = [False]

    def one(p: str) -> str:
        p = edf41dlc.rewrite(p)   # Mounted paths and shadowed story SGOs share the scripts' canonical mapping.
        if folder and p.lower().startswith('app:/object/'):
            new = f'OBJECT/{folder}/{rel_of(p).split("/", 1)[1]}'
            if moved.get(new) == rel_of(p):
                return f'app:/Object/{folder}/{p.split(":/", 1)[1].split("/", 1)[1]}'
        return p

    def walk(v: object) -> object:
        if isinstance(v, str):
            new = ';'.join(one(p) for p in v.split(';'))
            if new != v:
                changed[0] = True
            return new
        if isinstance(v, list):
            return [walk(x) for x in v]
        return v

    out = {k: walk(v) for k, v in members.items()}
    return sgo.write_depth_first(version, out) if changed[0] else data


def convert(games: Games, rel: str) -> bytes:
    data = games.read4(rel)
    ext = os.path.splitext(rel)[1]
    if ext == '.SGO':
        return retarget(rel, legacy_sgo.convert(data), games.moved)
    if ext == '.CAS' and rel in FRIEND_CAS:   # every object naming it ships the same bytes (build's clash check)
        return friend_cas(games, rel, legacy_assets.convert(rel, data))
    if ext in ('.RAB', '.MRAB', '.CAS', '.CANM'):
        return legacy_assets.convert(rel, data)
    if ext == '.SHKT':
        return data
    raise ValueError(f'no conversion for {ext} files')


@dataclass(frozen=True)
class StandIn:
    template: str             # the EDF6 object in its place (OBJECT/<name>, 4.1's SGO format)
    model: tuple[str, str]    # its animation_model[0]: (RAB, MDB)
    override: tuple[tuple[str, object], ...] = ()   # top-level keys set to 4.1's values (the template's differ)


# Files these need that the tools already ship elsewhere: Mods path -> path under the tools' data (not copied again).
SHARED: dict[str, str] = {}   # source V301 archives are shipped by edf41tank, not an EDF5 remake

STAND_INS: dict[str, StandIn] = {}   # V301 now keeps its own model and physics (edf41tank).


def stand_in(games: Games, s: StandIn) -> tuple[bytes, list[str]]:
    """(the SGO in its place, the files it needs EDF6 lacks: SHARED ones)."""
    version, members = sgo.read(games.read6('OBJECT/' + s.template))
    am = members['animation_model']
    am[0] = [s.model[0], s.model[1]]
    for k, v in s.override:
        if k not in members:
            raise ValueError(f'{s.template}: no key {k} to override')
        members[k] = v
    need = [r for r in (rel_of(s.model[0]),) if r not in games.have6]
    missing = [r for r in need if r not in SHARED]
    if missing:
        raise ValueError(f'{missing}: neither EDF6 nor the tools have it')
    return sgo.write_depth_first(version, members), need


# ---- UfoMother301, EDF4.1's mothership (docs/notes/edf41-ufomother301.md) ------------------------------------------------------
# EDF6 has no class that does its job: the plugin registers UfoMother301 and its four part classes (src/edf41mother.cpp: the
# hull on UfoCarrier508's constructor, the parts on EventAnimationObject's, each under a cloned vtable). The hull SGO keeps
# 4.1's class name and its mp_* part lists; what the two EDF6 constructors read unchecked is added here (mother301_fix).
MOTHER301_ROOT = 'UFOMOTHER301.SGO'
# UfoCarrier508's constructor and its base read: CAS players in_ring / out_ring (grafted), the main player's states
# open_state / close_state (the mothership's CAS names them show / hide ... open / close: aliased), the keys of E508_CARRIER
# (setdefault), and the MAB locators 排出口 and ダメージエフェクト by name without asking whether they exist (EDF+0x4F60DD, 0x4F874D
# -> 0x6BADD0): 4.1's hull has neither (only ターゲット), so the carrier's two are added on the hull's waist bone.
MOTHER301_ALIAS = Alias('UfoMother301', 'E508_CARRIER.SGO', ('in_ring', 'out_ring'),
                         state_aliases=(('main', 'close_state', 'close'), ('main', 'open_state', 'open')),
                         # se_list names E508's cues (the bank of UFOCARRIER301.ACB): its bank joins the mothership's own
                         # The hull is 757 m across and flies 600 m up: past 1000 m from the camera the near pass clips it
                         # (docs/re/view-distance-re.md section 3; the 2026-10-13 real run showed an empty sky). EDF6's own far
                         # carrier E508_CARRIER_FAR.SGO differs from E508_CARRIER.SGO in exactly these two keys.
                         override=(('game_sound', ['app:/sound/adx/tikyuu4_en_MotherShip.acb',
                                                   'app:/sound/adx/tikyuu4_en_UFOcarrier301.acb']),
                                   ('UfoCarryer_EnableFarRender', 1), ('spawn_effect_setting', [0.0, 80.0, 80.0])),
                         inert_materials="the 4.1 mothership has no material animation (its lights are code-driven): E508's "
                                         "entries (Metal, Weakpoint) bind nothing on its model, the slots only have to exist (prototype)")
MOTHER301_LOCATORS = (
    mab_legacy.Locator('排出口', 'waist', 2, (0.0, -40.0, 0.0, 1.0), (5.0, 5.0, 5.0, 1.0), (0.0, 0.0, 3.1415927, 1.0)),
    mab_legacy.Locator('ダメージエフェクト', 'waist', 4, (0.0, -40.0, 0.0, 1.0), 80.0, (0.0, -1.2, 0.0, 1.0)),
)


def se41_table(games: 'Games', prefixes: tuple[str, ...]) -> list[list]:
    """4.1's SEPRESET entries whose name starts with one of `prefixes`, as the plugin's SGO key edf41_se wants them:
    [[name, cue, volume, pitch, a, b, c], ...] (src/edf41classes.h PlaySe: EDF6's SEPRESET has none of 4.1's names; the cues
    are in the tikyuu4_* banks EDF6 ships)."""
    data = games.read4('SOUND/SEPRESET.SGO')
    try:
        table = sgo.load(data=data)
    except Exception:   # noqa: BLE001 - 4.1's classic SGO through the converter
        table = sgo.load(data=legacy_sgo.convert(data))
    out = []
    for name, v in sorted(table.items()):
        if name.startswith(prefixes) and isinstance(v, list) and len(v) >= 6 and isinstance(v[0], str):
            out.append([name, v[0], *(float(x) for x in v[1:6])])
    if not out:
        raise ValueError(f'4.1 SEPRESET has no entry starting with {prefixes}')
    return out


def mother301_fix(games: 'Games', files: dict[str, bytes]) -> None:
    """The hull SGO after the alias: the carrier's two MAB locators added, the model's size recorded for the plugin's log,
    only the files the SGO names kept, the part classes' CAS and model fixes (mother_parts_fix)."""
    rel = 'OBJECT/' + MOTHER301_ROOT
    version, members = sgo.read(files[rel])
    # mp_* (the parts: [sgo path, euler degrees, position]) and resource stay: the plugin makes the parts from them (phase 2 step 1)
    # and the six part SGOs, their models, CASs and ragdolls come over with the hull.
    am = members['animation_model']
    am[2] = mab_legacy.mab_add_locators(mab_block(am[2]), list(MOTHER301_LOCATORS))
    # What the plugin logs back at creation to show the game was given this model: [mdb name, half extents x y z, bones]
    # (src/edf41mother.cpp; read from the file, so a different model in the archive changes it).
    rab_rel = rel_of(am[0][0][0])
    body = next(f for f in mdb.rab_read(files[rab_rel]).files if f.name.lower() == am[0][0][1].lower())
    md = mdb.mdb_read(body.data)
    ext = [max(abs(x) for x in mdb.rigid_extent(md, ax)) for ax in range(3)]
    members['edf41_mother_model'] = [am[0][0][1], *ext, len(md.bones)]
    members['edf41_se'] = se41_table(games, ('母船UFO',))   # the hull's table: its parts play from it too
    files[rel] = sgo.write_depth_first(version, members)
    prune(files, rel)
    mother_parts_fix(files)


# The part classes (UfoMother301_Hatch / _Panel / _Cannon / _BigCannon) are built by the plugin on EventAnimationObject
# (src/edf41mother.cpp): its constructor asks the CAS player "main" for the state "default". 4.1's part CASs have no such state:
# it is an alias of the state the part rests in (the cannon's CAS has only "appear"; the others rest in "close_state").
MOTHER_PART_REST = {'UFOMOTHER301_CANNON.CAS': 'appear'}


def mother_parts_fix(files: dict[str, bytes]) -> None:
    for rel in [r for r in files if r.startswith('OBJECT/UFOMOTHER301_') and r.endswith('.CAS')]:
        rest = MOTHER_PART_REST.get(rel.split('/', 1)[1], 'close_state')
        files[rel] = cas_graft.alias_states(files[rel], {'main': [('default', rest)]})
    # These animation sounds own real MAB channels: preserve their precise stop events instead
    # of approximating the whole appear/close clip as one fire-and-forget cue.
    for name in ('UFOMOTHER301_BIGCANNON', 'UFOMOTHER301_CANNON'):
        rel = 'OBJECT/' + name + '.SGO'
        if rel not in files:
            continue
        version, members = sgo.read(files[rel])
        am = members['animation_model']
        members['edf41_sound_events'] = edf41_sound.animation_events(files[rel_of(am[1])], mab_block(am[2]))
        files[rel] = sgo.write_depth_first(version, members)
    # The panels have no CAS in 4.1 (animation_model[1] is the int 0); EventAnimationObject's constructor asks for the player "main",
    # so they get the hatch's (its clips name bones the panel's model lacks: nothing binds, the state only has to exist).
    for rel in [r for r in files if r.startswith('OBJECT/UFOMOTHER301_PANEL') and r.endswith('.SGO')]:
        version, members = sgo.read(files[rel])
        am = members['animation_model']
        if isinstance(am[1], int):
            am[1] = 'app:/object/UfoMother301_Hatch.cas'
            files[rel] = sgo.write_depth_first(version, members)



# ---- UfoMother401, EDF4.1's Earth Eater (docs/notes/edf41-ufomother401.md) -------------------------------------------------------
# A hull with no model of its own that lays out up to 361 hexagonal panels (19 x 19, panel_layout_map*) by its action_list; the
# panels (UfoMother401_Panel01 / _WeakPanel / _Core / _BigCannon01 / _Generator / _FinalCannon01 / _FinalGenerator) and the gun
# batteries hung on Panel01's 砲台 locators (_GunBattery_SmallLaser / _Sniper / _PlasmaCannon / _RapidCannon) are real objects. The
# plugin registers all twelve classes (src/edf41mother401.cpp), every one built on EventAnimationObject (a model, a CAS player
# "main", a ragdoll, durability). Every variant SGO keeps 4.1's class and keys; what EventAnimationObject's constructor reads
# unchecked and what the plugin reads from the model are added (mother401_fix). The variants by mission (4.1's BVM scripts,
# jobs/14618f05/tmp/re401/notes_D_missions.md): the base file M018; 401M009 M009, M012 M012, M019 M019, M201 M201, M412 M412,
# M550 M516, M551 M312, M552 M145, M553 M142, M554 M518, M555 M149, M556 M132, M557 M308, M602 M602; DLC pack 2's two M809, MP503.
MOTHER401_ROOTS: dict[str, int] = {
    'UFOMOTHER401.SGO': 1, 'UFOMOTHER401M009.SGO': 1, 'UFOMOTHER401M012.SGO': 1, 'UFOMOTHER401M019.SGO': 1,
    'UFOMOTHER401M201.SGO': 1, 'UFOMOTHER401M412.SGO': 1, 'UFOMOTHER401M550.SGO': 1, 'UFOMOTHER401M551.SGO': 1,
    'UFOMOTHER401M552.SGO': 1, 'UFOMOTHER401M553.SGO': 1, 'UFOMOTHER401M554.SGO': 1, 'UFOMOTHER401M555.SGO': 1,
    'UFOMOTHER401M556.SGO': 1, 'UFOMOTHER401M557.SGO': 1, 'UFOMOTHER401M602.SGO': 1,
}
MOTHER401_DLC_ROOTS: dict[str, int] = {'EDF41MP02/UFOMOTHER401_DLC_M809.SGO': 1, 'EDF41MP02/UFOMOTHER401_DLC_MP503.SGO': 1}
MOTHER401_HULL = 'UfoMother401'
# The hull has no model, collision or durability of its own in 4.1; EventAnimationObject's constructor reads animation_model and
# ragdoll unchecked (EDF+0x5B60C9 hands the model loader whatever the key gave, 0x5B61ED throws on a missing ragdoll). It gets the
# model and ragdoll of a part of its own set, the smallest the variant has (the small laser battery, 10 x 30 m, else a panel);
# the plugin builds the hull far under its spawn point and never moves that model or ragdoll again (its Update skips
# EventAnimationObject's own, src/edf41mother401.cpp).
MOTHER401_HULL_DONORS = ('UfoMother401_GunBattery_SmallLaser', 'UfoMother401_WeakPanel', 'UfoMother401_Panel01')
# 4.1's panels and batteries mostly have no CAS (animation_model[1] is 0); EventAnimationObject's constructor asks the player main
# for the state default. They get the flat panel's CAS with every clip emptied (cas_graft.hollow): the players and states exist,
# nothing moves. The two CASs 4.1 has (cannon panel, flat panel: open / close / open_state / close_state) rest in close_state.
MOTHER401_FLAT_CAS = 'OBJECT/MOTHERSHIP401_FLATPANEL.CAS'
MOTHER401_CASES = (MOTHER401_FLAT_CAS, 'OBJECT/MOTHERSHIP401_CANNONPANEL.CAS')
MOTHER401_STILL_CAS = 'OBJECT/UFOMOTHER401_STILL.CAS'
MOTHER401_STILL_APP = 'app:/Object/UfoMother401_Still.cas'
# Points the plugin needs on a part's model, from 4.1's MAB locators (node bind matrix x the locator's position; the panels are
# rigid, so the rest pose is the pose): the battery mounts (Panel01's 砲台, each one), the muzzle (発射口: BigCannon01,
# FinalCannon01, the batteries), the spawn point of a generator (出現位置 / 排出位置), the lock-on point (ターゲット: the MAB's
# list 1, the list EDF6's lock-point component 0x6C74E0 hands to AddLockTarget 0x547A50; EventAnimationObject has no such
# component, so the plugin adds the point itself), and the weak body's bone (weakpoint).
MOTHER401_POINTS = (('edf41_401_mounts', ('砲台',), True), ('edf41_401_muzzle', ('発射口',), False),
                    ('edf41_401_spawn', ('出現位置', '排出位置'), False), ('edf41_401_lock', ('ターゲット',), False))


# The charge glows: 4.1 hangs a Particle3_k emitter (ParticleObject 0x1c2d80) on the muzzle of BigCannon01 (0x262684),
# FinalCannon01 and FinalGenerator (jobs/14618f05/tmp/re401/notes_A 1.5, notes_B 1.3 / 3.1) and switches it on while charging /
# firing, coloured per state. EDF6 has the same emitter behind gunbattery::ChargeEffect_StdParticle, whose SGO form E510's
# batteries carry (charge_effect_std: [[], ['ChargeEffect_StdParticle', [[key, value, ...], [se]]]]; the keys are EDF6's
# parser table 0x303710: 3 / 4 ints, 8 [0: the flag byte +0x50], 11 [1: +0xb8, 2: +0xbc], 12 [1: +0xc4, 2: +0xc8, 3: +0xcc],
# 13 [1: colour +0xe0, 3: colour +0x100], 15 [0: texture]); 4.1's block writes the same offsets: ints 4 / 4 / 2, +0x50 = 1,
# +0xb8 = 0, +0xc4 / +0xc8 / +0xcc = 80 / 100 / -25, colours +0xe0 and (0, 0, 0, 1) at +0x100. The colour of each glow the
# class switches on (one ChargeEffect per colour); the se is EDF6's (empty: the plugin plays 4.1's charge sounds itself).
MOTHER401_GLOWS = {
    'UfoMother401_BigCannon01': ((1.0, 1.0, 3.0, 1.0),),                               # charge and fire
    'UfoMother401_FinalCannon01': ((10.0, 1.0, 5.0, 1.0), (1.0, 1.0, 5.0, 1.0), (2.0, 2.0, 10.0, 1.0)),   # genocide charge,
    'UfoMother401_FinalGenerator': ((1.0, 10.0, 5.0, 1.0),),                           # lightning charge, lightning fire; summon
}


def mother401_glow(colour: tuple) -> list:
    """One EDF6 ChargeEffect_StdParticle node of 4.1's muzzle emitter in `colour` (MOTHER401_GLOWS)."""
    keys = [2, 4, 3, 4, 4, 2, 8, [0, 1], 11, [1, 0.0, 2, 0.0], 12, [1, 80.0, 2, 100.0, 3, -25.0],
            13, [1, [float(c) for c in colour], 3, [0.0, 0.0, 0.0, 1.0]], 15, [0, 'Particle3_k.dds']]
    return [[], ['ChargeEffect_StdParticle', [keys, ['']]]]


def mother401_point(md: 'mdb.Mdb', world: list, node: str, a: tuple) -> list[float]:
    m = world[mdb.bone_named(md, node)]
    return [round(a[0] * m[0 + j] + a[1] * m[4 + j] + a[2] * m[8 + j] + m[12 + j], 4) for j in range(3)]


def mother401_part(files: dict[str, bytes], rel: str) -> None:
    """One part SGO of the 401 set (class UfoMother401_*): the still CAS where 4.1 has none, the plugin's points added."""
    version, members = sgo.read(files[rel])
    am = members['animation_model']
    if isinstance(am[1], int):
        am[1] = MOTHER401_STILL_APP
    entry = model_entries(am[0])[0]
    by_name = {f.name.lower(): f for f in mdb.rab_read(files[rel_of(entry[0])]).files}
    md = mdb.mdb_read(by_name[entry[1].lower()].data)
    world = mdb.bind_world(md)
    locs = [loc for _i, loc in mab_legacy.mab_locators(mab_block(am[2]))] if isinstance(am[2], bytes) else []
    for key, names, many in MOTHER401_POINTS:
        found = [mother401_point(md, world, loc.node, loc.a) for loc in locs if loc.name in names]
        if found:
            members[key] = found if many else found[0]
    weak = members.get('weakpoint')
    if isinstance(weak, str):
        m = world[mdb.bone_named(md, weak)]
        members['edf41_401_weak'] = [round(m[12 + j], 4) for j in range(3)]
    glows = MOTHER401_GLOWS.get(str(members.get('xgs_scene_object_class')))
    if glows:
        members['edf41_401_charge'] = [mother401_glow(c) for c in glows]
    files[rel] = sgo.write_depth_first(version, members)


def mother401_cues(games: 'Games', files: dict[str, bytes], rel: str) -> None:
    """edf41_401_se of a 401 SGO: per se_table entry, 4.1's preset for that name ([cue, volume, pitch, near, far, priority],
    4.1's SOUND/SEPRESET.SGO) or 0 where se_table has 0. ValueError when a name is no 4.1 preset or its cue is in neither the
    banks the SGO lists in game_sound nor a resident one."""
    version, members = sgo.read(files[rel])
    table = members.get('se_table')
    if not isinstance(table, list):
        return
    if not hasattr(games, 'seset41'):
        games.seset41 = sgo.load(data=games.read4('SOUND/SEPRESET.SGO'))
    _seset, banks = sound_cues(games)
    loaded = set(RESIDENT_BANKS) | {s.rsplit('/', 1)[-1].upper() for s in strings(members.get('game_sound'))}
    cues = set().union(*(banks.get(b, set()) for b in loaded))
    out: list = []
    for name in table:
        if not isinstance(name, str) or not name:
            out.append(0)
            continue
        preset = games.seset41.get(name)
        if not isinstance(preset, list) or not preset or preset[0] not in cues:
            raise ValueError(f'{rel}: se_table {name!r} is {preset!r} in 4.1, no cue of {sorted(loaded)}')
        out.append([preset[0], *[float(x) for x in preset[1:]]])
    members['edf41_401_se'] = out
    files[rel] = sgo.write_depth_first(version, members)


def mother401_fix(games: 'Games', files: dict[str, bytes]) -> None:
    """The converted files of one 401 variant: the hull SGO with a part's model and ragdoll (MOTHER401_HULL_DONORS), every
    part SGO through mother401_part, every SGO's sounds as cues (mother401_cues), the CASs with a default state, the still CAS
    added. Idempotent (a second variant gets the files the first fixed) and the same bytes for a shared file whichever variant
    fixes it."""
    if MOTHER401_FLAT_CAS not in files:
        raise ValueError(f'{MOTHER401_FLAT_CAS} is not in the closure: no CAS to base the still one on')
    for rel in MOTHER401_CASES:
        if rel in files and 'default' not in cas_graft.states(files[rel]).get('main', set()):
            files[rel] = cas_graft.alias_states(files[rel], {'main': [('default', 'close_state')]})
    files[MOTHER401_STILL_CAS] = cas_graft.hollow(files[MOTHER401_FLAT_CAS])
    hulls, parts = [], {}
    for rel in sorted(r for r in files if r.endswith('.SGO')):
        cls = str(sgo.load(data=files[rel]).get('xgs_scene_object_class'))
        if cls == MOTHER401_HULL:
            hulls.append(rel)
        elif cls.startswith(MOTHER401_HULL + '_'):
            mother401_part(files, rel)
            parts.setdefault(cls, rel)
        if cls.startswith(MOTHER401_HULL):
            mother401_cues(games, files, rel)
    if len(hulls) != 1:
        raise ValueError(f'the closure holds {len(hulls)} UfoMother401 hulls: {hulls}')
    donor = next((parts[c] for c in MOTHER401_HULL_DONORS if c in parts), None)
    if donor is None:
        raise ValueError(f'the closure holds none of {MOTHER401_HULL_DONORS}: no model for the hull')
    part = sgo.read(files[donor])[1]
    version, members = sgo.read(files[hulls[0]])
    members['animation_model'] = copy.deepcopy(part['animation_model'])
    members['ragdoll'] = copy.deepcopy(part['ragdoll'])
    files[hulls[0]] = sgo.write_depth_first(version, members)
    prune(files, hulls[0])


# Native classes the plugin implements (src/edf41mother.cpp ...): their root's alias, then this fix of the converted files.
ROOTS[MOTHER301_ROOT] = 6   # M016 M110 M123 M130 M210 M603 (DLC pack 1's M993 names the same story file)
ALIASES[MOTHER301_ROOT] = MOTHER301_ALIAS
NATIVE_FIXES: dict[str, Callable[['Games', dict[str, bytes]], None]] = {MOTHER301_ROOT: mother301_fix}
# The 401 has no stock template (no alias): its fix runs on 4.1's converted files as they are.
ROOTS.update(MOTHER401_ROOTS)
NATIVE_FIXES.update({root: mother401_fix for root in (*MOTHER401_ROOTS, *MOTHER401_DLC_ROOTS)})
def dragon_fix(games: 'Games', files: dict[str, bytes]) -> None:
    """After the giant's alias: its ragdoll's mass, its MAB sound table (build checks the sounds after it)."""
    dragon_ragdoll_fix(games, files)
    dragon_events(files)


NATIVE_FIXES['DRAGONBIG401.SGO'] = dragon_fix   # after its alias (the giant dragon above)


# ---- UfoRobo, EDF4.1's transforming ship / walking robot (docs/notes/edf41-uforobo.md) -----------------------------------------
# EDF6 has no class that flies and walks as one object (the script keeps one handle across the transformation: M007 registers
# its durability events on it after ObjectAction 0). The plugin registers UfoRobo itself (src/edf41robo.cpp: the object on
# EventAnimationObject's constructor, which reads only animation_model and ragdoll, under a cloned vtable) and runs 4.1's state
# machines. No alias: the SGO keeps 4.1's class name and every 4.1 key the plugin reads (robo_*_muzzle_setting,
# robo_attack_table, se_table, the bullet classes and custom parameters, ik_control_info, game_object_durability). robo_fix adds
# what EventAnimationObject and the plugin need (below).
ROBO_ROOT = 'UFOROBO401.SGO'
ROBO_ROOT_BONE = 'globalSRT'
# The MAB events the plugin raises itself, as it plays the clips (EDF6's EventAnimationObject registers no handler for 4.1's
# events): kind numbers of edf41_robo_events (src/edf41robo.cpp EventKind). 4.1 registers 攻撃判定 / 砲撃開始 / 砲撃終了 /
# ジェノサイド砲発射 (EDF41.exe 0x2732B0 -> 0x277790 / 0x277C10 / 0x277D90 / 0x277DB0); se / se_stop are the engine's own.
ROBO_EVENTS = {'se': 0, 'se_stop': 1, '攻撃判定': 2, '砲撃開始': 3, '砲撃終了': 4, 'ジェノサイド砲発射': 5}
# SEPRESET names 4.1's class code plays by name (the guns' charge / shot / hit cues, the flying buster charge: EDF41.exe
# 0x27B0A0 / 0x2744B0 / 0x278480), besides se_table, ragdoll_contact and the MAB's se events.
ROBO_CLASS_SE = ('ロボ小ビームチャージ', 'ロボ小ビーム発射', 'ロボビーム着弾小', 'ロボ飛行形態中型キャノンチャージ', 'ロボ肩ビーム発射',
                 'ロボビーム着弾中', 'ロボバスター砲発射', 'ロボビーム着弾大', 'ロボ飛行形態バスター砲チャージ')
# Names the plugin looks up in the files and uses (check_class_names holds the object to them): the CAS states its state
# machines play (and default, which EventAnimationObject's constructor plays), the muzzle / attack range / foot locators.
ROBO_STATES = ('default', 'ship', 'transform', 'stand', 'fall', 'fall_land', 'walk_f_nl', 'walk_f_lr', 'walk_f_rl',
               'walk_f_ln', 'walk_f_rn', 'walk_b_nl', 'walk_b_lr', 'walk_b_rl', 'walk_b_ln', 'walk_b_rn', 'side_step_l',
               'side_step_r', 'turn_l45', 'turn_r45', 'turn_l90', 'turn_r90', 'turn_l180', 'turn_r180', 'attack_chop_l',
               'attack_chop_r', 'attack_stomp_l', 'attack_stomp_r', 'attack_fire360', 'attack_fire_cross',
               'attack_fire_genocide', 'attack_fire_straight', 'dead')
ROBO_LOCATORS = ('muzzle_small_l', 'muzzle_small_r', 'muzzle_middle_l', 'muzzle_middle_r', 'muzzle_big_l', 'muzzle_big_r',
                 '右手攻撃範囲', '右手攻撃範囲2', '右手攻撃範囲3', '左手攻撃範囲', '左手攻撃範囲2', '左手攻撃範囲3', '右足歩行衝撃',
                 '左足歩行衝撃', 'ロックオン')
# The plugin's own limits (src/edf41robo.cpp): longer tables are refused there, so they are refused here.
ROBO_MOST_EVENTS = 24        # kMostEvents: per clip
ROBO_SE_PREFIXES = ('ロボ',)   # 4.1's SEPRESET entries copied into edf41_se (se41_table): every name the robot plays
ROBO_MOST_MOTION_KEYS = 512  # kMostMotionKeys
ROBO_MATERIAL_PAIRS = ((0, 0), (1, 2))   # (4.1 blob, slot): the lights' loop and the death (EDF41.exe 0x273FB2 / 0x274046)



def robo_events(cas: bytes, mab: bytes) -> list:
    """edf41_robo_events: [[CAS state, clip number in the state, [[time, kind, text, a, b, c], ...]], ...] for every state of
    the CAS's main player whose clips have MAB events: the clips a state plays (its play data command's tcontrol, in order;
    attack_fire_genocide plays attack_fire_genocide_charge then attack_fire_genocide), each with its track's keys (ROBO_EVENTS
    kinds; time in clip units, the CAS player's +0xE8). se: text the 4.1 SEPRESET name; 攻撃判定: text the locator, a damage
    (default 10), b scale (1), c quake (0.2: EDF41.exe 0x277790); 砲撃開始 / ジェノサイド砲発射: a charge_frame."""
    clips = cas_graft.state_clips(cas)['main']
    tracks = mab_legacy.mab_event_params(mab)
    out = []
    for state, names in sorted(clips.items()):
        for n, clip in enumerate(names):
            keys = []
            for key, time, p in tracks.get(clip, []):
                if key not in ROBO_EVENTS:
                    raise ValueError(f'MAB track {clip}: event {key} is not one the plugin raises')
                kind = ROBO_EVENTS[key]
                text = p.get('name', p.get('collision', ''))
                a = float(p.get('damage', 10.0) if kind == 2 else p.get('charge_frame', 0) if kind in (3, 5) else
                          p.get('channel', -1))
                b = float(p.get('scale', 1.0))
                c = float(p.get('quake', 0.2))
                keys.append([float(time), kind, str(text), a, b, c])
            if keys:
                if len(keys) > ROBO_MOST_EVENTS:
                    raise ValueError(f'MAB track {clip}: {len(keys)} events, the plugin takes {ROBO_MOST_EVENTS}')
                out.append([state, n, keys])
    return out


def robo_motion(cas: bytes) -> tuple[list, set[str]]:
    """(edf41_robo_motion, the clips it covers): [[CAS state, clip length, [x, z, yaw, ...] per key], ...] for the states whose
    one clip moves the root bone (ROBO_ROOT_BONE: the walks, side steps and turns), relative to the clip's start (cas_pose
    root_motion). 4.1 moves the object by the clip's root motion (EDF41.exe 0x276DFA reads the player's root motion; the
    robot's horizontal speed is that motion x 60, turned by the yaw it had when the step began, 0x324); the plugin does the
    same from these keys and the bone's own tracks are dropped (cas_pose.strip_bone) so the model does not move twice."""
    pose = cas_pose.CasPose(cas)
    by_name = {c.name: c for c in pose.clips}
    out, moved = [], set()
    for state, names in sorted(cas_graft.state_clips(cas)['main'].items()):
        motions = [(n, cas_pose.root_motion(pose, by_name[n], ROBO_ROOT_BONE)) for n in names]
        motions = [(n, m) for n, m in motions if m]
        if not motions:
            continue
        if len(names) != 1:
            raise ValueError(f'CAS state {state} moves the root over {len(names)} clips: the plugin follows one')
        name, keys = motions[0]
        if len(keys) > ROBO_MOST_MOTION_KEYS:
            raise ValueError(f'clip {name}: {len(keys)} root motion keys, the plugin takes {ROBO_MOST_MOTION_KEYS}')
        duration, _step, _frames = cas_pose.clip_info(pose, by_name[name])
        out.append([state, float(duration), [round(v, 4) for k in keys for v in k]])
        moved.add(name)
    return out, moved


def robo_fix(games: Games, files: dict[str, bytes]) -> None:
    """UfoRobo401's files for the plugin's class (src/edf41robo.cpp):
    - CAS: main gets `default` (EventAnimationObject's constructor plays it; 4.1's class starts in ship) as an alias of
      ship; the root bone's tracks of the moving clips dropped (robo_motion);
    - edf41_robo_events (robo_events), edf41_robo_motion (robo_motion); material_animation as [blob, slot] pairs (below);
    - edf41_se: [[4.1 SEPRESET name, cue, volume, pitch, inner, reference, cull], ...] for every name the object plays (se_table, ragdoll_contact,
      the MAB's se events, ROBO_CLASS_SE; se41_table's form, all of 4.1's ロボ* entries): EDF6's SEPRESET has none of 4.1's robot names (EDF6 ships the bank,
      TIKYUU4_EN_UFOROBO.ACB, with every en_Robo_* cue, but no preset naming them), so the plugin plays the cues by name
      with 4.1's volume and pitch; check_sounds holds each cue to the banks the object loads."""
    rel = 'OBJECT/' + ROBO_ROOT
    version, members = sgo.read(files[rel])
    am = members['animation_model']
    cas_rel = rel_of(am[1])
    mab = mab_block(am[2])
    cas = files[cas_rel]
    # material_animation: 4.1's class drives its two lights itself (EDF41.exe 0x273FB2: blob 0 added with slot 0 and played
    # looping from the start, blob 1 with slot 2 and played once at the death, 0x278DEB) from bare MTAB blobs, the form EDF6's
    # material code faults on: [[blob, slot], ...] pairs here (material_pairs), which src/edf41robo.cpp hands to EDF6's own
    # material animation player (0x6DBE90 / 0x6DC6B0, UfoCarrier508's); EventAnimationObject's constructor does not read the key.
    members['material_animation'] = material_pairs(members['material_animation'], ROBO_MATERIAL_PAIRS)
    members['edf41_robo_events'] = robo_events(cas, mab)
    members['edf41_robo_motion'], moved = robo_motion(cas)
    cas = cas_pose.strip_bone(cas, moved, ROBO_ROOT_BONE)
    files[cas_rel] = cas_graft.alias_states(cas, {'main': [('default', 'ship')]})
    table = se41_table(games, ROBO_SE_PREFIXES)
    names = list(strings(members.get('se_table'))) + [members['ragdoll_contact'][0]] + list(ROBO_CLASS_SE)
    names += [e[2] for _s, _n, keys in members['edf41_robo_events'] for e in keys if e[1] == ROBO_EVENTS['se']]
    missing = sorted(set(names) - {e[0] for e in table})
    if missing:
        raise ValueError(f'{rel}: sounds {missing} are not in EDF4.1\'s SEPRESET.SGO')
    # only what the robot plays: 4.1 also has ロボ３６０停止 (en_Robo_fire360_shotStop), which no MAB event or code plays and
    # EDF6's bank lacks (check_sounds holds every edf41_se cue to the loaded banks)
    members['edf41_se'] = [e for e in table if e[0] in set(names)]
    files[rel] = sgo.write_depth_first(version, members)


ROOTS[ROBO_ROOT] = 2   # M007 M411 (DLC pack 1's M415 / M416 and pack 2's M010 name the same story file)
NATIVE_FIXES[ROBO_ROOT] = robo_fix   # no alias: build() runs it on the converted closure before the checks

def alias(games: Games, root: str, files: dict[str, bytes], a: Alias) -> None:
    """In `files` (the converted closure of OBJECT/`root`): its SGO under class a.cls with a.template's keys it
    lacks, its CAS with a.template's players it lacks (when the CAS is one of the files; else EDF6's own is used).
    A template in EDF6's DSGO form goes through alias_dsgo."""
    rel = 'OBJECT/' + root
    t_data = games.read6('OBJECT/' + a.template)
    if t_data[:4] == b'DSGO':
        alias_dsgo(games, root, files, a, t_data)
        return
    version, members = sgo.read(files[rel])
    t_version, theirs = sgo.read(t_data)
    if t_version != version:
        raise ValueError(f'{a.template}: SGO {t_version:#x}, not {version:#x} as {root}')
    members['xgs_scene_object_class'] = a.cls
    for k, v in theirs.items():
        if k not in a.drop:
            members.setdefault(k, v)
    for k in a.take:
        members[k] = theirs[k]
    if a.fracture:
        members['animation_model'] = with_fracture(files, members['animation_model'], theirs['animation_model'], root)
    for k, v in a.override:
        members[k] = v
    if a.material_from:
        members['material_animation'] = sgo.read(legacy_sgo.convert(games.read4('OBJECT/' + a.material_from)))[1][
            'material_animation']
    for k, layout in a.material_pairs:
        members[k] = material_pairs(members[k], layout)
    if a.se_prefix[0]:
        for k in SE_KEYS:
            if k in members:
                members[k] = [a.se_prefix[1] + n[len(a.se_prefix[0]):] if n.startswith(a.se_prefix[0]) else n
                              for n in members[k]]
    for k in a.pad:
        mine, full = members.get(k), theirs.get(k)
        if isinstance(mine, list) and isinstance(full, list) and len(mine) < len(full):
            members[k] = mine + full[len(mine):]
    if a.bones:
        for entry in model_entries(members['animation_model'][0]):
            rab_rel = rel_of(entry[0])
            if rab_rel in files:
                files[rab_rel] = reboned(files[rab_rel], a.bones)
    if a.mab:
        model = members['animation_model']
        model[2] = remabbed(model[2], a.mab)
    for locator, node in a.locator_nodes:
        members['animation_model'][2] = mab_legacy.mab_retarget(members['animation_model'][2], locator, node)
    if a.add_locators:
        members['animation_model'][2] = mab_legacy.mab_add_locators(members['animation_model'][2], list(a.add_locators))
    am = members.get('animation_model')
    cas = rel_of(am[1]) if isinstance(am, list) and len(am) > 1 and isinstance(am[1], str) else None
    t_am = theirs.get('animation_model')   # a part (animation_model_d) has none: no CAS to graft
    if a.stock_cas and cas and cas not in files:
        files[cas] = convert(games, cas) if cas in games.in4 else games.read6(cas)
    if a.own_cas:
        if cas:
            raise ValueError(f'{root} has a CAS of its own: own_cas is for an object without one')
        cas = 'OBJECT/' + root.rsplit('.', 1)[0] + '.CAS'
        files[cas] = cas_graft.hollow(games.read6(rel_of(t_am[1])))
        members['animation_model'] = [am[0], 'app:/' + cas.lower(), *am[2:]]
    if a.post:
        a.post(members)
    if a.games_post:
        a.games_post(games, members)
    files[rel] = sgo.write_depth_first(version, members)
    if a.prune:
        prune(files, rel)
    check_fracture(members, files, rel)
    graft_cas(games, a, files, cas, rel_of(t_am[1]) if t_am and isinstance(t_am[1], str) else '')
    check_materials(games, files, rel, {k: len(theirs[k]) for k in MATERIAL_KEYS if k in theirs}, a.inert_materials)
    if root not in NATIVE_FIXES:   # else after the fix (build), which may add the plugin's sound keys
        check_sounds(games, files[rel], rel)


def hidden_model(rab: bytes, donor_mdb: str, name: str) -> bytes:
    """A model archive holding one model `name`: `donor_mdb` of `rab` (its bones, so the donor's ragdoll fits) with no mesh,
    material or texture: a part the class needs a model for where 4.1's has none (FortressPart.hidden)."""
    archive = mdb.rab_read(rab)
    f = next(x for x in archive.files if x.name.lower() == donor_mdb.lower())
    md = mdb.mdb_read(f.data)
    for ob in md.objects:
        ob.meshes = []
    md.materials, md.textures, md.buffer_order = [], [], None
    raw = mdb.mdb_write(md)
    one = mdb.RabFile(name, f.folder, f.flag, mdb.cmpl_compress(raw) if f.stored[:4] == b'CMPL' else raw)
    return mdb.rab_write(mdb.Rab(archive.version, archive.folders, [one]))


def fortress_part(games: 'Games', files: dict[str, bytes], root: str, p: FortressPart) -> None:
    """files['OBJECT/' + root] (4.1's fortress part, converted) as a MovingFortress_Battery doing what 4.1's part does
    (FortressPart): p.template's keys but the other weapons', 4.1's model (or a meshless one, p.hidden), ragdoll, HP and
    material animation, its MAB with the locators the class looks up, the weapon, aim and timing of p."""
    rel = 'OBJECT/' + root
    version, mine = sgo.read(files[rel])
    t_version, theirs = sgo.read(games.read6('OBJECT/' + p.template))
    if t_version != version:
        raise ValueError(f'{p.template}: SGO {t_version:#x}, not {version:#x} as {root}')
    out = {k: v for k, v in theirs.items() if k not in FORTRESS_PART_DROP}
    for k, v in mine.items():
        if k.startswith('game_object_') or k in ('animation_model', 'ragdoll'):
            out[k] = v
    out['xgs_scene_object_class'] = theirs['xgs_scene_object_class']
    t_am = theirs['animation_model']
    if p.hidden:
        donor = sgo.read(files['OBJECT/ALIEN4LEGTANK301_BIT.SGO'])[1]   # the bit: the smallest model and ragdoll of the set
        body_rab = rel_of(donor['animation_model'][0][0][0])
        own = 'OBJECT/' + root.rsplit('.', 1)[0] + '.MRAB'
        files[own] = hidden_model(files[body_rab], donor['animation_model'][0][0][1], p.hidden)
        mab = donor['animation_model'][2]
        out['animation_model'] = [[['app:/Object/' + own.rsplit('/', 1)[-1].lower(), p.hidden]], 0, mab,
                                  [list(t_am[3][0]), [-1.0, -1.0, -1.0], [1.0, 1.0, 1.0]]]
        out['ragdoll'] = donor['ragdoll']
        out['material_animation'] = theirs['material_animation']
    else:
        am = mine['animation_model']
        entry = am[0][0]
        body = mdb.mdb_read(next(f for f in mdb.rab_read(files[rel_of(entry[0])]).files
                                 if f.name.lower() == entry[1].lower()).data)
        box = [mdb.rigid_extent(body, ax) for ax in range(3)]
        out['animation_model'] = [am[0], 0, am[2], [list(t_am[3][0]), [float(lo) for lo, _ in box],
                                                    [float(hi) for _, hi in box]]]
        out['material_animation'] = material_pairs(mine['material_animation'], ((0, 0), (1, 0), (1, 1)))
    bone, at, pivot = p.muzzle
    out['animation_model'][2] = mab_legacy.mab_add_locators(out['animation_model'][2], [
        mab_legacy.Locator('AIM_TARGET', bone, 0, (*at, 1.0), 5.0),
        mab_legacy.Locator('AIM', bone, 0, (*pivot, 1.0), 5.0),
        mab_legacy.Locator('AIM_AXIS', bone, 2, (*pivot, 1.0), (5.0, 5.0, 5.0, 1.0), (0.0, 0.0, 0.0, 1.0)),
        mab_legacy.Locator('爆破A', bone, 0, (*pivot, 1.0), 3.0)])
    if p.durability is not None:
        out['game_object_durability'] = p.durability
    out['game_sound'] = FORTRESS_BANKS
    out['bullet_edf41'] = p.bullet
    out['battery_config'] = ['AIM_TARGET', p.fire, 'charge_effect_std', p.charge]
    out['attack'] = [[0, p.wait]]
    out['attack_target_range'] = [0, 100000]
    out['aim_config'] = p.aim
    out['fort_parts_destroy_info'] = p.destroy
    files[rel] = sgo.write_depth_first(version, dict(sorted(out.items())))
    stock = games.stock_by_class()
    check_class_keys(stock, rel, files[rel])
    check_materials(games, files, rel, {'material_animation': len(theirs['material_animation'])},
                    "the meshless cannon binds no material: the template's entries only have to exist" if p.hidden else '')
    check_sounds(games, files[rel], rel)
    check_battery(files, rel)


def check_battery(files: dict[str, bytes], rel: str) -> None:
    """ValueError when a MovingFortress_Battery SGO cannot fire or die: every name the class reads unchecked must be there:
    the bullet key battery_config[1][0] names (0x4d403e), the charge effect key [2], the locators AIM_TARGET / AIM /
    AIM_AXIS (0x4cf4e5..), the muzzle [0] and each fort_parts_destroy_info[5] locator (0x6badd0, list 0 of its MAB)."""
    members = sgo.read(files[rel])[1]
    cfg = members.get('battery_config')
    if not isinstance(cfg, list) or len(cfg) != 4:
        raise ValueError(f'{rel}: battery_config is not [muzzle, fire row, charge effect, charge frames]')
    for key in (cfg[1][0], cfg[2], 'attack', 'aim_config', 'ragdoll', 'se_table', 'fort_parts_destroy_info'):
        if key not in members:
            raise ValueError(f'{rel}: no key {key}, which the class reads unchecked')
    names = {loc.name for lst, loc in mab_legacy.mab_locators(members['animation_model'][2]) if lst == 0}
    want = {'AIM_TARGET', 'AIM', 'AIM_AXIS', cfg[0], *members['fort_parts_destroy_info'][5]}
    if want - names:
        raise ValueError(f'{rel}: its MAB has no locator {sorted(want - names)}')


def material_pairs(blobs: list, layout: tuple[tuple[int, int], ...]) -> list:
    """[blob, ...] (4.1's bare MTAB blobs, bytes as sgo.read gives them) -> [[blob, slot], ...], the form the classes'
    reader takes (EDF+0x6dc6b0 / Deiroi 0x31d540: a sub-array per entry, blob first, int slot at +0x14; a bare blob gave
    it a null data pointer, which the per-frame update derefs, EDF+0x1101102). `layout` lists the entries the class
    indexes, each (index of 4.1's blob, slot): 4.1 passes slot 0 with the blob whose first dword is 1 (a loop) and 2 with
    the others (UfoCarrier301 0x24bb10, Deiroi 0x1de02f / 0x1de06c); the classes index more entries than 4.1 has, so
    some blobs serve twice. Already pairs: kept."""
    if not all(isinstance(b, bytes) for b in blobs):
        return blobs
    return [[blobs[i], slot] for i, slot in layout]


def dsgo_value(v: object) -> dsgo.Value:
    """A value of 4.1's SGO (sgo.read) or a plain Python one as a DSGO value: numbers become doubles, lists and dicts
    Nodes (a dict's keys its names), raw blocks Blobs (kind 2, as every MAB, MTAB and ragdoll block of EDF6's own
    objects is; a MAB still in 4.1's form is converted)."""
    if isinstance(v, bool):
        raise ValueError('no booleans in an SGO')
    if isinstance(v, bytes):
        if v[:4] == b'MAB\0' and mab_legacy.mab_layout(v).flag == mab_legacy.LEGACY:
            v = mab_legacy.mab_from_edf5(v)
        return dsgo.Blob(v, 2)
    if isinstance(v, list):
        return dsgo.Node([dsgo_value(x) for x in v])
    if isinstance(v, dict):
        node = dsgo.Node([])
        for k, x in v.items():
            node.set(k, dsgo_value(x))
        return node
    if isinstance(v, int):
        return float(v)
    if isinstance(v, sgo.Float):
        return float(v.value)
    if isinstance(v, (float, str)):
        return v
    raise ValueError(f'{type(v).__name__} in an SGO')


def node_path(node: dsgo.Node, path: str) -> dsgo.Value:
    """The value at `path` ('A/B/0': a name, or an index into a list) of a DSGO container."""
    for seg in path.split('/'):
        if not isinstance(node, dsgo.Node):
            raise KeyError(path)
        node = node.items[int(seg)] if seg.isdigit() else node.get(seg)
    return node


def set_path(node: dsgo.Node, path: str, value: dsgo.Value) -> None:
    """`value` at `path` (node_path's form); a name that is not there yet is added to its container."""
    head, _, last = path.rpartition('/')
    parent = node_path(node, head) if head else node
    if not isinstance(parent, dsgo.Node):
        raise KeyError(path)
    if last.isdigit():
        parent.items[int(last)] = value
    else:
        parent.set(last, value)


# SGO keys whose strings the class resolves to CAS states once, at construction, and later plays by that index alone:
# a name the CAS lacks resolves to -1 and the play faults (BerserkerSettings.EncountAnimations: 0x33D4AD stores it at
# +0x18D4, 0x33F861 plays it on first sight with no name to fall back on; the 2026-10-13 M153 crash).
STATE_KEYS = ('BerserkerSettings/EncountAnimations',)
CLIMB_KEY = 'WalkingEnemyBase/ClimbOver/animations'


@dataclass(frozen=True)
class ClassNames:
    """Names a class looks up in the object's files and uses unchecked: a miss is a crash, not a fallback."""
    states: tuple[str, ...] = ()       # CAS states (any player)
    locators: tuple[str, ...] = ()     # MAB locators (animation_model[2])
    bodies: tuple[str, ...] = ()       # ragdoll bodies (RagDollProxys.<name> in the ragdoll's SHKT)
    # (MAB event, states): states needed only by an object whose MAB raises that event (they are played after it)
    when_event: tuple[tuple[str, tuple[str, ...]], ...] = ()
    bodies_key: str = ''               # an SGO key, a list of names the plugin hands the class in place of `bodies`: with
                                       # it, those are the ragdoll bodies needed (src/edf41smalldragon.cpp)
    variables: tuple[str, ...] = ()    # CAS variables
    bone_keys: tuple[str, ...] = ()    # SGO keys naming a bone of the model (animation_model[0]'s first MDB)
    # (SGO key, states): states needed only by an object that has that key (the class plays them because of it)
    when_key: tuple[tuple[str, tuple[str, ...]], ...] = ()


# What check_class_names holds every object of the class to. DragonSmall (EDF.dll 0x32c000..0x33c000, the names its code
# passes by address; a sweep of every UTF-16 string the range loads, 2026-10-14):
#  - ragdoll bodies koshi and mune: on a hit that knocks it about, 0x3395E6 / 0x339601 hand both to 0x4A8570, which looks
#    each up in the ragdoll's body table (0x6E4160, a hash map, this+0xB10) and dereferences the miss: the end sentinel's
#    null value, EDF+0x6E42EB `mov rbx,[rax+8]` (DLC M805 2026-10-14: 4.1's SmallDragon401 ragdoll has koshi but spine1 /
#    spine2 where EDF5's frog dragon, which EDF6's class was written for, has mune). An object with edf41_ragdoll_bodies:
#    those names instead, which src/edf41smalldragon.cpp hands 0x4A8570 (the class's other ragdoll call, 0x339DD6 ->
#    0x4A8620, passes no names);
#  - the CAS states it plays by name (every one EDF6's own six dragons' CAS has); capture_* only after a bite closed, which
#    needs the MAB event 捕食判定開始 (DragonBig401 has none: it never bites);
#  - the MAB locators 捕食判定 (read in the constructor, EDF+0x32E84A) and 捕食固定位置 (where the prey is held), and 発射口
#    (the muzzle, 0x32E78B: its handle at +0x1798 is what the fireball and src/edf41dragon.cpp's flame read);
#  - the CAS variables v_glide_angle / v_glide_tilt (0x333A92 / 0x333AAA, through 0x1167170);
#  - wakeup_node, a bone of the model (0x32E679: 0x11001F0 on the skeleton at +0x6D0; the result, at +0x1598, is read
#    unchecked by the wake-up at 0x3396B7);
#  - not held to: RandomReactionTable's states, resolved in the CAS player random_reaction (0x32E4A0 -> 0x6EF260), whose
#    miss plays nothing (4.1's own DragonBig names them all over an empty random_reaction player, as in 4.1).
# The range's other strings are SGO keys, MAB event names and their parameters' keys, or another class's (ダメージ判定 at
# 0x32DA55 is DeiroiFootParts_Toe's).
CLASS_NAMES: dict[str, ClassNames] = {
    # 4.1's soldiers under EDF6's soldier classes (FRIEND_LOOKS, and the Omega team's ROOTS): the nodes the classes
    # find by name in the model and the aliased states their CAS gets (FRIEND_CAS)
    **{cls: ClassNames(states=('knockout', 'down', 'noWeapon_stand', 'vehicle503_bike_driver'),
                       bone_keys=('human_move_node', 'human_wakeup_node', 'human_aim_target_adjust_node') + extra,
                       when_key=((SOLDIER_CLIMB_KEY, SOLDIER_CLIMB_STATES),))
       for cls, extra in (('AssultSoldier', ()), ('HeavyArmor', ()), ('PaleWing', ('pale_wing_booster_cetner',)))},
    # The plugin's own class (src/edf41robo.cpp): what it looks up by name (ROBO_STATES / ROBO_LOCATORS above).
    'UfoRobo': ClassNames(states=ROBO_STATES, locators=ROBO_LOCATORS),
    'DragonSmall': ClassNames(
        states=('capture', 'damage_1', 'damage_2', 'damage_3', 'dead', 'down', 'fly', 'fly_attack', 'fly_begin',
                'fly_damage_1', 'fly_damage_2', 'fly_damage_3', 'fly_damage_large', 'glide', 'glide_end', 'glide_fly',
                'glide_start', 'ground_attack', 'landing', 'wakeup'),
        locators=('捕食判定', '捕食固定位置', '発射口'),
        bodies=('koshi', 'mune'),
        bodies_key='edf41_ragdoll_bodies',
        variables=('v_glide_angle', 'v_glide_tilt'),
        bone_keys=('wakeup_node',),
        when_event=(('捕食判定開始', ('capture_bite', 'capture_impact', 'capture_swing', 'capture_throw',
                                     'capture_throw_fly', 'capture_throw_over')),)),
}


def ragdoll_body(shkt: bytes, name: str) -> bool:
    """The ragdoll packfile `shkt` has a body RagDollProxys.<name> (the name whole: a 2014 packfile follows it with a
    tag byte, EDF6's own with a NUL)."""
    return re.search(rb'RagDollProxys\.' + re.escape(name.encode('ascii')) + rb'(?![A-Za-z0-9_])', shkt) is not None


def class_bodies(spec: ClassNames, members: dict, rel: str) -> tuple[str, ...]:
    """The ragdoll bodies the class looks up for this object: spec.bodies, or the names of its spec.bodies_key, which the
    plugin hands the class in their place (ValueError when the key is not a list of names the plugin takes)."""
    if not spec.bodies_key or spec.bodies_key not in members:
        return spec.bodies
    names = members[spec.bodies_key]
    if not (isinstance(names, list) and 1 <= len(names) <= SMALL_DRAGON_MOST_BODIES
            and all(isinstance(n, str) and 1 <= len(n) <= SMALL_DRAGON_LONGEST_BODY for n in names)):
        raise ValueError(f'{rel}: {spec.bodies_key} is not 1..{SMALL_DRAGON_MOST_BODIES} names of at most '
                         f'{SMALL_DRAGON_LONGEST_BODY} characters: {names!r}')
    return tuple(names)


def model_bones(file: Callable[[object], bytes | None], am: object) -> set[str]:
    """The bone names of the first MDB animation_model[0] names (its archive through `file`); empty when it is not there."""
    md = model_mdb(file, am)
    return {md.name_of(b.name) for b in md.bones} if md else set()


def check_class_names(games: 'Games', files: dict[str, bytes], rel: str) -> None:
    """ValueError when the object at `rel` (in `files`; the files it names from there, else EDF6's) lacks a name
    CLASS_NAMES says its class looks up: a CAS state or variable, a MAB locator, a ragdoll body (those of the class, or
    of the plugin's key), the model bone a key names."""
    members = sgo.load(data=files[rel])
    spec = CLASS_NAMES.get(str(members.get('xgs_scene_object_class')))
    if spec is None:
        return

    def file(ref: object) -> bytes | None:
        r = rel_of(ref) if isinstance(ref, str) and ref.lower().startswith('app:/') else None
        return None if r is None else files[r] if r in files else games.read6(r) if r in games.have6 else None

    am = members.get('animation_model')
    cas = file(am[1]) if isinstance(am, list) and len(am) > 1 else None
    mab = am[2] if isinstance(am, list) and len(am) > 2 else None
    mab = bytes.fromhex(mab[4:]) if isinstance(mab, str) and mab.startswith('raw:') else mab
    mab = mab if isinstance(mab, bytes) and mab[:4] == b'MAB\0' else None
    states = set().union(*cas_graft.states(cas).values()) if cas else set()
    events = {k for track in (mab_legacy.mab_events(mab) if mab else {}).values() for k, _t in track}
    want = list(spec.states) + [st for ev, sts in spec.when_event if ev in events for st in sts]
    want += [st for key, sts in spec.when_key if key in members for st in sts]
    missing = [f'state {n}' for n in want if n not in states]
    locators = {loc.name for _l, loc in mab_legacy.mab_locators(mab)} if mab else set()
    missing += [f'locator {n}' for n in spec.locators if n not in locators]
    rd = members.get('ragdoll')
    shkt = file(rd[0]) if isinstance(rd, list) and rd else None
    missing += [f'ragdoll body {n}' for n in class_bodies(spec, members, rel)
                if not shkt or not ragdoll_body(shkt, n)]
    variables = set(cas_graft.variable_names(cas)) if cas else set()
    missing += [f'CAS variable {n}' for n in spec.variables if n not in variables]
    bones = model_bones(file, am)
    missing += [f'bone {members.get(k)!r} ({k})' for k in spec.bone_keys if members.get(k) not in bones]
    if missing:
        raise ValueError(f'{rel}: class {members["xgs_scene_object_class"]} looks up {missing}, which its files lack')


def check_states(out: dsgo.Node, cas: bytes | None, rel: str) -> None:
    """ValueError when a STATE_KEYS entry of `out` names a state no player of `cas` has."""
    have = set().union(*cas_graft.states(cas).values()) if cas else set()
    for key in STATE_KEYS:
        try:
            names = node_path(out, key)
        except KeyError:
            continue
        values = names.items if isinstance(names, dsgo.Node) else []
        missing = [n for n in values if isinstance(n, str) and n not in have]
        if missing:
            raise ValueError(f'{rel}: {key} names states its CAS has not: {missing}')
    # WalkingEnemyBase.ClimbOver.animations: [[height, state], ...]. The climb (EDF+0x540C00, entered at 0x541701) first
    # puts the object on the obstacle's top (0x53F764 -> 0x6DB060 moves the character controller there) and then plays
    # the state; without it the object has been moved and nothing animates the climb.
    try:
        climbs = node_path(out, CLIMB_KEY)
    except KeyError:
        return
    if isinstance(climbs, dsgo.Node):
        missing = [c.items[1] for c in climbs.items if isinstance(c, dsgo.Node) and len(c.items) > 1
                   and isinstance(c.items[1], str) and c.items[1] not in have]
        if missing:
            raise ValueError(f'{rel}: {CLIMB_KEY} names states its CAS has not: {missing} (drop WalkingEnemyBase/ClimbOver)')


# Classes whose body is a voxel-destruction object (VoxelBody, this+0x5C0 of an AntHill): animation_model[3] builds it
# (EDF+0x6BDD1B allocates it only when that entry is a list; 0x6B8843 starts the member null) and the damage path
# dereferences it unchecked (EDF+0x4EB8D7 -> 0x6CAF22; the 2026-10-13 M115 crash on a 4.1 nest without the entry).
FRACTURE_CLASSES = ('AntHill',)
# The sub-list of the block: six (min, max) pairs of tuning and the debris models' names. The class reads all seven
# entries once the block has a sub-list (EDF+0x6BE2B7..0x6BEBBE, no per-entry length test).
FRACTURE_TUNING = 6


def fracture_block(rab_bytes: bytes, mdb_name: str, template: list) -> list:
    """animation_model[3] for an object whose model is `mdb_name` in `rab_bytes`: `template`'s grid and tuning around
    the model's own bounding box, no debris. `template` is another AntHill's block (E517_ANTHILL's)."""
    grid, _lo, _hi, tuning = template[:4]
    if len(grid) != 3 or len(tuning) != FRACTURE_TUNING + 1:
        raise ValueError(f'the template block is not [grid, min, max, [6 pairs, debris]]: {template!r}')
    by_name = {f.name.lower(): f for f in mdb.rab_read(rab_bytes).files}
    body = mdb.mdb_read(by_name[mdb_name.lower()].data)
    box = [mdb.rigid_extent(body, ax) for ax in range(3)]
    return [list(grid), [float(lo) for lo, _ in box], [float(hi) for _, hi in box],
            [list(p) for p in tuning[:FRACTURE_TUNING]] + [[]]]


def with_fracture(files: dict[str, bytes], model: list, template_model: list, root: str) -> list:
    """`model` (animation_model of 4.1's object: [models, cas, mab]) with the voxel block as its fourth entry."""
    if len(model) != 3:
        raise ValueError(f'{root}: animation_model has {len(model)} entries, not 4.1\'s 3: the block is added, not replaced')
    if len(template_model) < 4 or not isinstance(template_model[3], list):
        raise ValueError(f'{root}: the template has no voxel block (animation_model[3])')
    entry = model[0]
    block = fracture_block(files[rel_of(entry[0])], entry[1], template_model[3])
    return [*model, block]


def check_fracture(members: dict, files: dict[str, bytes], rel: str) -> None:
    """ValueError when `members` (an SGO's top level) is of a FRACTURE_CLASSES class and its animation_model[3] is
    not a block the class can build its body from: a list of [grid (3 positive ints), min (3), max (3, above min)]
    with, when it has a sub-list, six pairs and a debris list whose every name is a model of the object's archive."""
    if members.get('xgs_scene_object_class') not in FRACTURE_CLASSES:
        return
    am = members.get('animation_model')
    block = am[3] if isinstance(am, list) and len(am) > 3 else None
    if not isinstance(block, list) or len(block) < 3:
        raise ValueError(f'{rel}: no voxel block in animation_model[3]: the first hit dereferences a null body')
    grid, lo, hi = block[:3]
    ok = (isinstance(grid, list) and len(grid) == 3 and all(isinstance(g, (int, float)) and g >= 1 for g in grid)
          and isinstance(lo, list) and isinstance(hi, list) and len(lo) == len(hi) == 3
          and all(isinstance(v, (int, float)) for v in lo + hi) and all(a < b for a, b in zip(lo, hi)))
    if not ok:
        raise ValueError(f'{rel}: the voxel block\'s grid / box is malformed: {block[:3]!r}')
    if len(block) == 3:
        return
    tuning = block[3]
    pairs = tuning[:FRACTURE_TUNING] if isinstance(tuning, list) else []
    if (len(tuning) != FRACTURE_TUNING + 1 or not isinstance(tuning[-1], list)
            or any(not isinstance(p, list) or len(p) != 2 for p in pairs)):
        raise ValueError(f'{rel}: the voxel block\'s tuning is not six pairs and a debris list: {tuning!r}')
    names = {f.name.lower() for f in mdb.rab_read(files[rel_of(am[0][0])]).files}
    gone = [n for n in tuning[-1] if str(n).lower() not in names]
    if gone:
        raise ValueError(f'{rel}: the voxel block names debris models its archive has not: {gone}')


def mission_scripts(games: 'Games', edf6: bool) -> list[bytes]:
    """The mission scripts of EDF4.1 (every MISSION/<id>/*.BVM), or of EDF6's own missions (MISSION/EDF6 and EDF6_DLC:
    *.AC text, *.JSON), as bytes."""
    if edf6:
        want = {'EDF6', 'EDF6_DLC'}
        return [games.read6(k) for k in sorted(games.have6)
                if k.split('/')[0] == 'MISSION' and k.count('/') >= 2 and k.split('/')[1] in want
                and k.endswith(('.AC', '.JSON'))]
    return ([games.read4(k) for k in sorted(games.in4) if k.startswith('MISSION/') and k.endswith('.BVM')]
            + [s for _mount, _mid, s in dlc_mission_scripts(games)])


def dlc_mission_scripts(games: 'Games') -> list[tuple[str, str, bytes]]:
    """(mount, mission id, script) of every BVM script of the missions each installed DLC pack lists in its
    MISSION/MISSIONLIST.SGO (the pack's folders of missions it does not list are not played)."""
    out = []
    for mount, d in sorted(games.dlc.items()):
        listed = sgo.load(data=d.read('MISSION/MISSIONLIST.SGO'))
        ids = sorted({edf41dlc.MOUNT.match(s).group(2).split('/')[-1].upper() for s in strings(listed)
                      if edf41dlc.is_mounted(s) and edf41dlc.MOUNT.match(s).group(2).upper().startswith('MISSION/')})
        for mid in ids:
            for inner in sorted(k for k in d.files if k.startswith(f'MISSION/{mid}/') and k.endswith('.BVM')):
                out.append((mount, mid, d.read(inner)))
    return out


def script_dlc_sgos(script: bytes) -> set[str]:
    """The DLC objects (mp01:/...sgo, mp02:/...sgo) a BVM script names, as Mods paths (edf41dlc.mods_rel)."""
    texts = [m.group().decode('utf-16le') for m in re.finditer(rb'(?:[\x20-\x7e]\x00){4,}', script)]
    return {edf41dlc.mods_rel(p.strip()) for t in texts for p in t.split(';')
            if edf41dlc.is_mounted(p.strip()) and p.strip().lower().endswith('.sgo')}


def dlc_mission_roots(games: 'Games') -> dict[str, int]:
    """{root (EDF41MP01/GIANTANT04.SGO, the Mods path under OBJECT/): how many listed DLC missions name it}."""
    count: dict[str, set[tuple[str, str]]] = {}
    for mount, mid, script in dlc_mission_scripts(games):
        for rel in script_dlc_sgos(script):
            count.setdefault(rel.split('/', 1)[1], set()).add((mount, mid))
    return {root: len(ms) for root, ms in sorted(count.items())}


def script_sgos(script: bytes) -> set[str]:
    """The app:/...sgo paths a mission script names (Mods style): BVM strings are UTF-16, AC / JSON text is UTF-8."""
    texts = [script.decode('utf-8', 'ignore')]
    texts += [m.group().decode('utf-16le') for m in re.finditer(rb'(?:[\x20-\x7e]\x00){4,}', script)]
    return {rel_of(p) for t in texts for p in re.findall(r"(?i)app:/[^\"\s;,'()]+?\.sgo", t)}


def sgo_closure(roots: set[str], read: Callable[[str], bytes | None]) -> set[str]:
    """`roots` and every SGO they name, recursively, through the SGO that `read` gives (None: no such file)."""
    seen: set[str] = set()
    todo = sorted(roots)
    while todo:
        rel = todo.pop()
        if rel in seen:
            continue
        seen.add(rel)
        data = read(rel)
        if data is None:
            continue
        try:
            members = sgo.load(data=data)
        except Exception:   # noqa: BLE001 - a file this reader does not parse names nothing we can follow
            continue
        todo += [rel_of(s) for s in strings(members) if s.lower().startswith('app:/') and s.lower().endswith('.sgo')]
    return seen


def spawned_objects(games: 'Games') -> set[str]:
    """Every SGO the EDF4.1 missions' scripts spawn, as the game loads it: a path EDF6's archives serve is followed
    through EDF6's file (its children are what loads), any other through 4.1's."""
    def read(rel: str) -> bytes | None:
        return games.read6(rel) if rel in games.have6 else games.read4(rel) if rel in games.in4 else None
    return sgo_closure({r for s in mission_scripts(games, False) for r in script_sgos(s)}, read)


def stale_stock(stock: dict[str, dict[str, dict]], spawned: set[str], overridden: set[str],
                proven: set[str], only41: Callable[[str], bool] = lambda rel: False) -> list[str]:
    """The stock EDF6 SGOs (`stock`: stock_by_class) among `spawned` that this port neither replaces (`overridden`) nor
    can show to load, as 'rel: names [files]' / 'rel: lacks [keys]' / 'rel: no sibling to test': the class reads its
    keys by name and several dereference a miss unchecked, so a file lacking a key every OTHER stock SGO of its class
    has is a leftover its class cannot load (Transporter401_Formation, no se_preset_list: EDF6's own missions never
    spawn it, its sibling has the key). So is one naming a file the game cannot load that 4.1 has (`only41`:
    Games.lacks), whatever its keys: a model archive only 4.1 ships leaves the class a null model (Monster501_King,
    keys as its sibling's: EDF+0x1100303). `proven` (SGOs EDF6's own missions spawn, directly or through the files
    they name) are loaded by the game, so they pass: that is the only evidence for a class with a single member."""
    out: list[str] = []
    for cls, members in sorted(stock.items()):
        for rel, mine in sorted(members.items()):
            if rel not in spawned or rel in overridden or rel in proven:
                continue
            absent = sorted(r for r in {ref_rel(s) for s in strings(mine) if is_ref(s)} if only41(r))
            if absent:
                out.append(f'{rel}: class {cls} names {absent}, which only EDF4.1 has')
                continue
            others = [set(m) for r, m in members.items() if r != rel]
            if not others:
                out.append(f'{rel}: class {cls} has no other stock SGO to test against and no EDF6 mission spawns it')
                continue
            lacks = sorted(set.intersection(*others) - set(mine))
            if lacks:
                out.append(f'{rel}: class {cls} lacks {lacks}, which every other stock SGO of the class has')
    return out


def proven_stock(games: 'Games') -> set[str]:
    """The SGOs EDF6's own missions spawn (EDF6 and EDF6_DLC scripts), with the SGOs those name: loaded by the game."""
    return sgo_closure({r for s in mission_scripts(games, True) for r in script_sgos(s)},
                       lambda rel: games.read6(rel) if rel in games.have6 else None)


def as_dsgo(data: bytes) -> bytes:
    """The classic SGO `data` as a DSGO with the same values (numbers become doubles, raw blocks Blobs: dsgo_value)."""
    if data[:4] == b'DSGO':
        return data
    _version, members = sgo.read(data)
    root = dsgo.Node([])
    for k, v in members.items():
        root.set(k, dsgo_value(v))
    return dsgo.compact(dsgo.Document(root, []))


def check_class_format(dsgo_classes: set[str], rel: str, data: bytes) -> None:
    """ValueError when the SGO `data` is a classic SGO of a class whose every stock SGO is a DSGO: the class reads its
    object through the dictionary API (EDF+0xD7480 over the table at object+0xA8), which a classic SGO leaves empty;
    a constructor that does not guard it (Vehicle501_FortressRobo slot 6, 0x609E98: ai_attack_interval, then
    ai_attack_setting) faults on the null default table (MP004 2026-10-13, EDF+0xD74D9)."""
    cls = str(sgo.load(data=data).get('xgs_scene_object_class'))
    if data[:4] != b'DSGO' and cls in dsgo_classes:
        raise ValueError(f'{rel}: a classic SGO of class {cls}, whose every stock SGO is a DSGO')


def class_keys(stock: dict[str, dict[str, dict]], cls: str) -> set[str]:
    """The top-level keys every stock EDF6 SGO of class `cls` has. The classes read their keys by name and several
    dereference a miss unchecked (named lookup -1, then a load through it: Hector's weak_point, EDF+0x551E0; the
    AlienTrailer's se_list, EDF+0x30A4D7; the AntHill's voxel block, 0x4EB8D7): a key all of them have is a key the
    class may count on."""
    sets = [set(m) for m in stock.get(cls, {}).values()]
    return set.intersection(*sets) if sets else set()


def missing_class_keys(stock: dict[str, dict[str, dict]], members: dict) -> list[str]:
    return sorted(class_keys(stock, str(members.get('xgs_scene_object_class'))) - set(members))


def fill_class_keys(stock: dict[str, dict[str, dict]], read: Callable[[str], bytes], rel: str,
                    files: dict[str, bytes]) -> dict | None:
    """The keys of `files[rel]` (a 4.1 SGO under an EDF6 class, converted) that every stock SGO of its class has and
    it lacks, taken from the stock SGO of that class whose game_object_durability is nearest its own (ties: by
    name): {'template', 'keys'} for what was filled, None when nothing was missing. Only those keys: what 4.1's
    object has stays, and what the class does with the rest is what check_class_keys then finds already settled.
    `read` gives a stock SGO's bytes. A DSGO result (an alias's) is not filled: the alias carries its own keys, and
    check_class_keys still tests it. When the template is a DSGO (the classes EDF6 wrote in its own form: a key may
    be a named dictionary, which 4.1's SGO has no form for) the object becomes a DSGO with the same values (numbers
    as doubles, dsgo_value) and the template's keys added."""
    data = files[rel]
    if data[:4] == b'DSGO':
        return None
    version, members = sgo.read(data)
    need = missing_class_keys(stock, members)
    if not need:
        return None
    dur = sgo.plain(members.get('game_object_durability'))   # a Float (4 stored bytes) to a number
    near = lambda item: (abs(item[1].get('game_object_durability', 0.0) - dur) if isinstance(dur, (int, float)) else 0.0, item[0])
    name, theirs = min(stock[members['xgs_scene_object_class']].items(), key=near)
    t_data = read(name)
    if t_data[:4] == b'DSGO':
        root = dsgo.Node([])
        for k, v in members.items():
            root.set(k, dsgo_value(v))
        donor = dsgo.parse(t_data).root
        for k in need:
            root.set(k, copy.deepcopy(donor.get(k)))
        files[rel] = dsgo.compact(dsgo.Document(root, []))
        return {'template': name, 'keys': need, 'as': 'DSGO'}
    t_version, full = sgo.read(t_data)
    if t_version != version:
        raise ValueError(f'{rel}: {name} is SGO {t_version:#x}, not {version:#x}')
    for k in need:
        members[k] = full[k]
    files[rel] = sgo.write_depth_first(version, members)
    return {'template': name, 'keys': need}


def root_soldier_grip(games: 'Games', out: dict[str, bytes], rel: str, filled: dict | None) -> None:
    """Complete a ROOTS soldier with its private source weapon/model/IK contract."""
    if not filled or 'soldier_weapon_grab_adjust' not in filled['keys'] or out[rel][:4] != b'DSGO':
        raise ValueError(f'{rel}: soldier_weapon_grab_adjust not filled into a native-compatible soldier ({filled})')
    members = sgo.load(data=out[rel])
    md = model_mdb(files_reader(games, out), members['animation_model'])
    mode = spine_mode(md, members['human_direction_adjust'][1])
    if members['human_direction_adjust'][0] != mode:
        raise ValueError(f'{rel}: human_direction_adjust does not twist the source model about its up axis ({mode})')
    friend_weapon_contract(games, out, rel)


# Keys every stock SGO of the class has whose absence the class checks before any use (with where): an object may leave
# them out.
NULL_CHECKED_KEYS: dict[str, dict[str, str]] = {
    cls: {SOLDIER_CLIMB_KEY: 'human+0x1298 stays null and every reader tests it first (SOLDIER_CLIMB_STATES)'}
    for cls in ('AssultSoldier', 'HeavyArmor', 'PaleWing', 'Engineer')
}


def check_class_keys(stock: dict[str, dict[str, dict]], rel: str, data: bytes) -> None:
    """ValueError when the SGO `data` lacks a key every stock SGO of its class has (but NULL_CHECKED_KEYS')."""
    members = sgo.load(data=data)
    optional = NULL_CHECKED_KEYS.get(str(members.get('xgs_scene_object_class')), {})
    need = [k for k in missing_class_keys(stock, members) if k not in optional]
    if need:
        raise ValueError(f'{rel}: lacks {need}, which every EDF6 SGO of its class has')


# Objects whose animation_model has no MAB block (item 2 is 0) while every stock SGO of their class has one, with why that
# works: the class looks MAB locators up by name through a pointer a missing MAB leaves null (EDF+0x6BAE06), and the
# object names none.
MAB_LESS: dict[str, str] = {
    'TRANSPORTER401_FORMATION.SGO': 'boosts is empty: no booster locator is looked up (0x5E4830 -> 0x6BADD0)',
}


def has_mab(members: dict) -> bool:
    """True when animation_model[2] is a MAB block (a 'raw:' hex string in an SGO read, or bytes)."""
    am = members.get('animation_model')
    blk = am[2] if isinstance(am, list) and len(am) > 2 else None
    return (isinstance(blk, str) and blk.startswith('raw:4d414200')) or (isinstance(blk, bytes) and blk[:4] == b'MAB\0')


def check_model_mab(stock: dict[str, dict[str, dict]], rel: str, data: bytes) -> None:
    """ValueError when the SGO `data` has no MAB block in animation_model[2] and every other stock SGO of its class has
    one, unless MAB_LESS says why it works (Transporter401_Formation: its boosts named locators in a MAB it did not
    have, the null read at EDF+0x6BAE06, MP003 2026-10-13). DSGO results and classes without a stock sibling are
    not compared."""
    if data[:4] == b'DSGO':
        return
    members = sgo.load(data=data)
    siblings = [m for r, m in stock.get(str(members.get('xgs_scene_object_class')), {}).items() if r != rel]
    if siblings and all(has_mab(m) for m in siblings) and not has_mab(members) and rel.split('/')[-1] not in MAB_LESS:
        raise ValueError(f'{rel}: animation_model has no MAB block, which every other stock SGO of its class has '
                         '(the class looks locators up in it unchecked)')


def remove_key(node: dsgo.Node, key: str) -> None:
    """The member `key` of a DSGO dictionary taken out (the others keep their names)."""
    at = next((i for i, n in node.names.items() if n == key), None)
    if at is None:
        return
    del node.items[at]
    node.names = {(i - 1 if i > at else i): n for i, n in node.names.items() if i != at}


def own_model_archive(games: 'Games', files: dict[str, bytes], rab_rel: str, mdb_name: str, template_rab: str,
                      fragments: list[str]) -> bytes:
    """The object's own model archive: 4.1's (files[rab_rel], converted) with its model `mdb_name` and no other model,
    plus the debris models the template's damage map names (`fragments`) with the textures they use, taken from the
    template's own archive: the class loads those from the object's archive by name, and 4.1's has none."""
    rab = mdb.rab_read(files[rab_rel])
    rab.files = [f for f in rab.files if not f.name.lower().endswith('.mdb') or f.name.lower() == mdb_name.lower()]
    # 4.1's archive interleaves each model with its own textures; with the other models gone a model can sit before
    # textures it binds, which the engine then never binds (mdb.insert_member). Back into folder order, stably.
    rab.files.sort(key=lambda f: f.folder)
    add_fragments(games, rab, template_rab, fragments)
    return mdb.rab_write(rab)


def part_archive(rab41: bytes, models: tuple[str, ...]) -> mdb.Rab:
    """4.1's model archive (`rab41`, converted) cut down to the members `models` (any case) and the textures they bind:
    for each texture filename stem.ext the members stem.ext and stem.lod.ext (TEXTURE) and stem.ext (HD-TEXTURE), in
    folder order, so every texture comes ahead of the models (one after its model renders black: mdb.insert_member).
    ValueError for a model the archive has not."""
    rab = mdb.rab_read(rab41)
    by_name = {f.name.lower(): f for f in rab.files}
    chosen: list[mdb.RabFile] = []
    for name in models:
        f = by_name.get(name.lower())
        if f is None or not f.name.lower().endswith('.mdb'):
            raise ValueError(f'no model {name} in the archive')
        chosen.append(f)
    wanted: set[str] = set()
    for f in chosen:
        for t in mdb.mdb_read(f.data).textures:
            stem, ext = os.path.splitext(t.filename.lower())
            wanted |= {stem + ext, stem + '.lod' + ext}
    keep = {id(f) for f in chosen}
    rab.files = sorted((f for f in rab.files if id(f) in keep or
                        (not f.name.lower().endswith('.mdb') and f.name.lower() in wanted)), key=lambda f: f.folder)
    return rab


# body_archive's results by (archive, SHA-256 of 4.1's archive): every root naming it gets the same bytes
SHARED_MODELS: dict[tuple[str, str], bytes] = {}


def body_archive(games: 'Games', shared: str, rab41: bytes, template_rab: str, fragments: list[str]) -> bytes:
    """The archive `shared` (HECTOR_MODEL) every Hector variant names: 4.1's two bodies (HECTOR_BODIES, as 4.1's archive
    holds them: no weapon on them), the textures they bind (part_archive) and the template's debris models
    (add_fragments). Every variant gets the same bytes, so the roots' closures agree on the file (build's clash check),
    and one root built alone (--only) still finds its body there."""
    key = (shared, hashlib.sha256(rab41).hexdigest())
    if key not in SHARED_MODELS:
        rab = part_archive(rab41, HECTOR_BODIES)
        add_fragments(games, rab, template_rab, fragments)
        SHARED_MODELS[key] = mdb.rab_write(rab)
    return SHARED_MODELS[key]


def model_corner(rab_bytes: bytes, name: str) -> tuple[list[float], list[float]]:
    """The (min, max) corner of model `name` of an archive (every vertex in its bone's frame: mdb.rigid_extent)."""
    md = mdb.mdb_read(next(f for f in mdb.rab_read(rab_bytes).files if f.name.lower() == name.lower()).data)
    return ([mdb.rigid_extent(md, ax)[0] for ax in range(3)], [mdb.rigid_extent(md, ax)[1] for ax in range(3)])


def add_fragments(games: 'Games', rab: mdb.Rab, template_rab: str, fragments: list[str]) -> None:
    """The template's debris models (`fragments`, by name) into `rab` with the textures they use, from the template's
    own archive (own_model_archive, body_archive)."""
    donor = mdb.rab_read(games.read6(template_rab))
    have = {f.name.lower() for f in rab.files}
    members = {f.name.lower(): f for f in donor.files}
    for name in fragments:
        frag = members[name.lower()]
        wanted = [frag]
        for t in mdb.mdb_read(frag.data).textures:
            stem, ext = os.path.splitext(t.filename.lower())
            # the texture's own member, its low-resolution one (stem.lod.ext) and its HD one: whichever the archive holds
            wanted += [f for n, f in members.items() if n in (stem + ext, stem + '.lod' + ext)]
        for f in wanted:
            if f.name.lower() not in have:
                have.add(f.name.lower())
                mdb.insert_member(rab, f)


def missing_textures(rab_bytes: bytes, model: str) -> list[str]:
    """The textures of the archive's model member `model` that the loader would not bind: a texture member must be
    there by its filename or as stem.lod.ext, in the TEXTURE folder, **before the model** (mdb.insert_member's
    docstring; one after it renders black); the HD members are optional."""
    rab = mdb.rab_read(rab_bytes)
    at = next(i for i, f in enumerate(rab.files) if f.name.lower() == model.lower())
    names = {f.name.lower() for f in rab.files[:at] if f.folder == 0}
    out = []
    for t in mdb.mdb_read(rab.files[at].data).textures:
        stem, ext = os.path.splitext(t.filename.lower())
        if stem + ext not in names and stem + '.lod' + ext not in names:
            out.append(t.filename)
    return out


def alias_dsgo(games: 'Games', root: str, files: dict[str, bytes], a: Alias, t_data: bytes) -> None:
    """alias() for a template in EDF6's DSGO form: `files` gets the object's DSGO (the template's keys, 4.1's value
    for each key both have, then a's drops and overrides), its CAS grafted, its MAB with the locators the class looks up,
    its model archive (its own, or the shared body archive) and, with guns, the weapon objects (hector_weapons). See
    Alias for the fields; the 4.1 object's own keys the
    template has no use for (hector_*, resoruce, material_animation) do not come over: `material_animation` becomes
    the template's animation_model[4], the per-material table of the same blocks."""
    rel = 'OBJECT/' + root
    unsupported = [n for n, v in (('own_cas', a.own_cas), ('bones', a.bones), ('mab', a.mab), ('pad', a.pad)) if v]
    if unsupported:
        raise ValueError(f'{unsupported}: alias fields of the SGO path; the DSGO path does not apply them')
    _version, mine = sgo.read(files[rel])
    doc = dsgo.parse(t_data)
    out = doc.root
    t_am = out.get('animation_model')
    assert isinstance(t_am, dsgo.Node)
    keys = set(out.names.values())
    guns_of_template = copy.deepcopy(out.get('gun_control'))
    for k, v in mine.items():
        if k in keys:
            out.set(k, dsgo_value(v))
    for k in a.drop:     # a top-level key, or a path ('A/B': B taken out of A)
        head, _, last = k.rpartition('/')
        parent = node_path(out, head) if head else out
        if isinstance(parent, dsgo.Node):
            remove_key(parent, last)
    out.set('xgs_scene_object_class', a.cls)
    for path, value in a.override:
        set_path(out, path, dsgo_value(value))

    am = mine['animation_model']
    mrab, mdb_name = am[0][0][0], am[0][0][1]
    template_rab = rel_of(t_am.items[0].items[0])
    fragments = list(node_path(t_am, '3/3/6').items)
    rab41 = files[rel_of(mrab)]
    if a.shared_model:
        rab_rel = a.shared_model
        rab_bytes = body_archive(games, rab_rel, rab41, template_rab, fragments)
    else:
        rab_rel = 'OBJECT/' + root.rsplit('.', 1)[0] + '.MRAB'
        rab_bytes = own_model_archive(games, files, rel_of(mrab), mdb_name, template_rab, fragments)
    if not any(f.name == mdb_name for f in mdb.rab_read(rab_bytes).files):
        raise ValueError(f'{rab_rel}: no member {mdb_name}, which {rel} names')
    lo, hi = model_corner(rab_bytes, mdb_name)
    # each gun's muzzle: the barrel's end along +Z of the arm bone its object is placed on (the weapon model's frame is
    # the arm bone's: hector_weapons; every 4.1 weapon's root and rigid bones have the identity local)
    barrel = [weapon_barrel(rab41, gun.mdb) for gun in a.guns]
    for model in (mdb_name, *fragments):
        if missing_textures(rab_bytes, model):
            raise ValueError(f'{rab_rel}: {model} would render black: {missing_textures(rab_bytes, model)}')
    files[rab_rel] = rab_bytes

    locators = []
    if a.eye:
        locators.append(mab_legacy.Locator('目の基準位置', a.eye[0], 0, (*a.eye[1], 1.0), 1.0))
    for gun, z in zip(a.guns, barrel):
        locators.append(mab_legacy.Locator(gun.muzzle, gun.node, 2, (0.0, 0.0, z, 1.0), (0.1, 0.1, 5.0, 1.0),
                                           (0.0, 0.0, 0.0, 1.0)))
    mab = mab_legacy.mab_add_locators(mab_block(am[2]), locators)

    model = copy.deepcopy(t_am)
    model.items[0].items[0] = 'app:/Object/' + rab_rel.rsplit('/', 1)[-1].lower()
    model.items[0].items[1] = mdb_name
    model.items[1] = am[1]
    model.items[2] = dsgo.Blob(mab, 2)
    grid = model.items[3]
    grid.items[0] = dsgo.Node([24.0, 48.0, 12.0])
    grid.items[1] = dsgo.Node([lo[0] - 0.25, lo[1] - 1.0, lo[2] - 0.25])
    grid.items[2] = dsgo.Node([hi[0] + 0.25, hi[1] + 0.25, hi[2] + 0.25])
    # Berserker's base class enables material animation slots by number, unchecked (EDF+0x6dc830): 0 and 2 at spawn and on
    # a hit (0x348d1d, 0x33ef81 -> 0x6c0200), 1 and 3 elsewhere (BERSERKER_DEATH_SLOT). A list shorter than the template's
    # (4) hands it the memory past its end: a null player (M113) or whatever text follows (M131, "NT02"). The body's own
    # 4.1 glow serves every slot but the death one, which gets 4.1's death block; each keeps the template's mode. The
    # weapons' glow and death blocks are their own objects' (hector_weapons): nothing is merged or renamed here.
    if a.guns:
        glow, death = hector_blocks(mine['material_animation'], None, None, rel)
    else:
        glow = death = mine['material_animation'][0]
    slots = [dsgo.Node([dsgo.Blob(death if i == BERSERKER_DEATH_SLOT else glow, 2), c.items[1]])
             for i, c in enumerate(t_am.get('material_animation').items)]
    model.items[4] = dsgo.Node(slots)
    out.set('animation_model', model)

    if a.guns:
        entries = []
        for gun in a.guns:
            entry = copy.deepcopy(guns_of_template.items[gun.entry])
            set_path(entry, 'gun_battery/muzzle/shape', gun.muzzle)
            entries.append(entry)
        out.set('gun_control', dsgo.Node(entries))
        if not all(g.fire for g in a.guns):
            raise ValueError(f'{rel}: a gun without its HectorWeapon (what it fires and its object)')
        hector_fire(games, files, mine, out, a, barrel)
        hector_weapons(games, files, mine, out, a, rab41)

    cas = rel_of(am[1])
    template_cas = rel_of(t_am.items[1])
    graft_cas(games, a, files, cas, template_cas)
    check_states(out, files.get(cas), rel)
    files[rel] = dsgo.compact(dsgo.Document(out, doc.pool))
    check_materials(games, files, rel, {'material_animation': len(t_am.get('material_animation').items)})
    check_sounds(games, files[rel], rel)
    if a.prune:
        prune(files, rel)


def num(v: object) -> float:
    """A number of 4.1's SGO (int, float or sgo.Float) as a float."""
    return float(v.value) if isinstance(v, sgo.Float) else float(v)


def level_product(coef: float) -> dsgo.Blob:
    """The expression `coef * V11` (EDF6's damage: Berserker's bullets are `2.0 * V11`, 28 bytes: push constant,
    push variable 11, multiply, end)."""
    return dsgo.Blob(struct.pack('<IdIIII', 1, coef, 3, 11, 7, 0), 4)


def level_lerp(lo: float, hi: float, full_at: float) -> dsgo.Blob:
    """lerp(lo, hi, saturate(V11 / full_at)). EDF6's table at 0x6F370 supplies saturate (5) and lerp (6)."""
    body = struct.pack('<IdIdIdIII', 1, lo, 1, hi, 1, 1.0 / full_at, 3, 11, 7)
    body += struct.pack('<IIIII', 4, 0x80000005, 4, 0x80000006, 0)
    return dsgo.Blob(body, 4)


def level_affine(at_one: float, step: float) -> dsgo.Blob:
    """4.1's value at s=1, plus step for every additional level. EDF6 lerp itself does not clamp t."""
    return dsgo.Blob(struct.pack('<IdIdIIIII', 1, at_one - step, 1, at_one, 3, 11, 4, 0x80000006, 0), 4)


def hector_bullet(games: 'Games', w: HectorWeapon, hp_ratio: float, custom: list[float],
                  weapon_range: float, hit_se: str) -> dsgo.Node:
    """The bullet node of one Hector gun: the donor bullet (BULLET_DONORS) with 4.1's speed, lifetime, damage and
    blast. `custom` is the weapon SGO's bullet_custom_param. hit_se is the template's own: the donors' cue names are
    in sound banks the Hector does not load."""
    donor_file, path = BULLET_DONORS['solid' if w.bullet == 'none' else w.bullet]
    bullet = copy.deepcopy(node_path(dsgo.parse(games.read6('OBJECT/' + donor_file)).root, path))
    bullet.set('speed', w.speed or 1.0)
    bullet.set('alive_time', w.alive)
    bullet.set('hit_se', hit_se)
    damage = w.damage if w.damage is not None else custom[1]
    dmg = level_product(damage * hp_ratio)
    lo, hi = w.radius
    if w.bullet == 'rocket':
        # Grand Mother's difficulty array references node 116 of its own file. In Hector that slot is TurnSpeed[1].
        # EDF6 0x548F80 reads scalar damage on every difficulty; the port uses the Hector's own level curve.
        remove_key(bullet, '_base_damage')
        launcher = w.cls.endswith('_Launcher')
        if launcher:
            dmg = level_affine(damage * hp_ratio, (5.0 if w.cls == 'Hector301_Launcher' else 6.0) * hp_ratio)
            bullet.set('speed', level_affine(w.speed, 0.1))
            bullet.set('explosion_radius', level_affine(lo, 0.3))
        else:
            bullet.set('explosion_radius', lo)
        bullet.set('damage', dmg)
        size, hit_adjust, color = HECTOR_ROCKET_LOOK['launcher' if launcher else 'cannon']
        bullet.set('size', size)
        if hit_adjust is not None:
            bullet.set('hit_size_adjust', hit_adjust)
        bullet.set('color', dsgo.Node([float(x) for x in color]))
        params = bullet.get('custom_parameter')
        params.items[3] = 0.0                    # 4.1's fourth rocket parameter is 0 (the donor's 0.0005 accelerates)
    else:
        bullet.set('damage', dmg)
        bullet.set('size', HECTOR_BULLET_SIZE[w.cls])
        if w.bullet == 'plasma':
            bullet.set('speed', level_affine(w.speed, 0.0225))
            bullet.set('explosion_radius', level_lerp(lo, hi, (hi - lo) / 0.45))
            # EDF41 0x225822 writes 0.5 to +0x770, InitParam (+0x6D0 at 0x225B55) +0xA0.
            # EDF6's empty aiming node already defaults is_aim_adjust_gravity_factor to 1
            # (0x6D64CB, consumed at 0x6D2BEB). Keep that native adjustment, once.
            bullet.set('gravity_factor', 0.5)
            bullet.set('color', dsgo.Node([float(x) for x in HECTOR_PLASMA_COLOR]))
            # Both engines read the positional mode and trail lifetime. EDF6's optional density/grain lifetime
            # default to 0.5 / 16 (0x25B650), matching the fixed 4.1 settings (0x18D001 / 0x18C523).
            bullet.set('custom_parameter', dsgo.Node(custom))
        else:
            bullet.set('explosion_radius', 0.0)
            if w.bullet == 'solid':
                bullet.set('custom_parameter', dsgo.Node([float(x) for x in custom]))
                bullet.set('color', dsgo.Node([0.5, 0.5, 2.0, 1.0]))  # 301 0x2263A7, 401 0x228B62
    if w.bullet != 'plasma':
        # Native gun-battery range override (0x6D2100); the MG donor's V278 only has meaning in the donor file.
        bullet.set('custom_range', weapon_range)
    return bullet


def hector_fire(games: 'Games', files: dict[str, bytes], mine: dict, out: dsgo.Node, a: Alias, muzzles: list[float]) -> None:
    """gun_control's entries made to fire what 4.1's arms hold, and the AI's gun range their longest: each entry
    gets the bullet of its HectorWeapon, fire.count / interval / accuracy, and 4.1's time to the first shot as its
    charge (HECTOR_CHARGE; one frame for the weapons that fire at once). No battery effect (no effect_arc, no
    charge / fire effect) and no sound of the template's: the plugin gives it 4.1's look (HECTOR_FX) at the muzzle and 4.1's
    sounds (HECTOR_SE),
    `muzzles` (each gun's locator z on its arm bone).
    The weapon SGOs (in `files`: the closure holds them until prune) are checked against the table and give
    hector_weapon_range and bullet_custom_param. Damage is scaled to this object's HP / 4.1's HP. Node V11 in
    these files is game_object_level: EDF6 0x54E88F..0x54E8BE stores the adjusted level divided by 10 there,
    the same unit as s in EDF41.exe's weapon constructors."""
    arms = mine['hector_weapon']
    entries = out.get('gun_control').items
    hit_se = entries[0].get('gun_battery').get('bullet').get('hit_se')
    hp_ratio = float(out.get('game_object_durability')) / num(mine['game_object_durability'])
    reach = 0.0
    ranges: list[float] = []
    fx: list[list[float]] = []
    sounds: list[HectorSound] = []
    for gun, arm, entry, z in zip(a.guns, arms, entries, muzzles, strict=True):
        w = gun.fire
        if rel_of(arm[3]) != 'OBJECT/' + w.sgo:
            raise ValueError(f'{arm[0]} holds {arm[3]}, the table says {w.sgo}')
        weapon = sgo.load(data=files['OBJECT/' + w.sgo])
        if weapon['xgs_scene_object_class'] != w.cls:
            raise ValueError(f'{w.sgo}: class {weapon["xgs_scene_object_class"]}, not {w.cls}')
        custom = [num(x) for x in weapon.get('bullet_custom_param', [])]
        weapon_range = num(weapon.get('hector_weapon_range', 0.0))
        battery = entry.get('gun_battery')
        battery.set('bullet', hector_bullet(games, w, hp_ratio, custom, weapon_range, hit_se))
        set_path(battery, 'charge/time', HECTOR_CHARGE.get(w.cls, 1.0))
        kind, glow = HECTOR_FX[w.cls]
        remove_key(battery, 'effect_arc')
        remove_key(battery.get('charge'), 'effect')
        remove_key(battery.get('charge'), 'se')         # the template's beam sounds; the plugin plays 4.1's
        remove_key(battery.get('fire'), 'se')
        remove_key(battery.get('fire'), 'effect')
        sounds.append(HECTOR_SE[w.cls])
        if kind:
            flash = weapon['muzzle_flash_param']
            if weapon.get('muzzle_flash_class') != 'MuzzleFlash01' or len(flash) < 9 or len(flash[8]) != 4:
                raise ValueError(f'{w.sgo}: muzzle flash {weapon.get("muzzle_flash_class")} {flash}')
            rgb = [num(c) for c in flash[8][:3]]
            fx.append([float(kind), glow, float(z), *(c / max(rgb) for c in rgb), num(flash[4])])
        else:
            fx.append([0.0, 0.0, float(z), 0.0, 0.0, 0.0, 0.0])
        fire = battery.get('fire')
        fire.set('count', w.count)
        fire.set('interval', w.interval)
        if w.spread:
            fire.set('accuracy', w.spread)
        ranges.append(weapon_range)
        reach = max(reach, weapon_range)
    set_path(out, 'AiSettings/gun_attack/range', reach)
    # What Berserker's keys cannot say, for the plugin (src/edf41ai.cpp reads this key through the game's SGO accessors;
    # the class never looks it up): each arm's sounds ([fire, loops, charge, spin], HECTOR_SE; '' none), its own
    # range (4.1 starts only the arms that reach the target), whether the
    # two arms hold the same weapon class (4.1 then always fires both), 4.1's hector_ai_setting (back-off cycle), and each
    # arm's charge and fire look (HECTOR_FX).
    ai = [num(x) for x in mine['hector_ai_setting']]
    if len(ai) != 7:
        raise ValueError(f'hector_ai_setting has {len(ai)} numbers, not 7')
    out.set('edf41_hector', dsgo_value({'ranges': ranges, 'same_weapon': float(a.guns[0].fire.cls == a.guns[1].fire.cls),
                                        'ai': ai, 'fx': fx,
                                        'se': [[s.fire, float(s.loops), s.charge, s.spin] for s in sounds]}))
    played = sorted({n for s in sounds for n in (s.fire, s.charge, s.spin) if n})
    if played:
        table = [e for e in se41_table(games, tuple(played)) if e[0] in played]
        if [e[0] for e in table] != played:
            raise ValueError(f'4.1 SEPRESET: {[e[0] for e in table]}, not {played}')
        out.set('edf41_se', dsgo_value(table))


# The 4.1 Hector's weapons as the objects 4.1 makes of them (EDF41.exe, H; docs/re/edf41-hector-shield-re.md,
# docs/notes/edf41-hector-split-models.md): every arm weapon is an object of its own (Hector301_Cannon ... Hector401_Shield, the
# SGOs the Hector's hector_weapon names: [arm bone, attach bone, index, SGO]) on its arm bone, with its own model (4.1's
# Hector.mrab member Hector301cannon.mdb ...), its own ragdoll (0x22A740 -> 0x3327E0, owner = the Hector), its own CAS
# (401's: open / close / fire) and its own material_animation (the glow, looped from the start; the death block, played
# when the Hector dies: each weapon object plays its own, 0x2255D4 .. 0x22A289). The shield (factory 0x3CB310, ctor
# 0x22A080, vtable 0xA98C10) also tags every body of its ragdoll with property 2 = its team (0x3342B0): the bullet filter
# 0x169550 lets a bullet meet a tagged body only when the team table says it is hostile to the shield's (own and friendly
# fire passes), and the Hector's damage filter (vtable 0xA987E0 slot 10, 0x2210E0) refuses a hit whose sub-hit nearest the
# hit centre is a tagged body: it stops hostile bullets and takes nothing.
# The port: each weapon is an EventAnimationObject of the plugin's (src/edf41ai.cpp: class Hector41_Weapon; the shield
# Hector401_Shield) made from weapon_rel(w, 'SGO'), once per weapon kind whichever variants carry it: its model the
# weapon's own archive (its mdb and the textures it binds, weapon_rel(w, 'MRAB')), the still CAS HECTOR_WEAPON_CAS
# (EventAnimationObject's constructor plays main / default; the weapon's own clips are sampled into HECTOR_WEAPON_ANIM_KEY
# and posed by the plugin on the object's bones), 4.1's weapon ragdoll (EventAnimationObject builds one from the SGO; the
# plugin switches it off on every weapon but a live shield, whose bodies it moves to the Hector's layer and whose hits it
# refuses), and its own material_animation [[glow, 0], [death, 2]] (the load kinds of the template's glow and death
# slots). The Hector's SGO names them in HECTOR_WEAPONS_KEY {sgo: [arms_l's, arms_r's], shield: [gun_control entry of
# each shield arm]} and preloads them (`resource`). The plugin makes them when the Hector first updates and puts each on
# its arm bone every frame after the arms are aimed.
HECTOR_WEAPON_CLASS = 'Hector41_Weapon'
HECTOR_SHIELD_CLASS = 'Hector401_Shield'
HECTOR_WEAPONS_KEY = 'edf41_hector_weapons'
HECTOR_WEAPON_ANIM_KEY = 'edf41_weapon_anim'
HECTOR_WEAPON_CAS = 'OBJECT/EDF41_HECTOR_WEAPON_STILL.CAS'      # main / default, nothing moves
HECTOR_WEAPON_KINDS = (0, 2)       # material_animation load kinds of [glow, death] (the template's slots 0 and 3)
# 4.1's shield ragdoll: the bodies 4.1 tags (all of them), checked against the file (weapon_object)
HECTOR_SHIELD_BODIES = ('RagDollProxys.gun_arms', 'RagDollProxys.gun_shield')


def app_path(rel: str) -> str:
    """OBJECT/X.MRAB -> app:/Object/x.mrab (the form the port writes for its own files)."""
    folder, name = rel.split('/', 1)
    return f'app:/{folder.capitalize()}/{name.lower()}'


def weapon_rel(w: HectorWeapon, ext: str) -> str:
    """The port's object of 4.1 weapon `w` (OBJECT/EDF41_HECTOR301_CANNON.SGO, .MRAB): a path of its own (4.1's own path
    is the closure's copy of 4.1's file, which the next variant's closure takes)."""
    return f'OBJECT/EDF41_{w.sgo.rsplit(".", 1)[0]}.{ext}'


def weapon_barrel(rab41: bytes, name: str) -> float:
    """The barrel's end of 4.1's weapon model `name` (a member of 4.1's Hector archive `rab41`): its largest z."""
    md = mdb.mdb_read(next(f for f in mdb.rab_read(rab41).files if f.name.lower() == name.lower()).data)
    return mdb.rigid_extent(md, 2)[1]


def hector_weapons(games: 'Games', files: dict[str, bytes], mine: dict, out: dsgo.Node, a: Alias, rab41: bytes) -> None:
    """A Hector variant's weapons as objects (see above): the files of each weapon it carries (weapon_object), the
    variant's HECTOR_WEAPONS_KEY and its `resource` (every file of those objects, preloaded with the Hector). ValueError
    when 4.1's files are not what this was written for."""
    loop, death = hector_blocks(mine['material_animation'], None, None, 'the body')
    sgos: list[str] = []
    shield: list[float] = []
    resource: list[str] = []
    for i, gun in enumerate(a.guns):
        w = gun.fire
        if w.mdb.lower() != gun.mdb.lower():
            raise ValueError(f'{gun.node}: model {gun.mdb}, its weapon {w.sgo} has {w.mdb}')
        for path in weapon_object(games, files, w, rab41, loop, death):
            if path not in resource:
                resource.append(path)
        sgos.append(app_path(weapon_rel(w, 'SGO')))
        if w.cls == HECTOR_SHIELD_CLASS:
            shield.append(float(i))
    out.set(HECTOR_WEAPONS_KEY, dsgo_value({'sgo': sgos, 'shield': shield}))
    out.set('resource', dsgo_value(resource))


def eao_camera(games: 'Games') -> list:
    """game_object_camera_setting of EDF6's own EventAnimationObject SGOs (the doors: [[0, 2, 0], [0, 2, -3.5]]), the class
    the weapon objects are clones of. ValueError when EDF6 has none or they disagree (not what this was written for)."""
    values = [m.get('game_object_camera_setting') for m in games.stock_by_class().get('EventAnimationObject', {}).values()]
    if not values or any(v is None or v != values[0] for v in values):
        raise ValueError(f"EDF6's EventAnimationObject SGOs: game_object_camera_setting {values}, not one value")
    return values[0]


def weapon_object(games: 'Games', files: dict[str, bytes], w: HectorWeapon, rab41: bytes, loop: bytes,
                  death: bytes) -> list[str]:
    """The object of weapon `w` (see above): files[weapon_rel(w, 'SGO')] (classic SGO, made of 4.1's weapon SGO, which the
    closure holds in `files` until prune), weapon_rel(w, 'MRAB') (4.1's weapon model and its textures: part_archive),
    HECTOR_WEAPON_CAS and 4.1's weapon ragdoll. `loop` / `death`: the body's glow and death blocks (the weapon's are on
    their timelines). Returns the app:/ paths the object loads, its SGO first. The same bytes whichever variant makes them
    (build's clash check). ValueError when 4.1's files are not what this was written for."""
    import hk2014
    version, w41 = sgo.read(files['OBJECT/' + w.sgo])
    if w41.get('xgs_scene_object_class') != w.cls:
        raise ValueError(f'{w.sgo}: class {w41.get("xgs_scene_object_class")}, not {w.cls}')
    am = w41['animation_model']
    entry = model_entries(am[0])[0]          # [archive, model]; 4.1's second entry is the _light LOD no archive holds
    if entry[1].lower() != w.mdb.lower():
        raise ValueError(f'{w.sgo}: model {entry[1]}, the table says {w.mdb}')
    rab = part_archive(rab41, (entry[1],))
    name = next(f.name for f in rab.files if f.name.lower() == entry[1].lower())
    model = mdb.mdb_read(next(f for f in rab.files if f.name == name).data)
    mrab_rel = weapon_rel(w, 'MRAB')
    files[mrab_rel] = mdb.rab_write(rab)
    if missing_textures(files[mrab_rel], name):
        raise ValueError(f'{mrab_rel}: {name} would render black: {missing_textures(files[mrab_rel], name)}')
    rag = w41['ragdoll']
    shkt = rel_of(rag[0])
    files[shkt] = files.get(shkt) or convert(games, shkt)
    bodies = tuple(b.name for b in hk2014.rigid_bodies(hk2014.read(files[shkt])))
    if not bodies or (w.cls == HECTOR_SHIELD_CLASS and bodies != HECTOR_SHIELD_BODIES):
        raise ValueError(f'{shkt}: bodies {bodies}')
    for body in bodies:
        if not has_bone(model, body.split('.', 1)[-1]):
            raise ValueError(f'{shkt}: body {body} has no bone of that name in {name}')
    mats = [model.name_of(x.name) for x in model.materials]
    anims: list = []
    blocks = w41.get('material_animation', [])
    if blocks:      # 301's gatling: 4.1 animates nothing on it
        glow, end = hector_blocks(blocks, loop, death, w.sgo)
        for blob, kind in ((glow, HECTOR_WEAPON_KINDS[0]), (end, HECTOR_WEAPON_KINDS[1])):
            if blob is None:
                continue
            stray = [n for n, _c, _t in mtab_entries(blob) if mats.count(n) != 1]
            if stray:      # EDF6 binds an entry to the first material of its name (EDF+0x110D570): one each
                raise ValueError(f'{w.sgo}: its material animation names {stray}, its model has {mats}')
            anims.append([blob, kind])
    flat = convert(games, MOTHER401_FLAT_CAS)
    files[HECTOR_WEAPON_CAS] = cas_graft.hollow(cas_graft.alias_states(flat, {'main': [('default', 'close_state')]}))
    members: dict[str, object] = {
        'xgs_scene_object_class': HECTOR_SHIELD_CLASS if w.cls == HECTOR_SHIELD_CLASS else HECTOR_WEAPON_CLASS,
        'animation_model': [[[app_path(mrab_rel), name]], app_path(HECTOR_WEAPON_CAS), mab_block(am[2])],
        'ragdoll': rag,
        # EventAnimationObject's durability (GameObjectBase reads it): any above 0; the plugin makes it take no damage
        'game_object_durability': 1.0,
        # Required of every GameObject: its constructor (0x545670 -> 0x54DDF0) looks the key up in the object's SGO and
        # takes item 0 of what it finds; a classed SGO without it throws (0x54DEF1 -> 0x54E350), inside the plugin's
        # noexcept MakeWeapon: abort the moment a Hector first updates. EventAnimationObject's own value (eao_camera).
        'game_object_camera_setting': eao_camera(games),
    }
    if anims:
        members['material_animation'] = anims
    anim = weapon_anim(files, w, {model.name_of(b.name): list(b.local) for b in model.bones})
    if anim:
        members[HECTOR_WEAPON_ANIM_KEY] = anim
    files[weapon_rel(w, 'SGO')] = sgo.write_depth_first(version, members)
    return [app_path(weapon_rel(w, 'SGO')), app_path(mrab_rel), app_path(HECTOR_WEAPON_CAS), rag[0]]


# EDF6_Berserker_Large's material_animation slots (BerserkerBase, EDF.dll, enabled through 0x6DC830 / 0x6C0200(model,
# slot, mode)): 0 at spawn (0x348D1D, mode 2), 1 in 0's place (vtable slot 26 0x343C70: 0x6C04F0 stops 0, then 1 in mode
# 2) and in the death state (0x34B2DE, mode 1), 2 on every hit (0x33EF81), 3 once at death (vtable slot 48 0x33F4A0, after
# the explosion 0x2E5ED0: 0x33F76F, mode 1). The template's blobs agree: 0 and 1 its looping glow, 2 a 20-frame flash,
# 3 a 60-frame fade over every material. 4.1's Hector has two blocks: the looping glow (EDF41.exe 0x21F062, played in mode
# 2 from the start) and a 180-frame one played once when it dies (0x222A72, after its weapons' death calls); its weapons
# the same two (each weapon object plays its own: 0x2255D4 .. 0x22A289).
BERSERKER_DEATH_SLOT = 3


def mtab_entries(blob: bytes) -> list[tuple[str, int, int]]:
    """(material, track count, its tracks' offset from the blob's start) of each material an MTAB blob animates
    (EDF+0x1104350: the table at the offset at +0x18, 12-byte entries {track count, name, tracks}, both offsets relative
    to the entry; a track's {channels, name, channel table} and a channel's key offset are relative to themselves too,
    so a blob's body moves as one piece)."""
    n, base = struct.unpack_from('<i', blob, 0xc)[0], struct.unpack_from('<i', blob, 0x18)[0]
    out = []
    for i in range(n):
        at = base + 12 * i
        count, name, tracks = struct.unpack_from('<iii', blob, at)
        p = q = at + name
        while blob[q:q + 2] != bytes(2):
            q += 2
        out.append((blob[p:q].decode('utf-16-le'), count, at + tracks))
    return out


def hector_blocks(blocks: list, loop: bytes | None, death: bytes | None, what: str) -> tuple[bytes, bytes | None]:
    """(the looping glow, the death block or None) of a 4.1 Hector part's material_animation. The body's: block 0 loops,
    block 1 is played once (`loop` and `death` None). A weapon's: the block on the body's glow's timeline, and the one
    that is not looped and as long as the body's death block (301's cannon has a third, its own 120 frames, that 4.1
    plays while it fires: no Berserker slot does that)."""
    if loop is None:
        if len(blocks) != 2 or blocks[0][:4] != b'\1\0\0\0' or blocks[1][:4] != b'\0\0\0\0':
            raise ValueError(f'{what}: material_animation is not [looped glow, death] ({len(blocks)} blocks)')
        return blocks[0], blocks[1]
    glow = [b for b in blocks if b[:8] == loop[:8]]
    end = [b for b in blocks if death is not None and b[:8] == death[:8]]
    if len(glow) != 1 or len(end) > 1:
        raise ValueError(f'{what}: {len(glow)} glow / {len(end)} death blocks among {len(blocks)}')
    return glow[0], (end[0] if end else None)


# The 4.1 weapons' own CAS animations, for the plugin to play on the weapon object's own bones (src/hector_ai.h, "the
# weapons' own animations"; src/edf41ai.cpp WeaponPose): HECTOR_WEAPON_ANIM_KEY of the weapon's SGO, [kind, [bone], open,
# close, roll] with kind 1 open / close (401 cannon, launcher), 2 roll (401 gatling); a clip [frames, step, then per frame
# per bone tx ty tz qx qy qz qw] ([] when the kind has none). The bones are the weapon model's own, every one a clip moves
# but gun_arms (the skin root, which hangs on the arm bone as the object does). The other weapons have no such key.
HECTOR_ANIM_CLIPS = {1: ('open', 'close', None), 2: (None, None, 'fire')}
HECTOR_ANIM_KINDS = {'Hector401_Cannon': 1, 'Hector401_Launcher': 1, 'Hector401_Gatling': 2}


def mdb_bones(rab_bytes: bytes, mdb_name: str) -> dict[str, list[float]]:
    """{bone name: its local matrix} of model `mdb_name` in a model archive."""
    rab = mdb.rab_read(rab_bytes)
    md = mdb.mdb_read(next(f for f in rab.files if f.name.lower() == mdb_name.lower()).data)
    return {md.name_of(b.name): list(b.local) for b in md.bones}


def pose_matrix(p: list[float]) -> list[float]:
    """src/hector_ai.h PoseMatrix: translation + quaternion (x y z w) as the game's row-vector local matrix."""
    x, y, z, w = p[3:7]
    return [1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0.0,
            2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0.0,
            2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0.0,
            p[0], p[1], p[2], 1.0]


def weapon_cas(data: bytes) -> bytes:
    return data if data[:8] == b'CAS\0\x04\x02\0\0' else cas_graft.cl.cas_from_legacy(data)


def weapon_anim(files: dict[str, bytes], w: HectorWeapon, bones: dict[str, list[float]]) -> list:
    """HECTOR_WEAPON_ANIM_KEY's value for weapon `w` ([] for a weapon whose class plays none): its CAS (its 4.1 SGO's
    animation_model[1], in `files` until prune) sampled frame by frame on its model's bones (`bones`: name -> local).
    ValueError when a clip the weapon's class plays is missing or moves a bone the model has not, or when a moved bone's
    clip pose and the model disagree where 4.1's data says they agree (the launcher's model is posed open: its open clip
    ends on the model's locals, which checks the rotation convention)."""
    kind = HECTOR_ANIM_KINDS.get(w.cls, 0)
    if not kind:
        return []
    am = sgo.read(files['OBJECT/' + w.sgo])[1]['animation_model']
    cas_rel = rel_of(am[1])
    pose = cas_pose.CasPose(weapon_cas(files[cas_rel]))
    clips = {c.name: c for c in pose.clips}
    want = [n for n in HECTOR_ANIM_CLIPS[kind] if n]
    missing = [n for n in want if n not in clips]
    if missing:
        raise ValueError(f'{cas_rel}: no clip {missing}')
    moved: list[str] = []
    for n in want:
        for t in clips[n].tracks:
            if t.name.startswith('gun_') and t.name != 'gun_arms' and t.name not in moved:
                moved.append(t.name)
    absent = [n for n in moved if n not in bones]
    if absent:
        raise ValueError(f'{cas_rel}: the weapon model has no bone {absent}')
    out: list = [float(kind), moved]
    for name in HECTOR_ANIM_CLIPS[kind]:
        if not name:
            out.append([])
            continue
        clip = clips[name]
        _duration, step, frames = cas_pose.clip_info(pose, clip)
        tracks = {t.name: t for t in clip.tracks}
        values: list[float] = [float(frames), float(step)]
        for f in range(frames):
            for n in moved:
                t = tracks.get(n)
                local = bones[n]
                tr = list(pose.translation(t.translation, f)) if t and t.translation >= 0 else local[12:15]
                ro = list(cas_rotation(pose, t.rotation, f)) if t and t.rotation >= 0 else [0.0, 0.0, 0.0, 1.0]
                values += [float(v) for v in tr + ro]
        out.append(values)
    if w.cls == 'Hector401_Launcher':      # the model is the open pose
        last = out[2][2 + (int(out[2][0]) - 1) * len(moved) * 7:]
        for i, n in enumerate(moved):
            m = pose_matrix(last[i * 7:i * 7 + 7])
            if max(abs(p - q) for p, q in zip(m, bones[n])) > 2e-3:
                raise ValueError(f'{cas_rel}: {n} open pose {m} is not the model\'s {bones[n]}')
    return out


def cas_rotation(pose: 'cas_pose.CasPose', channel: int, frame: int) -> tuple[float, float, float, float]:
    """cas_pose.rotation, normalised (the stored keys are f32 xyzw)."""
    q = cas_pose.rotation(pose, channel, frame)
    n = sum(v * v for v in q) ** 0.5 or 1.0
    return tuple(v / n for v in q)


def mab_block(block: object) -> bytes:
    """4.1's animation_model[2], a MAB block, in EDF6's form."""
    if not isinstance(block, bytes) or block[:4] != b'MAB\0':
        raise ValueError('no MAB block in animation_model[2]')
    return block


def prune(files: dict[str, bytes], root_rel: str) -> None:
    """`files` left with only the files `root_rel` names, directly or through the SGOs it names (a closure taken over
    4.1's SGO holds objects the port does not use: Hector's weapon objects, their ragdolls)."""
    keep: set[str] = set()
    todo = [root_rel]
    while todo:
        rel = todo.pop()
        if rel in keep or rel not in files:
            continue
        keep.add(rel)
        if rel.endswith('.SGO'):
            todo += [rel_of(s) for s in strings(sgo.load(data=files[rel])) if s.lower().startswith('app:/')]
    for rel in [r for r in files if r not in keep]:
        del files[rel]


def graft_cas(games: 'Games', a: Alias, files: dict[str, bytes], cas: str | None, template_cas: str) -> None:
    """files[cas] with the players and variables of a's template CAS (a.players, a.variables) and of a's other donors
    (a.cas_donors) that it lacks (cas_graft.graft)."""
    if not cas or cas not in files:
        return
    for old, new in a.rename_players:
        files[cas] = cas_graft.rename_group(files[cas], old, new)
    for player, old, new in a.rename_states:
        files[cas] = cas_graft.rename_state(files[cas], player, old, new)
    if a.players or a.variables:
        files[cas] = cas_graft.graft(files[cas], games.read6(template_cas), list(a.players), a.variables)
    for donor, players, variables in a.cas_donors:
        files[cas] = cas_graft.graft(files[cas], games.read6(donor), list(players), variables)
    if a.state_aliases:
        aliases: dict[str, list[tuple[str, str]]] = {}
        for player, new, old in a.state_aliases:
            aliases.setdefault(player, []).append((new, old))
        files[cas] = cas_graft.alias_states(files[cas], aliases)
    for player, new, clip_name, template_state in a.clip_states:
        files[cas] = cas_graft.clip_state(files[cas], player, new, clip_name, template_state)


def has_bone(md: mdb.Mdb, name: str) -> bool:
    return any(md.name_of(b.name) == name for b in md.bones)


def reboned(rab: bytes, ops: tuple[tuple[str, str, str], ...]) -> bytes:
    """A model RAB with `ops` (Alias.bones) applied to every MDB in it. An op whose result the MDB already shows (a
    model another object's alias already reboned: UFO401 and the DLC's UFO401ACE share ufo401.mrab, and the closure
    hands the second the first's result) is not applied again; the archive is returned as it is when none applies."""
    archive = mdb.rab_read(rab)
    changed = False
    for f in archive.files:
        if not f.name.lower().endswith('.mdb'):
            continue
        md = mdb.mdb_read(f.data)
        done = 0
        for op, a, b in ops:
            if op == 'rename' and not has_bone(md, a) and has_bone(md, b):
                continue
            if op == 'insert' and has_bone(md, a):
                if md.name_of(md.bones[md.bones[mdb.bone_named(md, a)].parent].name) != b:
                    raise ValueError(f'{f.name}: bone {a} is there, but not under {b}')
                continue
            if op == 'rename':
                mdb.rename_bone(md, a, b)
            elif op == 'insert':
                mdb.insert_bone(md, a, b)
            else:
                raise ValueError(f'bone op {op}')
            done += 1
        if done:
            changed = True
            f.stored = mdb.cmpl_compress(mdb.mdb_write(md)) if f.stored[:4] == b'CMPL' else mdb.mdb_write(md)
    return mdb.rab_write(archive) if changed else rab


def remabbed(mab: object, names: tuple[tuple[str, str], ...]) -> bytes:
    """An SGO's MAB block with each bone name (a NUL-terminated UTF-16 string) changed in place."""
    if not isinstance(mab, bytes):
        raise ValueError('no MAB block in animation_model[2]')
    for old, new in names:
        at = mab.find(old.encode('utf-16le') + b'\0\0')
        if at < 0 or at % 2:
            raise ValueError(f'MAB has no bone name {old}')
        mab = sgo.replace_utf16(mab, at, old, new)
    return mab


def dlc_roots(games: Games) -> dict[str, int]:
    """DLC_ROOTS, once the DLC missions' scripts are shown to name exactly those (and DLC_EXCLUDED's) objects that many
    times (dlc_mission_roots): ValueError when a pack is not installed or the table is not what the scan finds."""
    missing = sorted(set(edf41dlc.PACKS) - set(games.dlc))
    if missing:
        raise ValueError(f'EDF4.1 DLC packs {missing} are not installed (<EDF4.1>/DLC/<hash>/dlc.cpk): their objects '
                         'would drop out of the registry')
    found = dlc_mission_roots(games)
    if set(found) - set(DLC_EXCLUDED) != set(DLC_ROOTS) or any(found[r] != n for r, n in DLC_ROOTS.items()):
        raise ValueError(f'DLC_ROOTS is not what the DLC missions name: {found}')
    return dict(DLC_ROOTS)



def vehicle_spawn_objects(objects: list[dict], files: dict[str, bytes]) -> None:
    """Give direct-spawn vehicles their final default setup without changing call-in objects.

    A mission placement reads mission_setup; a transport call-in supplies its own
    settings through vehicle_setup. Keep the source call-in SGO byte for byte and
    register a private placement copy. AI variants keep their authored mission setup.
    """
    for obj in objects:
        root = obj['object']
        if not str(obj.get('class', '')).startswith('Vehicle') or root.upper().endswith('_AI.SGO'):
            continue
        data = files[root]
        members = sgo.load(data=data)
        setup = members.get('vehicle_setup')
        if not isinstance(setup, list) or not setup:
            raise ValueError(f'{root}: direct vehicle spawn has no final vehicle_setup')
        private = 'OBJECT/EDF41_RANGE_' + root.rsplit('/', 1)[-1]
        if private in files:
            raise ValueError(f'{root}: private spawn path already exists: {private}')
        if data[:4] == b'DSGO':
            doc = dsgo.parse(data)
            doc.root.set('mission_setup', copy.deepcopy(doc.root.get('vehicle_setup')))
            out = dsgo.write(doc)
        else:
            version, values = sgo.read(data)
            values['mission_setup'] = copy.deepcopy(values['vehicle_setup'])
            out = sgo.write_depth_first(version, values)
        changed = sgo.load(data=out)
        if changed['mission_setup'] != setup:
            raise ValueError(f'{root}: private spawn lost final vehicle setup values')
        if {k: v for k, v in changed.items() if k != 'mission_setup'} != {
                k: v for k, v in members.items() if k != 'mission_setup'}:
            raise ValueError(f'{root}: private spawn changed another vehicle contract')
        files[private] = out
        obj['spawn_object'] = private
        obj['files'].append(private)


def build(edf41: str, edf6: str, only: tuple[str, ...] = ()) -> tuple[dict, dict[str, bytes]]:
    """The whole conversion; `only` (SGO names like 'HECTOR301CC.SGO') limits it to those roots."""
    games = Games(edf41, edf6)
    objects, skipped, files = [], [], {}
    shared: dict[str, str] = {}
    vehicle_modules = (edf41tank, edf41heli, edf41mech, edf41bike)
    vehicle_roots = {root for module in vehicle_modules for root in module.ROOTS}
    for module in vehicle_modules:
        for root in module.ROOTS:
            if only and root not in only:
                continue
            out = module.build(games, root)
            # The same format rule as every other object (below): a class EDF6 ships only as DSGO gets a DSGO.
            # V301 is built on Vehicle601_Tank (pylib/edf41tank.py), whose every stock SGO is one; the module
            # writes the classic form its 4.1 source is in.
            rel = 'OBJECT/' + root
            check_vehicle_sounds(games, out[rel], rel)   # reads the classic form the module wrote
            if str(sgo.load(data=out[rel]).get('xgs_scene_object_class')) in games.dsgo_only_classes():
                out[rel] = as_dsgo(out[rel])
            check_class_format(games.dsgo_only_classes(), rel, out[rel])
            clash = [r for r in out if r in files and files[r] != out[r]]
            if clash:
                raise ValueError(f'{root}: vehicle resources differ between variants: {clash}')
            files.update(out)
            objects.append({'object': 'OBJECT/' + root,
                            'class': sgo.load(data=out['OBJECT/' + root])['xgs_scene_object_class'],
                            'missions': ROOTS.get(root, 0), 'files': list(out),
                            'ported_model': 'EDF4.1 original model, animations and Havok collision'})
    for root, s in STAND_INS.items():
        if only and root not in only:
            continue
        rel = 'OBJECT/' + root
        data, need = stand_in(games, s)
        files[rel] = data
        for r in need:
            shared[r] = SHARED[r]
        objects.append({'object': rel, 'class': sgo.load(data=data).get('xgs_scene_object_class'),
                        'missions': ROOTS.get(root, 0), 'files': [rel] + need, 'stand_in': s.template})
    friends = {r.split('/', 1)[1] for r in edf41friends.LOOKS}
    if not only or set(only) & friends:
        # every one or none: the missions' scripts name these paths (tools/make_edf41_missions.py), so a soldier that
        # cannot be built stops the build instead of leaving those missions a friend short
        for root, uses in friend_roots(games).items():
            if only and root not in only:
                continue
            try:
                out = friend_look(games, root)
            except ValueError as e:
                raise ValueError(f'4.1 friend {root}: {e}') from e
            clash = [r for r in out if r in files and files[r] != out[r]]
            if clash:
                raise ValueError(f'4.1 friend {root}: files another object needs differently: {clash}')
            files.update(out)
            rel = edf41friends.look_rel('OBJECT/' + root)
            objects.append({'object': rel, 'class': edf41friends.LOOKS['OBJECT/' + root], 'missions': uses,
                            'files': [rel] + [r for r in out if r != rel], 'look_of': 'OBJECT/' + root})
    roots = dict(ROOTS)
    if not only or set(only) & (set(DLC_ROOTS) | set(DLC_EXCLUDED)):
        roots.update(dlc_roots(games))
        skipped += [{'object': 'OBJECT/' + r, 'reason': why} for r, why in DLC_EXCLUDED.items()
                    if not only or r in only]
    for root, uses in roots.items():
        rel = 'OBJECT/' + root
        if root in STAND_INS or root in vehicle_roots or (only and root not in only):
            continue
        if rel in games.have6 and root not in STOCK_OVERRIDES:
            skipped.append({'object': rel, 'reason': 'EDF6 has it'})
            continue
        need, why = closure(games, rel)
        out: dict[str, bytes] = {}
        for r in need:
            if why:
                break
            try:
                out[r] = files[r] if r in files else convert(games, r)
            except ValueError as e:
                why.append(f'{r}: {e}')
        if not why and root in ALIASES:
            try:
                alias(games, root, out, ALIASES[root])
                if root in NATIVE_FIXES:
                    NATIVE_FIXES[root](games, out)
                    check_sounds(games, out[rel], rel)
            except ValueError as e:
                why.append(f'alias {ALIASES[root].cls}: {e}')
        if not why and root in NATIVE_FIXES and root not in ALIASES:   # a native class without an alias (UfoRobo, the 401)
            try:
                NATIVE_FIXES[root](games, out)
            except ValueError as e:
                why.append(f'native class: {e}')
        if not why and root in PATCHES:
            version, members = sgo.read(out[rel])
            PATCHES[root](members)
            out[rel] = sgo.write_depth_first(version, members)
        if not why and root not in ALIASES:
            try:
                check_materials(games, out, rel, {})
                check_sounds(games, out[rel], rel)
            except ValueError as e:
                why.append(str(e))
        for part in [r for r in out if r not in files and r.split('/', 1)[1] in PART_ALIASES]:
            try:
                alias(games, part.split('/', 1)[1], out, PART_ALIASES[part.split('/', 1)[1]])
            except ValueError as e:
                why.append(f'alias {part}: {e}')
        for part in [r for r in out if r.split('/', 1)[1] in FORTRESS_PARTS] if not why else []:
            try:
                fortress_part(games, out, part.split('/', 1)[1], FORTRESS_PARTS[part.split('/', 1)[1]])
            except ValueError as e:
                why.append(f'fortress part {part}: {e}')
        filled = None
        if not why:
            try:   # the keys every stock SGO of the class has (class_keys): what an alias or patch left out is filled
                stock = games.stock_by_class()   # from the nearest one (only those keys), then all are required
                filled = fill_class_keys(stock, games.read6, rel, out)
                if out[rel][:4] != b'DSGO' and str(sgo.load(data=out[rel]).get('xgs_scene_object_class')) in games.dsgo_only_classes():
                    out[rel] = as_dsgo(out[rel])
                check_class_format(games.dsgo_only_classes(), rel, out[rel])
                if str(sgo.load(data=out[rel]).get('xgs_scene_object_class')) in FRIEND_OVERRIDE:
                    root_soldier_grip(games, out, rel, filled)   # the Omega team: 4.1's soldiers kept whole
                    drop_climb(games, out, rel)
                    soldier_gestures(games, out, rel)
                check_class_keys(stock, rel, out[rel])
                check_model_mab(stock, rel, out[rel])
                check_fracture(sgo.load(data=out[rel]), out, rel)
                check_class_names(games, out, rel)
            except ValueError as e:
                why.append(str(e))
        if why:
            skipped.append({'object': rel, 'reason': '; '.join(why)})
            continue
        clash = [r for r in out if r in files and files[r] != out[r]]
        if clash:   # two objects needing different bytes for one file (a CAS grafted for one class only)
            skipped.append({'object': rel, 'reason': 'files another object needs differently: ' + ', '.join(clash)})
            continue
        files.update(out)
        cls = sgo.load(data=out[rel]).get('xgs_scene_object_class')
        objects.append({'object': rel, 'class': cls, 'missions': uses, 'files': list(out),
                        **({'class_keys_from': filled} if filled else {}),
                        **({'replaces_stock': STOCK_OVERRIDES[root]} if root in STOCK_OVERRIDES else {})})
    completions = []
    for root, why in STOCK_COMPLETIONS.items():
        if only and root not in only:
            continue
        rel = 'OBJECT/' + root
        out = complete_stock(games, rel)
        clash = [r for r in out if r in files and files[r] != out[r]]
        if clash:
            raise ValueError(f'{rel}: files another object needs differently: {clash}')
        files.update(out)
        sources = stock_member_sources(games, rel, out)
        completions.append({'object': rel, 'class': sgo.load(data=games.read6(rel)).get('xgs_scene_object_class'),
                            'files': list(out), 'completes_stock': why, **({'members_from': sources} if sources else {})})
    if not only:   # every stock SGO the 4.1 missions spawn is one EDF6 loads, or replaced / completed above
        stale = stale_stock(games.stock_by_class(), spawned_objects(games),
                            {o['object'] for o in objects + completions}, proven_stock(games), games.lacks)
        stale = [s for s in stale if s.split(':')[0] not in STOCK_EXEMPT]
        if stale:
            raise ValueError('EDF6 archives serve SGOs the 4.1 missions spawn that its classes cannot load (add the '
                             'root to ROOTS / ALIASES with STOCK_OVERRIDES, or to STOCK_COMPLETIONS):\n  '
                             + '\n  '.join(stale))
    kill_counters(files)
    # Older installed missions and players' own scripts name the former isolated SGO paths. Keep byte-identical
    # aliases in the canonical object's closure, without a second registry row (which would duplicate object lists).
    registered = {o['object']: o for o in objects}
    for source, target in edf41dlc.STORY_DRAGONS.items():
        canonical = 'OBJECT/' + target
        if canonical not in registered:
            continue
        legacy = f'OBJECT/{edf41dlc.STORY_FOLDER}/{source}'
        if legacy in files and files[legacy] != files[canonical]:
            raise ValueError(f'{legacy}: compatibility SGO differs from {canonical}')
        files[legacy] = files[canonical]
        if legacy not in registered[canonical]['files']:
            registered[canonical]['files'].append(legacy)
    vehicle_spawn_objects(objects, files)
    hashes = {r: hashlib.sha256(b).hexdigest() for r, b in files.items()}
    for r, path in shared.items():
        with open(os.path.join(HERE, '..', *path.split('/')), 'rb') as f:
            hashes[r] = hashlib.sha256(f.read()).hexdigest()
    data = {'source': 'EDF4.1 Root.cpk and its DLC packs; tools/make_edf41_objects.py', 'objects': objects,
            'stock_completions': completions, 'skipped': skipped, 'files': dict(sorted(hashes.items())),
            'shared': shared}
    return data, files


def kill_counter(data: bytes) -> str | None:
    """The SGO's (classic or DSGO) game_object_kill_counter, or None."""
    if data[:4] == b'DSGO':
        root = dsgo.parse(data).root
        value = next((root.items[i] for i, n in root.names.items() if n == 'game_object_kill_counter'), None)
    else:
        value = sgo.read(data)[1].get('game_object_kill_counter')
    return None if value is None else str(value)


def kill_counters(files: dict[str, bytes]) -> None:
    """Every SGO here that counts its kills (game_object_kill_counter) counts into the port's own counter for it
    (pylib/edf41kills.py ported: 4.1's name, or EDF6's AntHillKillCount a nest's template brought in), not into an EDF6
    category or into a name EDF6's counters lack (counted nowhere: EDF+0xCF640 adds only to a variable
    APP:/ETC/Achievement.sgo has; docs/re/kill-counter-re.md). The user, 2026-10-18: each 4.1 unit a category of its own in
    the battle record. ValueError for a counter with no category (edf41kills.COUNTERS is missing one)."""
    for rel in sorted(files):
        if not rel.upper().endswith('.SGO'):
            continue
        data = files[rel]
        if data[:4] not in (b'DSGO', b'SGO\0'):
            continue
        name = kill_counter(data)
        if name is None:
            continue
        try:
            new = edf41kills.ported(name)
        except KeyError:
            raise ValueError(f'{rel}: kill counter {name} has no category of the port (pylib/edf41kills.py)') from None
        if new == name:
            continue
        if data[:4] == b'DSGO':
            doc = dsgo.parse(data)
            doc.root.set('game_object_kill_counter', new)
            files[rel] = dsgo.compact(doc)
        else:
            version, members = sgo.read(data)
            members['game_object_kill_counter'] = new
            files[rel] = sgo.write_depth_first(version, members)


def complete_stock(games: Games, rel: str) -> dict[str, bytes]:
    """The files the stock SGO `rel` (STOCK_COMPLETIONS) names that only 4.1 has (Games.lacks), converted. ValueError
    when it names none (nothing to complete), when one is an SGO (that would be an object of its own: a root), or when
    a model archive it names lacks the MDB it names there (the class would get the null model all the same)."""
    members = sgo.load(data=games.read6(rel))
    need = sorted(r for r in {ref_rel(s) for s in strings(members) if is_ref(s)} if games.lacks(r))
    if not need:
        raise ValueError(f'{rel}: names no file only 4.1 has; STOCK_COMPLETIONS has nothing to complete')
    if any(r.endswith('.SGO') for r in need):
        raise ValueError(f'{rel}: names SGOs only 4.1 has ({need}): port it as a root (STOCK_OVERRIDES)')
    out = {r: convert(games, r) for r in need}
    for rab, name in [(e[0], e[1]) for e in model_entries((members.get('animation_model') or [None])[0])
                      if len(e) > 1 and isinstance(e[0], str) and isinstance(e[1], str) and is_ref(e[0])]:
        r = ref_rel(rab)
        if r in out and not any(f.name.lower() == name.lower() for f in mdb.rab_read(out[r]).files):
            raise ValueError(f'{rel}: {r} has no {name}, which its animation_model names')
    return out


def stock_member_sources(games: Games, rel: str, out: dict[str, bytes]) -> dict[str, dict[str, list]]:
    """{archive of `out`: {sha256: [EDF6 archive, RAB path, member index, member name]}}: the members of the archives a
    completion ships (`out`, for the stock SGO `rel`) whose stored bytes a model archive of EDF6's own SGOs of its class
    holds (the King: Monster501's MONSTER501.MRAB). The install reads those from the player's game instead (rabpool
    manifest rows with a source; tools/edf41_objects.py checks each by its SHA-256)."""
    cls = sgo.load(data=games.read6(rel)).get('xgs_scene_object_class')
    donors = sorted({ref_rel(e[0]) for members in games.stock_by_class().get(str(cls), {}).values()
                     for e in model_entries((members.get('animation_model') or [None])[0])
                     if e and isinstance(e[0], str) and is_ref(e[0])} & games.have6)
    found: dict[str, list] = {}
    for donor in (d for d in donors if rabpool.is_archive(d)):
        archive = os.path.basename(games.in6[donor].cpk.path)
        for i, f in enumerate(mdb.rab_read(games.read6(donor)).files):
            found.setdefault(hashlib.sha256(f.stored).hexdigest(), [archive, donor, i, f.name])
    sources: dict[str, dict[str, list]] = {}
    for r, data in out.items():
        if rabpool.is_archive(r):
            mine = {s: found[s] for s in (hashlib.sha256(f.stored).hexdigest() for f in mdb.rab_read(data).files) if s in found}
            if mine:
                sources[r] = dict(sorted(mine.items()))
    return sources


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    edf6 = gamedir.find_or_dev()
    ap.add_argument('--edf41', default=gamedir.find_other(gamedir.EDF41, near=edf6))
    ap.add_argument('--edf6', default=edf6)
    ap.add_argument('--out', help='write objects/ and objects.json under this folder instead of edf41port/')
    ap.add_argument('--only', action='append', default=[], metavar='SGO',
                    help='build only this root (HECTOR301CC.SGO; repeatable)')
    a = ap.parse_args()
    if not a.edf41:
        ap.error('EDF4.1 not found: set EDF41_DIR or pass --edf41')
    data, files = build(a.edf41, a.edf6, tuple(r.upper() for r in a.only))
    out_json, out_files = (os.path.join(a.out, 'objects.json'), os.path.join(a.out, 'objects')) if a.out else (OUT, FILES)
    shutil.rmtree(out_files, ignore_errors=True)
    sources = {r: s for c in data['stock_completions'] for r, s in c.get('members_from', {}).items()}
    for rel, b in rabpool.pack(files, sources).items():   # archives as manifests over shared members (pylib/rabpool.py)
        path = os.path.join(out_files, *rel.split('/'))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'wb') as f:
            f.write(b)
    os.makedirs(os.path.dirname(out_json), exist_ok=True)
    with open(out_json, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(data, f, ensure_ascii=False, indent=1)
        f.write('\n')
    size = sum(len(b) for b in files.values())
    print(f'{out_json}: {len(data["objects"])} objects, {len(files)} files ({size / 1e6:.1f} MB), {len(data["skipped"])} skipped')
    for s in data['skipped']:
        print('  skipped', s['object'], s['reason'][:200])
    return 0


if __name__ == '__main__':
    sys.exit(main())
