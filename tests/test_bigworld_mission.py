"""The big-world missions (tools/bigworld_mission.py): rows after the range's own, each under its place's key and pin; the
scripts and their points; with the game or the model packs here, every file named exists and every point stands on the
place's own ground."""
from __future__ import annotations

import os
import re
import struct
import tempfile
import unittest
from unittest.mock import patch

import bigworld_mission as bm
import building_plan
import combined_arms_mission as ca
import formations as order
import gamedir
import gen
import make_edf5_campaign as packs
import mdb
import obj_model
import placenav
import rmpa_legacy
import streamworld
import worldbuildings_pack
import worldhires_pack as wp
import worldmap

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
PLANS = bm.plans()
MODELS = obj_model.model_dir(wp.MODEL_DIR)
BUILDINGS = obj_model.model_dir('worldmap_buildings')
HALF_LEVEL = streamworld.HEIGHT_SCALE / 2      # m: half a step of the stored heights, 0.0305


def points(data: bytes) -> dict[str, tuple[float, float, float]]:
    doc, _ = rmpa_legacy.decode6(data)
    return {p['name']: struct.unpack('>3f', b''.join(p['pos'][:3]))
            for sec in doc['points']['list'] for group in sec['items'] for p in group['items']}


class Rows(unittest.TestCase):
    def test_old_rows_stay_where_they_were(self) -> None:
        now = packs.definition_keys(packs.RANGE)
        own = [k for k in now if not k.startswith(worldmap.PLACE_KEY_PREFIX)]
        self.assertEqual(now[:len(own)], own)
        self.assertEqual(now[len(own):], [worldmap.place_key(p) for p in PLANS])
        layouts = packs.released_layouts(packs.RANGE.tag)
        self.assertIn(own, layouts)                 # the saves from before the places are mapped from it
        self.assertEqual(layouts[-1], now)
        self.assertEqual(len(set(map(str.upper, now))), len(now))

    def test_every_row_has_its_name_text_picture_and_digest(self) -> None:
        with open(bm.THUMBS, 'rb') as f:
            pictures = {x.name.upper(): x for x in mdb.rab_read(f.read()).files}
        rows = bm.rows()
        self.assertEqual([r['place'] for r in rows], list(PLANS))
        for r in rows:
            for field in ('title', 'brief'):
                self.assertEqual(set(r[field]), set(bm.LANGS))
                self.assertTrue(all(r[field].values()), r['key'])
            for text in r['brief'].values():
                self.assertIn('OpenStreetMap', text)
                self.assertIn('Copernicus', text)
                self.assertIn('WorldCover', text)
            self.assertEqual(set(r['sha']), {'DATA', 'MISSION.AC', 'MISSION.RMPA'})
            dds = mdb.cmpl_decompress(pictures[packs.thumb_name(r['key']).upper()].data)
            self.assertEqual((dds[:4], struct.unpack_from('<2I', dds, 12), dds[84:88]), (b'DDS ', (220, 440), b'DXT1'), r['key'])
        self.assertEqual(len(pictures), len(rows))

    def test_a_place_without_its_data_is_locked_and_keeps_its_row(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            rows = packs.place_rows(root)
            self.assertEqual([r['key'] for r in rows], [worldmap.place_key(p) for p in PLANS])
            self.assertFalse(any(packs.available(r) for r in rows))
            self.assertEqual(packs.place_files(rows), {})
            self.assertIn(str(len(PLANS)), packs.places_note(rows))
            place = next(iter(PLANS))
            path = os.path.join(root, f'{streamworld.place_map(place)}.STREAM')
            with open(path, 'wb') as f:
                f.write(b'x')
            for value, playable in ((int(PLANS[place]['data'], 16), True), (int(PLANS[place]['data'], 16) ^ 1, False)):
                with patch.object(streamworld, 'parse_place') as parsed, \
                        patch.object(worldbuildings_pack, 'installed', return_value={place.upper(): path}):
                    parsed.return_value.data_hash = value
                    rows = packs.place_rows(root)
                self.assertEqual([r['place'] for r in rows if packs.available(r)], [place] if playable else [])
                self.assertEqual(set(packs.place_files(rows)),
                                 {f'{bm.folder(place)}/MISSION.AC', f'{bm.folder(place)}/MISSION.RMPA'} if playable else set())

    def test_the_pin_is_the_place(self) -> None:
        with open(os.path.join(ROOT, 'src', 'worldmap.inc'), encoding='utf-8') as f:
            text = f.read()
        at = [(float(a), float(b)) for a, b in re.findall(r'^    \{(-?[\d.]+)f?,\s*(-?[\d.]+)f?,', text, re.M)]
        self.assertEqual(len(at), len(worldmap.PLACES))
        order = list(worldmap.PLACES)
        for place in PLANS:
            row = re.search(rf'\{{L"{re.escape(worldmap.place_key(place))}",(\d+)\}}', text)
            self.assertIsNotNone(row, place)
            i = int(row.group(1))  # type: ignore[union-attr]
            self.assertEqual(order[i], place)
            p = worldmap.PLACES[place]
            self.assertAlmostEqual(at[i][0], p.lat, places=3)
            self.assertAlmostEqual(at[i][1], p.lon, places=3)


# The functions the scripts call, as EDF.dll declares them to its AngelScript (test_the_declarations_are_the_games) and as
# AsCommon.h defines MissionClear. One call that fits none and the whole script does not compile: no Main, no map, an empty
# mission that never ends (all of these rows until 2026-12-23, by a Bgm with a fade time).
DECLARED = """
void internal_Initialize(uint32 )
::EventState@ internal_GetEventState(uint32 )
void internal_InitEventThread(uint32 , uint32 , const string & in, const string & in)
void SetName(const string & in)
void BeginLoading()
void EndLoading()
void PreloadMap(const string & in, const string & in, int )
void Preload(const string & in, int )
void PreloadPlayerResource()
void WaitPreload()
void Online_WaitStart()
void Map(const string & in, const string & in)
void CreatePlayer(const string & in)
::Object CreateVehicle2(const string & in, const string & in, float )
::Object CreateFriendSquad(const string & in, float , const string & in, const string & in, int , float , bool )
::Object CreateFriend(const string & in, const string & in, float , bool )
::ObjectGroup CreateEnemyGroup(const string & in, float , const string & in, int , float , bool )
::Object CreateEnemy(const string & in, const string & in, float , bool )
void Bgm(const string & in)
void CrossFadeBgm(const string & in, float )
void Wait(float )
int GetTeamObjectCount(::TeamID )
void SendTeamEncount(::TeamID )
uint32 PlayerCount()
::Difficulty GetDifficulty()
::Object& SetEnemyGenerator(int , const string & in, int , float , float , float , bool )
::Object& Vehicle_SetAiAttack(bool )
""".strip().splitlines()
COMMON = {'MissionClear': [[]]}


def signatures(declared) -> dict[str, list[list[str]]]:  # noqa: ANN001 - declarations
    """name -> the parameter types of each of its overloads."""
    out: dict[str, list[list[str]]] = {}
    for d in declared:
        m = re.search(r'(\w+)\((.*)\)$', d)
        assert m, d
        out.setdefault(m.group(1), []).append([re.sub(r'const|&|\bin\b|\s', '', a) for a in m.group(2).split(',')] if m.group(2).strip() else [])
    return out


def bad_calls(text: str, known: dict[str, list[list[str]]]) -> list[str]:
    """The calls of a script that fit no function known or its own: by name, number of arguments and the kind of each literal."""
    text = re.sub(r'//[^\n]*', '', re.sub(r'^\s*#[^\n]*', '', text, flags=re.M))
    known = dict(known)
    for name, args in re.findall(r'^(?:void|int|float|bool|string)\s+(\w+)\(([^)]*)\)\s*\{', text, re.M):
        known[name] = [[a.split()[-2] for a in args.split(',')] if args.strip() else []]
    out = []
    for m in re.finditer(r'(?<![\w])(\w+)\s*\(', text):
        name, line = m.group(1), text[text.rfind('\n', 0, m.start()) + 1:].split('\n', 1)[0].strip()
        if name in ('if', 'while', 'for', 'return', 'switch', 'int', 'float', 'uint'):
            continue
        args, depth, quoted, i = [''], 1, False, m.end()
        while depth:
            c = text[i]
            quoted ^= c == '"'
            depth += 0 if quoted else (c == '(') - (c == ')')
            if c == ',' and depth == 1 and not quoted:
                args.append('')
            elif depth:
                args[-1] += c
            i += 1
        args = [a.strip() for a in args] if args != [''] else []

        def fits(arg: str, kind: str) -> bool:
            if arg.startswith('"'):
                return kind == 'string'
            if arg in ('true', 'false'):
                return kind == 'bool'
            return kind not in ('string', 'bool') if re.fullmatch(r'-?[\d.]+f?', arg) else True
        if not any(len(o) == len(args) and all(map(fits, args, o)) for o in known.get(name, [])):
            out.append(line)
    return out


class Compiles(unittest.TestCase):
    def test_every_call_fits_a_function_of_the_game(self) -> None:
        known = signatures(DECLARED) | COMMON
        self.assertEqual(bad_calls('void Main()\n{\n    Bgm("x", 5.0f);\n    Wait(1.0);\n    Nothing();\n    Preload(1, -1);\n}\n', known),
                         ['Bgm("x", 5.0f);', 'Nothing();', 'Preload(1, -1);'])
        for place, p in PLANS.items():
            self.assertEqual(bad_calls(bm.script(place, p).decode('utf-8-sig'), known), [], place)

    @unittest.skipUnless(gamedir.find() is not None, 'needs the game')
    def test_the_declarations_are_the_games(self) -> None:
        import rootcpk
        with open(os.path.join(gamedir.find(), 'EDF.dll'), 'rb') as f:
            game = {m.group().decode() for m in re.finditer(rb'[ -~]*\w\([ -~]*\)(?=\0)', f.read())}
        self.assertEqual([d for d in DECLARED if d not in game], [])
        self.assertIn('\nvoid MissionClear()', rootcpk.Game(gamedir.find()).read('MISSION', 'ASCOMMON.H').decode('utf-8', 'replace').replace('\r', ''))


class Battles(unittest.TestCase):
    def test_script_and_points_agree(self) -> None:
        for place, p in PLANS.items():
            with self.subTest(place):
                files = bm.files(place, p)
                text = files[f'{bm.folder(place)}/MISSION.AC'].decode('utf-8-sig')
                at = points(files[f'{bm.folder(place)}/MISSION.RMPA'])
                used = set(re.findall(r'Create\w+\("([^"]+)"', text))
                self.assertLessEqual(used, set(at))
                for name, (x, y, z, _) in p['points'].items():
                    self.assertEqual(tuple(round(v, 2) for v in at[name]), (x, y, z))
                    self.assertLess(max(abs(x), abs(z)), placenav.HALF)
                self.assertIn(f'"app:/Map/{streamworld.place_map(place)}.mac"', text)
                self.assertEqual(text.count('{'), text.count('}'))
                self.assertNotIn('None', text)
                made = set(re.findall(r'"(app:/object/[^"]+)"', '\n'.join(s for s in text.splitlines() if 'Preload(' not in s)))
                loaded = set(re.findall(r'Preload\("(app:/object/[^"]+)"', text))
                self.assertLessEqual(made, loaded)

    def test_waves_vehicles_friends_win_and_lose(self) -> None:
        for place, p in PLANS.items():
            text = bm.script(place, p).decode('utf-8-sig')
            self.assertEqual(text.count('CreateVehicle2('), len(bm.VEHICLES))
            self.assertGreaterEqual(text.count('CreateFriendSquad('), 2)
            self.assertIn('CreateFriend("patrol"', text)
            for site in bm.SITES:
                self.assertRegex(text, rf'CreateEnemyGroup\("{site}\d"', place)
                self.assertRegex(text, rf'CreateEnemy\w*\("{site}_air"', place)
            self.assertEqual(len(re.findall(r'^    Fight\(', text, re.M)), 4)
            self.assertLess(text.rindex('Fight(0);'), text.index('MissionClear();'))
            # lost when all are dead: AsCommon's own event, which this set-up starts
            self.assertLess(text.index('internal_InitEventThread('), text.index('CreatePlayer('))
            self.assertLess(text.index('Online_WaitStart();'), text.index('    Map(map'))

    def test_every_wave_has_its_enemies(self) -> None:
        """All the places: no group of a wave comes to nothing whoever plays and however hard, and what the live judge wants of each wave
        (wave_sizes) is what the script makes."""
        call = re.compile(r'^    (CreateEnemy(?:Group)?)\("(\w+)".*$', re.M)
        for place, p in PLANS.items():
            text = bm.script(place, p).decode('utf-8-sig')
            # cut at the script's own waits: a | a_air | b and c | transports | leaders
            parts = re.split(r'^    (?:Wait\(20\.0\)|Fight\(\d+\));$', text[text.index('// Site a'):], flags=re.M)[:5]
            for players in range(1, 5):
                for difficulty in range(5):
                    want = bm.wave_sizes(p['theme'], players, difficulty)
                    self.assertEqual(list(want), ['a', 'a_air', 'bc', 'carriers', 'boss'])
                    for name, part in zip(want, parts):
                        singles = sum(m[1] == 'CreateEnemy' for m in call.finditer(part))
                        groups = [order.group_size(*map(int, m), players, difficulty) for m in re.findall(r'GroupSize\((\d+), (\d+), (\d+), (\d+)\)', part)]
                        self.assertEqual(len(groups) + singles, len(call.findall(part)), (place, name))
                        for g in re.findall(r'GroupSize\((\d+), (\d+), (\d+), (\d+)\)', part):
                            base, reserved = int(g[0]), int(g[1])
                            self.assertGreaterEqual(base * (9 + difficulty) * (9 + players) // 100, reserved, (place, name))
                        self.assertEqual(singles + sum(groups), want[name], (place, name))
            self.assertEqual(parts[3].count('e508_carrier'), bm.CARRIERS, place)
            self.assertTrue(all(k in parts[4] for k, _ in bm.THEMES[p['theme']].boss), place)
        # the live run of 2026-12-23 (sakae, one player): struck 32, 22, 27
        self.assertEqual(list(bm.wave_sizes(PLANS['sakae']['theme'], 1, 1).values()), [30, 12, 32, 22, 27])

    def test_sites_are_apart(self) -> None:
        for place, p in PLANS.items():
            q = p['points']
            far = [((q[a][0] - q[b][0]) ** 2 + (q[a][2] - q[b][2]) ** 2) ** 0.5
                   for a, b in (('player', 'a1'), ('a1', 'b1'), ('b1', 'c1'), ('c1', 'd1'), ('a1', 'd1'), ('b1', 'd1'), ('a1', 'c1'))]
            self.assertGreater(min(far), 400, place)

    def test_generated_vehicles_are_ones_the_range_always_writes(self) -> None:
        names = {v for _, v in bm.VEHICLES if v.startswith('edf6tr_')}
        self.assertLessEqual(names, ca.spawned())
        self.assertLessEqual(names, set(gen.always_spawned()))

    @unittest.skipUnless(gamedir.find() is not None, 'needs the game')
    def test_every_file_named_is_in_the_game(self) -> None:
        import rootcpk
        game = rootcpk.Game(gamedir.find())
        have = {n.upper() for n in game.names('OBJECT')}
        for place, p in PLANS.items():
            for name in set(re.findall(r'app:/object/([^"]+)', bm.script(place, p).decode('utf-8-sig'))):
                if not name.startswith('edf6tr_'):
                    self.assertIn(name.upper(), have, place)


@unittest.skipUnless(MODELS and BUILDINGS, 'needs the places\' model packs')
class Grounds(unittest.TestCase):
    def test_points_stand_on_open_dry_ground(self) -> None:
        """Every place: a point's height is the running game's ground, within half a height level."""
        import placeground
        import numpy as np
        for place, p in PLANS.items():
            with self.subTest(place):
                name = streamworld.place_map(place)
                with open(os.path.join(MODELS, f'{name}.STREAM'), 'rb') as f:
                    stream = f.read()
                self.assertEqual(streamworld.parse_place(stream).data_hash, int(p['data'], 16))
                g = placeground.PlaceGround(stream, os.path.join(MODELS, wp.PACK_FILE), os.path.join(MODELS, wp.SURFACE_FILE), placenav.CELLS)
                with open(os.path.join(BUILDINGS, f'{name}{building_plan.KIND}'), 'rb') as f:
                    walls = [building_plan.outline(q) for q in building_plan.load(f.read()).placed]
                for point, (x, y, z, clear) in p['points'].items():
                    ground = g.height(x, z)
                    if point.endswith('_air'):
                        self.assertGreater(y - ground, bm.AIR - 60, point)
                        continue
                    self.assertLessEqual(abs(y - ground), HALF_LEVEL, point)
                    self.assertEqual(g.water(x, z), 0.0, point)
                    for w in walls:
                        if np.abs(w - (x, z)).max(axis=1).min() < 200:
                            self.assertGreater(gap(w, x, z), clear, point)


def gap(ring, x: float, z: float) -> float:
    """From (x, z) to a building's outline, m; negative inside it."""
    least, inside = 1e9, False
    for (ax, az), (bx, bz) in zip(ring, [*ring[1:], ring[0]]):
        dx, dz = bx - ax, bz - az
        u = max(0.0, min(1.0, ((x - ax) * dx + (z - az) * dz) / (dx * dx + dz * dz or 1.0)))
        least = min(least, ((x - ax - u * dx) ** 2 + (z - az - u * dz) ** 2) ** 0.5)
        if (az > z) != (bz > z) and x < ax + (z - az) * dx / dz:
            inside = not inside
    return -least if inside else least


if __name__ == '__main__':
    unittest.main()
