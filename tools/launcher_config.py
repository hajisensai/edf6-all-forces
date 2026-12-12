"""Installer bridge for the two shipped INIs. Patch only explicitly edited keys."""
from __future__ import annotations

import codecs
import math
from pathlib import Path
import re
import sys
import threading

import allforces_launch
import config_keys as ck
import modfiles
import support_config
import support_loadout as loadout
from i18n import tr

CHOICES = {'HudLanguage': ['auto', 'zh-CN', 'zh-TW', 'ja', 'en'],
           'BuildingCollapseMode': ['shatter', 'rigid'],
           'MapUnderlay': ['0', '1'], 'MapTexturePool': ['0', '1'], 'Edf41MaterialCompatibility': ['0', '1'],
           # PackContent in src/plugin.cpp only accepts the fixed IDs in mission_packs.h or 0.
           'EDF5CampaignContent': ['0', '65'], 'TestRangeContent': ['0', '68'], 'EDF41Content': ['0', '69'],
           **{key: [name for name, _ in support_config.WEAPONS] for key, _ in support_config.WEAPON_KEYS}}
_LOCK = threading.RLock()


def choices(key: ck.Key) -> list[str] | None:
    # VehicleCrew Debug=2 also enables verbose logging. AutoTurret Debug is a binary switch.
    if key.name == 'Debug' and key.field == 'debug':
        return ['0', '1', '2']
    return CHOICES.get(key.name)


BOUNDS = {'hudscale::kUserMin': .5, 'hudscale::kUserMax': 3,
          'scopepip::kModeLowest': 0, 'scopepip::kModeHighest': 2}
for _name, _pair in {'SniperHip': (1, 20), 'SniperHipMin': (0, .2), 'Hip': (1, 5), 'Aim': (.1, 1)}.items():
    for _end, _value in zip(('lo', 'hi'), _pair):
        BOUNDS[f'scopespread::k{_name}Range.{_end}'] = _value

TURRET_BOUNDS = {'TrackRange': (0, 1), 'SlewWeight': (0, 5000), 'DragDeadzone': (0, 1),
                 'BurstVisualScale': (.2, 10), 'GunnerRange': (10, 3000), 'GunnerCone': (.001, .5),
                 'GunnerMinDistance': (0, 500), 'LockCone': (1, 90), 'LockRange': (0, 5000),
                 'LockClearMs': (200, 5000), 'AutoAimKey': (0, 254), 'LockKey': (0, 254),
                 'AutoAimButton': (0, 65535), 'LockButton': (0, 65535)}


def schema(plugin: str) -> list[ck.Key]:
    if plugin == 'VehicleCrew':
        keys = [k for k in ck.KEYS if k.shipped] + [
            ck.Key('SupportAircraftCount_' + name, None, ck.INT, '0', '0', str(support_config.AIRCRAFT_MOST),
                   ini=(support_config.label(name) + tr(' 架数（0 = 默认）', ' aircraft (0 = default)'),))
            for name in support_config.AIR_KEYS]
        for name, seats in loadout.SEATS.items():
            keys.append(ck.Key('SupportPreset_' + name, None, ck.TEXT, '',
                               ini=(loadout.label(name) + tr(f' 编组，最多 {seats} 人，例如 rifle*2,sniper。',
                                                             f' roster, up to {seats} soldiers, e.g. rifle*2,sniper.'),)))
        for name in loadout.VEHICLE_KEYS:
            keys.append(ck.Key('SupportVehicle_' + name, None, ck.TEXT, '',
                               ini=(loadout.vehicle_label(name) + tr(' 配装，留空为原版。修改后重新安装生成资源。',
                                                                     ' loadout. Blank for stock. Reinstall to build resources.'),)))
        for name in support_config.UNIT_KEYS:
            if name not in loadout.CREWLESS:
                keys.append(ck.Key('SupportCrewColour_' + name, None, ck.TEXT, '',
                                   ini=(support_config.label(name) + tr(' 乘员主色:副色，RRGGBB:RRGGBB，X 为原色。修改后重新安装。',
                                                                        ' crew RRGGBB:RRGGBB, X for stock. Reinstall after editing.'),)))
        return keys
    if plugin != 'AutoTurret':
        raise ValueError('Unknown plugin')
    bundle = getattr(sys, '_MEIPASS', None)
    folder = Path(bundle) / 'plugin' if bundle else Path(__file__).resolve().parents[1] / 'autoturret'
    keys, comments = [], []
    for line in (folder / 'EDF6AutoTurret.ini').read_text(encoding='utf-8-sig').splitlines():
        if line.startswith(';'):
            comments.append(line)
        elif '=' in line:
            name, default = line.split('=', 1)
            kind = ck.FLOAT
            if name in 'Enabled Debug Lead FeedForward FuseToTarget ContactFuse GunnerAI GunnerAssist AutoAim'.split():
                kind = ck.BOOL
            elif name.endswith(('Ms', 'Key', 'Button')) or name == 'FuseMinFrames':
                kind = ck.DWORD
            lo, hi = TURRET_BOUNDS.get(name, (None, None))
            keys.append(ck.Key(name, None, kind, default, str(lo) if lo is not None else None,
                               str(hi) if hi is not None else None, ini=tuple(comments)))
            comments = []
    return keys


def number(text: str) -> float:
    return int(text, 16) if text.lower().startswith('0x') else float(text.removesuffix('f'))


def bound(text: str | None, fields: dict) -> float | None:
    if text is None:
        return None
    if text in BOUNDS:
        return BOUNDS[text]
    if text.startswith('n.'):
        return number(fields[text[2:]])
    return number(text)


def validate(key: ck.Key, value: str, fields: dict) -> str:
    if not isinstance(value, str) or len(value) > 1023 or (value and not value.isprintable()):
        raise ValueError(key.name)
    value = value.strip()
    options = choices(key)
    if key.name in dict(support_config.WEAPON_KEYS):
        return support_config.weapon(value)
    if options:
        for option in options:
            if value.lower() == option.lower():
                return option
        raise ValueError(key.name + tr(' 允许值 ', ' expected ') + ' / '.join(options))
    if key.type == ck.BOOL:
        if value not in ('0', '1'):
            raise ValueError(key.name)
    elif key.type == ck.TEXT:
        if key.name == 'SupportDisabled':
            return support_config.units(value)
        if key.name == 'SupportPlatoonWeapons':
            return support_config.platoon(value)
        if key.name.startswith('SupportCrewColour'):
            return loadout.format_crew(loadout.parse_crew(value))
        if key.name.startswith('SupportPreset_'):
            return loadout.format_preset(loadout.parse_preset(value, loadout.SEATS[key.name.removeprefix('SupportPreset_')]))
        if key.name.startswith('SupportVehicle_'):
            body = loadout.VEHICLE_KEYS[key.name.removeprefix('SupportVehicle_')]
            vehicle = loadout.parse_vehicle(value, body)
            return loadout.format_vehicle(vehicle) if vehicle else ''
        raise ValueError(key.name)
    elif key.name.startswith('SupportAircraftCount_'):
        return support_config.aircraft_count(value)
    else:
        try:
            if len(value) >= 64:
                raise ValueError
            if key.type == ck.FLOAT:
                if not re.fullmatch(r'[+-]?(?:[0-9]+\.?[0-9]*|\.[0-9]+)(?:[Ee][+-]?[0-9]+)?', value):
                    raise ValueError
                n = float(value)
                if not math.isfinite(n) or abs(n) > 3.4e38:
                    raise ValueError
            else:
                if not re.fullmatch(r'-?[0-9]+|0[xX][0-9a-fA-F]+', value):
                    raise ValueError
                n = int(value, 16 if value.lower().startswith('0x') else 10)
                if not (-2147483648 <= n <= 2147483647) or (key.type == ck.DWORD and n < 0):
                    raise ValueError
            if key.name == 'FrameRateCap' and n not in (-1, 0, 1) and not 61 <= n <= 1000:
                raise ValueError
            if key.name == 'ViewDistance' and n not in (-1, 0) and not 1000 <= n <= 1e6:
                raise ValueError
            if n or key.check != 'nonzero':
                lo, hi = bound(key.lo, fields), bound(key.hi, fields)
                if (lo is not None and n < lo) or (hi is not None and n > hi):
                    raise ValueError
        except (ValueError, OverflowError) as exc:
            raise ValueError(key.name + tr(' 数值或范围不正确', ' invalid value or range')) from exc
    return value


def edit(game: str, plugin: str, changes: dict, revision: str) -> dict:
    with _LOCK:
        return _edit(game, plugin, changes, revision)


def _edit(game: str, plugin: str, changes: dict, revision: str) -> dict:
    keys = schema(plugin)
    path = Path(allforces_launch.plugins_dir(game)) / f'EDF6{plugin}.ini'
    if not path.is_file():
        raise ValueError(tr('请先安装全军出击', 'Install All Forces first.'))
    raw = path.read_bytes()
    if changes and revision != modfiles.sha256(raw):
        raise ValueError(tr('配置已被其他程序修改，请重新载入', 'Configuration changed. Reload before editing.'))
    bom = codecs.BOM_UTF8 if raw.startswith(codecs.BOM_UTF8) else b''
    encoding = 'utf-8'
    if raw.startswith(codecs.BOM_UTF16_LE):
        bom, encoding = codecs.BOM_UTF16_LE, 'utf-16-le'
    lines = raw[len(bom):].decode(encoding, 'surrogateescape').splitlines(keepends=True)
    names = {k.name.lower() for k in keys}
    rows, inside, end = {}, False, None
    for i, line in enumerate(lines):
        header = re.match(r'\s*\[([^\]]+)\]', line)
        if header:
            if inside:
                end = i
            inside = header[1].strip().lower() == plugin.lower()
            if inside:
                if end is not None:
                    raise ValueError('Duplicate section ' + plugin)
                end = len(lines)
        elif inside:
            # Support list and preset parsers treat ';' as a delimiter, including
            # when surrounded by spaces. Never retain a previous list's tail.
            m = re.fullmatch(r'([ \t]*(\w+)[ \t]*=[ \t]*)(.*?)([ \t]*\r?\n?)', line)
            if m:
                name = m[2].lower()
                if name in rows and name in names:
                    raise ValueError('Duplicate key ' + name)
                prefix, value, suffix = m[1], m[3], m[4]
                if not name.startswith(('supportdisabled', 'supportplatoonweapons', 'supportpreset_', 'supportvehicle_')):
                    body, marker, comment = value.partition(';')
                    value = body.rstrip()
                    suffix = body[len(value):] + marker + comment + suffix
                if len(value) >= 2 and value[0] in ('"', "'") and value[-1] == value[0]:
                    prefix, value, suffix = prefix + value[0], value[1:-1], value[-1] + suffix
                rows[name] = (i, prefix, value, suffix)
    if end is None or not isinstance(changes, dict) or changes.keys() - {k.name for k in keys}:
        raise ValueError('Invalid INI section or key')
    values = {}
    for k in keys:
        row = rows.get(k.name.lower()) or (rows.get(k.old.lower()) if k.old else None)
        # Never let stray bytes from a legacy codepage escape through the JSON
        # bridge. Untouched lines are re-encoded verbatim with surrogateescape.
        value = row[2] if row else ck.ini_value(k)
        values[k.name] = value.encode('utf-8', 'surrogateescape').decode('utf-8', 'replace')
    values.update(changes)
    fields = {k.field: values[k.name] for k in keys if k.field}
    if changes:
        nl = '\r\n' if any(line.endswith('\r\n') for line in lines) else '\n'
        additions = []
        changed_fields = {'n.' + k.field for k in keys if k.field and k.name in changes}
        for k in keys:
            if k.name not in changes:
                if k.lo in changed_fields or k.hi in changed_fields:
                    validate(k, values[k.name], fields)
                continue
            value = validate(k, changes[k.name], fields)
            if k.name.lower() in rows:
                i, prefix, _, suffix = rows[k.name.lower()]
                lines[i] = prefix + value + suffix
            else:
                additions.append(f'{k.name}={value}{nl}')
        if additions and end and not lines[end - 1].endswith('\n'):
            additions.insert(0, nl)
        lines[end:end] = additions
        updated = bom + ''.join(lines).encode(encoding, 'surrogateescape')
        if path.read_bytes() != raw:
            raise ValueError(tr('配置已变化，请重新载入', 'INI changed. Reload before editing.'))
        modfiles.atomic_write(str(path) + '.bak', raw)
        if path.read_bytes() != raw:
            raise ValueError(tr('配置已变化，请重新载入', 'INI changed. Reload before editing.'))
        modfiles.atomic_write(str(path), updated)
        return _edit(game, plugin, {}, '')
    return {'revision': modfiles.sha256(raw), 'items': [
        {'name': k.name, 'type': k.type, 'value': values[k.name], 'default': ck.ini_value(k),
         'choices': choices(k), 'lo': k.lo, 'hi': k.hi,
         'help': ' '.join(x.lstrip('; ').strip() for x in k.ini if x and not x.startswith('; ----')),
         'en': ' '.join(k.note)} for k in keys]}
