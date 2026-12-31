"""Stage and collect a manual two-PC test, or compare two collected runs.

This tool never starts the game, joins a room, or transfers a log. Run prepare
and finish on the same PC. Compare reads only the two offline directories.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import re
import shutil
import sys
from collections import Counter
from collections.abc import Iterable, Iterator
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path

import _paths  # noqa: F401
import gamedir
import gamelease

META = 'net_accept.json'
LOG = 'EDF6VehicleCrew.log'
LOGS = (LOG, LOG + '.1', LOG + '.2')
PLUGINS = ('EDF6VehicleCrew.dll', 'EDF6AutoTurret.dll')
BUILD = Path(__file__).resolve().parents[1] / 'build' / 'Mods' / 'Plugins'
IDENTITY = ('scenario', 'crew_sha256', 'turret_sha256', 'mission_sha256')
DAY = 86_400_000  # milliseconds
TIME = re.compile(r'^\[([01]\d|2[0-3]):([0-5]\d):([0-5]\d)\.(\d{3})\] ')
BATTLE = re.compile(
    r'SWBATTLE complete=([01]) players=(\d+) blocks=\d+ player=\(-?\d+,-?\d+\) '
    r'allies=(\d+) hp=(-?\d+(?:\.\d+)?) enemies=(\d+) hp=(-?\d+(?:\.\d+)?)')
ERRORS = ('BULLETSTEP MISMATCH', 'BULLETSTEP REFUSED', 'TEAMWAKE MISMATCH', 'TEAMWAKE REFUSED',
          'TEAMWAKE message id clash', 'TEAMWAKE rollback failed', 'EXPANDCULL MISMATCH', 'SWEEPINDEX CHANGED')
# A single metric per line. Do not let the checked count mask the mismatch count.
BULLET = re.compile(r'\b(\d+) parallel segments\b.*?\b(\d+) mismatched\b')
WAKE = re.compile(r'\bchecked/mismatched (\d+)/(\d+)\b')


@dataclass(frozen=True)
class Sample:
    ms: int
    complete: bool
    players: int
    allies: int
    ally_hp: float
    enemies: int
    enemy_hp: float


@dataclass(frozen=True)
class Session:
    samples: tuple[Sample, ...]
    installed: frozenset[str]
    parallel: int
    bullet_bad: int
    wake_bad: int
    errors: tuple[str, ...]
    notes: tuple[str, ...]
    wake_reports: int = 0


@dataclass(frozen=True)
class Check:
    name: str
    ok: bool
    value: str
    standard: str


def parse(lines: Iterable[str]) -> Session:
    """Choose the last battle with a second player, retaining its entire low-player tail."""
    installed, errors, notes = set(), Counter(), Counter({'BULLETSTEP RESYNC': 0})
    damage = ''
    samples: list[Sample] = []
    segment: list[Sample] = []
    metrics = []
    day = 0
    previous = None
    for line in lines:
        at = TIME.match(line)
        body = line[at.end():].strip() if at else line.strip()
        if body in ('BULLETSTEP installed', 'TEAMWAKE installed'):
            installed.add(body.split()[0])
        for reason in ERRORS:
            if body.startswith(reason):
                errors[reason] += 1
        if body.startswith('BULLETSTEP RESYNC'):
            notes['BULLETSTEP RESYNC'] += 1
        elif body.startswith('TEAMWAKE ') and "carries EDF6Coop's damage pre-filter" in body:
            notes["TEAMWAKE carries EDF6Coop's damage pre-filter"] += 1
        elif body.startswith(('ROOM join refused', 'NET session on')):
            notes[body[:240]] += 1
        elif body.startswith('DAMAGESTATS so far'):
            damage = body[:512]
        if not at:
            continue
        h, m, s, ms = map(int, at.groups())
        clock = ((60 * h + m) * 60 + s) * 1000 + ms
        if previous is not None and previous - clock > DAY // 2:
            day += DAY
        previous = clock
        stamp = day + clock
        if body.startswith('SWBATTLE complete='):
            match = BATTLE.fullmatch(body)
            if not match:
                raise ValueError('战斗采样格式有误或记录被截断')
            whole, players, friends, hp, enemies, health = match.groups()
            sample = Sample(stamp, whole == '1', int(players), int(friends), float(hp), int(enemies), float(health))
            if not math.isfinite(sample.enemy_hp) or not math.isfinite(sample.ally_hp):
                raise ValueError('战斗采样的血量不是有限数')
            if segment and stamp <= segment[-1].ms:
                raise ValueError('战斗采样时间回退或重复')
            if segment and stamp - segment[-1].ms > 10_000:
                segment = []
            # Earlier single-player records do not belong to the session.
            # Once it starts, death, departure and partial scans do not cut it short.
            if segment or sample.players >= 2:
                segment.append(sample)
                samples = segment
        elif body.startswith('PERF BULLETSTEP '):
            metrics.append((stamp, 'BULLETSTEP', BULLET.search(body)))
        elif body.startswith('PERF TEAMWAKE '):
            metrics.append((stamp, 'TEAMWAKE', WAKE.search(body)))

    parallel = bullet_bad = wake_bad = wake_reports = 0
    for stamp, kind, match in metrics:
        if not samples or not samples[0].ms <= stamp <= samples[-1].ms:
            continue
        if not match:
            raise ValueError(f'{kind} 性能记录不完整')
        a, b = map(int, match.groups())
        if kind == 'BULLETSTEP':
            parallel += a
            bullet_bad += b
        else:
            wake_reports += 1
            wake_bad += b

    def summaries(items: Counter) -> tuple[str, ...]:
        return tuple(f'{key} × {n}' for key, n in items.items())

    return Session(tuple(samples), frozenset(installed), parallel, bullet_bad, wake_bad,
                   summaries(errors), summaries(notes) + ((damage,) if damage else ()), wake_reports)


def _complete(session: Session) -> list[Sample]:
    return [row for row in session.samples if row.complete]


def _offset(a: list[Sample], b: list[Sample], shift: float) -> int:
    # The first available log on only one machine may start after midnight.
    days = round((a[0].ms - b[0].ms) / DAY)
    return days * DAY + round(shift * 1000)


def _overlap(a: list[Sample], b: list[Sample], offset: int) -> int:
    return min(a[-1].ms, b[-1].ms + offset) - max(a[0].ms, b[0].ms + offset)


def _pairs(host: list[Sample], guest: list[Sample], offset: int) -> Iterator[tuple[Sample, float, float, float]]:
    """Return absolute deltas at host instants. Never extrapolate beyond a guest observation."""
    index = 1
    for row in host:
        t = row.ms - offset
        if t < guest[0].ms:
            continue
        while index < len(guest) and guest[index].ms < t:
            index += 1
        if index == len(guest):
            break
        left, right = guest[index-1], guest[index]
        ratio = (t - left.ms) / (right.ms - left.ms)
        e = left.enemies + ratio * (right.enemies - left.enemies)
        hp = left.enemy_hp + ratio * (right.enemy_hp - left.enemy_hp)
        f = left.allies + ratio * (right.allies - left.allies)
        yield row, abs(e - row.enemies), abs(hp - row.enemy_hp), abs(f - row.allies)


def _fighting(samples: list[Sample]) -> bool:
    if not samples:
        return False
    high = max(r.enemy_hp for r in samples)
    return high > 0 and high - min(r.enemy_hp for r in samples) >= high * .01


def align(host: Session, guest: Session) -> tuple[float, float] | None:
    """Estimate seconds to ADD to guest time. Compare both enemy tracks, not the ally track."""
    a, b = _complete(host), _complete(guest)
    if not _fighting(a) or not _fighting(b):
        return None
    scale_n = max(1, max(r.enemies for r in a))
    scale_hp = max(1, max(r.enemy_hp for r in a))
    best = None
    for half in range(-240, 241):
        shift = half / 2
        offset = _offset(a, b, shift)
        if _overlap(a, b, offset) < 60_000:
            continue
        loss = count = 0
        for _, enemies, hp, _ in _pairs(a, b, offset):
            loss += enemies / scale_n + hp / scale_hp
            count += 1
        if count:
            candidate = (loss / count, abs(half), shift)
            if best is None or candidate < best:
                best = candidate
    return None if best is None else (best[2], best[0])


def _lost(session: Session) -> tuple[int, int]:
    """Longest recovered drop and final unreturned drop, measured on THIS machine's whole session."""
    longest = 0
    start = None
    for row in session.samples:
        if not row.complete:
            continue
        if row.players < 2:
            if start is None:
                start = row.ms
        elif start is not None:
            longest = max(longest, row.ms - start)
            start = None
    return longest, 0 if start is None else session.samples[-1].ms - start


def judge(host: Session, guest: Session, shift: float) -> list[Check]:
    a, b = _complete(host), _complete(guest)
    if not a or not b:
        raise ValueError('没有完整采样')
    offset = _offset(a, b, shift)
    duration = _overlap(a, b, offset)
    end = min(a[-1].ms, b[-1].ms + offset)
    n = enemies = hp = friends = final = 0
    for row, de, dh, df in _pairs(a, b, offset):
        n += 1
        enemies += de <= max(10, .03 * row.enemies)
        hp += dh <= .03 * row.enemy_hp
        friends += df <= max(2, .03 * row.allies)
        final += end - row.ms <= 10_000 and de == 0 and dh <= .01 * row.enemy_hp

    def fraction(name: str, valid: int, bound: str) -> Check:
        return Check(name, n > 0 and 100 * valid >= 95 * n, f'{valid}/{n}', f'≥95% 采样差值 ≤ {bound}')

    checks = [
        Check('时长', duration >= 180_000, f'{duration/1000:g} 秒', '重叠 ≥180 秒'),
        fraction('敌人数', enemies, 'max(10, 房主的 3%)'),
        fraction('敌人血量', hp, '房主的 3%'),
        fraction('友军数', friends, 'max(2, 房主的 3%)'),
        Check('收尾', bool(final), f'符合 {final} 次', '最后 10 秒至少一次敌人数相同且血量差 ≤1%'),
    ]
    for side, session in (('房主', host), ('客人', guest)):
        gap, tail = _lost(session)
        bullet = 'BULLETSTEP' in session.installed
        wake = 'TEAMWAKE' in session.installed
        checks += [
            Check(f'{side}联机未断', gap <= 60_000 and tail <= 15_000,
                  f'中途最长 {gap/1000:g} 秒，末段 {tail/1000:g} 秒', '中途 ≤60 秒，末段 ≤15 秒'),
            Check(f'{side}子弹多核', bullet and session.parallel > 0 and not session.bullet_bad,
                  f'安装 {int(bullet)}，并行 {session.parallel}，差异 {session.bullet_bad}', '已安装，并行 >0，差异 0'),
            Check(f'{side}受伤通知', wake and session.wake_reports > 0 and not session.wake_bad,
                  f'安装 {int(wake)}，记录 {session.wake_reports}，差异 {session.wake_bad}', '已安装，有记录，差异 0'),
            Check(f'{side}无报错', not session.errors, '、'.join(session.errors) or '0', '无拒绝、回滚失败或校验异常'),
        ]
    return checks


def _metadata(path: Path) -> dict:
    meta = json.loads(path.read_text(encoding='utf-8-sig'))
    if (not isinstance(meta, dict) or not isinstance(meta.get('scenario'), str) or not meta['scenario']
            or any(not isinstance(meta.get(k), str) or not re.fullmatch('[a-fA-F0-9]{64}', meta[k])
                   for k in IDENTITY[1:])):
        raise ValueError(f'{path} 缺少有效场景或文件摘要')
    return meta


def compare(host_dir: Path, guest_dir: Path) -> int:
    dirs = Path(host_dir), Path(guest_dir)
    try:
        left, right = (_metadata(root / META) for root in dirs)
        bad = [key for key in IDENTITY if left[key] != right[key]]
        if bad:
            raise ValueError('两机版本或场景不一致，差异字段 ' + ', '.join(bad))
        if left == right and left.get('prepared_at') and left.get('log_ino'):
            raise ValueError('两边重复使用同一份准备记录')
        if (dirs[0] / 'session.log').samefile(dirs[1] / 'session.log'):
            raise ValueError('两份日志指向同一文件')
        sessions = []
        for role, root in zip(('房主', '客人'), dirs):
            with (root / 'session.log').open(encoding='utf-8-sig', errors='replace') as stream:
                session = parse(stream)
            points = _complete(session)
            if not any(row.players >= 2 for row in points):
                raise ValueError(f'{role}没有完整的联机战斗采样')
            if not _fighting(points):
                raise ValueError(f'{role}敌人总血量变化不足 1%，无法对齐交战曲线')
            sessions.append(session)
        host, guest = sessions
        alignment = align(host, guest)
        if alignment is None:
            raise ValueError('两机时钟在 ±120 秒内没有至少 60 秒重叠')
        shift, score = alignment
        checks = judge(host, guest, shift)
    except (OSError, ValueError, OverflowError) as exc:
        print(f'不算数，{exc}')
        return 2
    if not checks[0].ok:
        print('不算数，重叠不足 180 秒')
        code = 2
    else:
        code = int(not all(test.ok for test in checks))
        print('不过' if code else '过')
    print(f"同版本  场景 {left['scenario']!r}，主插件、炮塔插件和任务目录的 SHA-256 均一致")
    for check in checks:
        print(f'{"通过" if check.ok else "未通过"}  {check.name}  {check.value}  要求 {check.standard}')
    for role, session in zip(('房主', '客人'), sessions):
        for note in session.notes:
            print(f'{role}附注  {note!r}')
    print(f'客人时钟加 {shift:+.1f} 秒，对齐代价 {score:.8g}')
    return code


def _mission(game: str) -> Path:
    import gen
    return Path(gen.mission_dir(game, gen.RANGE_MISSION))


def _mission_hash(directory: Path) -> str:
    """Frame each path and digest independently of mtimes and absolute install locations."""
    digest = hashlib.sha256()
    files = sorted(p for p in directory.rglob('*') if p.is_file())
    if not files:
        raise ValueError('缺少测试场任务文件')
    for path in files:
        name = path.relative_to(directory).as_posix().encode('utf-8')
        digest.update(len(name).to_bytes(4, 'little'))
        digest.update(name)
        with path.open('rb') as source:
            digest.update(hashlib.file_digest(source, 'sha256').digest())
    return digest.hexdigest()


def _digests(game: str, plugins: Path) -> dict[str, str]:
    import perfrun
    return dict(crew_sha256=perfrun.sha256(str(plugins / PLUGINS[0])),
                turret_sha256=perfrun.sha256(str(plugins / PLUGINS[1])),
                mission_sha256=_mission_hash(_mission(game)))


def _restore(game: str, *, staged: bool = True) -> bool:
    import drive
    import gen
    clean = True
    # write_scenario may already have undone a failed preparation. A missing
    # original in finish, on the other hand, must never count as a restore.
    for label, action, required in (('插件', drive.restore_placed, True), ('测试场', gen.restore_scenario, staged)):
        try:
            if not action(game) and required:
                clean = False
        except Exception as exc:  # still attempt the independent backup, and never report success
            print(f'{label}还原失败，{exc}', file=sys.stderr)
            clean = False
    if not clean:
        print('未能完全还原。请确认游戏已关闭，检查保留的原件并运行 python tools/perfrun.py --restore',
              file=sys.stderr)
    return clean


def prepare(game: str, scenario: str = 'bench:1500', installed: bool = False) -> int:
    import drive
    import gen
    import perfrun

    plan = perfrun.plan_for(scenario)
    if plan is None:
        raise ValueError('需要测试场场景，例如 bench:1500')
    with gamelease.lease(game, 'net_accept prepare'), drive.test_mount(game):
        drive.require_closed()
        plugins = Path(drive.plugins(game))
        if drive.anything_left(game) or os.path.lexists(gen.scenario_backup(game)):
            raise RuntimeError('存在未还原的上次测试，请先检查并运行 python tools/perfrun.py --restore')
        if os.path.lexists(plugins / META):
            raise FileExistsError(plugins / META)
        source = plugins if installed else BUILD
        for name in PLUGINS:
            if not (source / name).is_file() or not (source / name).stat().st_size:
                raise FileNotFoundError(source / name)
        ini = drive.ini_with(game, ('Debug=1', 'PerfProbe=1'))
        staged = False
        try:
            skipped = gen.write_scenario(game, plan)
            staged = True
            if not installed:
                for name in PLUGINS:
                    drive.place_file(game, 'Plugins/' + name, (source / name).read_bytes())
            drive.place_file(game, 'Plugins/EDF6VehicleCrew.ini', ini)
            versions = _digests(game, plugins)
            log = plugins / LOG
            if not log.exists():
                log.touch(exist_ok=False)
            stat = log.stat()
            if not stat.st_ino:
                raise RuntimeError('无法读取日志文件编号')
            meta = dict(scenario=scenario, **versions, log_offset=stat.st_size, log_ino=stat.st_ino,
                        prepared_at=datetime.now(timezone.utc).isoformat())
            drive.place_file(game, 'Plugins/' + META, json.dumps(meta, indent=2).encode('utf-8'), new=True)
        except BaseException:
            _restore(game, staged=staged)
            raise
    print('场景', scenario)
    for key, value in versions.items():
        print(key, value)
    for item in skipped:
        print(item)
    print('请确认两台机器的场景和三个摘要一致，从同版本全军出击启动器进入游戏。'
          '在 finish 完成前不要切换安装或进行其他测试。')
    return 0


def since_prepare(plugins_dir: Path, meta: dict) -> bytes | None:
    """Use the original file ID even if its name moved once or twice in common/log.cpp."""
    inode, offset = meta.get('log_ino'), meta.get('log_offset')
    if type(inode) is not int or inode <= 0 or type(offset) is not int or offset < 0:
        return None
    newer = []
    for name in LOGS:
        path = Path(plugins_dir) / name
        try:
            info = path.stat()
        except FileNotFoundError:
            return None  # missing live log or hole in the rotation chain
        if info.st_ino == inode:
            if info.st_size < offset:
                return None
            with path.open('rb') as original:
                original.seek(offset)
                first = original.read()
            return b''.join([first, *(part.read_bytes() for part in reversed(newer))])
        newer.append(path)
    return None


def _collect(game: str, plugins: Path, out: Path) -> int:
    shutil.copyfile(plugins / META, out / META)
    coop = plugins / 'EDF6Coop.log'
    if coop.is_file():
        shutil.copyfile(coop, out / coop.name)
    meta = _metadata(out / META)
    session = since_prepare(plugins, meta)
    if session is None or not all(meta[k] == v for k, v in _digests(game, plugins).items()):
        for name in LOGS:
            if (plugins / name).is_file():
                shutil.copyfile(plugins / name, out / name)
        print('日志轮转太多次或被换掉，本次不算数' if session is None else '插件或任务文件在准备后发生变化，本次不算数')
        return 2
    (out / 'session.log').write_bytes(session)
    return 0


def finish(game: str, out: Path) -> int:
    import drive

    out = Path(out).resolve()
    if any(out.is_relative_to((Path(game) / name).resolve()) for name in ('Mods', 'Mods-AllForces', 'Mods-VanillaBackup')):
        raise ValueError('输出目录不能放在临时挂载目录中')
    with gamelease.lease(game, 'net_accept finish'), drive.test_mount(game):
        drive.require_closed()
        plugins = Path(drive.plugins(game))
        if out.exists() and (not out.is_dir() or any(out.iterdir())):
            raise ValueError('输出目录已存在且非空，请另选目录')
        # A stray finish must not restore an unrelated or mixed transaction.
        entries = {row['dest']: row for row in drive._manifest(game)}
        files = {'Plugins/' + META, 'Plugins/EDF6VehicleCrew.ini'}
        if entries.keys() not in (files, files | {'Plugins/' + name for name in PLUGINS}):
            raise ValueError('放置清单不属于独立的双机测试，请核对安装和准备步骤')
        try:
            # Never use an edited offset or file ID to collect older private logs.
            expected = entries['Plugins/' + META]['payload_sha256']
            if hashlib.sha256((plugins / META).read_bytes()).hexdigest() != expected:
                raise ValueError('准备记录被替换，不读取日志')
            out.mkdir(parents=True, exist_ok=True)
            code = _collect(game, plugins, out)
        except (OSError, ValueError) as exc:
            print('收集失败，', exc, file=sys.stderr)
            code = 1
        finally:
            clean = _restore(game)
    return code if clean else 1


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description='双机战斗辅助。准备和收集在各自电脑运行，对账只读取本地两份结果。不会启动游戏或建房。')
    sub = parser.add_subparsers(dest='action', required=True)
    start = sub.add_parser('prepare', help='在本机放好指定场景和插件')
    start.add_argument('scenario', nargs='?', default='bench:1500')
    start.add_argument('--installed', action='store_true', help='保留已安装的两份插件')
    sub.add_parser('finish', help='收集日志并还原本机文件').add_argument('out', type=Path)
    read = sub.add_parser('compare', help='离线比较两份日志')
    read.add_argument('host', type=Path)
    read.add_argument('guest', type=Path)
    args = parser.parse_args(argv)
    if args.action == 'compare':
        return compare(args.host, args.guest)
    game = os.environ.get('EDF6_DIR') or gamedir.find()
    if not gamedir.is_game(game):
        print('没有找到 EDF6 安装目录，请核对 EDF6_DIR', file=sys.stderr)
        return 2
    try:
        if args.action == 'prepare':
            return prepare(game, args.scenario, args.installed)
        return finish(game, args.out)
    except ValueError as exc:
        print(f'参数或记录无效，{exc}', file=sys.stderr)
        return 2
    except (OSError, RuntimeError) as exc:
        print(f'操作失败，{exc}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
