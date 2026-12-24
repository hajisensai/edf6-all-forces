"""When a stage of the big world's run (tests/autopilot/bigworld_run.py) can no longer come to its end: told from the plugin's rows
as they come, so that the run goes on at once and does not sit out the stage's whole limit. No game, no clock of its own.

A stage is given up, each for its own reason, when
  - the mission runs and no `STREAMWORLD map NAME` of its own map came MAP_S later (its script never got to its PreloadMap: 2026-12-22,
    a script that did not compile cost the battle 400 s and the win 1200 s), or that map did not go live within LIVE_S, or the plugin
    refused it: nothing can be measured in this mission, the stages after it there are not begun either (`mission`);
  - the plugin never wrote that it got the probe (PROBE_S);
  - the probe wrote nothing for its STALL_S;
  - nothing at all was written for HANG_S: the game stands still, no stage after it is begun (`game`).
The limits are over the longest of the whole runs of 2026-12-22: map row 0 s after the mission's start, live 41 s after it, the probes'
longest silence 55 s (their own longest wait for the memory to settle is 180 s), the log's 11.4 s (PERFHUD twice a second).
"""
from __future__ import annotations

import re
from typing import NamedTuple

MAP_S, LIVE_S, PROBE_S, HANG_S = 30.0, 180.0, 30.0, 120.0
STALL_S = {'win': 120.0}    # its longest silence is the 20 s a wave stands and the script's 20 s before the next
STALL_ELSE_S = 240.0
PROGRESS = re.compile(r'\] SW(?!PROP |PTEST frames )[A-Z]+ ')     # the probes' own rows: SWPROP and the frames windows come with no probe


class Stuck(NamedTuple):
    why: str
    rest: str       # what else cannot be run: '' nothing, 'mission' the mission's other stages, 'game' all of them


class Still:
    """The game's log looked at as it grows: Stuck once nothing came for HANG_S."""

    def __init__(self) -> None:
        self.rows, self.wrote = -1, 0.0

    def look(self, rows: list[str], now: float) -> Stuck | None:
        if len(rows) != self.rows:
            self.rows, self.wrote = len(rows), now
        if now - self.wrote <= HANG_S:
            return None
        return Stuck(f'the game stands still: its log got no row for {HANG_S:.0f} s (last {rows[-1][:120] if rows else "none"})', 'game')


class Watch:
    """One stage. `map_name`: the mission's own (AF_...), `streamed`: its ground is; `asked`: the text of the row that says the plugin
    got the probe. look() is called with the rows since the mission was asked for, those since the stage's probe, and the time (s, any
    clock) since when the mission runs; the first look() starts the stage's own times."""

    def __init__(self, stage: str, map_name: str, streamed: bool, asked: str) -> None:
        self.map, self.streamed, self.asked = map_name, streamed, asked
        self.stall = STALL_S.get(stage, STALL_ELSE_S)
        self.began: float | None = None
        self.still = Still()
        self.steps, self.stepped = -1, 0.0

    def look(self, mission: list[str], stage: list[str], now: float) -> Stuck | None:
        if self.began is None:
            self.began = self.stepped = now
        steps = sum(PROGRESS.search(r) is not None for r in stage)
        if steps != self.steps:
            self.steps, self.stepped = steps, now
        still = self.still.look(mission, now)
        if still:
            return still
        spent = now - self.began
        refused = next((r for r in mission if 'STREAMWORLD refused' in r), None) if self.streamed else None
        if refused:
            return Stuck(refused.partition(' ')[2], 'mission')
        if not any(f'STREAMWORLD map {self.map}:' in r for r in mission):
            if spent <= MAP_S:
                return None
            other = next((r.partition(' ')[2][:80] for r in reversed(mission) if 'STREAMWORLD map ' in r), 'no map\'s at all')
            return Stuck(f'the mission runs, but its map never came: no `STREAMWORLD map {self.map}` within {MAP_S:.0f} s ({other}): its '
                         f'script did not get to PreloadMap', 'mission')
        if self.streamed and not any(f'STREAMWORLD live on {self.map}:' in r for r in mission):
            return Stuck(f'{self.map} came, but its ground did not go live within {LIVE_S:.0f} s', 'mission') if spent > LIVE_S else None
        if not any(self.asked in r for r in stage):
            return Stuck(f'the plugin never got the probe (no `{self.asked}` within {PROBE_S:.0f} s)', '') if spent > PROBE_S else None
        if now - self.stepped > self.stall:
            last = next((r[:160] for r in reversed(stage) if PROGRESS.search(r)), 'none')
            return Stuck(f'the probe wrote nothing for {self.stall:.0f} s (last {last})', '')
        return None
