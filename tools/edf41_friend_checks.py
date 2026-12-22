"""EDF4.1 friendly soldiers' shipped-file contracts (tools/make_edf41_objects.py's output in edf41port/): the weapons they
hold, the climb they may enter, the gestures they play, and, where EDF4.1 and EDF6 are installed, the source frames
carried over exactly.

tools/selftest.py runs these as its tests; tests/edf41_npc_visual_contract_test.py, edf41_npc_climb_test.py and
edf41_npc_gesture_test.py call them (and mutate eo.read under them) without importing tools/selftest.py. That import
pulled the whole selftest suite's closure (the installer, every generator, autoturret's tools: every test domain) into two
edf41 tests, so a half-saved edit anywhere in it failed exactly these two in a batch while they passed alone (2026-11-29
PR #438, pr438-e14ec079).
"""
from __future__ import annotations

EDF41_SOLDIERS = ('OBJECT/AIARMYSOLDIER_OMG.SGO', 'OBJECT/AIARMYSOLDIER_OMG_LEADER.SGO')   # + LOOKS' (look_rel)


def edf41_friend_grip_shipped() -> None:
    """All 28 source soldiers carry private source-model weapons, without a bind-pose IK approximation."""
    import dsgo
    import edf41_objects as eo
    import edf41friends as ef
    import mab_legacy
    import make_edf41_objects as m
    import sgo
    reg = eo.registry()
    units = [ef.look_rel(r) for r in ef.LOOKS] + list(EDF41_SOLDIERS)
    weapon_paths = set()
    for rel in units:
        d = sgo.load(data=eo.read(rel))
        md = m.model_mdb(lambda r: eo.read(m.rel_of(r)), d['animation_model'])
        hda = d['human_direction_adjust']
        assert hda[0] == m.spine_mode(md, hda[1]) == 1, (rel, hda)
        assert d['soldier_weapon_grab_adjust'] == [[0.0] * 3, [0.0] * 3], rel
        for path in d['soldier_load_weapon']:
            private = m.rel_of(path)
            assert private.startswith('WEAPON/EDF41_NPC/'), (rel, private)
            assert private in reg['files'], private
            weapon_paths.add(private)
    assert len(units) == 28 and len(weapon_paths) == 19, (len(units), len(weapon_paths))
    for rel in weapon_paths:
        doc = dsgo.parse(eo.read(rel))
        assert all('name.' + lang in doc.root.names.values() for lang in ('ja', 'en', 'cn', 'sc', 'kr')), rel
        am = doc.root.get('animation_model')
        ref = dsgo.to_py(am.items[0])
        assert m.rel_of(ref[0]).startswith('WEAPON/EDF41_NPC/'), (rel, ref)
        md = m.model_mdb(lambda r: eo.read(m.rel_of(r)), dsgo.to_py(am))
        assert md is not None, rel
        bones = {md.name_of(b.name) for b in md.bones}
        assert all(loc.node in bones for _kind, loc in mab_legacy.mab_locators(am.items[2].data)), rel
        own_cas = am.items[1]
        if isinstance(own_cas, str) and own_cas.lower().startswith('app:/'):
            assert m.rel_of(own_cas).startswith('WEAPON/EDF41_NPC/'), (rel, own_cas)


def edf41_friend_climb_shipped() -> None:
    """No shipped soldier carries human_climb_settings (EDF6's climb over a ledge) unless its CAS's main player has every
    climb state the climb plays (make_edf41_objects SOLDIER_CLIMB_STATES): the climb state leaves only when that state is done,
    so a CAS without them froze the soldier in place for good (2026-10-19: 「NPC有的会立正」). 4.1's three soldier CAS
    have none, so none of the 28 4.1 soldiers climbs; every other shipped soldier keeps its climb only with the states."""
    import cas_graft
    import edf41_objects as eo
    import edf41friends as ef
    import make_edf41_objects as m
    import sgo
    reg = eo.registry()
    soldiers = 0
    for rel in sorted(r for r in reg['files'] if r.endswith('.SGO')):
        d = sgo.load(data=eo.read(rel))
        if str(d.get('xgs_scene_object_class')) not in m.NULL_CHECKED_KEYS:
            continue
        soldiers += 1
        cas_rel = m.rel_of(d['animation_model'][1])
        assert cas_rel in reg['files'], (rel, cas_rel)
        missing = m.climb_states_missing(eo.read(cas_rel))
        assert m.SOLDIER_CLIMB_KEY not in d or not missing, (rel, cas_rel, missing)
    for cas_rel in m.FRIEND_CAS:
        assert m.climb_states_missing(eo.read(cas_rel)) == list(m.SOLDIER_CLIMB_STATES), cas_rel
    units = [ef.look_rel(r) for r in ef.LOOKS] + list(EDF41_SOLDIERS)
    assert all(m.SOLDIER_CLIMB_KEY not in sgo.load(data=eo.read(r)) for r in units)
    assert soldiers >= len(units) == 28, (soldiers, len(units))


def edf41_friend_gestures_shipped() -> None:
    """Each of the 28 4.1 soldiers gestures as 4.1 does (make_edf41_objects soldier_gestures): its appeal_animation names a
    4.1 folder, its talk file is the private copy whose every gesture is an `ap...` of 4.1 that is a state of its CAS or a
    shipped CANM of that folder (the fencers' ap010b, which 4.1 has nowhere, aside), joining the player makes a ranger
    gesture, and every shipped CANM is EDF6's version and moves bones its soldier's model has."""
    import cas_graft
    import cas_legacy
    import edf41_objects as eo
    import edf41friends as ef
    import make_edf41_objects as m
    import sgo
    files = set(eo.registry()['files'])
    folders: dict[str, set[str]] = {}
    for rel in [ef.look_rel(r) for r in ef.LOOKS] + list(EDF41_SOLDIERS):
        d = sgo.load(data=eo.read(rel))
        folder = m.rel_of(d['appeal_animation'][1]) + '/'
        assert folder in ('OBJECT/ARMYSOLDIER/APPEAL/', 'OBJECT/HEAVYARMOR/APPEAL/', 'OBJECT/PALEWING/APPEAL/'), (rel, folder)
        talk_file = m.rel_of(d['game_object_talk_setting'][0])
        assert talk_file.startswith('OBJECT/EDF41/') and talk_file in files, (rel, talk_file)
        talk = sgo.load(data=eo.read(talk_file))
        states = {s.lower() for s in cas_graft.states(eo.read(m.rel_of(d['animation_model'][1]))).get(m.APPEAL_PLAYER, set())}
        said = {e[m.TALK_GESTURE] for row in talk.values() for e in m.talk_entries(row)} - {''}
        lost = {g for g in said if g.lower() not in states and f'{folder}{g.upper()}.CANM' not in files}
        assert lost <= ({'ap010b'} if folder.startswith('OBJECT/HEAVYARMOR') else set()), (rel, lost)
        if folder.startswith('OBJECT/ARMYSOLDIER'):
            assert all(e[m.TALK_GESTURE] for e in m.talk_entries(talk['合流'])), (rel, talk_file)
        folders.setdefault(folder, set()).update(m.model_bones(lambda r: eo.read(m.rel_of(r)), d['animation_model']))
    clips = 0
    for rel in sorted(files):
        if not rel.endswith('.CANM'):
            continue
        folder = rel.rsplit('/', 1)[0] + '/'
        canm = cas_legacy._parse_canm(eo.read(rel), 0)
        assert canm.version == cas_legacy.CANM_6, (rel, hex(canm.version))
        # 4.1's clips also name the scene and the rig above the skeleton (Scene_Root, Asl_Rig), which no model has
        extra = {n for n in canm.names if n != 'Scene_Root' and not n.endswith('_Rig')} - folders.get(folder, set())
        assert folder in folders and not extra, (rel, extra)
        clips += 1
    assert len(folders) == 3 and clips >= 20, (sorted(folders), clips)


def edf41_friend_grip_matches_weapons() -> None:
    """Actual 4.1 source MAB/IK/model/CAS and HOLD fields are preserved exactly, not only close in bind pose."""
    import dsgo
    import edf5port
    import edf41_objects as eo
    import edf41friends as ef
    import legacy_assets
    import mab_legacy
    import make_edf41_objects as m
    import sgo
    import gamedir
    edf6 = gamedir.find()
    edf41 = gamedir.find_other(gamedir.EDF41, near=edf6)
    if not (edf41 and edf6):
        print('skip  edf41_friend_grip_matches_weapons: needs EDF4.1 and EDF6 installed')
        return
    games = m.Games(edf41, edf6)
    _presets, banks = m.sound_cues(games)
    resident = set().union(*(banks[name] for name in m.RESIDENT_BANKS))
    seen = set()
    for rel in [ef.look_rel(r) for r in ef.LOOKS] + list(EDF41_SOLDIERS):
        original = sgo.load(data=games.read4(rel))
        current = sgo.load(data=eo.read(rel))
        assert [m.friend_weapon_rel(w) for w in original['soldier_load_weapon']] == [
            m.rel_of(w) for w in current['soldier_load_weapon']], rel
        old_missing = m.friend_hold_missing(original, games.read4(m.rel_of(original['animation_model'][1])),
                                             lambda p: games.read4(m.rel_of(p)))
        new_missing = m.friend_hold_missing(current, eo.read(m.rel_of(current['animation_model'][1])),
                                             lambda p: eo.read(m.rel_of(p)))
        assert not new_missing - old_missing, (rel, sorted(new_missing - old_missing))
        for path in original['soldier_load_weapon']:
            source = m.rel_of(path)
            if source in seen:
                continue
            seen.add(source)
            _version, own = sgo.read(games.read4(source))
            doc = dsgo.parse(eo.read(m.friend_weapon_rel(source)))
            native = dsgo.parse(games.read6(source)).root
            assert set(native.names.values()) <= set(doc.root.names.values()), source
            assert doc.root.get('xgs_scene_object_class') == native.get('xgs_scene_object_class'), source
            # All holding keys including class-specific nested attacks, not a
            # whitelist borrowed from other soldier classes or weapon models.
            for key in ('ModelConstraint', 'BaseAnimation', 'AimAnimation', 'ChangeAnimation',
                        'ReloadAnimation', 'custom_parameter'):
                assert dsgo.to_py(doc.root.get(key)) == dsgo.to_py(edf5port.to_value(own[key])), (source, key)
            for key in m.FRIEND_WEAPON_SE_FIELDS:
                if key not in own:
                    continue
                expected = edf5port.to_value(own[key])
                actual = doc.root.get(key)
                if isinstance(expected, dsgo.Node) and len(expected.items) > 1 and expected.items[1]:
                    if expected.items[1] not in resident:
                        expected.items[1] = native.get(key).items[1]
                    assert actual.items[1] in resident, (source, key, actual.items[1])
                assert dsgo.to_py(actual) == dsgo.to_py(expected), (source, key)
            original_am = own['animation_model']
            assert doc.root.get('animation_model').items[2].data == mab_legacy.mab_from_edf5(original_am[2]), source
            for path in m.strings(sgo.load(data=games.read4(source))):
                if not path.lower().startswith('app:/weapon/'):
                    continue
                asset = m.rel_of(path)
                if not asset.endswith(('.RAB', '.MRAB', '.CAS', '.SHKT')):
                    continue
                expected = games.read4(asset)
                if not asset.endswith('.SHKT'):
                    expected = legacy_assets.convert(asset, expected)
                assert eo.read(m.friend_weapon_rel(asset)) == expected, (source, asset)
    assert len(seen) == 19, len(seen)
