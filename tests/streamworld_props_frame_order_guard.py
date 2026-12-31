"""The streamed props' tick (src/streamworld_props.cpp StreamWorldPropsTick) leaves no frame of nothing where a single
should stand, and counts what the frame's draw shows (docs/notes/streamworld-props.md §3.6, §9 `SWPTEST near`):

- the near singles not placed are counted after AttachStep, not in Wants: a prefetched block published this tick is
  attached in it (`SWPROP ready ... ticks=0`), so a count before the attach called its singles missing for a frame the
  draw had them in (the 1-frame, 1-building `missing_frames` of every lap at the same block swaps);
- a fallen single the stock let go is replaced by its ruin in the same tick (Succeed: retired, laid out, its Preload
  made and attached), every tick (FallStep before Wants), not taken down to wait for an expiry, a worker batch and an
  attach in later ticks (the frames between `SWPROP let go` and `SWPROP replay`).

Source only, no game."""
from __future__ import annotations

import os
import re
import sys
import srcscan  # noqa: E402  (the one C++ reader: comments, literals, bodies, calls)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = open(os.path.join(ROOT, 'src', 'streamworld_props.cpp'), encoding='utf-8').read()
checks = 0


def check(ok: object, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


tick = srcscan.function(src, 'StreamWorldPropsTick')
wants = srcscan.function(src, 'Wants')
check(tick and wants, 'StreamWorldPropsTick and Wants found')

# --- the near count: after the frame's attaches ---
check(not srcscan.mentions(wants, 'nearMissing'), 'Wants counts the near singles missing: before the attach (a frame the draw has them)')
count = srcscan.function(src, 'CountNearMissing')
check(count and re.search(r'\+\+\s*nearMissing', srcscan.masked(count)), 'CountNearMissing counts nearMissing')
check(srcscan.calls(count, 'NearMissing'), 'CountNearMissing asks sp::NearMissing (the one rule, checked offline)')
check(srcscan.order(tick, 'AttachStep', 'CountNearMissing'), 'the near count runs after AttachStep in the tick')
mask = srcscan.masked(tick)
count_at = re.search(r'\bCountNearMissing\s*\(', mask).start()
sum_at = mask.find('++sumNearMissFrames')
check(sum_at > count_at, 'the summary\'s missing frames taken from the count after the attaches')
check(len(re.findall(r'\+\+\s*nearMissing', srcscan.masked(src))) == 1, 'nearMissing counted in one place only')

# --- the workers' part in a slow frame (src/thread_watch.h): every thread of the subsystem's on the watch's list before it runs ---
SOURCES = {n: srcscan.code(open(os.path.join(ROOT, 'src', n), encoding='utf-8').read())
           for n in ('streamworld_props.cpp', 'streamworld_objects.cpp', 'map_packs.cpp', 'streamworld.cpp')}
made = {n: re.findall(r'MakeWorker\([^,]*,\s*threadwatch::(\w+)', s) for n, s in SOURCES.items()}
check(made == {'streamworld_props.cpp': ['kProps'], 'streamworld_objects.cpp': ['kObjects'], 'map_packs.cpp': ['kPack'], 'streamworld.cpp': ['kPlace']},
      f'every worker made under the watch: {made}')
bare = {n: re.findall(r'CreateThread\(nullptr,0,&(\w+)', s) for n, s in SOURCES.items()}
check([x for v in bare.values() for x in v] == ['Worker'] and 'watch.Standing(threadwatch::kGround' in srcscan.function(SOURCES['streamworld.cpp'], 'Worker'),
      f'the ground\'s standing worker alone made otherwise, and it says so itself: {bare}')
watch = srcscan.code(open(os.path.join(ROOT, 'src', 'thread_watch.h'), encoding='utf-8').read())
check(re.search(r'SetThreadPriority\(t,LevelOf\(who\)\);.*?ResumeThread\(t\)', srcscan.function(watch, 'MakeWorker'), re.S),
      'a worker at its level before its first instruction (it takes the renderer\'s lock: never below the threads that wait for it)')
ground = srcscan.function(SOURCES['streamworld.cpp'], 'Worker')
check('LevelOf(threadwatch::kGround)' in ground and ground.index('LevelOf') < ground.index('jobs.empty'), 'the ground\'s worker at its level before each block')
check(not any('BELOW_NORMAL' in s or 'THREAD_PRIORITY_LOWEST' in s for s in SOURCES.values()), 'no worker of the subsystem is put below the game\'s threads')
check(re.search(r'kRenderThreadSaysSig.*kAsksGameThreadSig.*threadwatch::renderer\.store', srcscan.function(SOURCES['streamworld.cpp'], 'InstallStreamWorld'), re.S),
      'the renderer\'s thread ids read only from the supported build')
build = srcscan.function(src, 'BuildThread')
check(build and 'WorkerTurn' in srcscan.masked(build) and srcscan.masked(build).find('WorkerTurn') > srcscan.masked(build).find('WaitForSingleObject'),
      'the worker\'s turn begins once the batch before it is over')

# --- the game thread waits for no worker in play (src/worker_end.h; run 12 of 2026-12-23: 139 ms for one that had said done) ---
callers = lambda file, name: sorted(srcscan.callers(SOURCES[file], name))   # noqa: E731
forever = {n: [m for m in re.findall(r'WaitForSingleObject\(([^,]+),INFINITE\)', s)] for n, s in SOURCES.items()}
check(forever == {'streamworld_props.cpp': ['j->after'], 'streamworld_objects.cpp': [], 'map_packs.cpp': ['p.worker'], 'streamworld.cpp': []},
      f'an endless wait only in the build worker (for the batch before it) and at a scene\'s end: {forever}')
check(re.search(r'WaitForSingleObject\(p\.worker,INFINITE\)', srcscan.function(SOURCES['map_packs.cpp'], 'SceneOver') or ''), 'the packs\' is SceneOver\'s')
check(callers('streamworld_props.cpp', 'WaitOver') == ['LetGoAll'], f'the props wait a worker out where a map goes alone: {callers("streamworld_props.cpp", "WaitOver")}')
check(callers('streamworld_objects.cpp', 'WaitOver') == ['ResetStreamWorldObjects', 'Stop'], 'the objects probe where its run is given up or its mission ends')
check(not any(re.search(r'\bdone\.(store|load)\(', SOURCES[n]) for n in ('streamworld_props.cpp', 'streamworld_objects.cpp', 'map_packs.cpp')),
      'no worker\'s word stands for its thread\'s end')
for n, name in (('streamworld_props.cpp', 'BatchDone'), ('map_packs.cpp', 'Finish'), ('streamworld_objects.cpp', 'WorkerStep')):
    check(re.search(r'if\([^;]*!workerend::Take\(', srcscan.function(SOURCES[n], name) or ''), f'{name} takes a worker whose thread is over, else comes back later')

# --- a fallen single: its ruin in the same tick ---
succeed = srcscan.function(src, 'Succeed')
check(succeed, 'Succeed found (a let-go fallen single replaced)')
check(srcscan.order(succeed, 'FreeItem', 'LayOut', 'BuildHere', 'Attach'),
      'Succeed: the old pair retired, laid out, its Preload made, attached, in that order')
check(not srcscan.calls(succeed, 'TakeDown'), 'Succeed takes nothing down (its object is gone already)')
fall = srcscan.function(src, 'FallStep')
check(fall and srcscan.calls(fall, 'Succeed') and srcscan.mentions(fall, 'fell') and srcscan.calls(fall, 'Alive'),
      'FallStep replaces the fallen singles whose object went')
check(srcscan.order(tick, 'FallStep', 'Wants'), 'FallStep runs every tick before Wants')
watch = srcscan.function(src, 'WatchStep')
check(watch, 'WatchStep found')
# WatchStep's let-go branch: a fallen one replaced, never taken down to wait for the expiry, a batch and an attach.
branch = srcscan.masked(watch)
fell_at = re.search(r'if\s*\(\s*it\.fell\s*\)\s*\{\s*Succeed\s*\(', branch)
check(fell_at, 'WatchStep hands a fallen let-go single to Succeed')
check(fell_at and branch.find('TakeDown(') > fell_at.start(), 'WatchStep takes down only the unexplained let-go (fell=0)')

# --- a Preload built on the game thread: registered with the culling at once ---
# The ctor only queues its registration. Left in the stock's queue it would be run after the Preload was let go, and a
# replay's render= would read 0 whatever is drawn a step later (the six render=0 ruins of swprops6).
relay = srcscan.function(src, 'Relay')
here = srcscan.function(src, 'BuildHere')
check(srcscan.calls(succeed, 'BuildHere') and relay and srcscan.calls(relay, 'BuildHere') and srcscan.order(here, 'MakePreload', 'Run'),
      'Succeed and Relay build through BuildHere, which runs its registrations')
check(len(re.findall(r'\bMakePreload\s*\(', srcscan.masked(src))) == 2, 'MakePreload only in BuildHere and on the build thread, each with its own queue')

# --- a block let go and wanted again: live at once with what it still has, not built anew when the teardown is through ---
hooks = srcscan.function(src, 'TakeHooks')
fetch = srcscan.function(src, 'Prefetch')
bring = srcscan.function(src, 'BringBack')
check(bring and srcscan.calls(hooks, 'BringBack') and srcscan.calls(fetch, 'BringBack'), 'a block being let go, published or in the prefetch\'s reach, is brought back')
check(not re.search(r'\bagain\s*=\s*(?:true|false)|\bb\.again\b', srcscan.masked(src)), 'nothing waits for the teardown\'s end to begin again')
check(srcscan.calls(bring, 'BackSt') and re.search(r'b\.marksOf\.Forget\(\);\s*b\.followed\s*=\s*0', srcscan.masked(bring)),
      'BringBack: every item by BackSt, and the falls recorded meanwhile gone through again')
check(not srcscan.calls(bring, 'FreeItem') and not srcscan.calls(bring, 'TakeDown') and
      re.search(r'RuinAtOnce\s*\([^;]*\)\s*\)\s*\{[^}]*LeaveCulling[^}]*unseen\s*=\s*true', srcscan.masked(bring)), 'BringBack takes nothing down: what fell meanwhile leaves the draw at once')
unseen = srcscan.function(src, 'UnseenStep')
check(unseen and srcscan.order(unseen, 'TakeNearest', 'TakeDown') and re.search(r'TakeNearest\s*\([^;]*LetGoMore', srcscan.masked(unseen)) and
      srcscan.order(srcscan.function(src, 'StreamWorldPropsTick'), 'TakeHooks', 'UnseenStep', 'Settle'), '...and goes by the tick\'s share, before anything else does')
check(all('unseen' in srcscan.masked(srcscan.function(src, f)) for f in ('FollowStep', 'WatchStep')), '...no collapse played on it')
down = srcscan.function(src, 'TeardownStep')
check(re.search(r'tear\s*\.\s*Step\s*\(', srcscan.masked(down)), 'TeardownStep lets go by TearWalk (checked offline)')
settle = srcscan.function(src, 'Settle')
check(srcscan.calls(settle, 'OtherOrigin') and srcscan.calls(settle, 'LetGoMore'), 'what stands for another room origin is laid anew, by the tick\'s share')
check(srcscan.calls(fetch, 'HoldNear'), 'what stood near when the player jumped away is held')
check(srcscan.order(tick, 'AttachStep', 'BackStep'), 'the return is measured after the frame\'s attaches')
held = srcscan.function(src, 'HoldNear')
check(srcscan.calls(held, 'HoldAnew') and srcscan.calls(held, 'OtherOrigin'), 'HoldNear: by HoldAnew, nothing that stands under another origin')
check(re.search(r'memcpy\s*\(\s*origin\s*,[^;]*;[^}]*heldUntil\s*=\s*0', srcscan.masked(hooks)), 'the room\'s origin moved: no block is held on')
for name in ('BackStep', 'BackBegin'):
    check(srcscan.calls(srcscan.function(src, name), 'Measured'), f'{name}: only in debug runs or with the probe on')
measured = srcscan.masked(re.search(r'bool Measured\(\) noexcept \{[^}]*\}', src)[0])
check('Cfg().debug' in measured and 'probe.on' in measured, 'Measured: Debug or the probe')
check(srcscan.order(tick, 'Wants', 'FeetStep', 'StartBatch', 'AttachStep'), 'what is at the player\'s feet stands in the tick, before the rest')
feet = srcscan.function(src, 'FeetStep')
check(srcscan.calls(feet, 'BeginBatch') and srcscan.calls(feet, 'BatchDone') and srcscan.calls(feet, 'Attach'), 'FeetStep: built on the worker, waited for, attached')
check(srcscan.calls(feet, 'FeetNext') and srcscan.order(feet, 'FrontWithin', 'BatchDone') and not srcscan.calls(feet, 'WaitOver') and 'INFINITE' not in feet,
      'FeetStep waits within the landing\'s share')
check(re.search(r'StepMore\([^\n]*&& BatchDone\(', srcscan.function(src, 'StreamWorldPropsTick')), 'the tick goes on once a batch is not over')
# --- nobody shut in a building that comes up (its collision is its faces) ---
for name in ('FeetStep', 'AttachStep'):
    check(srcscan.order(srcscan.function(src, name), 'RoomFor', 'Attach'), f'{name}: no building attached before RoomFor')
room = srcscan.function(src, 'RoomFor')
check(room and all(srcscan.calls(room, f) for f in ('Shuts', 'WayOut', 'OutRound', 'WarpHuman', 'StreamWorldBodies', 'WhoIsIn', 'PutOut', 'RoomNext')) and 'FloorAt' in room and
      srcscan.calls(srcscan.function(src, 'FloorAt'), 'MapGroundNear') and not srcscan.calls(room, 'StreamWorldBaseGround'),
      'RoomFor: the player and the units put out on real ground (craters, bridges), one that cannot be waited for, not for ever')
way = srcscan.function(src, 'OutRound')
check(way and srcscan.calls(way, 'WayOutRound') and srcscan.calls(way, 'SolidsRound') and 'FloorAt' in way and srcscan.masked(src).count('sp::WayOutRound(') == 2 and
      srcscan.calls(srcscan.function(src, 'PutVehicleOut'), 'SolidsRound') and srcscan.calls(srcscan.function(src, 'PutOut'), 'PutVehicleOut') and
      srcscan.calls(srcscan.function(src, 'PutOut'), 'OutRound'), 'every way out is looked for as far as the buildings reach (OutRound), not among those within one distance')
check(srcscan.calls(srcscan.function(src, 'SolidsRound'), 'EachSolid'), 'nobody is put out into a tree\'s trunk')
check(re.search(r'person=mine \|\| in\.person;', srcscan.masked(room)) and re.search(r'RoomNext\(in\.unit,person,', srcscan.masked(room)),
      'RoomFor: a person aboard a vehicle or on another machine is never shut in')
check(re.search(r'RoomDo::clear\)\s*\{[^}]*PutOut\(', srcscan.masked(room)) and srcscan.masked(room).count('PutOut(') == 1, 'RoomFor: units are moved only for a building about to come up')
world = open(os.path.join(ROOT, 'src', 'streamworld.cpp'), encoding='utf-8').read()
check('playerActor' in srcscan.masked(srcscan.function(world, 'BattlePoint')).split('push_back')[1], 'StreamWorldBodies says which of them somebody plays')
for name in ('ResetStreamWorld', 'StreamWorldSceneOver'):
    check('bodiesNow.clear()' in srcscan.masked(srcscan.function(world, name)), f'{name}: nobody of the last mission is kept')
# Whoever waits for a place's heights is woken by every way they stop being read.
check(all(srcscan.calls(srcscan.function(world, f), 'WakeAllConditionVariable') for f in ('PlaceReader', 'StreamWorldMapLoading')) and
      len(re.findall(r'WakeAllConditionVariable\(&placeRead\)', srcscan.masked(srcscan.function(world, 'StreamWorldMapLoading')))) == 2 and
      'kPlaceSayMs' in srcscan.masked(srcscan.function(world, 'SpawnPlace')), 'a wait for the heights ends when no thread reads them, and says what it is for')
out = srcscan.function(src, 'PutOut')
check(out and srcscan.before(srcscan.code(out), 'gravity::Holding(', 'PutVehicleOut(') and 'return false' not in srcscan.masked(out),
      'PutOut leaves what the gravity gun has, and says why of all it leaves')
check(srcscan.before(srcscan.code(out), 'gravity::net::Held(u.object)', 'PutVehicleOut(') and srcscan.before(srcscan.code(out), 'gravity::net::Held(u.object)', 'PutAt('),
      'nor what another player\'s has')
check(srcscan.before(srcscan.code(out), 'gravity::Round(', 'OutRound(') and re.search(r'OutRound\(u\.x,u\.y,u\.z,sp::RoundOf\(radius\)\)', srcscan.masked(out)),
      'a unit\'s way out is looked for by its own controller\'s size (run 25: an ant\'s 2 m ball put 0.6 m off a wall)')
check('kVehicleWayMost' in srcscan.masked(srcscan.function(src, 'PutVehicleOut')) and srcscan.calls(srcscan.function(src, 'PutVehicleOut'), 'Aloft'),
      'a vehicle goes no farther than its own limit, and one in the air stays as high')
visit = srcscan.function(world, 'BattleVisitInline')
check(visit and re.search(r'if\(o\[kDead\]\) \{[^}]*PlayerVehicle\(o\)[^}]*,true\}\);\s*return;', srcscan.masked(visit)), 'what a dead player lies in is told as a player\'s')
rooms = srcscan.function(src, 'RoomTick')
check(rooms and srcscan.masked(rooms).count('RoomOver(') == 2 and srcscan.masked(rooms).count('RoomFail(') == 6 and srcscan.calls(srcscan.function(src, 'RoomFail'), 'RoomNextCase'),
      'a case of the probe that fails is a row, and the next one begins')
check(out and srcscan.before(srcscan.code(out), 'OnlineRunsHere(', 'PutAt(') and 'u.object' in out, 'PutOut moves only what this machine runs, by this tick\'s object')
check(srcscan.order(tick, 'UnseenStep', 'WardStep', 'Wants') and re.search(r'UnitShow\([^;]*u\.isNear \|\| u\.warded', srcscan.function(src, 'Wants')),
      'the buildings by the living units are wanted as those by the player')
# The AI's ring (run 21 of 2026-12-24: the game's thread waited 1 to 4.6 s a tick for the AI's to take the obstacles told).
owed = srcscan.function(src, 'ObstacleStep')
check(src.count('aiobstacle::Register(') == 1 and owed and srcscan.before(srcscan.code(owed), 'RingTakes(', 'Register('), 'an obstacle is told only while the AI\'s ring has room')
check(srcscan.order(tick, 'AttachStep', 'ObstacleStep') and 'it.owed' in srcscan.function(src, 'ObstacleGone'), 'told after the attaches; one gone before is not told')
check(srcscan.order(owed, 'Alive', 'ObstacleGone', 'Register') and
      srcscan.before(srcscan.code(owed), 'kObjDestroyed', 'Register('),
      'a previously queued hull is rechecked after waiting for space in the AI ring')
check('groundRun' in srcscan.code(srcscan.function(src, 'GraphsOf')),
      'graph metadata is looked up again on a restart even if the frame number was reused')
look = srcscan.function(src, 'LookAtPlayer')
check(look and srcscan.calls(look, 'StreamWorldAboard') and 'kDead' in srcscan.masked(look) and '0x380' not in src,
      'aboard by the vehicle itself, not the flag the command view sets on foot too; the dead are not moved')
for name in ('StartBatch', 'AttachStep'):
    check(srcscan.calls(srcscan.function(src, name), 'OwnDist'), f'{name}: by each building\'s own distance, not its group\'s')

# --- the scene's end: every Preload freed before its map is, or its pack's slot is lost for good ---
over = srcscan.function(src, 'LetGoAll')
check(over and srcscan.order(over, 'LeaveBehind', 'LeftStep', 'Settle'), 'LetGoAll frees what has no object any more')
check(srcscan.calls(over, 'RoomOver') and 'roomHold=RoomHold{}' in srcscan.function(src, 'RoomOver').replace(' ', ''),
      'the probe\'s building is not held down over the scene\'s end')
mission = open(os.path.join(ROOT, 'src', 'mission.cpp'), encoding='utf-8').read()
group = srcscan.code(srcscan.function(mission, 'ReleaseGroupHook') or '')
check(0 < group.find('StreamWorldPropsSceneOver()') < group.find('mappacks::SceneOver()') < group.find('(image+kReleaseGroup)'),
      'the scene\'s end lets the props go, closes their packs, then the stock frees the map')
check(group.find('StreamWorldPropsSceneOver()') < group.find('RenderArraysSceneOver()') < group.find('(image+kReleaseGroup)') and 'RenderArraysSceneOver()' in group,
      'the renderer\'s outgrown arrays go with the scene, after the last builder')

# --- the packs asked for while the mission loads: round its player's start, under the name its script gives CreatePlayer ---
lease = srcscan.function(src, 'LeaseStart')
check(lease and srcscan.order(lease, 'missionpoint::Player', 'PrefetchBlocks'), 'LeaseStart goes by the start point')
points = open(os.path.join(ROOT, 'src', 'mission_point.h'), encoding='utf-8').read()
places = open(os.path.join(ROOT, 'tools', 'bigworld_mission.py'), encoding='utf-8').read()
testground = open(os.path.join(ROOT, 'testrange', 'gen.py'), encoding='utf-8').read()
check(re.findall(r'CreatePlayer\("([^"]*)"\)', places) == ['player'] and 'L"player"' in points, 'the places start where mission_point.h looks')
check("p.name == 'プレイヤー'" in testground and 'L"プレイヤー"' in points, 'the test range too')

# --- a fall another machine reports (docs/notes/streamworld-props.md §5): played on the one standing here ---
# Marks once set `none` on it as well, which FollowStep passes over: a tree or a one-storey house felled elsewhere stood here on.
follow = srcscan.function(src, 'FollowStep')
check(follow and srcscan.calls(follow, 'RoomFall') and srcscan.calls(srcscan.function(src, 'RoomFall'), 'FallOf') and srcscan.calls(follow, 'ForceDestroy'), 'FollowStep asks sp::FallOf (the one rule, checked offline)')
check(srcscan.calls(srcscan.function(src, 'Marks'), 'NothingOf'), 'Marks asks sp::NothingOf: none of a single that is still here')
check(srcscan.order(settle_ := srcscan.function(src, 'Settle'), 'FreeItem', 'BackToIdle') and srcscan.order(settle_, 'Expire', 'BackToIdle') and
      srcscan.calls(succeed, 'BackToIdle'), 'a single let go is marked none once it is gone')

# --- the ground of a destroyed prop, whatever block is loaded here ---
# The soldiers' AI is the host's: opened only with the block's items, a building felled beside a far guest was gone round for good.
apply = srcscan.code(srcscan.function(src, 'StreamWorldPropsState') or '')
check('groundAsk.push_back(' in apply, 'a state event asks for its ground by the prop id')
take = srcscan.function(src,'TakeTable')
install = srcscan.function(src,'InstallTable')
handover = open(os.path.join(ROOT,'src','streamworld_earth_handover.inc'),encoding='utf-8').read()
earth_step = srcscan.function(handover,'EarthStep')
prepare = open(os.path.join(ROOT,'src','streamworld_earth_props.inc'),encoding='utf-8').read()
reader = srcscan.function(prepare,'ReadEarthWorker')
check(srcscan.order(take,'LetGoAll','ReleaseSRWLockExclusive','InstallTable') and
      srcscan.order(earth_step,'BeginTeardown','CanRebind','InstallTable') and
      'InstallTable(packs);' in srcscan.code(take) and 'InstallTable(job->packs,job.get());' in srcscan.code(earth_step),
      'new maps and completed survey handovers both activate through InstallTable')
check('groundWhole=true' in srcscan.code(srcscan.function(src, 'StreamWorldPropsStatesClear') or '').replace(' ', '') and
      'groundWhole=true' in srcscan.code(install).replace(' ', '') and
      srcscan.before(srcscan.code(install),'groundWhole=true','++groundRun','if(!table)return;'),
      'the whole table is re-announced on map load, survey handover and state reset')
check(srcscan.order(reader,'ReadEarthProps','PreparePlacePacks','Build') and
      not any(srcscan.calls(reader,f) for f in ('ActivatePlacePacks','InstallTable','LeaseStart')) and
      srcscan.order(install,'ActivatePlacePacks','Exchange') and
      'pendingEarth!=earthVisit' in srcscan.code(earth_step) and 'pendingTable!=table' in srcscan.code(earth_step) and
      'states.Clear(' not in srcscan.code(earth_step) and 'states.Clear(' not in srcscan.code(install),
      'private index preparation stays off the game thread and activation retains irreversible prop state')
check(re.findall(r'MakeWorker\([^,]*,\s*threadwatch::(\w+)',srcscan.code(prepare))==['kPlace','kPlace'] and
      not any(srcscan.calls(prepare+handover,f) for f in ('CreateThread','WaitForSingleObject','WaitOver')),
      'survey read and deferred retirement use watched workers with no blocking join during play')
ground = srcscan.function(src, 'GroundStep')
check(ground and srcscan.calls(ground, 'PropNamed') and srcscan.calls(ground, 'Each'), 'GroundStep goes by the table, not the blocks loaded')
check(srcscan.order(tick, 'TakeFalls', 'GroundStep'), 'GroundStep runs in the tick')
check(srcscan.order(ground, 'Fresh', 'TellGround', 'GroundUnder') and not srcscan.calls(ground, 'Reset'),
      'other graphs than those told are told all of it, what stands asked of them; what a kept graph has open is not forgotten')
check(all('++groundRun' in srcscan.code(srcscan.function(src, f) or '') for f in ('InstallTable', 'ResetStreamWorldProps')) and
      'groundRun' in srcscan.code(ground or ''), 'a map and a mission are another run to the graphs told')
tell = srcscan.function(src, 'TellGround')
check(srcscan.order(tell, 'OpenOk', 'Set'), 'an EDF.dll without the call is asked for nothing: no table gone through tick after tick')
# The analyzer's proof that a destroyed prop came back as nothing: said wherever that is settled, not by Attach alone (a block
# built again settles it in Marks, before anything is attached).
check(srcscan.code(src).count('destroyed=1 none=1') == 1 and 'destroyed=1 none=1' in srcscan.code(srcscan.function(src, 'NothingStands') or ''),
      'NothingStands says the replay of a prop that builds nothing')

# --- built ahead (sp::PrepNow): the singles within near + prep of the player made ready whatever the lead ---
# swprops6: after the racetrack's corner the eased lead pointed the old way; a unit on the new way was first wanted the
# step it came near and missed the frame its batch took.
check(re.search(r'u\.prep\s*=.*PrepNow\(', srcscan.code(wants)), 'Wants works out each unit\'s prep (PrepNow)')
check(re.search(r'UseOf\(s,[^\n]*,u\.prep,', srcscan.code(wants)) and 'it.prep=use.prep;' in srcscan.code(wants), 'Wants hands the unit\'s prep to its singles')
settle = srcscan.function(src, 'Settle')
check(re.search(r'kReady\s*:\s*if\s*\(\s*!it\.want\s*&&\s*!it\.prep\b', srcscan.code(settle)),
      'Settle keeps a ready item built ahead (frees it only neither wanted nor prep)')
check(re.search(r'it\.want\s*\|\|\s*it\.prep', srcscan.code(srcscan.function(src, 'StartBatch'))),
      'StartBatch builds the items built ahead, not only the wanted')
check(re.search(r'kReady\s*&&\s*it\.want\b', srcscan.code(srcscan.function(src, 'AttachStep'))),
      'AttachStep places only the wanted (a ready item built ahead stays unplaced)')

# --- SWPTEST watch dist=: a measurement whether the prop's block record lives or not ---
# The analyzer judges a destroyed prop with no far group "not near again" from dist=; it was the item's (-1 with the
# block's record gone: a sentinel read as a distance, swprops6's "nearest -1 m").
report = srcscan.code(src)
watch_at = report.find('SWPTEST watch id=')
check(watch_at > 0, 'the SWPTEST watch line found')
loop = report[report.rfind('probe.watched)', 0, watch_at):watch_at]
check('PropBox(' in loop and 'SegmentBoxDistance(' in loop, 'the watch measures dist= from the table prop\'s footprint to the lead segment')
check('hit->dist' not in report[watch_at:watch_at + 1200], 'the watch does not print the item\'s dist (none with its block gone)')

# --- what the game thread does not do (the live run of 2026-12-22: 2443 ms, ten frames over 200 ms) ---
# HeapSummary walks every block of the process heap under its lock: twice for each pack opened and closed, 400 ms a walk.
packs = open(os.path.join(ROOT, 'src', 'map_packs.cpp'), encoding='utf-8').read()
memory = srcscan.code(srcscan.function(packs, 'MemoryNow') or '')
check(srcscan.masked(packs).count('HeapSummary(') == 1 and re.search(r'if\s*\(\s*!measureHeap\s*\)\s*return[^;]*;.*HeapSummary\(', memory, re.S),
      'map_packs walks the process heap only where the leak probe asked (measureHeap)')
check(re.search(r'\bbool\s+measureHeap\s*=\s*false', srcscan.code(packs)), 'measureHeap is off until asked')
check(not re.search(r'HeapSummary|HeapWalk|MeasureHeap', srcscan.code(src)), 'the props never ask for the heap walk')
# A lookup's first hit loads a model: under the list's lock it would hold up the game thread's Add / Remove for as long.
find = srcscan.function(packs, 'Find')
check(find and srcscan.order(find, 'Enter', 'lookup', 'Leave') and 'SRWLock' not in srcscan.masked(packs),
      'Find looks the open packs up outside their list\'s lock (LiveList)')
check(re.search(r'live\.Idle\(', srcscan.code(srcscan.function(packs, 'TryClose') or '')), 'a pack is not closed under a lookup still in it')

# The place's own packs stay open in play and go with the scene (one of 15000 resources let go is the game thread's work).
over = srcscan.code(srcscan.function(packs, 'SceneOver') or '')
check(re.search(r'p\.kept=false;.*TryClose\(', over, re.S) and 'NextToClose(' in srcscan.code(srcscan.function(packs, 'Tick') or ''),
      'a tick closes one pack, never the loaded place\'s own; the scene\'s end closes them all')

# --- the build thread allocates nothing of ours: a bad_alloc there ends the process ---
for name in ('Gate', 'BuildThread'):
    body = srcscan.masked(srcscan.function(src, name) or 'std::vector')
    check(not re.search(r'std::(vector|string|wstring|map|make_)|\bnew\b|\breserve\(|\bresize\(', body), name + ' allocates on the worker')
start = srcscan.code(srcscan.function(src, 'BeginBatch') or '')
check(0 < start.find('job.held.reserve(job.needs.size())') < start.find('LayOut('), 'BeginBatch makes the room the worker fills, before anything is laid out')

pack_tick = srcscan.code(srcscan.function(packs, 'Tick') or '')
check(pack_tick.count('TryClose(') == 1 and re.search(r'if\(next>=0\)TryClose\(', pack_tick), 'at most one pack is closed a tick (its dtor is milliseconds)')
check('TryClose(' not in srcscan.code(srcscan.function(packs, 'Release') or 'TryClose('), 'a lease let go closes nothing in the props\' own tick')
# A name's first hit loads its model or collision: the build worker's, not StartBatch's.
check(srcscan.order(srcscan.function(src, 'BuildThread') or '', 'RouterUp', 'Gate', 'MakePreload', 'RouterDown'),
      'the build worker finds the batch\'s names (Gate) under its router, before the Preloads')
# What the worker's Preloads register with umbra goes into a queue of its own, run once the batch is over: the steps' run of the
# game's queue reads a command before its writer has filled it, or drops it (src/cull_queue.h, tests/cull_queue_test.cpp).
for file in ('streamworld_props.cpp', 'streamworld_objects.cpp'):
    code = srcscan.code(open(os.path.join(ROOT, 'src', file), encoding='utf-8').read())
    check(srcscan.before(srcscan.code(srcscan.function(code, 'BuildThread') or ''), 'cullqueue::Take own(', 'MakePreload('),
          f'{file}: the worker queues its culling registrations apart')
check(srcscan.before(srcscan.code(srcscan.function(src, 'BatchDone') or ''), 'workerend::Take(', 'PopFront()', 'cullqueue::Run(', 'FreeItem('),
      'BatchDone registers the batch once the worker is over, before any of it is let go')
# Two batches overlap: the second's thread starts building once the first's is over (the ring's order is the build order).
check(srcscan.before(srcscan.code(srcscan.function(src, 'BuildThread') or ''), 'WaitForSingleObject(j->after', 'RouterUp('),
      'a batch builds after the one before it')
check(re.search(r'while\s*\(\s*jobsOn\s*\).*WaitOver\(.*PopFront\(', srcscan.code(srcscan.function(src, 'LetGoAll') or ''), re.S), 'every batch of the ring is waited out at a scene\'s end')
# A block taken down in one tick was 15 ms (1448 singles): marked here, let go a share a tick.
check(not srcscan.calls(srcscan.function(src, 'BeginTeardown') or 'TakeDown()', 'TakeDown'), 'BeginTeardown takes nothing down itself')
check(srcscan.calls(srcscan.function(src, 'LetGoMore'), 'StepMore') and all(srcscan.calls(srcscan.function(src, f), 'LetGoMore') for f in ('TeardownStep', 'Settle')) and srcscan.calls(srcscan.function(src, 'AttachStep'), 'StepMore'),
      'the teardown and the attaching stop at the tick\'s budget')
# 1900 let go by a warp were freed in one tick: 11.7 ms (2026-12-22). What nobody sees waits: after the attaches, a share a tick.
check(srcscan.calls(srcscan.function(src, 'ReleaseRetired'), 'StepMore'), 'the freeing stops at the tick\'s budget')
# What a tick taken up by something else may not cut (run 10 of 2026-12-23: four laid out and one attached a frame beside a landed player).
check('TickBudget' not in srcscan.code(srcscan.function(src, 'BeginBatch') or 'TickBudget'), 'a batch is laid out whole (2 us an item), whatever the tick has taken')
check(re.search(r'StepMore\(done\s*,\s*least\b', srcscan.code(srcscan.function(src, 'AttachStep') or '')) and
      srcscan.before(srcscan.code(srcscan.function(src, 'AttachStep') or ''), 'AttachFirst(', 'AttachLeast(', 'StepMore('),
      'what stands round the player now is attached first, AttachLeast of it whatever the tick has taken')
check(re.search(r'for\([^)]*kJobMost\)\s*if\(!BeginBatch\(', srcscan.code(srcscan.function(src, 'StartBatch') or '')), 'every batch that may be out is sent in the tick')
check(srcscan.order(tick, 'AttachStep', 'TeardownStep', 'ReleaseRetired', 'Summary'), 'what was let go is freed with what the attaches left of the tick')
check(srcscan.before(srcscan.code(srcscan.function(src, 'StreamWorldPropsTick') or ''), 'cullqueue::Installed()', 'StartBatch('),
      'nothing is built on the worker without its own queue')
check(not any(srcscan.calls(srcscan.function(src, f), 'Gate') for f in ('StartBatch', 'BeginBatch', 'FeetStep')), 'StartBatch loads nothing on the game thread')
check(srcscan.calls(watch, 'WatchShare'), 'WatchStep reads a share of the block a tick, not all of it in one')
# The packs of the start are asked as the mission loads, and let go only once the blocks hold their own.
check(srcscan.calls(take,'InstallTable') and srcscan.order(install,'Build','Exchange','LeaseStart') and
      re.search(r'if\s*\(\s*!prepared\s*\)\s*\{[^{}]*LeaseStart\(\);',srcscan.masked(install)),
      'the initial table requests the starting packs, without replaying that start on a survey handover')
check(srcscan.order(srcscan.function(src, 'Prefetch'), 'NewBlock', 'DropStart'), 'the start\'s lease goes after the blocks have theirs')
check(srcscan.calls(srcscan.function(src, 'LetGoAll'), 'DropStart'), 'a map left before its first tick lets the start\'s lease go')

print(f'OK {checks} checks')
