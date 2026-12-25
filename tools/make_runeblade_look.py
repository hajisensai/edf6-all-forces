"""The Rune Blade's (ZwRuneBlade, type 5) look and motions (docs/re/newclass/runeblade-look-plan.md).

  MODEL      the battle / menu model's source: None while the Ranger's stands in (make_zw_classes.ASSETS 'placeholder';
             no fitting model found, the plan's §1 lists what was searched and the pipeline still missing)
  CAS        the class's own CAS, generated: the Ranger's EDF6ArmySoldier.cas with the Fencer's (EDF6HeavyArmor.cas)
             melee posture and melee states grafted in, their clips with their real tracks (build_cas)
  MOTIONS    each of the class's actions (docs/plans/plan-2026-11-28-zero-worldline-gear.md §2: the combo, the lance's dash, the
             returning blades, the hammer, the draw, the circle-step) -> the CAS states it plays, the player (anmgroup)
             they are in (docs/re/newclass/motion.md §4.1: the melee weapons have no hit code of their own, the MAB's
             events 「武器 発射 / キャンセル」 on their clips drive them, so the motion is the stock state that carries them)
  FX         the shared effect objects each action shows (tools/make_runeblade_fx.py VARIANTS)

    build_cas(read) -> bytes          the class's CAS (read: (folder, name) -> bytes, the game's Root.cpk)
    body_mab(ranger_mab, read) -> bytes   a Ranger body MAB with the event tracks of the grafted clips added
    battle_sgo(sgo, read) -> bytes    a Ranger-based body SGO (DSGO) pointed at CAS_APP, its MAB body_mab'd
    files() -> [path under Mods]      what build(game) writes
    missing_motions(read) -> [(action, player, state)]   every named state the built CAS lacks; [] when all are there
    python tools/make_runeblade_look.py                  prints the table against the local game

Why a CAS of its own (motion.md §4.1): the factory is AssultSoldier-based (src/soldier_factory.h), so the body plays
EDF6ArmySoldier.cas; the stock Fencer weapon classes the melee rows copy (tools/zw_weapons.py: ImpactHammer /
Weapon_Swing / PileBanker) resolve their states by name on the soldier's players (0x11664F0, linear search, -1 when
absent: nothing plays and no event fires) and the soldier's own locomotion asks for '<BaseAnimation>_<action>', 'base_*'
for every Fencer weapon. Every one of those states is in the Fencer's CAS only. The weapon-set state machine that plays
them (0x5A2310) and the event handler (0x590880) are SoldierBase's: with the states in the body's CAS and the clips'
events in its MAB, the stock weapons work on the AssultSoldier body unchanged, on every machine (each loads the same
files; damage stays with the stock bullets, settled where they are fired).
"""
from __future__ import annotations

import os
import re
import struct
import sys
from dataclasses import dataclass

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import make_runeblade_fx as fx  # noqa: E402

MODEL = None   # no model of its own yet: runeblade-look-plan.md §1

RANGER_CAS = ('OBJECT', 'EDF6ARMYSOLDIER.CAS')    # the body's CAS (AssultSoldier)
FENCER_CAS = ('OBJECT', 'EDF6HEAVYARMOR.CAS')     # the melee posture and states (HeavyArmor's)
RANGER_CAS_APP = 'app:/Object/EDF6ArmySoldier.cas'
CAS_OUT = 'OBJECT/ZW_RUNEBLADE.CAS'
CAS_APP = 'app:/Object/ZW_RuneBlade.cas'
FENCER_TYPE = 3    # CONFIG.SGO SoldierInit[3]: the Fencer (its battle SGOs' MAB carries the melee clips' events)

# What is grafted: (the body's player, the Fencer's player, which of its states, their names on the body).
# main: the Fencer posture 'base_*' (every Fencer weapon's BaseAnimation) and the right hand's melee states. The Fencer
# resolves those as name + its weapon slot's suffix ('_r', soldier_weapon_slot item [3], 0x592FA0 -> weapon set +0x30 ->
# weapon +0x1420); the Ranger body's one slot has no suffix (item [3] 0.0), so they go in without it.
MELEE_R = re.compile(r'(hammer|pile|sword)_.*_r$')
# weapon: the right weapon set's aim / change / reload / charge states of the hammer and spear families (the weapons'
# AimAnimation / ChangeAnimation / ReloadAnimation and ImpactHammer's charge), into the Ranger's one weapon player.
WEAPON_STATES = ('aim_hammer', 'aim_pile', 'hammer_change1_down', 'hammer_change1_up', 'hammer_charge', 'hammer_reload1',
                 'hammer_reload1_finish', 'pile_change1_down', 'pile_change1_up', 'pile_recoilS2', 'pile_reload1',
                 'pile_reload1_finish')


def _main_seed(n: str) -> bool:
    return n.startswith('base_') or bool(MELEE_R.match(n))


def _main_name(n: str) -> str:
    return n[:-2] if MELEE_R.match(n) else n


PLAN = (('main', 'main', _main_seed, _main_name),
        ('weapon', 'weapon_r', lambda n: n in WEAPON_STATES, lambda n: n))
# The Ranger code's own '<base>_*' requests the Fencer posture has no state for (AssultSoldier's sprint): the Ranger's.
ALIASES = {'main': [('base_dash', 'assault_dash'), ('base_dash_end', 'assault_dash_end')]}
# The Fencer's CAS bones (look-at / IK data commands 30 / 31) as the Ranger's: its two shoulder lamps are the Ranger's
# one; a command naming a bone the Ranger has no counterpart of (arm_ik_*, backWeaponJoint_*) is dropped, the arm then
# follows its clip's own tracks.
BONE_AS = {'light_l': 'light', 'light_target_l': 'light', 'light_r': 'light', 'light_target_r': 'light_target'}
BONE_AS['light_target_l'] = 'light_target'
# MAB events of the grafted clips the AssultSoldier body has no handler for: ブースター is HeavyArmor's own (its dash
# thrust), registered by none of SoldierBase's (0x58D86C 武器 / 0x58D9B8 補助装備使用 / 0x58DB3E アクションキャンセル).
DROP_EVENTS = {'ブースター'}


@dataclass(frozen=True)
class Motion:
    action: str                 # plan §2's name
    player: str                 # the CAS anmgroup
    states: tuple[str, ...]     # in the order the action plays them
    fx: tuple[str, ...]         # make_runeblade_fx.VARIANTS it shows
    note: str


# The states as the stock weapons the melee rows copy resolve them (their custom_parameter / Animation members, read from
# Root.cpk 2026-11-28: hWeapon002 Force Blade ImpactHammer hammer_charge -> hammer_swing / hammer_turnImpact, hWeapon007
# Vulcan Hammer hammer_swingK / hammer_turnImpact, hWeapon008 Dynamo Blade + hammer_knockH, hPileBanker01 Weapon_Swing
# pile_swing1 / pile_swingH1; every one BaseAnimation 'base', AimAnimation aim_hammer / aim_pile).
MOTIONS: tuple[Motion, ...] = (
    Motion('M1 破晓 三段连斩', 'main', ('hammer_swing', 'hammer_swingUp', 'hammer_turnSwing'), ('TRAIL', 'HIT'),
           '横斩→上挑→回旋斩；ImpactHammer 档位动画，「キャンセル」开连段窗口'),
    Motion('M1 破晓 空中急坠下劈', 'main', ('hammer_jumpKnock',), ('TRAIL', 'HIT', 'BURST'), '空中档的下砸状态'),
    Motion('M2 天穹 蓄力突刺', 'main', ('pile_swing1', 'pile_swingH1', 'pile_dashH1', 'pile_dashH2'), ('TRAIL', 'BURST'),
           'Weapon_Swing 条目 pile_swing1 / pile_swingH1（hPileBanker01）；冲刺状态 pile_dashH1 / H2 一并移植'),
    Motion('M3 群星 双刃乱舞', 'main', ('hammer_turnSwing', 'hammer_turnImpact'), ('TRAIL', 'HIT'),
           '近身旋斩；掷出光环的回旋弹种另做（plan §3 缺口）'),
    Motion('M4 坠星 地面横扫', 'main', ('hammer_swing', 'hammer_KnockRoller'), ('TRAIL', 'HIT'), '横扫击退'),
    Motion('M4 坠星 空中下砸', 'main', ('hammer_jumpKnock', 'hammer_knockH'), ('BURST',), '耗尽以太槽，落地大光阵'),
    Motion('M5 残光 架势', 'weapon', ('hammer_charge', 'aim_hammer'), ('BACK',),
           '按住架势：ImpactHammer 蓄力分级（帧阈值→动画→爆炸弹，Dynamo Blade 的做法）'),
    Motion('M5 残光 拔刀', 'main', ('hammer_swingK', 'hammer_turnImpact'), ('TRAIL', 'HIT'), '满蓄横斩'),
    Motion('踏阵 起跳', 'main', ('base_jump_start', 'base_jump_up', 'base_jump_up_f'), ('FOOT',),
           '原版跳跃状态按 BaseAnimation 取 base_jump_*；每次踏阵脚下出 FOOT'),
    Motion('踏阵 高跳 / 连踏', 'main', ('base_high_jump_start', 'base_high_jump_up', 'base_high_jump_up_f'), ('FOOT',),
           '剑兵推进跳状态（插件按名播放时用）'),
    Motion('踏阵 滑翔下落 / 落地', 'main', ('base_jump_fall', 'base_jump_land'), ('BACK',), '飞行中背后 BACK'),
    Motion('近战 持武器移动', 'main', ('base_stand', 'base_walk_f', 'base_run_f', 'base_dash'), (), '剑兵姿态的站立 / 走 / 跑'),
    Motion('近战 换武器 / 装填', 'weapon', ('hammer_change1_up', 'hammer_change1_down', 'hammer_reload1',
                                      'pile_change1_up', 'pile_reload1'), (), '武器的 ChangeAnimation / ReloadAnimation'),
    Motion('R1/R2 持枪射击', 'weapon', ('aim', 'assault_recoil1', 'assault_reload1'), ('HIT',),
           '远程槽沿用突击兵持枪（原 CAS 的状态原样保留）'),
)


# ------------------------------------------------------------------------------------------ the CAS graft

def _cas():  # noqa: ANN202 - the pylib modules, imported on use (the table above needs none)
    import cas_graft as cg
    import cas_legacy as cl
    return cg, cl


def _groups(cg, b: bytes, lay) -> dict[str, tuple[int, list]]:  # noqa: ANN001
    return {cg._name(b, at): (at, ms) for at, ms in lay.tree.anmgroups}


def _anmdatas(m) -> list:  # noqa: ANN001 - cas_legacy.McAnm
    return [m.first, *m.more]


def _datagroups(m) -> list:  # noqa: ANN001
    return [x.group for x in _anmdatas(m) if x.group is not None] + [g for g in m.groups if g is not None]


def _closure(cg, b: bytes, d_ms: list, d_names: list[str], seed, rename, t_names: list[str]) -> tuple[list[int], dict[int, str]]:  # noqa: ANN001,E501
    """(the donor states to graft, in the donor's order; {donor index: target state name} for the ones a grafted state
    goes on to (an anmdata's +0: a state index in the same player) that the target has already, by name)."""
    want = [i for i, n in enumerate(d_names) if seed(n)]
    have: dict[int, str] = {}
    todo = list(want)
    while todo:
        i = todo.pop()
        for x in _anmdatas(d_ms[i]):
            j, = struct.unpack_from('<i', b, x.at)
            if j < 0 or j in want or j in have:
                continue
            if j >= len(d_names):
                raise ValueError(f'state {d_names[i]} goes on to state {j}: outside its player')
            if rename(d_names[j]) in t_names:
                have[j] = rename(d_names[j])
            else:
                want.append(j)
                todo.append(j)
    return sorted(want), have


def graft_states(target: bytes, donor: bytes, plan=PLAN, bone_as: dict[str, str] | None = None) -> tuple[bytes, list[str]]:  # noqa: ANN001,E501
    """`target` (EDF6 CAS 0x204) with states of `donor`'s added to its players, their clips with their own tracks:
    (the CAS, the new clips' names in clip order). plan: [(target player, donor player, seed(state) -> bool,
    rename(state) -> name)]; a grafted state takes the states it goes on to along (unless the target has one of that
    name: it goes on to that one).

    What a state brings (cas_legacy's struct tree; cas_graft's module docstring): the mcanm (renamed), its anmdatas
    (+0 the next state's index: renumbered in the target player), their datagroups and data commands, the tcontrols the
    commands and the mcanm name (including indirect play via v_anim_track; one of the target's own of the same
    name and clips instead, the shared common_* / noWeapon_* ones), and every CANM clip those tcontrols play that the
    target has no clip of that name of: the clip, its tracks (each bone by name onto the target's CANM bone table; a
    bone the target lacks: its track dropped) and their channels with their key blocks (quaternion keys 16-aligned).
    Data commands 30 / 31 (look-at / two-bone IK) name CAS bones (type 1 arguments): mapped by name through `bone_as`,
    a command with a bone neither table has is dropped. Every other data argument is a variable (vcontrol) index or a
    constant: the donor's variables must be a prefix of the target's (they are: HeavyArmor's 22 are ArmySoldier's first
    22), so they stay."""
    cg, cl = _cas()
    bone_as = BONE_AS if bone_as is None else bone_as
    lt, ld = cl.cas_layout(target), cl.cas_layout(donor)
    if lt.version != cl.CAS_6 or ld.version != cl.CAS_6:
        raise ValueError('graft_states takes EDF6 CAS 0x204 files')
    tv = [cg._name(target, v) for v in lt.tree.vcontrols]
    dv = [cg._name(donor, v) for v in ld.tree.vcontrols]
    if tv[:len(dv)] != dv:
        raise ValueError('the donor\'s variables are not the first of the target\'s: their indices would need renumbering')
    base = len(target)
    b = bytearray(target + donor)
    sd = cg._shift_layout(ld, base)
    synth_at = len(b)
    synth = bytearray()
    synth_fields: list[int] = []
    tg, dg = _groups(cg, target, lt), _groups(cg, bytes(b), sd)
    t_cas_bones = [cg._name(target, x) for x in lt.tree.bones]
    d_cas_bones = [cg._name(donor, x) for x in ld.tree.bones]

    def cas_bone(i: int) -> int | None:
        n = d_cas_bones[i]
        n = bone_as.get(n, n)
        return t_cas_bones.index(n) if n in t_cas_bones else None

    extra: dict[int, list] = {}            # target player -> its new mcanms
    next_state: dict[int, dict[int, int]] = {}    # donor anmdata (address in b) -> {donor state index: target index}
    rewrite: dict[int, list[tuple[int, int]]] = {}   # donor data command -> [(argument field, new bone index)]
    counts: dict[int, int] = {}            # donor datagroup -> its kept commands' count
    tc_commands: set[int] = set()  # data commands with a literal tcontrol at +0x10, before relocation
    used_tc: list[int] = []
    for t_player, d_player, seed, rename in plan:
        t_at, t_ms = tg[t_player]
        _d_at, d_ms = dg[d_player]
        t_names = [cg._name(target, m.at) for m in t_ms]
        d_names = [cg._name(bytes(b), m.at) for m in d_ms]
        want, have = _closure(cg, bytes(b), d_ms, d_names, seed, rename, t_names)
        index = {j: t_names.index(n) for j, n in have.items()}
        for k, i in enumerate(want):
            index[i] = len(t_ms) + k
        new_names = [rename(d_names[i]) for i in want]
        clash = sorted(set(new_names) & set(t_names)) + sorted({n for n in new_names if new_names.count(n) > 1})
        if clash:
            raise ValueError(f'player {t_player} has states {clash} already')
        out = []
        for i, name in zip(want, new_names):
            m = d_ms[i]
            groups = []
            for g in _datagroups(m):
                kept, seen = [], set()
                for d in g.data:
                    op, dst_type, dst, src_type, tc, kind = struct.unpack_from('<6I', b, d)
                    # +0x0C tags +0x10: 0 literal, 1 variable. Stand and fall first assign a
                    # tcontrol to v_anim_track (op 24), then play that variable (op 0). Moving
                    # the variable index instead leaves the body with no valid idle animation.
                    play = op in (0, 4) and kind == 2 or op == 1
                    if op == 24 and dst_type == 1 and dst >= len(dv):
                        raise ValueError(f'{d_names[i]}: unknown assignment variable {dst}')
                    assign = op == 24 and dst_type == 1 and dv[dst] == 'v_anim_track'
                    if op == 1 and kind not in (1, 2):
                        raise ValueError(f'{d_names[i]}: blend command of an unknown kind')
                    if play or assign:
                        if src_type == 0:
                            tc_commands.add(d)
                            if tc not in used_tc:
                                used_tc.append(tc)
                        elif src_type != 1 or tc >= len(dv) or dv[tc] != 'v_anim_track':
                            raise ValueError(f'{d_names[i]}: unknown animation track reference {src_type}/{tc}')
                    if op in (30, 31):
                        args = []
                        for k in range(3 if op == 30 else 4):
                            kind, val = struct.unpack_from('<II', b, d + 4 + 8 * k)
                            if kind == 1:
                                args.append((d + 8 + 8 * k, cas_bone(val)))
                        if any(v is None for _f, v in args):
                            continue
                        key = (op, tuple(v for _f, v in args))
                        if key in seen:
                            continue                  # the two lamps' look-at, now one bone: once
                        seen.add(key)
                        rewrite[d] = args
                    kept.append(d)
                if len(kept) != len(g.data):
                    counts[g.at] = len(kept)
                    g.data[:] = kept
            tc, = struct.unpack_from('<I', b, m.at + 0x20)
            if tc != cg.NO_TCONTROL and tc not in used_tc:
                used_tc.append(tc)
            for x in _anmdatas(m):
                next_state[x.at] = index
            where = synth_at + len(synth)
            raw = bytearray(b[m.at:m.at + cg.MCANM])
            struct.pack_into('<i', raw, 0, cg.MCANM)             # the name follows the struct
            text = name.encode('utf-16le') + b'\0\0'
            synth += raw + text + bytes(-len(text) % 4)
            synth_fields.append(where)
            out.append(cl.McAnm(where, m.first, m.more, m.groups))
        extra[t_at] = out
    b += synth

    # tcontrols: the target's own of the same name and clips, else the donor's appended
    pt, pd = lt.canm, ld.canm
    t_tc = {cg._name(target, at): (k, [pt.clips[struct.unpack_from('<I', target, w)[0]].name for w in ws])
            for k, (at, ws) in enumerate(lt.tree.tcontrols)}
    t_clip = {c.name: k for k, c in enumerate(pt.clips)}
    tc_index: dict[int, int] = {}
    appended: list[int] = []
    for tc in sorted(used_tc):
        at, ws = ld.tree.tcontrols[tc]
        name = cg._name(donor, at)
        clips = [pd.clips[struct.unpack_from('<I', donor, w)[0]].name for w in ws]
        if name in t_tc and t_tc[name][1] == clips:
            tc_index[tc] = t_tc[name][0]
        else:
            tc_index[tc] = len(lt.tree.tcontrols) + len(appended)
            appended.append(tc)
    new_clips: list[int] = []          # donor clip indices, in new clip order
    clip_index: dict[int, int] = {}
    for tc in appended:
        for w in ld.tree.tcontrols[tc][1]:
            ci, = struct.unpack_from('<I', donor, w)
            if ci in clip_index:
                continue
            n = pd.clips[ci].name
            if n in t_clip:
                clip_index[ci] = t_clip[n]
            else:
                clip_index[ci] = len(pt.clips) + len(new_clips)
                new_clips.append(ci)

    groups = [(at, ms + extra.get(at, [])) for at, ms in lt.tree.anmgroups]
    merged = cl.Tree(lt.tree.tcontrols + [sd.tree.tcontrols[i] for i in appended], lt.tree.vcontrols, lt.tree.bones,
                     groups, lt.tree.unnamed)
    lay = cl.CasLayout(cl.CAS_6, lt.canm_at, {**lt.structs, **sd.structs},
                       lt.string_fields + sd.string_fields + synth_fields, lt.strings | sd.strings, lt.canm,
                       lt.strings_at, merged)
    emit = cl._Emit(bytes(b), lay, cl.COMMON_SIZE[cl.CAS_6])
    area = emit.run()
    struct.pack_into('<I', area, 0x0C, len(merged.tcontrols))
    n_states = {at: len(ms) for at, ms in groups}
    for new, old in emit.sources.items():
        kind = emit.kinds[new]
        if kind == 'anmgroup':
            struct.pack_into('<I', area, new + 4, n_states[old])
        if old < base:
            continue                                   # the target's own: as it was
        if kind == 'datagroup' and old in counts:
            struct.pack_into('<I', area, new, counts[old])
        elif kind == 'data':
            if old in tc_commands:
                tc, = struct.unpack_from('<I', area, new + 0x10)
                struct.pack_into('<I', area, new + 0x10, tc_index[tc])
            for field, v in rewrite.get(old, []):
                struct.pack_into('<I', area, new + (field - old), v)
        elif kind == 'mcanm':
            tc, = struct.unpack_from('<I', area, new + 0x20)
            if tc != cg.NO_TCONTROL:
                struct.pack_into('<I', area, new + 0x20, tc_index[tc])
        elif kind == 'anmdata':
            j, = struct.unpack_from('<i', area, new)
            if j >= 0:
                struct.pack_into('<i', area, new, next_state[old][j])
        elif kind == 'tcontrol_anim':
            ci, = struct.unpack_from('<I', area, new)
            struct.pack_into('<I', area, new, clip_index[ci])

    canm, name_fields, extra_text = _canm_with_tracks(target, lt, donor, ld, new_clips)
    canm_at = len(area)
    blob_at = canm_at + len(canm)
    blob = target[lt.strings_at:]
    tail = bytearray()
    tail_at: dict[int, int] = {}
    for s in sorted({o for _f, o in emit.strings if o >= base}):
        tail_at[s] = len(blob) + len(extra_text) + len(tail)
        tail += b[s:cl._text_end(bytes(b), s)]
    for field_at, old in emit.strings:
        rel = old - lt.strings_at if old < base else tail_at[old]
        struct.pack_into('<i', area, field_at, blob_at + rel - field_at)
    canm = bytearray(canm)
    for field_at, rel, holder in name_fields:          # CANM fields: relative to their clip / table entry
        to = len(canm) + (rel if rel >= 0 else len(blob) + (-rel - 1))
        struct.pack_into('<i', canm, field_at, to - holder)
    struct.pack_into('<I', area, 8, canm_at)
    out = bytes(area + canm + blob + extra_text + tail)
    cl.cas_layout(out)
    return out, [pd.clips[ci].name for ci in new_clips]


def _canm_with_tracks(target: bytes, lt, donor: bytes, ld, new_clips: list[int]):  # noqa: ANN001,ANN202
    """The target's CANM 0x300 tables with the donor clips `new_clips` appended, tracks and all: (the tables, [(field,
    string, holder)] for every string field (string >= 0: its offset in the target's string blob; < 0: -1 - its offset
    in the returned new strings; the field holds string - holder), the new clips' names). Layout as the game's: header,
    channels, key blocks, clips, tracks, bone-name table; the target's key blocks and tracks keep their bytes, moved."""
    tc, dc = lt.canm, ld.canm
    t0 = lt.canm_at
    nch = len(tc.channels)
    keys_from, keys_to = tc.channels_at + 0x30 * nch, tc.clips_at        # the target's key blocks
    tracks_from, tracks_to = tc.clips_at + 28 * len(tc.clips), tc.names_at
    if tc.channels_at != t0 + 0x20 or any(c.keys_at is not None and not keys_from <= c.keys_at < keys_to
                                           for c in tc.channels):
        raise ValueError('the target CANM is not laid out header, channels, keys, clips, tracks, names')
    if any(not tracks_from <= c.tracks_at <= tracks_to for c in tc.clips):
        raise ValueError('the target CANM\'s tracks are not after its clips')
    bone = {n: k for k, n in enumerate(tc.names)}
    chan_map: dict[int, int] = {}
    rows: list[list[tuple[int, int, int, int]]] = []
    for ci in new_clips:
        row = []
        for b_, t, r, s in dc.clips[ci].tracks:
            name = dc.names[b_]
            if name not in bone:
                continue                       # a bone the body has not (HeavyArmor's armour / IK helpers)
            ch = []
            for x in (t, r, s):
                if x >= 0 and x not in chan_map:
                    chan_map[x] = nch + len(chan_map)
                ch.append(chan_map[x] if x >= 0 else -1)
            row.append((bone[name], *ch))
        rows.append(sorted(row))
    order = sorted(chan_map, key=chan_map.get)
    grow = 0x30 * len(order)
    head = bytearray(struct.pack('<4sI6I', b'CANM', 0x300, 0, 0, 0, 0x20, len(tc.names), 0))
    chans = bytearray()
    for k, c in enumerate(tc.channels):
        raw = bytearray(c.raw)
        if c.keys_at is not None:
            ko, = struct.unpack_from('<i', raw, 0x20)
            struct.pack_into('<i', raw, 0x20, ko + grow)
        chans += raw
    keys = bytearray(target[keys_from:keys_to])
    new_keys_at = 0x20 + 0x30 * (nch + len(order))         # relative to the CANM
    donor_chans = []
    for x in order:
        c = dc.channels[x]
        raw = bytearray(c.raw)
        if c.keys_at is not None:
            size = 6 * c.count if c.kind == 1 else 16 * c.count
            if c.kind == 3:
                keys += bytes(-(new_keys_at + len(keys)) % 16)
            at = new_keys_at + len(keys)
            keys += donor[c.keys_at:c.keys_at + size]
            here = 0x20 + 0x30 * (nch + len(donor_chans))
            struct.pack_into('<i', raw, 0x20, at - here)
        donor_chans.append(raw)
    for raw in donor_chans:
        chans += raw
    keys += bytes(-(new_keys_at + len(keys)) % 16)
    clips_at = new_keys_at + len(keys)
    n_clips = len(tc.clips) + len(new_clips)
    tracks_at = clips_at + 28 * n_clips
    old_tracks = target[tracks_from:tracks_to]
    names_at = tracks_at + len(old_tracks) + 8 * sum(len(r) for r in rows)
    fields: list[tuple[int, int, int]] = []
    clips = bytearray()
    for k, c in enumerate(tc.clips):
        at = clips_at + 28 * k
        loop, _so, dur, step, frames, cnt, _off = struct.unpack_from('<IiffIIi', target, c.at)
        clips += struct.pack('<IiffIIi', loop, 0, dur, step, frames, cnt, tracks_at + (c.tracks_at - tracks_from) - at)
        fields.append((at + 4, c.name_at - lt.strings_at, at))
    new_text = bytearray()
    pos = tracks_at + len(old_tracks)
    for k, (ci, row) in enumerate(zip(new_clips, rows)):
        c = dc.clips[ci]
        at = clips_at + 28 * (len(tc.clips) + k)
        loop, _so, dur, step, frames, _cnt, _off = struct.unpack_from('<IiffIIi', donor, c.at)
        clips += struct.pack('<IiffIIi', loop, 0, dur, step, frames, len(row), pos - at)
        fields.append((at + 4, -1 - len(new_text), at))
        new_text += c.name.encode('utf-16le') + b'\0\0'
        pos += 8 * len(row)
    tracks = bytearray(old_tracks)
    for row in rows:
        for r in row:
            tracks += struct.pack('<Hhhh', *r)
    names = bytearray(4 * len(tc.names))
    for k, s in enumerate(tc.name_ats):
        fields.append((names_at + 4 * k, s - lt.strings_at, names_at + 4 * k))
    struct.pack_into('<4sI6I', head, 0, b'CANM', 0x300, n_clips, clips_at, nch + len(order), 0x20, len(tc.names),
                     names_at)
    out = head + chans + keys + clips + tracks + names
    assert len(out) == names_at + 4 * len(tc.names)
    return bytes(out), fields, bytes(new_text)


def build_cas(read) -> tuple[bytes, list[str]]:  # noqa: ANN001 - (folder, name) -> bytes
    """The class's CAS and its grafted clips' names (in clip order: body_mab adds their event tracks in that order)."""
    cg, _cl = _cas()
    cas, clips = graft_states(read(*RANGER_CAS), read(*FENCER_CAS))
    return cg.alias_states(cas, ALIASES), clips


# ------------------------------------------------------------------------------------------ the MAB's event tracks

def _mab_blocks(b: bytes, lay) -> dict[int, bytes]:  # noqa: ANN001 - mab_legacy.Layout
    """{SGO block start: its bytes (to the next block, the last to the strings)} of a MAB block."""
    vecs, strs = struct.unpack_from('<II', b, 0x1C)
    starts = sorted({to for _a, _b, to in lay.offsets if vecs <= to < strs and b[to:to + 4] == b'SGO\0'})
    return {s: b[s:e] for s, e in zip(starts, starts[1:] + [strs])}


def mab_add_tracks(b: bytes, donor: bytes, names: list[str], drop: set[str] = frozenset()) -> bytes:  # noqa: B006
    """The EDF6 MAB block `b` (flag 0x83) with `donor`'s event tracks `names` (a track per CAS clip, named as the clip)
    appended, in that order, their keys after its keys (an event named in `drop` left out), their keys' SGO blocks
    (the events' arguments: 武器 {name 発射 / キャンセル, weapon_set}) after its blocks, new strings after its strings.
    The block's tracks are its CAS's clips one for one, in clip order (EDF6ArmySoldier 638 / 638): the new clips' tracks
    go in the clips' order. Every offset field is re-aimed through mab_legacy.mab_layout as mab_add_locators does."""
    import mab_legacy as ml
    lay, dl = ml.mab_layout(b), ml.mab_layout(donor)
    if lay.flag != ml.RELATIVE or dl.flag != ml.RELATIVE:
        raise ValueError('mab_add_tracks takes EDF6 (0x83) blocks')
    nlists, ntracks, nvec, nstr = struct.unpack_from('<4H', b, 0x0C)
    heads, tracks, vecs, strs = struct.unpack_from('<4I', b, 0x14)
    keys = tracks + ml.TRACK * ntracks
    counts = [struct.unpack_from('<i', b, t + 0xC)[0] for t in range(tracks, keys, ml.TRACK)]
    keys_end = keys + ml.KEY * sum(counts)
    # the donor's tracks by name
    d_ntracks, = struct.unpack_from('<H', donor, 0x0E)
    d_tracks, = struct.unpack_from('<I', donor, 0x18)

    def dtarget(at: int) -> int:
        return at + struct.unpack_from('<i', donor, at)[0]

    d_by_name: dict[str, tuple[int, int]] = {}
    for i in range(d_ntracks):
        t = d_tracks + ml.TRACK * i
        name = t + struct.unpack_from('<i', donor, t + 8)[0]       # relative to the track, as every 0x83 field
        d_by_name[ml._text_at(donor, name)] = (dtarget(t), struct.unpack_from('<i', donor, t + 0xC)[0])
    missing = [n for n in names if n not in d_by_name]
    if missing:
        raise ValueError(f'the donor MAB has no track {missing[:5]}')
    d_blocks = _mab_blocks(donor, dl)
    texts = {ml._text_at(b, s): s for s in lay.strings}
    add_text = bytearray()
    new_text: dict[str, int] = {}

    def text(s: str) -> None:
        if s not in texts and s not in new_text:
            new_text[s] = len(add_text)
            add_text.extend(s.encode('utf-16le') + b'\0\0')

    new_tracks: list[tuple[str, list[tuple[str, float, int]]]] = []     # (name, [(event, time, donor block)])
    used_blocks: list[int] = []
    for n in names:
        first, count = d_by_name[n]
        ks = []
        for j in range(count):
            k = first + ml.KEY * j
            ev = ml._text_at(donor, dtarget(k))
            if ev in drop:
                continue
            blk, = struct.unpack_from('<i', donor, k + 0xC)
            blk = k + blk if blk else 0
            if blk and blk not in d_blocks:
                raise ValueError(f'donor MAB key {k:#x}: its SGO block is not one of the blocks')
            if blk and blk not in used_blocks:
                used_blocks.append(blk)
            ks.append((ev, struct.unpack_from('<f', donor, k + 4)[0], blk))
            text(ev)
        text(n)
        new_tracks.append((n, ks))
    grow_t = ml.TRACK * len(new_tracks)
    grow_k = ml.KEY * sum(len(ks) for _n, ks in new_tracks)
    new_keys_end = keys_end + grow_t + grow_k
    new_vecs = (new_keys_end + 15) // 16 * 16
    shift_v = new_vecs - vecs
    blocks = bytearray()
    block_at: dict[int, int] = {}
    for blk in used_blocks:
        blocks += bytes(-(strs + shift_v + len(blocks)) % 16)
        block_at[blk] = strs + shift_v + len(blocks)
        blocks += d_blocks[blk]
    new_strs = strs + shift_v + len(blocks)

    def f(x: int) -> int:
        if x < keys:
            return x
        if x < keys_end:
            return x + grow_t
        if x == keys_end and keys_end < vecs:
            return x + grow_t
        if x < vecs:
            raise ValueError(f'MAB offset into the padding at {x:#x}')
        if x < strs:
            return x + shift_v
        return x + shift_v + len(blocks)

    out = bytearray(b[:keys]) + bytes(grow_t) + b[keys:keys_end] + bytes(grow_k)
    out += bytes([ml.PAD]) * (new_vecs - len(out))
    out += b[vecs:strs] + blocks + b[strs:] + add_text
    if nstr + len(add_text) > 0xFFFF:
        raise ValueError('the MAB strings would outgrow their u16 size')
    struct.pack_into('<4H', out, 0x0C, nlists, ntracks + len(new_tracks), nvec, nstr + len(add_text))
    struct.pack_into('<4I', out, 0x14, heads, tracks, new_vecs, new_strs)
    track_ends = {t + 4 for t in range(tracks, keys, ml.TRACK)}
    track_keys = set(range(tracks, keys, ml.TRACK))
    for at, base_, to in lay.offsets:
        if at in track_ends:
            continue
        if at in track_keys:            # a track's first key (an empty last track's: the old keys' end)
            struct.pack_into('<i', out, at, to + grow_t - at)
            continue
        struct.pack_into('<i', out, f(at), f(to) - f(base_))
    str_at = new_strs + (len(b) - strs)

    def string(s: str) -> int:
        return f(texts[s]) if s in texts else str_at + new_text[s]

    for t in range(tracks, keys + grow_t, ml.TRACK):
        struct.pack_into('<i', out, t + 4, new_keys_end - t)        # every track's: the last key's end
    k_at = keys_end + grow_t
    for j, (n, ks) in enumerate(new_tracks):
        t = keys + ml.TRACK * j
        struct.pack_into('<i', out, t, k_at - t)
        struct.pack_into('<i', out, t + 8, string(n) - t)
        struct.pack_into('<i', out, t + 0xC, len(ks))
        for ev, time, blk in ks:
            struct.pack_into('<ifii', out, k_at, string(ev) - k_at, time, 0, block_at[blk] - k_at if blk else 0)
            k_at += ml.KEY
    result = bytes(out)
    ml.mab_layout(result)
    return result


def _fencer_mab(read) -> bytes:  # noqa: ANN001
    import dsgo
    import sgo
    init = sgo.plain(sgo.read(read('DEFAULTPACKAGE', 'CONFIG.SGO'))[1])['SoldierInit'][FENCER_TYPE]
    if init[1] != 'SoldierType_Fencer':
        raise ValueError(f'CONFIG.SGO SoldierInit[{FENCER_TYPE}] is {init[1]}, not the Fencer')
    folder, name = init[2][0].split(':/', 1)[1].split('/', 1)
    am = dsgo.parse(read(folder.upper(), name.upper())).root.get('animation_model')
    if am.items[1].lower() != 'app:/object/edf6heavyarmor.cas':
        raise ValueError('the Fencer body does not play EDF6HeavyArmor.cas')
    return am.items[2].data


def body_mab(ranger_mab: bytes, read, clips: list[str]) -> bytes:  # noqa: ANN001
    return mab_add_tracks(ranger_mab, _fencer_mab(read), clips, DROP_EVENTS)


def battle_sgo(data: bytes, read, clips: list[str]) -> bytes:  # noqa: ANN001
    """A Ranger-based body SGO (the class's battle SGOs, its support soldier's) playing CAS_APP: animation_model [1] the
    CAS, [2] its MAB with the grafted clips' event tracks. The rest as it was."""
    import dsgo
    doc = dsgo.parse(data)
    am = doc.root.get('animation_model')
    if not isinstance(am, dsgo.Node) or len(am.items) < 3 or not isinstance(am.items[2], dsgo.Blob):
        raise ValueError('the body SGO has no animation_model [model, CAS, MAB, ...]')
    if am.items[1].lower() != RANGER_CAS_APP.lower():
        raise ValueError(f'the body SGO plays {am.items[1]}, not the Ranger\'s CAS')
    am.items[1] = CAS_APP
    am.items[2] = dsgo.Blob(body_mab(am.items[2].data, read, clips), am.items[2].kind)
    return dsgo.compact(doc)


def files() -> list[str]:
    return [CAS_OUT]


def build(game) -> tuple[dict[str, bytes], list[str]]:  # noqa: ANN001 - vcobjects.Game
    """({CAS_OUT: the CAS}, its grafted clips' names: battle_sgo's argument)."""
    cas, clips = build_cas(game.read)
    return {CAS_OUT: cas}, clips


# ------------------------------------------------------------------------------------------ checks

def missing_motions(read, cas: bytes | None = None) -> list[tuple[str, str, str]]:  # noqa: ANN001
    import cas_graft
    have = cas_graft.states(cas if cas is not None else build_cas(read)[0])
    return [(m.action, m.player, s) for m in MOTIONS for s in m.states if s not in have.get(m.player, set())]


def bad_fx() -> list[tuple[str, str]]:
    return [(m.action, f) for m in MOTIONS for f in m.fx if f not in fx.VARIANTS]


def main(argv: list[str]) -> int:
    import vcobjects as vc
    game = vc.Game(argv[0] if argv else vc.DEFAULT_GAME)
    cas, clips = build_cas(game.read)
    gaps = missing_motions(game.read, cas)
    print(f'{CAS_OUT}: {len(cas)} bytes, {len(clips)} clips grafted')
    for m in MOTIONS:
        print(m.action, '|', m.player, '|', ', '.join(m.states), '|', '+'.join(m.fx))
    for gap in gaps + bad_fx():
        print('缺', gap)
    return 1 if gaps or bad_fx() else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
