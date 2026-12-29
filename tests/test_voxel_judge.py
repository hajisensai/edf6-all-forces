"""pylib/voxel_judge.py on made-up launches: every item of the voxel probe and of the acceptance said YES, NO and NODATA, and the
made-up rows held to the format strings of tests/autopilot/voxel_probe.cpp (so they cannot drift from what it writes)."""
from __future__ import annotations

import os
import re
import sys
import unittest

import numpy as np

import voxel_judge as judge

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.join(HERE, 'autopilot', 'voxel_probe.cpp')
HEARD = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'src', 'voxel_hits.cpp')

PROBE = '''\
begin P2
begin P1V
begin P1B
begin P3C
P2 threads=3 ids=11,12,13 immediate=0 deferred=900 other=0 frames=300
P2 pass=0 groups=100 small=0 tall=0 behind=0 coloured=0
P2 pass=1 groups=500 small=300 tall=300 behind=0 coloured=600
P2 mapped models=1
P2 box copy x0=0.6000 y0=0.4000 x1=0.8000 y1=0.7000
P2 box real x0=0.2000 y0=0.4000 x1=0.4000 y1=0.7000
P2 copies=900 p0=0 p1=300 p2=0 p3=300 p4=0 p5=0 faults=0
end P2 why=done phase=2 ticks=300 cleared=1
P1V vehicle wall=whole moved=12.10 origin=237.200 edge=240.980 face=241.000 parts=3 from=227.100 off=0.30 aside=0.20 half=8.00 told=300 set=300 direct=0
P1V vehicle wall=holed passed=1 origin=246.200 trail=242.300 ticks=130 off=0.30 aside=0.20 half=8.00
end P1V why=done phase=2 ticks=400 cleared=1
P1B bullets wall=whole fired=100 on_wall=100 behind=0 inline=0
P1B bullets wall=holed fired=100 on_wall=0 behind=100 inline=0
end P1B why=done phase=2 ticks=300 cleared=1
P3 compute chunks=1 p50=0.0100 p95=0.0150 runs=60
P3 compute chunks=8 p50=0.0500 p95=0.0600 runs=60
P3 compute chunks=32 p50=0.1900 p95=0.2400 runs=60
end P3C why=done phase=0 ticks=200 cleared=1
begin P1
P1 wall body=2a flags=1 filter=11 boxes=1,3
P1 shapes thread=game router=1 made=120 refused=0 whole_p50=0.0040 whole_p95=0.0060 hole_p50=0.0060 hole_p95=0.0090 b82_p50=0.0900 b82_p95=0.1200
P1 shapes thread=worker router=1 made=120 refused=0 whole_p50=0.0040 whole_p95=0.0060 hole_p50=0.0060 hole_p95=0.0090 b82_p50=0.0900 b82_p95=0.1200
P1 person wall=whole walked=13.20 origin=238.400 edge=238.980 face=239.000 parts=1 from=225.200 off=0.05 aside=0.02 half=4.00
P1 swaps=201 p50=0.0030 p95=0.0050 worst=0.0200 worker_shapes=1
P1 rays holed=0 all=100000 open=15000 same=98400 wrong=0 edge=1600 other=0 worst=0.0160
P1 rays holed=1 all=101000 open=40000 same=98500 wrong=0 edge=2500 other=0 worst=0.0170
P1 person after=200 moved=1.900
P1 person wall=holed passed=1 ticks=90 origin=241.600 trail=240.100 x=0.010 off=0.05 aside=0.02 half=4.00
end P1 why=done phase=5 ticks=1900 cleared=1
begin P3
P3 geometry=0 building=0 count=1200 stride=48 layout=position0:4@0,normal0:7@16
P3 readback frames=2 geometries=1
P3 read geometry=0 bytes=57600 used=57600 written=1 own=1
end P3 why=done phase=2 ticks=400 cleared=1
begin P2B
P2B meshes=2 without=0
P2B box top x0=0.6000 y0=0.3000 x1=0.8000 y1=0.3800
P2B copies=600 p1=300 faults=0 replaced=300
end P2B why=done phase=2 ticks=120 cleared=1
begin P4
P4 mass=24000.000 inertia=20000.000,60000.000,50000.000 centre=1.000,1.000,2.000 flags=a
P4 extents apart=0.0004
P4 bodies=8 rise=-0.0100 rest=8 lost=0 nan=0 energy_first=110.00 energy_most=110.10 step_p50=0.8000 step_p95=1.1000
P4 bodies=16 rise=-0.0100 rest=16 lost=0 nan=0 energy_first=220.00 energy_most=220.10 step_p50=0.9000 step_p95=1.3000
P4 bodies=24 rise=-0.0100 rest=24 lost=0 nan=0 energy_first=330.00 energy_most=330.10 step_p50=1.0000 step_p95=1.5000
P4 pile=wreck bodies=1 rise=-0.0100 rest=1 lost=0 nan=0 on_top=1 through=0 energy_first=60.00 energy_most=60.10 ticks=170 met=0.00
P4 pile=pair bodies=2 rise=-0.0100 rest=2 lost=0 nan=0 on_top=1 through=0 energy_first=40.00 energy_most=40.10 ticks=170 met=5.20
P4 pile=same bodies=2 rise=-0.0100 rest=2 lost=0 nan=0 on_top=1 through=0 energy_first=41.00 energy_most=41.10 ticks=170 met=5.20
P4 settled pile=frozen flags=1 filter=9d8318
P4 pile=frozen bodies=1 rise=-0.0100 rest=1 lost=0 nan=0 on_top=1 through=0 energy_first=42.00 energy_most=42.10 ticks=170 met=0.00
P4 settled pile=frozen0F flags=1 filter=9e8311
P4 pile=frozen0F bodies=1 rise=-0.0100 rest=1 lost=0 nan=0 on_top=1 through=0 energy_first=43.00 energy_most=43.10 ticks=170 met=0.00
end P4 why=done phase=4 ticks=900 cleared=1
begin A2
A2 landed=64 gap=0.0000 side=3.0000 side_ours=1 ray_meets=1 follows=0.0000 cost_p95=0.0100
end A2 why=done phase=0 ticks=94 cleared=1
begin A2M
A2M body layer=18 motion=0 asked=09419dc6 hit=09018000 table=01018000
A2M body layer=18 motion=1 asked=09419dc6 hit=09018000 table=01018000
A2M body layer=11 motion=0 asked=09419dc6 hit=084015c6 table=084015c6
end A2M why=done phase=0 ticks=8 cleared=1
begin P6
P6 view=p6-shown behind_p1=0 behind_colour=0 front_p0=60 front_p1=60 properties=b calls=900
P6 view=p6-hidden behind_p1=60 behind_colour=60 front_p0=60 front_p1=60 properties=b calls=990
P6 view=p6-uncut behind_p1=60 behind_colour=60 front_p0=60 front_p1=60 properties=b calls=1100
P6 view=p6-alone behind_p1=60 behind_colour=60 front_p0=0 front_p1=0 properties=b calls=1200
end P6 why=done phase=4 ticks=500 cleared=1
begin A1
A1 box above x0=0.4000 y0=0.1000 x1=0.6000 y1=0.2000
A1 swapped=6 without=0
end A1 why=done phase=2 ticks=300 cleared=1
begin P7
P7 before live=900 slots=1100 capacity=16384 step=1.2000
P7 added=2000 asked=2000 ms=9.00 live=2900 slots=3100 capacity=16384
P7 rays tick=3 box=2000 build=0 map=0 round=0 person=0 person_layer=8
P7 rays tick=10 box=2000 build=2000 map=2000 round=2000 person=2000 person_layer=8
P7 step_p50=1.3000 step_p95=1.5000 dropped_ms=6.00
P7 after ours=0 live=1050 was=900
end P7 why=done phase=0 ticks=70 cleared=1
begin P8
P8 path who=0 lane=0 x=0.10 z=-8.00
P8 lane=0 people=4 near=4 through=4 around=0 late=0
P8 lane=1 people=4 near=4 through=4 around=0 late=0
end P8 why=done phase=0 ticks=10 cleared=1
begin P5
P5 body=stock by=bullet message=1 damage=1 root=0 hp=393.00 sight=stock before=398.00 found=0
P5 body=stock by=rocket message=1 damage=1 root=0 hp=380.00 sight=stock before=398.00 found=0
P5 body=ours by=bullet message=1 damage=1 root=0 hp=375.00 sight=ours before=398.00 found=1
P5 body=ours by=rocket message=1 damage=1 root=0 hp=370.00 sight=ours before=398.00 found=1
P5 body=reshaped by=bullet message=1 damage=1 root=0 sight=stock before=398.00
P5 final there=0 bodies=0 flag=-1
end P5 why=done phase=5 ticks=700 cleared=1
done after=5400'''

ACCEPT = '''\
VXPROBE begin idle
VXACC self ticks=900
VXACC way name=blast ok=1 why=none building=0 ticks=14
VXACC way name=round ok=1 why=none building=1 ticks=15
VXACC way name=damage ok=1 why=none building=4 ticks=13
VXACC takeover ok=1 alone=2 ticks=30
VXACC heard sent=1 area=1 slot=3 melts=0 queued=1 rounds=2 weak=0 harmless=0 wild=0 twice=0 full=0 later=1 strays=0 razes=0 reachless=0 nobody=0 hits=3 asked=3 stood=3 again=0 refused=0 why=none
VXACC foreign at=close pixels=120 places=0 from=-8.10,0.31,-11.21 to=-5.02,0.72,-11.12
VXACC idle taken=0 ticks=300 tick_p50=0.0030 tick_p95=0.0040 tick_worst=0.0600 frame_p50=8.000 frame_p95=8.600 frame_worst=11.000
VXACC ram wall=stock try=0 into=0.690 rest=2.150 stay=0.020 stay_rest=1.000 yaw=0.5 parts=3
VXACC stock moved=17.00 origin=-3.900 into=0.700 rest=2.150 stay=0.020 stay_rest=1.000 tries=3 parts=3 ours=0
VXACC part wall=ours body=1a hull=0 filter=18 flags=2 into=2.100 size=0.50,0.40,4.00
VXACC person wall=whole walked=13.00 origin=-0.420 into=-0.020 taken=2 parts=1
VXACC person wall=holed passed=1 trail=0.540 deep=0.500 clear=1 ticks=300
VXACC vehicle wall=whole moved=17.00 origin=-3.900 into=0.710 rest=2.100 stay=0.010 stay_rest=1.100 tries=3 taken=2 parts=3
VXACC fall rise=-0.1000 moving=0 lying=2 elsewhere=0 ticks=420 taken=2 seen=3
VXACC settled lying=2 tried=1 on=1 through=0 off=0 lies=30 seen=44 aside=0.02 surface=2.400 lowest=2.390 over=2.100 gap=-0.010 hangs=0.020 met=600 level=40 high=30
VXACC rays when=fresh all=980 open=400 same=980 fallen=15 other=5 apart_p99=0.0210 apart_worst=0.0300
VXACC vehicle wall=holed passed=1 trail=0.560 deep=0.500 clear=1 ticks=200
VXACC bullets at=wall fired=100 on_block=100 behind=0 inline=0 fallen=0 slot13=100 slot16=100 hp_lost=0.0000 gone=0
VXPROBE hit slot=9 building=1 thread=7 damage=0.001 radius=0.00 flags=5 at=1.00,2.00,3.00 contacts=1 body=20
VXPROBE hit slot=13 building=1 thread=7 damage=0.001 radius=0.00 flags=5 at=1.00,2.00,3.00 contacts=1 body=20
VXACC bullets at=hole fired=100 on_block=0 behind=100 inline=0 fallen=0 slot13=0 slot16=0 hp_lost=0.0000 gone=0
VXPROBE ACC box fronts x0=0.1000 y0=0.2000 x1=0.9000 y1=0.8000
VXACC ten what=ten base_p50=4.100 base_p95=8.600 base_frames=600 limit=16.600
VXACC ten seg=0 kind=whole frames=200 p50=4.100 p95=8.600 worst=11.000 own_p95=0.020 own_worst=0.050 over=0 cpu=0.250 cpu_others=0.050
VXACC ten seg=1 kind=whole frames=200 p50=4.100 p95=8.500 worst=10.900 own_p95=0.020 own_worst=0.050 over=0 cpu=0.250 cpu_others=0.050
VXACC ten seg=2 kind=whole frames=200 p50=4.100 p95=8.700 worst=11.100 own_p95=0.020 own_worst=0.050 over=0 cpu=0.250 cpu_others=0.050
VXACC ten seg=3 kind=breaks frames=600 p50=4.200 p95=9.900 worst=15.000 own_p95=0.900 own_worst=3.100 over=0 cpu=0.250 cpu_others=0.050
VXACC ten seg=4 kind=lies frames=300 p50=4.200 p95=9.100 worst=12.000 own_p95=0.200 own_worst=0.400 over=0 cpu=0.250 cpu_others=0.050
VXACC ten seg=5 kind=breaks frames=600 p50=4.200 p95=9.900 worst=15.100 own_p95=0.900 own_worst=1.100 over=0 cpu=0.250 cpu_others=0.050
VXACC ten seg=6 kind=lies frames=300 p50=4.200 p95=9.100 worst=12.100 own_p95=0.200 own_worst=0.410 over=0 cpu=0.250 cpu_others=0.050
VXACC ten seg=7 kind=breaks frames=600 p50=4.200 p95=9.900 worst=15.200 own_p95=0.900 own_worst=1.200 over=0 cpu=0.250 cpu_others=0.050
VXACC ten seg=8 kind=lies frames=300 p50=4.200 p95=9.100 worst=12.200 own_p95=0.200 own_worst=0.420 over=0 cpu=0.250 cpu_others=0.050
VXACC ten seg=9 kind=breaks frames=600 p50=4.200 p95=9.900 worst=15.300 own_p95=0.900 own_worst=1.300 over=0 cpu=0.250 cpu_others=0.050
VXACC ten seg=10 kind=lies frames=300 p50=4.200 p95=9.100 worst=12.300 own_p95=0.200 own_worst=0.430 over=0 cpu=0.250 cpu_others=0.050
VXACC sync failed=0 waited=4 taken=12 commit_worst=0.900 tick_worst=3.100 plain=0.800 plain_cpu=0.700 take=3.100 take_cpu=2.900 worker_worst=9.000 gpu=0.300 soot=0.120 cpu_mb=20.00 gpu_mb=60.00
VXACC seams beside=0.0000 all=300 met=291
VXACC seams beside=0.0001 all=300 met=300
VXACC seams beside=0.0010 all=300 met=300
VXACC seams beside=0.0100 all=300 met=300
VXACC gap rays=120 ticks=30 after=10 missed=0 first=0 moved=0.120 step0=0 step1=0 step2=0 seen=2,2,2
VXACC touching bodies=8 rise=0.0010 aside=0.0020 fell=1.180
VXACC beyond culling=1 clear=20 of=45 units=12
VXACC beyond culling=0 clear=20 of=45 units=12
VXPROBE ACC box beyond x0=0.1000 y0=0.2000 x1=0.9000 y1=0.8000
VXACC vista taken=2 p50=4.000 p95=5.000 frames=300
VXACC vista taken=12 p50=4.600 p95=5.900 frames=300
VXACC away flown epoch=3 was=1 at=10.0,20.0
VXACC moved building=0
VXACC rays when=back all=980 open=300 same=980 fallen=15 other=5 apart_p99=0.0210 apart_worst=0.0300
VXACC moved building=1
VXACC rays when=back all=970 open=400 same=970 fallen=25 other=5 apart_p99=0.0220 apart_worst=0.0310
VXACC under try=0 held=0 ticks=0 inside=0 free=1
VXACC under try=1 held=1 ticks=80 inside=0 free=2
'''
ACCEPT += ''.join(f'VXACC depth stage={s} at={a} flat={f} flat_p99={.02 if f else -1:.4f} flat_worst={.04 if f else -1:.4f} rough={r} rough_p99={.21 if r else -1:.4f} rough_worst={.45 if r else -1:.4f} bare=0 ghost=0 other=30 open=50\n'
                  for s, f, r in (('whole', 1100, 0), ('holed', 700, 300), ('fallen', 200, 600), ('heap', 150, 300)) for a in (judge.SEEN_FROM if s in ('fallen', 'heap') else (*judge.SEEN_FROM, *judge.SIDES)))
ACCEPT += ''.join(f'VXACC layer state={s} by={b} fired={n} stopped={n if s == "hard" else 0} through={0 if s == "hard" else n} inline=0 plate=1\n'
                  for s in judge.STATES for b, n in (('bullet', 100), ('rocket', 13)))
ACCEPT += ''.join(f'VXACC layer state={s} by={b} passed={s != "hard":d} into={-.02 if s == "hard" else 2.5:.3f} trail={-1. if s == "hard" else .1:.3f} up=0.10 parts=1 plate=1\n'
                  for s in judge.STATES for b in ('person', 'vehicle'))
ACCEPT += '''VXACC deep state=hard hull=0.710 rest=1.900 yaw=1.5 tries=3
VXACC layer state=stock by=vehicle passed=0 into=3.400 trail=-4.400 up=0.10 parts=1 plate=1
VXACC deep state=stock hull=0.700 rest=1.950 yaw=-0.7 tries=3
VXPROBE ACC box man x0=0.1000 y0=0.2000 x1=0.3000 y1=0.8000
VXPROBE ACC box soot x0=0.4000 y0=0.7000 x1=0.8000 y1=0.9000
VXPROBE ACC box alone x0=0.4000 y0=0.7000 x1=0.8000 y1=0.9000
VXPROBE ACC box open x0=0.6000 y0=0.6000 x1=0.8000 y1=0.8000
VXACC marks at=95.0,0.0,-35.0 open=-50.0,0.0,-60.0 soot=0.120
VXACC heap fell=2 columns=1800 raised=40 grid=40 agree=40 blocks=2 spot=1 x=-8.50
VXACC spot block=1a2b own=1 size=20.5 met=300 level=120 high=80 will=1 top=1.10
VXACC tread on=rubble by=box tried=1 lies_on=1 through=0 off=0 lies=30 seen=44 aside=0.01 surface=0.900 lowest=0.890 gap=-0.010
VXACC tread on=rubble by=car tried=1 lies_on=1 through=0 off=0 lies=30 seen=44 aside=0.01 surface=0.900 lowest=0.890 gap=-0.010
VXACC tread on=rubble by=man tried=1 lies_on=1 through=0 off=0 lies=30 seen=44 aside=0.01 surface=0.900 lowest=0.890 gap=-0.010
VXACC tread on=block by=box tried=1 lies_on=1 through=0 off=0 lies=30 seen=44 aside=0.01 surface=0.900 lowest=0.890 gap=-0.010
VXACC tread on=block by=car tried=1 lies_on=1 through=0 off=0 lies=30 seen=44 aside=0.01 surface=0.900 lowest=0.890 gap=-0.010
VXACC tread on=block by=man tried=1 lies_on=1 through=0 off=0 lies=30 seen=44 aside=0.01 surface=0.900 lowest=0.890 gap=-0.010
'''
ACCEPT += '\n'.join(f'VXPROBE A2M body layer={18 + i // 3} motion={i % 3} asked=1aff9dc6 hit=08000000 table=08000001' for i in range(18))

UNCAPPED = '12:00:00 FRAMERATE FrameRateCap=-1: frame gate=1, guards 3/3, input takes 2/2, sync=1, camera interpolation=1'
DRAWN = 'VOXEL DRAW frame=60 flip=50 buildings=2 bodies=5 waiting=0 hidden=8 redrawn=8 nested=0 ranges=30 unserved=0 crowded=0 ms=0.050 faults=0 ok=1'
PLUGIN = ['12:00:00 VOXEL havok: world filter=1', '12:00:00 VOXEL MODEL read: parts=1 meshes=2', f'12:00:01 {DRAWN}',
          '12:00:01 VOXEL BUILD frame=50 done=1 failed=0 refused=0 left=0 ms=0.90', '12:00:01 VOXEL shown n=1 frame=49']
SELF = ['12:00:00 VXSELF name=havok ok=1 why=every address is what was read', '12:00:00 VXSELF name=draw ok=1 why=frames=20 hidden=4', '12:00:00 VXSELF done rows=2 failed=0']
LONG = 'VXACC long seg=5 ms=60.00 ours=0.40 own=0.40 unsure=0.00 run=9.00 held=0.00 kept=48.00 wait=3.00 unseen=0.00 busy=0 taking=0 gpu=0.500 tick=0.100 commit=0.000 moving=0 game=5.0,20.0,0.0,0.0,35.0 render=4.0,55.0,0.0,0.0,1.0 why=0:35/- step=1.20 drawn=0.30 present=2.00 late=-1 robbed=0.00 starved=0.00 step_robbed=0.00 full=0.00 idle=6.00 mine=4.00 others=6.00 cores=16 stepped=1.20\n'
BLOCKS = [f'12:00:03 VOXEL {row}' for row in ('block key=80aa body=1 fell cells=465', 'block key=80aa body=1 broke cells=140', 'rest key=80aa body=1 as=heap cells=140 fits=102 stays=139 near=0',
                                              'block key=80aa body=2 fell cells=82', 'rest key=80aa body=2 as=lie cells=82 fits=8 stays=80 near=0',
                                              'block key=80aa body=3 fell cells=9', 'block key=80aa body=3 ended cells=9')]
MARKS = ['12:00:00 HOOK voxel marks installed: 5 calls', '12:00:01 VOXEL MARK the first blast mark kept off a building: at 1.0,2.0,3.0 size=4.00',
         "12:00:02 VOXEL MARK the first blast mark left as the stock's: at 9.0,2.0,3.0 size=4.00", "12:00:30 VOXEL MARK kept off: 14 blast marks, left as the stock's: 2"]
LEDGER = [UNCAPPED, '12:00:01 VOXEL ledger key=80aa seq=1 hash=11 why=commit', '12:00:02 VOXEL ledger key=80aa seq=2 hash=22 why=commit',
          '12:00:09 VOXEL ledger key=80aa seq=2 hash=22 why=origin', '12:00:12 VOXEL ledger key=80aa seq=2 hash=22 why=reload']


def lines(text: str = PROBE) -> list[str]:
    return [f'[  12.345] VXPROBE {row}' for row in text.splitlines()]


def view(*patches: tuple[tuple[float, float, float, float], tuple[int, int, int]]) -> np.ndarray:
    """A sky-grey 320 x 200 picture with filled boxes."""
    img = np.full((200, 320, 3), 150, np.uint8)
    for (x0, y0, x1, y1), colour in patches:
        img[int(y0 * 200):int(y1 * 200), int(x0 * 320):int(x1 * 320)] = colour
    return img


HOUSE, COPY = ((.2, .4, .4, .7), (120, 80, 60)), ((.6, .4, .8, .7), (122, 82, 61))
SHADE = ((.8, .62, .9, .7), (100, 100, 100))


def photos() -> dict[str, np.ndarray]:
    return {'p2-off': view(HOUSE), 'p2-copy': view(HOUSE, SHADE, COPY), 'p2b-off': view(HOUSE), 'p2b-own': view(HOUSE, ((.6, .28, .8, .7), (120, 80, 60))),
            'a1-off': view(((.4, .3, .6, .8), (90, 90, 90))), 'a1-on': view(((.4, .1, .6, .6), (90, 90, 90)))}


MORE = {'vertices': {0: 'edf6bldpk_sample_0001 mesh 0'}}


def answer(item: str, *changes: tuple[str, str], seen: dict | None = None, more: dict | None = None) -> judge.Verdict:
    text = PROBE
    for was, now in changes:
        if was not in text:
            raise AssertionError(f'not in the made-up log: {was}')
        text = text.replace(was, now)
    got = judge.probe(lines(text), photos() if seen is None else seen, MORE if more is None else more)
    return next(v for v in got if v.item == item)


def formats() -> list[re.Pattern]:
    """Each Row("...") of the probe as a pattern of the rows it can write."""
    with open(SOURCE, encoding='utf-8') as f:
        source = f.read()
    with open(HEARD, encoding='utf-8') as f:
        heard = re.sub(r'"\s*\n\s*"', '', f.read())
    source = source.replace('heard sent=%u %s', 'heard sent=%u ' + re.search(r'"(area=%u [^"]*)"', heard)[1])         # the plugin's own words
    out = []
    for text in re.findall(r'Row\("((?:VXPROBE|VXACC) [^"]*)"', re.sub(r'"\s*\n\s*"', '', source)):
        parts = re.split(r'(%[-0-9.]*(?:ll|l|z)?[a-zA-Z])', text)
        out.append(re.compile(''.join('-?[0-9.]+' if re.fullmatch(r'%.*[dufzl]', p) else r'\S+' if p.startswith('%') else re.escape(p) for p in parts) + r'\Z'))
    return out


class Contract(unittest.TestCase):
    def test_every_made_up_row_is_one_the_probe_writes(self) -> None:
        known = formats()
        self.assertGreater(len(known), 60)
        for row in [f'VXPROBE {r}' for r in PROBE.splitlines()] + ACCEPT.splitlines() + LONG.splitlines():
            self.assertTrue(any(p.match(row) for p in known), row)

    def test_a_row_it_does_not_write_is_found(self) -> None:
        self.assertFalse(any(p.match('VXPROBE P1 rays holed=0 all=1 equal=1') for p in formats()))

    def test_items_are_the_probes(self) -> None:
        with open(SOURCE, encoding='utf-8') as f:
            table = f.read().split('\nItem kItems[]={')[1].split('};')[0]
        self.assertEqual(tuple(re.findall(r'\{"(\w+)",', table)), judge.runs(judge.ITEMS))
        self.assertEqual({i for i in judge.ITEMS} | {p for ps in judge.RUNS.values() for p in ps}, set(judge.runs(judge.ITEMS)))


class Probe(unittest.TestCase):
    def test_all_yes(self) -> None:
        got = judge.probe(lines(), photos(), MORE)
        self.assertEqual([(v.item, v.answer) for v in got], [(i, judge.YES) for i in judge.ITEMS], '\n'.join(v.line() for v in got))
        self.assertTrue(judge.gates_answered(got))
        self.assertEqual(judge.ruling(got), 'change shapes in place; draw with units of our own; let Havok move what falls')

    def check(self, item: str, want: str, *changes: tuple[str, str], says: str = '', **k: dict) -> None:
        v = answer(item, *changes, **k)
        self.assertEqual(v.answer, want, v.line())
        self.assertIn(says, v.why)

    def test_p1_no(self) -> None:
        for change in (('same=98500 wrong=0', 'same=98490 wrong=10'),
                       ('edge=238.980', 'edge=239.200'),
                       ('after=200 moved=1.900', 'after=200 moved=0.010'),
                       ('person wall=holed passed=1', 'person wall=holed passed=0'),
                       ('vehicle wall=holed passed=1', 'vehicle wall=holed passed=0'),
                       ('wall=holed fired=100 on_wall=0 behind=100', 'wall=holed fired=100 on_wall=3 behind=97'),
                       ('wall=whole fired=100 on_wall=100 behind=0', 'wall=whole fired=100 on_wall=99 behind=1')):
            with self.subTest(change[1]):
                self.check('P1', judge.NO, change, says='exchange the body')

    def test_a_bonnet_in_the_wall_is_a_no(self) -> None:
        """The vehicle's own place is 4 m short of the wall while its bonnet is 1 m inside it."""
        self.check('P1', judge.NO, ('origin=237.200 edge=240.980', 'origin=237.200 edge=242.000'), says='vehicle at the wall: +1.00 m')
        self.check('P1', judge.YES, ('origin=237.200 edge=240.980', 'origin=241.050 edge=240.980'))      # where its own place is says nothing

    def test_p1_nodata(self) -> None:
        for change in (('edge=238.980', 'edge=238.400'), ('edge=240.980', 'edge=240.000'), ('edge=238.980 face=239.000 parts=1', 'edge=none face=239.000 parts=0'),
                       ('from=225.200 off=0.05', 'from=225.200 off=600.86'), ('from=225.200 off=0.05', 'from=239.500 off=0.05'), ('from=227.100 off=0.30', 'from=227.100 off=600.10'),
                       ('x=0.010 off=0.05 aside=0.02', 'x=0.010 off=0.05 aside=4.60'), ('ticks=130 off=0.30', 'ticks=130 off=9.00'),
                       ('on_wall=100 behind=0', 'on_wall=0 behind=0'), ('on_wall=100 behind=0', 'on_wall=80 behind=0'), ('behind=100 inline=0', 'behind=100 inline=1'),
                       ('P1 rays holed=0', 'P1 lost holed=0'), ('P1 swaps=201', 'P1 swaps=150'), ('all=101000 open=40000', 'all=101000 open=0'),
                       ('wrong=0 edge=2500', 'wrong=0 edge=9000'), ('edge=1600 other=0', 'edge=1600 other=30000'),
                       ('end P1 why=done', 'end P1 why=late'), ('end P1V why=done', 'end P1V why=fault'), ('end P1B why=done', 'end P1B why=late'), ('begin P1B\n', ''), ):
            changes = [change] if change[0] != 'begin P1B\n' else [change, ('end P1B why=done phase=2 ticks=300 cleared=1\n', '')]
            with self.subTest(change[1]):
                self.check('P1', judge.NODATA, *changes)

    def test_a_walk_under_the_ground_is_no_answer(self) -> None:
        """The first launch: he walked 40 m on the plain 600 m under the wall, and that was read as through the wall and as stopped at its hole."""
        was = ('walked=13.20 origin=238.400 edge=238.980 face=239.000 parts=1 from=225.200 off=0.05', 'walked=40.70 origin=265.700 edge=266.199 face=239.000 parts=19 from=225.200 off=600.86')
        hole = ('passed=1 ticks=90 origin=241.600 trail=240.100 x=0.010 off=0.05', 'passed=0 ticks=300 origin=295.700 trail=-0.217 x=0.000 off=600.86')
        self.check('P1', judge.NODATA, was, hole, says='+600.9 m off the foot of the wall')
        # Nor does his walking there after the changes say anything of the wall.
        got = judge.probe(lines(PROBE.replace(*hole)), photos(), MORE)
        self.assertEqual({n: x for n, x, _ in got[0 if got[0].item == 'P1' else 1].parts}['person after 200 changes'], judge.NODATA)
        # The same reach on the ground is a man through a wall.
        self.check('P1', judge.NO, (was[0], was[1].replace('600.86', '0.05')), says='exchange the body')

    def test_what_p1_did_answer_is_said(self) -> None:
        got = judge.probe(lines(PROBE.replace('edge=240.980', 'edge=230.000')), photos(), MORE)
        said = judge.ruling(got)
        self.assertIn('没有结论', said)
        self.assertIn('rays at the whole wall YES', said)
        self.assertIn('person at the wall YES', said)
        self.assertIn('rounds at the hole YES', said)
        self.assertNotIn('vehicle at the wall YES', said)
        self.assertNotIn('change shapes in place', said)

    def test_a_no_outlives_a_late_end(self) -> None:
        self.check('P1', judge.NO, ('after=200 moved=1.900', 'after=200 moved=0.010'), ('end P1 why=done', 'end P1 why=late'))

    def test_a_launch_that_died(self) -> None:
        cut = PROBE.split('P1 swaps')[0]
        got = {v.item: v for v in judge.probe(lines(cut), photos(), MORE)}
        self.assertEqual(got['P2'].answer, judge.YES)
        self.assertEqual(got['P1'].answer, judge.NODATA)
        self.assertIn('the launch ended in it', got['P1'].why)
        self.assertIn('never begun', got['P7'].why)
        self.assertFalse(judge.gates_answered(list(got.values())))
        self.assertIn('没有结论', judge.ruling(list(got.values())))

    def test_a_fault_is_one_items(self) -> None:
        got = {v.item: v for v in judge.probe(lines(PROBE.replace(
            'end P4 why=done', 'fault in=P4 code=c0000005 at=EDF+11b1270 touched=0 thread=1\nend P4 why=fault').replace('P4 bodies=24 rise', 'P4 lost rise')), photos(), MORE)}
        self.assertEqual(got['P4'].answer, judge.NODATA)
        self.assertIn('EDF+11b1270', got['P4'].why)
        self.assertEqual([i for i, v in got.items() if v.answer != judge.YES], ['P4'])

    def test_a_worker_that_cannot(self) -> None:
        self.check('P1', judge.YES, ('thread=worker router=1 made=120', 'thread=worker router=0 made=0'), says='NOT on a worker')

    def test_p2(self) -> None:
        self.check('P2', judge.YES, says='casts a shadow')
        self.check('P2', judge.NO, seen={**photos(), 'p2-copy': view(HOUSE)}, says='plan §13 1')
        self.check('P2', judge.NODATA, ('p1=300 p2', 'p1=0 p2'))
        self.check('P2', judge.NODATA, ('P2 copies=900 p0=0 p1=300 p2=0 p3=300', 'P2 copies=0 p0=0 p1=0 p2=0 p3=0'))
        self.check('P2', judge.NODATA, ('behind=0 coloured=600', 'behind=0 coloured=0'), says='colour')
        self.check('P2', judge.NODATA, ('box real x0=0.2000 y0=0.4000 x1=0.4000 y1=0.7000', 'box real none'))
        self.check('P2', judge.NODATA, ('box copy x0=0.6000 y0=0.4000 x1=0.8000', 'box copy x0=0.9500 y0=0.4000 x1=1.3000'))
        self.check('P2', judge.NODATA, ('box real x0=0.2000 y0=0.4000 x1=0.4000', 'box real x0=-0.4000 y0=0.4000 x1=-0.2000'))
        self.check('P2', judge.NO, ('p5=0 faults=0', 'p5=0 faults=1'))
        self.check('P2', judge.NO, seen={**photos(), 'p2-copy': view(HOUSE, (COPY[0], (255, 0, 255)))}, says='colours')
        self.check('P2', judge.YES, seen={**photos(), 'p2-copy': view(HOUSE, COPY)}, says='NO shadow')
        self.check('P2', judge.NODATA, seen={k: v for k, v in photos().items() if k != 'p2-copy'})
        self.check('P2', judge.NODATA, ('groups=500 small=300', 'groups=500 small=0'))
        self.check('P2', judge.NODATA, ('box copy x0=0.6000 y0=0.4000 x1=0.8000 y1=0.7000', 'box copy none'))
        dark = (photos()['p2-off'] * .6).astype(np.uint8)           # night fell: every pixel changed, the copy's place among them
        dark[80:110, 192:256] = photos()['p2-off'][80:110, 192:256]
        self.check('P2', judge.NODATA, seen={**photos(), 'p2-copy': dark}, says='whole view')

    def test_p3(self) -> None:
        self.check('P3', judge.NO, more={'vertices': {0: None}})
        self.check('P3', judge.NODATA, more={'vertices': None})
        self.check('P3', judge.NO, ('bytes=57600 used=57600', 'bytes=57600 used=0'), says='empty')      # its size is known before it is read
        self.check('P3', judge.NODATA, ('chunks=8 p50=0.0500 p95=0.0600 runs=60', 'chunks=8 p50=-1.0000 p95=-1.0000 runs=0'))
        self.check('P3', judge.NODATA, ('end P3C why=done', 'end P3C why=late'))
        self.check('P3', judge.NODATA, ('P3 compute chunks=32', 'P3 lost chunks=32'))
        self.check('P3', judge.NO, ('P3 compute chunks=1 p50=0.0100 p95=0.0150 runs=60', 'P3 compute refused'))

    def test_drawing_alternatives(self) -> None:
        self.check('P2B', judge.NO, seen={**photos(), 'p2b-own': photos()['p2-copy']})
        self.check('P2B', judge.NODATA, ('P2B meshes=2 without=0', 'P2B meshes=0 without=2'), ('P2B copies=600 p1=300', 'P2B copies=0 p1=0'))
        self.check('P2B', judge.NODATA, ('P2B meshes=2 without=0', 'P2B meshes=2 without=1'))
        self.check('P2B', judge.NODATA, ('P2B copies=600 p1=300', 'P2B copies=0 p1=0'))
        self.check('P2B', judge.NO, ('p1=300 faults=0', 'p1=300 faults=1'))
        self.check('P2B', judge.NODATA, seen={k: v for k, v in photos().items() if k != 'p2b-off'})     # P2's photo is not its own
        dusk = {k: (v * .6).astype(np.uint8) if k.startswith('p2b') else v for k, v in photos().items()}
        self.check('P2B', judge.YES, seen=dusk)                                                         # nor is P2's light
        self.check('P2B', judge.NO, seen={**dusk, 'p2b-own': dusk['p2b-off']})
        self.check('P2B', judge.NODATA, ('P2B copies=600 p1=300 faults=0 replaced=300', 'P2B nothing'))
        self.check('P2B', judge.NODATA, ('faults=0 replaced=300', 'faults=0 replaced=0'), says='replaced')     # the stock's buffers drew the copy
        self.check('P2B', judge.NODATA, ('faults=0 replaced=300', 'faults=0 replaced=0'), seen={**photos(), 'p2b-own': photos()['p2-copy']})
        self.check('A1', judge.NO, seen={**photos(), 'a1-on': photos()['a1-off']}, says='§14')
        self.check('A1', judge.NODATA, ('swapped=6', 'swapped=0'))
        self.check('A1', judge.NODATA, ('swapped=6 without=0', 'swapped=6 without=3'), seen={**photos(), 'a1-on': photos()['a1-off']})
        self.check('A1', judge.YES, says='not yet shown')

    def test_p4_a2(self) -> None:
        for change in (('bodies=16 rise=-0.0100', 'bodies=16 rise=0.0600'), ('rest=24', 'rest=20'), ('bodies=8 rise=-0.0100 rest=8 lost=0', 'bodies=8 rise=-0.0100 rest=8 lost=1'),
                       ('energy_most=220.10', 'energy_most=260.00'), ('P4 mass=24000.000', 'P4 mass=0.000')):
            with self.subTest(change[1]):
                self.check('P4', judge.NO, change, says='keyframed')
        self.check('P4', judge.NODATA, ('P4 bodies=24 rise', 'P4 lost rise'))
        for change in (('pile=wreck bodies=1 rise=-0.0100', 'pile=wreck bodies=1 rise=0.4000'), ('pile=pair bodies=2 rise=-0.0100', 'pile=pair bodies=2 rise=2.0000'),
                       ('pile=pair bodies=2 rise=-0.0100 rest=2', 'pile=pair bodies=2 rise=-0.0100 rest=1'), ('energy_most=40.10', 'energy_most=60.00'),
                       ('pile=wreck bodies=1 rise=-0.0100 rest=1 lost=0 nan=0 on_top=1 through=0', 'pile=wreck bodies=1 rise=-0.0100 rest=1 lost=0 nan=0 on_top=0 through=1')):
            with self.subTest(change[1]):
                self.check('P4', judge.NO, change, says='keyframed')
        self.check('P4', judge.NODATA, ('pile=wreck bodies=1 rise=-0.0100 rest=1 lost=0 nan=0 on_top=1 through=0', 'pile=wreck bodies=1 rise=-0.0100 rest=1 lost=0 nan=0 on_top=0 through=0'), says='slid')
        self.check('P4', judge.NODATA, ('P4 pile=pair', 'P4 lost=pair'))
        self.check('P4', judge.NODATA, ('extents apart=0.0004', 'extents apart=0.0300'))
        self.check('P4', judge.NODATA, ('P4 extents', 'P4 lost'))
        for pile, name in (('frozen', 'layer kept'), ('frozen0F', "the walls' layer")):          # what a settled block is to be: no word against Havok
            row = f'pile={pile} bodies=1 rise=-0.0100 rest=1 lost=0 nan=0 on_top=1 through=0'
            self.check('P4', judge.NO, (row, row.replace('on_top=1 through=0', 'on_top=0 through=1')), says=name)
            self.assertNotIn('keyframed', answer('P4', (row, row.replace('on_top=1 through=0', 'on_top=0 through=1'))).why)
        self.check('P4', judge.NO, ('pile=same bodies=2 rise=-0.0100 rest=2 lost=0 nan=0 on_top=1 through=0', 'pile=same bodies=2 rise=-0.0100 rest=2 lost=0 nan=0 on_top=0 through=1'), says='one building')
        self.check('P4', judge.NODATA, ('energy_most=40.10 ticks=170 met=5.20', 'energy_most=40.10 ticks=170 met=0.10'), says='both moved')     # never put: they met at rest
        self.check('P4', judge.NODATA, ('P4 pile=frozen0F', 'P4 lost=frozen0F'))
        self.check('A2', judge.NODATA, ('side=3.0000 side_ours=1 ray_meets=1', 'side=-1.0000 side_ours=0 ray_meets=0'))
        self.check('A2', judge.YES, ('side_ours=1 ray_meets=1', 'side_ours=1 ray_meets=0'))             # it was hit, whatever the table says
        self.assertTrue(any('1b' in f and 'table' in f for f in answer('A2').facts), answer('A2').facts)
        self.check('A2', judge.NO, ('landed=64 gap=0.0000', 'landed=64 gap=0.2000'))
        self.check('A2', judge.NO, ('side_ours=1', 'side_ours=0'))
        self.check('A2', judge.NODATA, ('A2 landed=64', 'A2 body refused'))

    def test_p5(self) -> None:
        self.check('P5', judge.NO, ('body=ours by=rocket message=1 damage=1', 'body=ours by=rocket message=0 damage=0'), says='keep the stock body')
        self.check('P5', judge.NO, ('body=ours by=rocket message=1 damage=1', 'body=ours by=rocket message=0 damage=0'),
                   ('body=reshaped by=bullet message=1 damage=1', 'body=reshaped by=bullet message=0 damage=0'), says='slot 9')
        self.check('P5', judge.NODATA, ('body=stock by=bullet message=1 damage=1', 'body=stock by=bullet message=0 damage=0'), says='missed')
        for sight in ('none', 'stock', 'other'):                # hit or not: it was not our body the shot was sent at
            self.check('P5', judge.NODATA, ('hp=375.00 sight=ours', f'hp=375.00 sight={sight}'), says=sight)
            self.check('P5', judge.NODATA, ('body=ours by=rocket message=1 damage=1 root=0 hp=370.00 sight=ours', f'body=ours by=rocket message=0 damage=0 root=0 hp=370.00 sight={sight}'))
        self.check('P5', judge.NO, ('body=ours by=rocket message=1 damage=1', 'body=ours by=rocket message=0 damage=0'), ('root=0 sight=stock', 'root=0 sight=none'),
                   says='find the building by the hit body')

    def test_p5_on_a_building_that_is_down(self) -> None:
        """The first launch: its strength was 0 before the shots at ours, and slot 13 is not asked of one that is down."""
        gone = ('body=ours by=rocket message=1 damage=1 root=0 hp=370.00 sight=ours before=398.00', 'body=ours by=rocket message=1 damage=0 root=0 hp=0.00 sight=ours before=0.00')
        self.check('P5', judge.NODATA, gone, says='down before')
        self.check('P5', judge.NO, (gone[0], gone[1].replace('before=0.00', 'before=398.00')), ('damage=1 root=0 sight=stock', 'damage=0 root=0 sight=stock'), says='slot 9: measured, 2 of 2')
        self.check('P5', judge.NO, (gone[0] + ' found=1', gone[1].replace('before=0.00', 'before=398.00') + ' found=0'), ('damage=1 root=0 sight=stock', 'damage=0 root=0 sight=stock'), says='1 of 2')

    def test_p6_p7_p8(self) -> None:
        self.check('P6', judge.NO, ('p6-hidden behind_p1=60', 'p6-hidden behind_p1=0'), says='occlusion')
        self.check('P6', judge.NODATA, ('p6-hidden behind_p1=60', 'p6-hidden behind_p1=0'), ('p6-uncut behind_p1=60', 'p6-uncut behind_p1=0'))
        self.check('P6', judge.NODATA, ('p6-alone behind_p1=60', 'p6-alone behind_p1=0'))
        self.check('P6', judge.NODATA, ('p6-shown behind_p1=0', 'p6-shown behind_p1=60'), says='does not hide')
        self.check('P6', judge.NODATA, ('p6-alone behind_p1=60 behind_colour=60', 'p6-alone behind_p1=60 behind_colour=0'), says='colour')
        self.check('P6', judge.NODATA, ('p6-shown behind_p1=0 behind_colour=0 front_p0=60 front_p1=60', 'p6-shown behind_p1=0 behind_colour=0 front_p0=60 front_p1=0'))
        self.check('P7', judge.NO, ('added=2000', 'added=1300'), says='join the chunks')
        self.check('P7', judge.NO, ('tick=10 box=2000 build=2000 map=2000 round=2000', 'tick=10 box=2000 build=2000 map=2000 round=1990'), says='rounds')
        self.check('P7', judge.NODATA, ('tick=10 box=2000 build=2000', 'tick=10 box=1200 build=1200'), says='box')
        self.check('P7', judge.NODATA, ('P7 rays tick', 'P7 lost tick'))
        self.check('P7', judge.NO, ('after ours=0', 'after ours=2000'))
        self.check('P7', judge.NODATA, ('P7 added=2000', 'P7 lost=2000'))
        self.check('P8', judge.NO, ('lane=0 people=4 near=4 through=4', 'lane=0 people=4 near=4 through=0'), says='way finder')
        self.check('P8', judge.NODATA, ('lane=0 people=4 near=4 through=4', 'lane=0 people=0 near=0 through=0'), says='nobody')
        self.check('P8', judge.NODATA, ('lane=0 people=4 near=4 through=4 around=0 late=0', 'lane=0 people=4 near=1 through=0 around=0 late=3'), says='past it')

    def test_rulings(self) -> None:
        def by(*without: str, **k: str) -> str:
            return judge.ruling([judge.Verdict(i, k.get(i, judge.YES), '') for i in judge.ITEMS if i not in without])
        own = 'draw with units of our own'
        self.assertIn(own, by())
        self.assertIn('exchange bodies', by(P1=judge.NO))
        self.assertIn('fallback 1', by(P2=judge.NO))
        self.assertIn('fallback 1', by(P2B=judge.NO))
        self.assertIn('still to be shown', by(P2=judge.NO))
        self.assertIn('plan §14', by(P2=judge.NO, A1=judge.NO))
        self.assertIn('--items A1', by(P2=judge.NO, A1=judge.NODATA))
        self.assertIn('fallback 2', by(P4=judge.NO))
        self.assertIn('--items A2', by(P4=judge.NO, A2=judge.NODATA))
        self.assertIn('--items A2', by('A2', P4=judge.NO))
        self.assertIn('--items P4', by(P4=judge.NODATA))
        for said in (by(P2B=judge.NODATA), by('P2B')):                 # drawing the stock's own vertices is not drawing ours
            self.assertNotIn(own, said)
            self.assertIn('--items P2B', said)
        for said in (by(P4=judge.NO, A2=judge.NODATA), by(P4=judge.NODATA), by(P1=judge.NODATA)):       # nothing follows from what nobody measured
            self.assertIn('没有结论', said)
            self.assertNotIn('cannot', said)
            self.assertNotIn('exchange bodies', said)
        said = by(P2=judge.NODATA)
        self.assertIn('没有结论', said)
        self.assertNotIn(own, said)
        self.assertIn('change shapes in place', said)

    def test_what_a_settled_block_is_to_be_says_nothing_of_havok(self) -> None:
        through = ('pile=frozen bodies=1 rise=-0.0100 rest=1 lost=0 nan=0 on_top=1 through=0', 'pile=frozen bodies=1 rise=-0.0100 rest=1 lost=0 nan=0 on_top=0 through=1')
        text = PROBE.replace(*through)
        said = judge.ruling(judge.probe(lines(text), photos(), MORE))
        self.assertIn('let Havok move what falls', said)
        self.assertIn('settled', said)
        self.assertIn('没有结论', judge.ruling(judge.probe(lines(text.replace('P4 pile=pair', 'P4 lost=pair')), photos(), MORE)))

    def test_items_bring_what_they_need(self) -> None:
        self.assertEqual(judge.with_needs(('A1',)), ('P3', 'A1'))
        self.assertEqual(judge.with_needs(('P2B',)), ('P3', 'P2B'))
        self.assertEqual(judge.with_needs(judge.ITEMS), judge.ITEMS)
        self.assertEqual(set(judge.runs(('P1', 'P2B'))), {'P1', 'P1V', 'P1B', 'P2B'})

    def test_a_cut_row_takes_no_other_with_it(self) -> None:
        got = judge.probe(lines(PROBE.replace('inertia=20000.000,60000.000,50000.000', 'inertia=20000.000,x')), photos(), MORE)
        self.assertEqual([v.item for v in got if v.answer != judge.YES], ['P4'])


class Accept(unittest.TestCase):
    def verdicts(self, *changes: tuple[str, str], ledger: list[str] = LEDGER, peers: tuple = (LEDGER,), plugin: list[str] = PLUGIN, marks: list[str] = MARKS, seen: dict | None = None, blocks: list[str] = BLOCKS) -> dict[str, judge.Verdict]:
        text = ACCEPT
        for was, now in changes:
            self.assertIn(was, text)
            text = text.replace(was, now)
        plain, ragged = self.break_photos()
        return {v.item: v for v in judge.acceptance(text.splitlines(), {'acc-before': plain, 'acc-after': ragged, 'acc-beyond': plain, 'acc-beyond-uncut': plain, 'acc-beyond-again': plain, **self.mark_photos(), **(seen or {})}, [*SELF, *marks, *blocks, *plugin, *ledger], list(peers))}

    @staticmethod
    def mark_photos() -> dict[str, np.ndarray]:
        plain = view()
        return {'acc-marks-ground-bare': plain, 'acc-marks-man-bare': plain, 'acc-marks-ground': view(((.35, .6, .9, 1.), (100, 100, 100))), 'acc-marks-man-before': plain, 'acc-marks-man': view(((.35, .6, .9, 1.), (100, 100, 100))), 'acc-marks-open-before': plain, 'acc-marks-open': view(((.55, .55, .85, .85), (90, 90, 90)))}

    @staticmethod
    def break_photos() -> tuple[np.ndarray, np.ndarray]:
        plain, y, x = np.full((200, 320, 3), 180, np.uint8), *np.mgrid[0:200, 0:320]
        slanted = plain.copy()
        slanted[np.abs(x - 160) * .8 + np.abs(y - 100) < 45] = 40
        return plain, slanted

    def test_good(self) -> None:
        got = self.verdicts()
        self.assertEqual({k for k, v in got.items() if v.answer != judge.YES}, {*judge.NOT_HERE}, '\n'.join(v.line() for v in got.values()))
        self.assertFalse(judge.accepted(list(got.values())))     # what nobody measures is never a pass

    def test_all_green_ends_in_0(self) -> None:
        code, last = judge.conclude(list(self.verdicts().values()), peers=True)
        self.assertEqual(code, 0, last)
        self.assertTrue(last.startswith('PASS'), last)
        alone = list(self.verdicts(peers=()).values())
        self.assertEqual(judge.conclude(alone, peers=False)[0], 0)
        self.assertEqual(judge.conclude(alone, peers=True)[0], 1)          # a peer's log was given and says nothing

    def test_one_red_or_unanswered_ends_in_1(self) -> None:
        good = list(self.verdicts().values())
        counted = [v.item for v in good if v.item not in judge.NOT_HERE]
        self.assertGreaterEqual(set(counted), {'idle', 'rays', 'person', 'vehicle', 'bullets', 'fall', 'settled', 'sync', 'ten', 'kept', 'room'})
        for item in counted:
            for said in (judge.NO, judge.NODATA):
                with self.subTest(item + ' ' + said):
                    code, last = judge.conclude([judge.Verdict(v.item, said, 'x') if v.item == item else v for v in good], peers=True)
                    self.assertEqual(code, 1)
                    self.assertTrue(last.startswith('FAIL') and f'{item} {said}' in last, last)
        code, last = judge.conclude(good, peers=True, broke=['the probe: refused'])
        self.assertEqual((code, '启动中断（the probe: refused）' in last, '还原' in last), (1, True, False), last)
        code, last = judge.conclude(good, peers=True, left=['x'])
        self.assertEqual((code, '未全部还原（x）' in last, '中断' in last), (1, True, False), last)
        self.assertEqual(judge.conclude([], peers=False)[0], 1)
        self.assertEqual(judge.conclude([v for v in good if v.item in judge.NOT_HERE], peers=False)[0], 1)

    def test_red(self) -> None:
        for item, was, now in (('idle', 'tick_p95=0.0040', 'tick_p95=0.0300'), ('takeover', 'takeover ok=1', 'takeover ok=0 why=never'), ('way.round', 'name=round ok=1 why=none', 'name=round ok=0 why=never'), ('rays', 'same=980', 'same=979'), ('rays', 'apart_p99=0.0210', 'apart_p99=0.0600'),
                               ('person', 'into=-0.020', 'into=0.300'), ('vehicle', 'origin=-3.900 into=0.710', 'origin=-3.900 into=1.700'), ('person', 'passed=1 trail=0.540', 'passed=0 trail=-0.800'), ('vehicle', 'passed=1 trail=0.560', 'passed=0 trail=-6.900'),
                               ('settled', 'on=1 through=0', 'on=0 through=1'), ('settled', 'on=1 through=0 off=0 lies=30 seen=44', 'on=0 through=0 off=0 lies=0 seen=180'),
                               ('bullets', 'on_block=0 behind=100', 'on_block=3 behind=97'), ('fall', 'rise=-0.1000', 'rise=0.0600'), ('fall', 'moving=0', 'moving=1'),
                               ('sync', 'failed=0', 'failed=1'), ('ten', ' p95=9.900', ' p95=10.700'), ('ten', ' p95=9.100', ' p95=10.700')):
            with self.subTest(item + ' ' + now):
                got = self.verdicts((was, now))
                self.assertEqual(got[item].answer, judge.NO, got[item].line())

    def test_whose_a_long_frame_was(self) -> None:
        def ten(*rows: str, over: tuple[int, ...] = (0, 1, 0, 0), lies: int = 0, more: tuple = ()) -> str:
            changes = [(f'kind=breaks frames=600 p50=4.200 p95=9.900 worst=15.{i}00 own_p95=0.900 own_worst={w} over=0', f'kind=breaks frames=600 p50=4.200 p95=9.900 worst=60.{i}00 own_p95=0.900 own_worst={w} over={n}')
                       for i, (n, w) in enumerate(zip(over, ('3.100', '1.100', '1.200', '1.300'))) if n]
            if lies:
                changes.append(('own_worst=0.430 over=0', f'own_worst=0.430 over={lies}'))
            return self.verdicts(*changes, *more, ('VXACC sync', ''.join(rows) + 'VXACC sync'))['ten'].answer
        self.assertEqual(ten(over=(0, 0, 0, 0)), judge.YES)
        self.assertEqual(ten(LONG), judge.YES)                                               # once, and the threads say it was nobody's of ours
        self.assertEqual(ten(), judge.NODATA)                                                # once, and nothing says whose
        self.assertEqual(ten(LONG.replace('unsure=0.00', 'unsure=9.60')), judge.YES)         # the clocks have all of ours, whatever the threads waited for
        self.assertEqual(ten(LONG.replace('held=0.00', 'held=8.00')), judge.NODATA)          # a lock our worker may have held
        for much in (('step=1.20', 'step=8.20'), ('drawn=0.30', 'drawn=7.90'), ('tick=0.100', 'tick=7.100'), ('step=1.20', 'step=-1.00'), ('drawn=0.30', 'drawn=-1.00'), (' step=1.20', '')):
            with self.subTest(much[1]):
                self.assertEqual(ten(LONG.replace(*much)), judge.NODATA)
        self.assertEqual(ten(LONG.replace('own=0.40', 'own=7.90')), judge.NO)                # with the graphics card's
        self.assertEqual(ten(LONG.replace('taking=0', 'taking=1')), judge.NODATA)            # 9 ms the engine ran right after a building's first bodies
        self.assertEqual(ten(LONG, over=(0, 2, 0, 0)), judge.NODATA)                         # one of the two is not told of
        self.assertEqual(ten(LONG, over=(0, 1, 1, 0)), judge.NODATA)
        self.assertEqual(ten(LONG, LONG.replace('seg=5', 'seg=7'), over=(0, 1, 1, 0)), judge.YES)            # twice, and each is told of
        self.assertEqual(ten(LONG, LONG.replace('step=1.20', 'step=8.20'), over=(0, 1, 1, 0)), judge.NODATA)
        # Whatever is measured: that it comes whenever something breaks, and else not, is enough.
        self.assertEqual(ten(LONG, over=(1, 1, 1, 0)), judge.NO)
        self.assertEqual(ten(LONG, over=(1, 1, 1, 1)), judge.NO)
        # Only what was before any of it counts as usual: that it lies there broken is ours too.
        self.assertEqual(ten(over=(1, 1, 1, 1), lies=3), judge.NO)
        before = [('worst=11.000 own_p95=0.020 own_worst=0.050 over=0', 'worst=60.000 own_p95=0.020 own_worst=0.050 over=1')]
        self.assertEqual(ten(over=(1, 1, 1, 1), more=tuple(before)), judge.YES)              # as often before
        self.assertEqual(ten(over=(0, 0, 0, 0), lies=1), judge.NODATA)                       # nothing says whose
        lying = LONG.replace('seg=5', 'seg=10')
        self.assertEqual(ten(lying, over=(0, 0, 0, 0), lies=1), judge.YES)
        self.assertEqual(ten(lying, over=(0, 1, 0, 0), lies=1), judge.NODATA)                # one of the two is not told of
        self.assertEqual(ten(lying, LONG, over=(0, 1, 0, 0), lies=1), judge.YES)
        self.assertEqual(ten(lying.replace('step=1.20', 'step=8.20'), over=(0, 0, 0, 0), lies=1), judge.NODATA)
        slow = tuple((f'own_worst=0.4{i}0 over=0', f'own_worst=0.4{i}0 over=1') for i in range(3))
        self.assertEqual(ten(lying, over=(0, 0, 0, 0), more=slow), judge.NO)                 # whenever it lies there
        # Other programs had the processors: not counted against us, but each still has to be told of.
        busy = LONG.replace('late=-1 robbed=0.00', 'late=0 robbed=48.00')
        def thrice(row: str) -> str:
            return ten(row, row.replace('seg=5', 'seg=7'), row.replace('seg=5', 'seg=9'), over=(0, 1, 1, 1))
        self.assertEqual(thrice(busy), judge.YES)
        self.assertEqual(thrice(busy.replace('robbed=48.00', 'robbed=30.00')), judge.NO)     # without that time it is long all the same
        self.assertEqual(thrice(busy.replace('robbed=48.00', 'robbed=30.00').replace('starved=0.00', 'starved=18.00')), judge.YES)      # both waited, another of the game's had none
        self.assertEqual(thrice(busy.replace(' robbed=48.00', '')), judge.NO)                # nobody counted
        self.assertEqual(ten(busy.replace('step=1.20', 'step=30.00')), judge.NODATA)
        self.assertEqual(ten(busy.replace('step=1.20', 'step=30.00').replace('step_robbed=0.00', 'step_robbed=28.00')), judge.YES)      # in the step, but nobody's work there
        # What its threads had of a processor is without that time already: it is not taken off twice.
        self.assertEqual(ten(busy.replace('step=1.20', 'step=14.00').replace('stepped=1.20', 'stepped=30.00').replace('step_robbed=0.00', 'step_robbed=14.00')), judge.NODATA)
        self.assertEqual(ten(busy.replace('step=1.20', 'step=14.00').replace('stepped=1.20', 'stepped=30.00').replace('step_robbed=0.00', 'step_robbed=28.00')), judge.YES)
        self.assertEqual(thrice(busy.replace('step=1.20', 'step=8.20')), judge.NODATA)
        # Our part of the drawing went on while its thread had no processor: that wait is not ours, one for something is.
        self.assertEqual(ten(busy.replace('drawn=0.30', 'drawn=22.00')), judge.YES)
        self.assertEqual(ten(LONG.replace('drawn=0.30', 'drawn=22.00')), judge.NODATA)       # nobody asked who had them
        self.assertEqual(ten(busy.replace('drawn=0.30', 'drawn=22.00').replace('render=4.0,55.0,0.0,0.0,1.0', 'render=4.0,47.0,0.0,0.0,9.0')), judge.NODATA)
        # The same blasts with nothing there to break have as many: the stock's. Fewer than half as many: ours.
        def blasts(over: int) -> str:
            return ''.join(f'VXACC ten seg={i} kind=blasts frames=600 p50=4.200 p95=9.900 worst=60.000 own_p95=0.020 own_worst=0.050 over={over} cpu=0.250 cpu_others=0.050\n' for i in range(20, 24))
        self.assertEqual(ten(blasts(1), over=(1, 1, 1, 1)), judge.YES)
        self.assertEqual(ten(blasts(0), over=(1, 1, 1, 1)), judge.NO)
        self.assertEqual(ten(blasts(1), over=(3, 3, 3, 3)), judge.NO)
        self.assertEqual(ten(blasts(1), over=(0, 0, 0, 0), lies=1), judge.NODATA)            # what lies there has no blast to blame
        # Whose they were is not told, but where nothing broke they are as frequent: only if chance is ruled out, and none is long by what may be ours.
        def alike(lying: tuple[int, ...], row: str = LONG.replace('drawn=0.30', 'drawn=22.00'), before: int = 2, blown: int = 6) -> str:
            text = blasts(blown) + ''.join(row.replace('seg=5', f'seg={4 + 2 * i}') for i, n in enumerate(lying) for _ in range(n))
            return ten(text, over=(0, 0, 0, 0), more=(('own_worst=0.050 over=0', f'own_worst=0.050 over={before}'), *((f'own_worst=0.4{i}0 over=0', f'own_worst=0.4{i}0 over={n}') for i, n in enumerate(lying))))
        self.assertEqual(alike((3, 3, 3, 4)), judge.YES)
        self.assertEqual(alike((3, 3, 3, 4), LONG.replace('drawn=0.30', 'drawn=22.00').replace('ms=60.00', 'ms=30.00')), judge.NODATA)      # without ours it were short
        self.assertEqual(alike((6, 6, 6, 6)), judge.NODATA)                              # twice as many
        self.assertEqual(alike((13, 0, 0, 0)), judge.NODATA)                                 # as many, all in one burst: chance is not ruled out
        self.assertEqual(alike((3, 3, 3, 4), blown=1), judge.NODATA)                         # but few where the same blasts broke nothing
        self.assertEqual(alike((1, 1, 0, 0), before=0, blown=0), judge.NODATA)               # none before (the 17th run): nothing to be alike to
        # Before anything broke the machine was no measure of anything (the 21st run: a limit of 174.7 ms, 8.6 % past it): no answer either way.
        slowly = ('base_p95=8.600 base_frames=600 limit=16.600', 'base_p95=9.600 base_frames=600 limit=17.600')
        often = ('own_worst=0.050 over=0', 'own_worst=0.050 over=3')
        for bad in (slowly, often):
            with self.subTest(bad[1]):
                self.assertEqual(ten(over=(0, 0, 0, 0), more=(bad,)), judge.NODATA)
                self.assertEqual(ten(over=(0, 0, 0, 0), more=(bad, ('p95=9.900 worst=15.000', 'p95=20.700 worst=15.000'))), judge.NODATA)
                self.assertEqual(ten(over=(0, 0, 0, 0), more=(bad, ('own_worst=0.420', 'own_worst=8.100'))), judge.NO)      # but what is measured ours is ours
        self.assertEqual(ten(over=(0, 0, 0, 0), more=(('own_worst=0.050 over=0', 'own_worst=0.050 over=2'),)), judge.YES)      # 1 in 100
        # Ours by the processor's time, in one frame of all: no long frame needed, and no excuse.
        self.assertEqual(ten(more=(('own_worst=1.200', 'own_worst=8.100'),)), judge.NO)
        self.assertEqual(ten(over=(0, 0, 0, 0), more=(('own_worst=0.420', 'own_worst=8.100'),)), judge.NO)
        self.assertEqual(ten(over=(0, 0, 0, 0), more=(('own_worst=1.200', 'own_worst=-1.000'),)), judge.NODATA)
        self.assertEqual(ten(over=(0, 0, 0, 0), more=(('p95=9.900 worst=15.000', 'p95=10.700 worst=15.000'),)), judge.NO)      # the first ten, once: all the taking over
        self.assertEqual(ten(over=(0, 0, 0, 0), more=(('seg=9 kind=breaks', 'seg=9 lost=breaks'),)), judge.NODATA)

    def test_a_stretch_the_others_had(self) -> None:
        """Left out where the other programs had nine tenths of the machine and never so much before; what is measured ours is ours there too."""
        def ten(*segs: int, over: int = 40, others: str = '0.950', rows: str = '', more: tuple = ()) -> judge.Verdict:
            rows_ = [ln for ln in ACCEPT.splitlines() if ln.startswith('VXACC ten seg=')]
            changes = [(ln, ln.replace('over=0', f'over={over}').replace('cpu_others=0.050', f'cpu_others={others}')) for ln in rows_ if int(ln.split('seg=')[1].split()[0]) in segs]
            return self.verdicts(*changes, *more, ('VXACC sync', rows + 'VXACC sync'))['ten']
        self.assertEqual(ten(5).answer, judge.YES, ten(5).why)
        self.assertIn('not counted', ten(5).why)
        self.assertEqual(ten(5, 6).answer, judge.YES)
        self.assertEqual(ten(5, others='0.800').answer, judge.NODATA)                    # not so much: each has to be told of
        self.assertEqual(ten(5, 7).answer, judge.NODATA)                                 # two of four: too few are left
        self.assertEqual(ten(4, 6, 8, 10).answer, judge.NODATA)
        self.assertEqual(ten(0, 5, over=0).answer, judge.YES)
        self.assertEqual(ten(5, over=0, more=(('own_worst=1.100', 'own_worst=8.100'),)).answer, judge.NO)
        self.assertEqual(ten(5, rows=LONG.replace('own=0.40', 'own=7.90')).answer, judge.NO)
        ours = tuple((f'own_worst={w} over=0', f'own_worst={w} over=3') for w in ('3.100', '1.200', '1.300'))      # and what the rest say counts
        self.assertEqual(ten(5, more=ours).answer, judge.NO)
        free = tuple(('worst=1%d.%d00 own_p95=0.020 own_worst=0.050 over=0 cpu=0.250 cpu_others=0.050' % k, 'worst=1%d.%d00 own_p95=0.020 own_worst=0.050 over=0 cpu=0.250 cpu_others=0.960' % k) for k in ((1, 0), (0, 9), (1, 1)))
        self.assertNotIn('not counted', ten(5, more=free).why)                           # as busy before: it was a measure all the same

    def test_the_first_time_is_a_stretch_of_its_own(self) -> None:
        """Left out, the next one's is not said to be it."""
        rows = [ln for ln in ACCEPT.splitlines() if ln.startswith('VXACC ten seg=')]
        first, second = [ln for ln in rows if 'kind=breaks' in ln][:2]
        gone = (first, first.replace('over=0', 'over=40').replace('cpu_others=0.050', 'cpu_others=0.950'))
        got = self.verdicts(gone)['ten']
        self.assertEqual(got.answer, judge.NODATA)
        self.assertIn('the first time anything broke is not measured', got.why)
        got = self.verdicts(gone, (second, second.replace('p95=9.900', 'p95=10.700')))['ten']
        self.assertEqual(got.answer, judge.NODATA)                                       # one slow stretch of three is not the first ten's cost

    def test_what_we_only_slow_down_is_said(self) -> None:
        got = self.verdicts(('own_worst=1.100 over=0', 'own_worst=1.100 over=1'), ('VXACC sync', LONG + 'VXACC sync'))['ten']
        self.assertEqual(got.answer, judge.YES)
        self.assertIn('1 long frames that neither other programs nor what is measured ours made, the longest 60.0 ms in stretch 5', got.why)
        self.assertTrue(got.facts[0].startswith('slowed: '))
        busy = LONG.replace('late=-1 robbed=0.00', 'late=0 robbed=48.00')
        self.assertNotIn('neither other', self.verdicts(('own_worst=1.100 over=0', 'own_worst=1.100 over=1'), ('VXACC sync', busy + 'VXACC sync'))['ten'].why)

    def test_what_became_of_every_block(self) -> None:
        def heap(*changes: tuple[str, str]) -> judge.Verdict:
            text = '\n'.join(BLOCKS)
            for was, now in changes:
                self.assertIn(was, text)
                text = text.replace(was, now)
            return self.verdicts(blocks=text.splitlines())['heap']
        self.assertEqual(heap().answer, judge.YES, heap().line())
        self.assertIn('325 cells broken off', heap().why)
        self.assertEqual(heap(('stays=139', 'stays=126')).answer, judge.YES)
        self.assertEqual(heap(('stays=139', 'stays=102')).answer, judge.NO)                  # over a quarter of it gone before everybody's eyes
        self.assertEqual(heap((' stays=139', '')).answer, judge.NODATA)
        self.assertEqual(heap(('as=lie', 'as=gone')).answer, judge.NO)
        self.assertEqual(heap(('body=3 ended cells=9', 'body=3 ended cells=40'), ('body=3 fell cells=9', 'body=3 fell cells=40')).answer, judge.NO)
        self.assertEqual(self.verdicts(blocks=[])['heap'].answer, judge.NODATA)
        # The log ends and nothing says what became of it.
        self.assertEqual(heap((BLOCKS[4], '')).answer, judge.NODATA)
        self.assertIn('body 2', heap((BLOCKS[4], '')).why)
        self.assertEqual(self.verdicts(blocks=[*BLOCKS, BLOCKS[0].replace('body=1', 'body=4')])['heap'].answer, judge.NODATA)
        self.assertEqual(self.verdicts(blocks=[*BLOCKS, BLOCKS[1].replace('body=1', 'body=2')])['heap'].answer, judge.YES)       # shot at where it lies
        self.assertEqual(self.verdicts(blocks=[*BLOCKS, BLOCKS[0].replace('body=1', 'body=2').replace('fell', 'back')])['heap'].answer, judge.YES)

    def test_the_marks(self) -> None:
        self.assertEqual(self.verdicts()['marks'].answer, judge.YES, self.verdicts()['marks'].line())
        for says, marks in ((judge.NO, ['HOOK voxel marks NOT installed: a call could not be redirected; the others are as they were', *MARKS[1:]]),
                            (judge.NO, [MARKS[0].replace('5', '4'), *MARKS[1:]]), (judge.NO, [*MARKS[:3], MARKS[3].replace('14', '0')]),
                            (judge.NO, [*MARKS[:3], MARKS[3].replace(': 2', ': 0')]), (judge.NO, [*MARKS, "VOXEL MARK no soot is drawn: the opaque pass has no target with the objects' ids"]),
                            (judge.NODATA, MARKS[1:]), (judge.NODATA, MARKS[:3]), (judge.NODATA, [MARKS[0], MARKS[1], MARKS[3]]), (judge.NODATA, [])):
            with self.subTest(marks):
                self.assertEqual(self.verdicts(marks=marks)['marks'].answer, says)
        dark, plain = view(((.05, .1, .35, .9), (110, 110, 110))), view()
        self.assertEqual(self.verdicts(seen={'acc-marks-man': dark})['marks'].answer, judge.NO)             # the soot lies on him
        self.assertEqual(self.verdicts(seen={'acc-marks-open': plain})['marks'].answer, judge.NODATA)       # no mark to be seen where the stock's should be
        dim = (self.mark_photos()['acc-marks-man'] * .7).astype(np.uint8)
        self.assertEqual(self.verdicts(seen={'acc-marks-man': dim})['marks'].answer, judge.YES)     # the sun went, for all of it
        self.assertEqual(self.verdicts(seen={'acc-marks-man': plain})['marks'].answer, judge.NO)           # no soot to be seen on the ground there
        self.assertEqual(self.verdicts(seen={'acc-marks-ground': plain})['marks'].answer, judge.NO)        # nor in a picture of the ground alone
        faint = view(((.35, .6, .9, 1.), (int(plain[-1, 0, 0] * .93),) * 3))
        self.assertEqual(self.verdicts(seen={'acc-marks-ground': faint})['marks'].answer, judge.NO)        # there, and nobody would see it
        # Rubble came to lie on that ground, brighter than it: what counts is what the soot takes from it, not what was there before.
        heap = view(((.35, .6, .9, 1.), (230, 230, 230)))
        self.assertEqual(self.verdicts(seen={'acc-marks-ground-bare': heap, 'acc-marks-ground': view(((.35, .6, .9, 1.), (170, 170, 170)))})['marks'].answer, judge.YES)
        self.assertEqual(self.verdicts(seen={'acc-marks-ground-bare': heap, 'acc-marks-ground': heap})['marks'].answer, judge.NO)
        self.assertEqual(self.verdicts(('soot=0.120\nVXACC heap', 'soot=-1.000\nVXACC heap'))['marks'].answer, judge.NO)
        self.assertEqual(self.verdicts(('box man x0', 'box lost x0'))['marks'].answer, judge.NODATA)

    def test_the_picture_with_the_collision(self) -> None:
        for frame, says in ((47, judge.YES), (46, judge.NO), (51, judge.NO), (59, judge.NODATA)):       # drawn from 50 on; the rows end at 60
            with self.subTest(frame):
                self.assertEqual(self.verdicts(plugin=[*PLUGIN[:-1], f'12:00:01 VOXEL shown n=1 frame={frame}'])['sync'].answer, says)

    def test_what_a_tick_takes_of_the_games_thread(self) -> None:
        for was, now, says in (('plain=0.800', 'plain=8.900', judge.NODATA), ('plain=0.800 plain_cpu=0.700', 'plain=2.400 plain_cpu=2.200', judge.NO),
                               ('take=3.100 take_cpu=2.900', 'take=6.000 take_cpu=5.500', judge.NO), ('take=3.100', 'take=6.000', judge.NODATA),
                               (' plain=0.800', '', judge.NODATA), ('plain=0.800 plain_cpu=0.700', 'plain=0.990 plain_cpu=0.980', judge.YES)):
            with self.subTest(now):
                self.assertEqual(self.verdicts((was, now))['sync'].answer, says)

    def test_a_block_that_hangs_in_the_air(self) -> None:
        for hangs, says in (('1.170', judge.NO), ('9.000', judge.NO), ('99.000', judge.NO), ('-1.000', judge.NODATA)):      # however high; not told is not high
            self.assertEqual(self.verdicts(('hangs=0.020', f'hangs={hangs}'))['settled'].answer, says, hangs)

    def test_red_of_what_the_runtime_adds(self) -> None:
        for item, was, now in (('gap', 'missed=0', 'missed=1'), ('picture', 'stage=whole at=away flat=1100 flat_p99=0.0200', 'stage=whole at=away flat=1100 flat_p99=0.0510'),
                               ('picture', 'stage=holed at=mid flat=700 flat_p99=0.0200', 'stage=holed at=mid flat=700 flat_p99=0.0600'),
                               ('picture', 'at=close flat=700 flat_p99=0.0200 flat_worst=0.0400 rough=300 rough_p99=0.2100', 'at=close flat=700 flat_p99=0.0200 flat_worst=0.0400 rough=300 rough_p99=0.3600'),
                               ('fallen', 'stage=fallen at=away flat=200 flat_p99=0.0200 flat_worst=0.0400 rough=600 rough_p99=0.2100', 'stage=fallen at=away flat=200 flat_p99=0.0200 flat_worst=0.0400 rough=600 rough_p99=0.4000'), ('touching', 'aside=0.0020', 'aside=0.4000'), ('touching', 'rise=0.0010', 'rise=0.2000'),
                               ('held', 'ticks=80 inside=0', 'ticks=80 inside=1'), ('moved', 'when=back all=980 open=300 same=980', 'when=back all=980 open=300 same=970'),
                               ('beyond', 'culling=1 clear=20 of=45 units=12', 'culling=1 clear=20 of=45 units=0'), ('vista', 'p50=4.600', 'p50=6.200'),
                               ('slots', 'slot13=100 slot16=100', 'slot13=0 slot16=100'), ('slots', 'slot13=100 slot16=100', 'slot13=200 slot16=100'),
                               ('slots', 'slot16=100 hp_lost=0.0000 gone=0', 'slot16=100 hp_lost=0.1000 gone=0'), ('slots', 'slot16=100 hp_lost=0.0000 gone=0', 'slot16=100 hp_lost=0.0000 gone=1'),
                               ('seams', 'beside=0.0010 all=300 met=300', 'beside=0.0010 all=300 met=299'), ('vehicle', 'into=0.710 rest=2.100', 'into=0.710 rest=2.400'), ('vehicle', 'into=0.710 rest=2.100', 'into=0.810 rest=2.100'),
                               ('vehicle', 'stay=0.010 stay_rest=1.100', 'stay=0.300 stay_rest=1.100'), ('vehicle', 'stay=0.010 stay_rest=1.100', 'stay=0.010 stay_rest=1.300'),
                               ('layers', 'state=hard hull=0.710', 'state=hard hull=0.900'), ('layers', 'hull=0.710 rest=1.900', 'hull=0.710 rest=2.900'),
                               ('heap', 'raised=40 grid=40 agree=40 blocks=2', 'raised=0 grid=0 agree=0 blocks=0'), ('fallen', 'stage=fallen at=mid flat=200 flat_p99=0.0200', 'stage=fallen at=mid flat=200 flat_p99=0.0600'), ('heap.block', 'on=block by=car tried=1 lies_on=1 through=0 off=0 lies=30 seen=44', 'on=block by=car tried=1 lies_on=0 through=0 off=0 lies=0 seen=180'), ('heap', 'grid=40', 'grid=30'), ('heap', 'agree=40', 'agree=30'), ('heap.block', 'on=block by=man tried=1 lies_on=1 through=0', 'on=block by=man tried=1 lies_on=0 through=1'), ('heap', 'on=rubble by=box tried=1 lies_on=1 through=0', 'on=rubble by=box tried=1 lies_on=0 through=1'),
                               ('fallen', 'stage=heap at=mid flat=150 flat_p99=0.0200 flat_worst=0.0400 rough=300 rough_p99=0.2100', 'stage=heap at=mid flat=150 flat_p99=0.0200 flat_worst=0.0400 rough=300 rough_p99=0.4000'),
                               ('table', 'layer=18 motion=0 asked=1aff9dc6 hit=08000000', 'layer=18 motion=0 asked=1aff9dc6 hit=08000002'),
                               ('layers', 'state=hard by=bullet fired=100 stopped=100 through=0', 'state=hard by=bullet fired=100 stopped=0 through=100'),
                               ('layers', 'state=moving by=rocket fired=13 stopped=0 through=13', 'state=moving by=rocket fired=13 stopped=13 through=0'),
                               ('layers', 'state=landed by=person passed=1 into=2.500', 'state=landed by=person passed=0 into=-0.020'),
                               ('layers', 'state=hard by=vehicle passed=0 into=-0.020', 'state=hard by=vehicle passed=1 into=6.000')):
            with self.subTest(item + ' ' + now):
                got = self.verdicts((was, now))
                self.assertEqual(got[item].answer, judge.NO, got[item].line())

    def test_what_came_down_is_trodden_as_rubble_or_as_a_block(self) -> None:
        flat = ('raised=40 grid=40 agree=40', 'raised=0 grid=0 agree=0')
        bare = [('on=rubble by=' + b + ' tried=1 lies_on=1', 'on=rubble by=' + b + ' tried=0 lies_on=0') for b in ('box', 'car')]
        self.assertEqual(self.verdicts(flat, *bare)['heap'].answer, judge.YES)       # no rubble at all: the blocks are what there is
        self.assertEqual(self.verdicts(('agree=40 blocks=2', 'agree=40 blocks=0'))['heap'].answer, judge.YES)
        # 300 columns of it by the grids and none by Havok: nothing of it is met at all.
        self.assertEqual(self.verdicts(('raised=40 grid=40 agree=40', 'raised=0 grid=300 agree=0'), *bare)['heap'].answer, judge.NO)
        # A few crumbs of it are nowhere to put a man: what cannot be told of them is not asked for, what goes wrong on them is still wrong.
        few = ('raised=40 grid=40 agree=40', 'raised=5 grid=5 agree=5')
        man = 'on=rubble by=man tried=1 lies_on=1 through=0 off=0 lies=30'
        self.assertEqual(self.verdicts(few, (man, 'on=rubble by=man tried=1 lies_on=0 through=0 off=1 lies=0'))['heap'].answer, judge.YES)
        self.assertEqual(self.verdicts(few, (man, 'on=rubble by=man tried=1 lies_on=0 through=1 off=0 lies=0'))['heap'].answer, judge.NO)
        self.assertEqual(self.verdicts((man, 'on=rubble by=man tried=1 lies_on=0 through=0 off=1 lies=0'))['heap'].answer, judge.NODATA)

    def test_put_again_after_it_slid_off(self) -> None:
        row = next(r for r in ACCEPT.splitlines() if r.startswith('VXACC settled lying'))
        slid = row.replace('on=1 through=0 off=0 lies=30 seen=44', 'on=0 through=0 off=1 lies=3 seen=31')
        self.assertEqual(self.verdicts((row, slid + '\n' + row))['settled'].answer, judge.YES)
        got = self.verdicts((row, '\n'.join([slid] * 3)))['settled']
        self.assertEqual(got.answer, judge.NODATA)
        self.assertIn('slid off', got.why)
        self.assertEqual(self.verdicts((row, slid.replace('through=0', 'through=1') + '\n' + row))['settled'].answer, judge.NO)

    def test_the_depth_judges_both_ways_and_the_worst(self) -> None:
        whole = 'stage=whole at=pitch flat=1100 flat_p99=0.0200 flat_worst=0.0400 rough=0 rough_p99=-1.0000 rough_worst=-1.0000 bare=0 ghost=0'
        holed = 'stage=holed at=corner flat=700 flat_p99=0.0200 flat_worst=0.0400 rough=300 rough_p99=0.2100 rough_worst=0.4500 bare=0 ghost=0'
        fallen = 'stage=fallen at=mid flat=200 flat_p99=0.0200 flat_worst=0.0400 rough=600 rough_p99=0.2100 rough_worst=0.4500 bare=0 ghost=0'
        for item, row, was, now in (('picture', whole, 'flat_worst=0.0400', 'flat_worst=0.1600'), ('picture', whole, 'flat_p99=0.0200', 'flat_p99=0.0600'),
                                    ('picture', whole, 'bare=0', 'bare=1'), ('picture', whole, 'ghost=0', 'ghost=1'), ('picture', holed, 'bare=0', 'bare=1'),
                                    ('picture', holed, 'rough_worst=0.4500', 'rough_worst=0.5100'), ('picture', holed, 'flat=700 flat_p99=0.0200', 'flat=3 flat_p99=0.0200 flat_worst=9.0'),
                                    ('fallen', fallen, 'bare=0', 'bare=2'), ('fallen', fallen, 'ghost=0', 'ghost=2'), ('fallen', fallen, 'rough_worst=0.4500', 'rough_worst=9.0000')):
            with self.subTest(item + ' ' + row[:22] + now):
                changed = row.replace(was, now, 1) if 'flat_worst=9.0' not in now else row.replace('flat=700 flat_p99=0.0200 flat_worst=0.0400', now)
                pixel = 'VXACC pixel ' + ' '.join(row.split()[:2]) + ' x=1 y=2 apart=9.000 drawn=5.000 met=-1.000 torn=1 bare=1 ghost=0 place=1.00,2.00,3.00 seen=1.00,2.00,3.00 hit=1f body=1f fell=0 still=1 drawn_of=ffffffff drawn_stands=1\n'
                got = self.verdicts((row, changed), ('VXACC touching', pixel + 'VXACC touching'))[item]
                self.assertEqual(got.answer, judge.NO, got.line())
                self.assertTrue(any('x=1 y=2' in f for f in got.facts))
        for at in judge.SIDES:
            for stage in ('whole', 'holed'):
                self.assertEqual(self.verdicts((f'stage={stage} at={at}', f'stage=lost at={at}'))['picture'].answer, judge.NODATA)

    def test_unanswered_of_what_the_runtime_adds(self) -> None:
        for item, was, now in (('gap', 'after=10', 'after=1'), ('gap', 'seen=2,2,2', 'seen=2,0,2'), ('gap', ' seen=2,2,2', ''),
                               ('picture', 'stage=whole at=away flat=1100', 'stage=whole at=away flat=40'), ('picture', 'stage=holed at=mid', 'stage=lost at=mid'),
                               ('picture', 'at=close flat=700 flat_p99=0.0200 flat_worst=0.0400 rough=300', 'at=close flat=700 flat_p99=0.0200 flat_worst=0.0400 rough=3'),
                               ('fallen', 'stage=fallen at=close flat=200 flat_p99=0.0200', 'stage=fallen at=close none why=never was'), ('fallen', 'stage=fallen at=mid flat=200', 'stage=fallen at=mid flat=0'), ('fallen', 'stage=heap at=mid flat=150', 'stage=heap at=mid flat=12'), ('fallen', 'stage=fallen at=away', 'stage=lost at=away'), ('touching', 'bodies=8', 'bodies=7'), ('held', 'held=1 ticks=80', 'held=0 ticks=0'), ('moved', 'epoch=3', 'epoch=1'),
                               ('beyond', 'culling=1 clear=20', 'culling=1 clear=0'), ('vista', 'taken=12 p50', 'taken=2 p50'), ('slots', 'building=1', 'building=0'),
                               ('slots', 'slot16=100 hp_lost=0.0000', 'slot16=100 hp_lost=nan'), ('seams', 'beside=0.0010 all=300', 'beside=0.0010 all=3'),
                               ('vehicle', 'VXACC stock moved', 'VXACC other moved'), ('vehicle', 'parts=3 ours=0', 'parts=3 ours=1'), ('vehicle', 'into=0.700 rest=2.150', 'into=0.700 rest=-1000'),
                               ('vehicle', 'tries=3 taken=2', 'tries=1 taken=2'), ('vehicle', 'into=0.710 rest', 'into=-2.000 rest'), ('layers', 'state=stock hull', 'state=lost hull'), ('layers', 'yaw=1.5 tries=3', 'yaw=33.4 tries=3'), ('layers', 'yaw=-0.7 tries=3', 'yaw=103.9 tries=3'), ('layers', 'yaw=1.5 tries=3', 'yaw=1.5 tries=1'), ('layers', 'state=stock hull=0.700', 'state=stock hull=-2.000'),
                               ('heap', 'heap fell=2', 'heap fell=0'), ('heap', 'columns=1800', 'columns=0'), ('heap.block', 'on=block by=man tried=1 lies_on=1', 'on=block by=man tried=0 lies_on=0'), ('heap', 'on=rubble by=man tried=1 lies_on=1', 'on=rubble by=man tried=0 lies_on=0'),
                               ('layers', 'state=hard by=person passed=0 into=-0.020 trail=-1.000 up=0.10', 'state=hard by=person passed=1 into=1.310 trail=0.100 up=3.05'),
                               ('table', 'A2M body layer=18 motion=0', 'A2M body lost=18 motion=0'),
                               ('layers', 'state=hard by=person passed=0 into=-0.020', 'state=hard by=person passed=0 into=-2.000'),
                               ('layers', 'state=moving by=bullet fired=100 stopped=0 through=100 inline=0', 'state=moving by=bullet fired=100 stopped=0 through=100 inline=1'),
                               ('layers', 'state=landed by=vehicle passed=1 into=2.500', 'state=landed by=vehicle passed=0 into=-3.000')):
            with self.subTest(item + ' ' + now):
                got = self.verdicts((was, now))
                self.assertEqual(got[item].answer, judge.NODATA, got[item].line())

    def test_the_renderers_rows(self) -> None:
        def said(item: str, *plugin: str) -> str:
            return self.verdicts(plugin=[PLUGIN[0], *plugin])[item].answer
        self.assertEqual([said(i) for i in ('draws', 'blocks', 'builds', 'refused')], [judge.NODATA] * 4)
        for was, now in (('redrawn=8', 'redrawn=7'), ('unserved=0', 'unserved=0x2'), ('faults=0', 'faults=1'), ('ok=1', 'ok=0')):
            self.assertEqual(said('draws', DRAWN, DRAWN.replace(was, now)), judge.NO, now)
        self.assertEqual(said('draws', DRAWN, 'VOXEL DRAW fault 0xc0000005 at 1 (EDF+0x1) in x: the stock buildings are drawn from now on'), judge.NO)
        self.assertEqual(said('blocks', DRAWN.replace('bodies=5', 'bodies=2')), judge.NODATA)
        self.assertEqual(said('builds', PLUGIN[3].replace('failed=0', 'failed=1')), judge.NO)
        far = 'VOXEL stray off=9.61 m: something is drawn that far from the cells it is of'
        self.assertEqual([said('stray'), said('stray', PLUGIN[3]), said('stray', PLUGIN[3], far)], [judge.NODATA, judge.YES, judge.NO])
        # A list another thread was adding to: the tables of the tick before are drawn by. That it goes on is said, and is a fault.
        for row, says in (('VOXEL MODEL put off: the lists are being added to by another thread (1 times so far)', judge.YES), ('VOXEL MODEL held: the lists are taken for 60 ticks on end', judge.NO)):
            self.assertEqual(self.verdicts(plugin=[*PLUGIN, row])['refused'].answer, says)
        got = self.verdicts(plugin=[*PLUGIN, 'VOXEL BUILDING refused at 12: a scaled pose: it stays the stock\'s'])['refused']
        self.assertEqual(got.answer, judge.NO)
        self.assertIn('a scaled pose', got.why)

    def test_a_world_without_the_filter_voids_the_launch(self) -> None:
        for rows, want in ((['VOXEL havok: world filter=0: it has none, no layer or group counts'], judge.NO), ([], judge.NODATA),
                           ([PLUGIN[0], 'VOXEL havok: world filter=0: not the game\'s'], judge.NO)):
            got = self.verdicts(plugin=[*rows, *PLUGIN[1:]])
            self.assertEqual(got.pop('filter').answer, want)
            self.assertEqual({v.answer for v in got.values() if not v.item.startswith("self")}, {judge.NODATA})
        self.assertEqual(next(iter(self.verdicts())), 'filter')

    def test_a_filter_that_comes_later_is_as_good(self) -> None:
        self.assertEqual(judge.world_filter(['VOXEL havok: world filter=0: it has none', PLUGIN[0]]).answer, judge.YES)

    def test_a_number_that_is_none_is_a_no(self) -> None:
        for row in ('VOXEL havok: refused a place that is not finite (body 000000, no. 1)', 'WARP refused: (1,nan,3) is no place (no. 1)',
                    'BULLET GrenadeBullet01 refused: not finite at (1,2,nan) speed=0 damage=5000 explosion=3 (no. 1)'):
            self.assertEqual(self.verdicts(plugin=[*PLUGIN, row])['numbers'].answer, judge.NO, row)
        self.assertEqual(self.verdicts(('VXACC takeover', 'VXPROBE numberless blast at=1,2,nan item=person\nVXACC takeover'))['numbers'].answer, judge.NO)

    def test_the_self_check_is_judged_row_by_row(self) -> None:
        def told(*plugin: str) -> dict[str, str]:
            return {v.item: v.answer for v in judge.self_check(list(plugin))}
        rows = ('VXSELF name=fracture ok=0 why=VOXEL FRACTURE says why', 'VXSELF name=draw ok=- why=no fracture material', 'VXSELF name=take ok=1 why=bodies=8')
        self.assertEqual(told(*rows, 'VXSELF done rows=3 failed=1'),
                         {'self': judge.YES, 'self.fracture': judge.NO, 'self.draw': judge.NODATA, 'self.take': judge.YES})
        for bad in ((), rows, (*rows, 'VXSELF done rows=4 failed=1')):          # never asked; died on the way; a row lost
            self.assertEqual(told(*bad)['self'], judge.NODATA)
        self.assertEqual({v.item: v.answer for v in judge.acceptance([], {}, list(rows))}['self.fracture'], judge.NO)      # void or not

    def test_what_the_self_check_drew_is_not_play(self) -> None:
        got = {v.item: v.answer for v in judge.acceptance(ACCEPT.splitlines(), {}, [*PLUGIN, *SELF, *LEDGER])}
        self.assertEqual((got['draws'], got['blocks']), (judge.NODATA, judge.NODATA))

    def test_an_idle_runtime_that_is_off_is_no_idle_one(self) -> None:
        got = {v.item: v for v in judge.acceptance(ACCEPT.splitlines(), {}, [*PLUGIN, *LEDGER, '12:00:00 VOXEL off: this machine cannot'])}
        self.assertEqual(got['idle'].answer, judge.NO)

    def test_too_few_ticks_say_nothing_of_the_idle(self) -> None:
        self.assertEqual(self.verdicts(('ticks=300 tick_p50', 'ticks=99 tick_p50'))['idle'].answer, judge.NODATA)

    def test_a_way_that_fails_is_its_own_no_and_the_rest_goes_on(self) -> None:
        got = self.verdicts(('name=blast ok=1 why=none', 'name=blast ok=0 why=never'))
        self.assertEqual([v.item for v in got.values() if v.answer == judge.NO], ['way.blast'])
        self.assertEqual(self.verdicts(('VXACC way name=damage', 'VXACC way other=damage'))['way.damage'].answer, judge.NODATA)

    def test_no_takeover_says_what_was_heard(self) -> None:
        self.assertIn('slot=3 melts=0 queued=1', self.verdicts(('takeover ok=1', 'takeover ok=0 why=never'))['takeover'].line())

    def test_missing_is_not_a_pass(self) -> None:
        got = judge.acceptance(['VXACC idle none: runtime=0 blast=1 house=1 block=1'], {}, [], [])
        self.assertEqual({v.answer for v in got}, {judge.NODATA})
        self.assertEqual(self.verdicts(('open=400', 'open=0'))['rays'].answer, judge.NODATA)
        self.assertEqual(self.verdicts(('rise=-0.1000', 'rise=-999.0000'))['fall'].answer, judge.NODATA)
        self.assertEqual(self.verdicts(peers=())['room'].answer, judge.NODATA)
        for item, was, now in (('person', 'into=-0.020', 'into=-0.900'), ('person', 'taken=2 parts=1', 'taken=1 parts=1'), ('person', 'into=-0.020 taken=2 parts=1', 'into=none taken=2 parts=0'),
                               ('vehicle', 'into=0.710', 'into=-3.900'), ('vehicle', 'tries=3 taken=2', 'tries=3 taken=1'),
                               ('bullets', 'behind=100 inline=0', 'behind=100 inline=2'), ('bullets', 'on_block=0 behind=100', 'on_block=0 behind=60'), ('fall', 'seen=3', 'seen=0'),
                               ('bullets', 'behind=0 inline=0 fallen=0', 'behind=0 inline=0 fallen=3'), ('bullets', 'behind=100 inline=0 fallen=0', 'behind=100 inline=0 fallen=1'),
                               ('person', 'passed=1 trail=0.540 deep=0.500 clear=1', 'passed=0 trail=-0.800 deep=0.500 clear=0'),
                               ('vehicle', 'passed=1 trail=0.560 deep=0.500 clear=1', 'passed=0 trail=-6.900 deep=0.500 clear=0'),
                               ('settled', 'lying=2 tried=1 on=1', 'lying=0 tried=0 on=0'), ('settled', 'on=1 through=0 off=0 lies=30 seen=44', 'on=0 through=0 off=1 lies=3 seen=31'),
                               ('settled', 'on=1 through=0 off=0 lies=30 seen=44', 'on=0 through=0 off=0 lies=0 seen=12'),
                               ('ten', 'base_p50=4.100', 'base_p50=16.670'), ('ten', 'base_frames=600', 'base_frames=3'), ('ten', 'frames=600 p50=4.200 p95=9.900 worst=15.200', 'frames=6 p50=4.200 p95=9.900 worst=15.200')):
            with self.subTest(item + ' ' + now):
                got = self.verdicts((was, now))
                self.assertEqual(got[item].answer, judge.NODATA, got[item].line())
        self.assertEqual(self.verdicts(ledger=LEDGER[1:])['ten'].answer, judge.NODATA)      # not known to run uncapped
        self.assertEqual(self.verdicts(ledger=[UNCAPPED.replace('=-1:', '=170:'), *LEDGER[1:]])['ten'].answer, judge.NODATA)

    def test_through_is_the_whole_of_them(self) -> None:
        """A tank whose bonnet is 2 m in while its tail stands before the wall is not through, whatever the row says."""
        for who, trail in (('person', '0.540'), ('vehicle', '0.560')):
            got = self.verdicts((f'trail={trail} deep', 'trail=-5.900 deep'))[who]
            self.assertEqual(got.answer, judge.NO, got.line())

    def test_what_falls_elsewhere_is_not_this_buildings(self) -> None:
        self.assertEqual(self.verdicts(('elsewhere=0', 'elsewhere=3'))['fall'].answer, judge.YES)

    def test_a_settled_block_is_ground_for_the_next(self) -> None:
        self.assertIn('through', self.verdicts(('on=1 through=0', 'on=0 through=1'))['settled'].why)

    def test_what_fell_in_the_way_is_no_disagreement(self) -> None:
        got = self.verdicts(('all=980 open=400 same=980 fallen=15 other=5', 'all=700 open=300 same=700 fallen=300 other=0'))['rays']
        self.assertEqual(got.answer, judge.YES, got.line())
        self.assertIn('300', got.why)

    def test_ledgers(self) -> None:
        other = [*LEDGER[:2], LEDGER[2].replace('hash=22', 'hash=23')]
        self.assertEqual(self.verdicts(peers=(other,))['room'].answer, judge.NO)
        self.assertEqual(self.verdicts(peers=(LEDGER[:2],))['room'].answer, judge.NO)       # it never got the last state
        self.assertEqual(self.verdicts(ledger=[*LEDGER[:4], LEDGER[4].replace('hash=22', 'hash=99')])['kept'].answer, judge.NO)

    def test_kept_wants_both_ways_back(self) -> None:
        for name, rows in {'none': [], 'one row': LEDGER[:2], 'commits only': LEDGER[:3], 'no reload': LEDGER[:4], 
                           'a commit said twice': [*LEDGER[:3], LEDGER[2], LEDGER[2]], 'no commit before': LEDGER[3:],
                           'no reason': [r.split(' why=')[0] for r in LEDGER]}.items():
            with self.subTest(name):
                got = self.verdicts(ledger=rows)['kept']
                self.assertEqual(got.answer, judge.NODATA, got.line())
        self.assertEqual(self.verdicts()['kept'].answer, judge.YES)
        got = self.verdicts(ledger=[*LEDGER[:3], LEDGER[4]])    # the test field's origin does not move: said by itself, and by whom it is measured
        self.assertEqual((got['kept'].answer, got['kept.origin'].answer), (judge.YES, judge.NODATA))
        self.assertIn('voxel_yard_test', got['kept.origin'].why)
        self.assertEqual(self.verdicts(ledger=[*LEDGER[:3], LEDGER[3].replace('hash=22', 'hash=99'), LEDGER[4]])['kept'].answer, judge.NO)

    def test_the_games_own_end_is_no_refusal(self) -> None:
        over = '12:00:20 VOXEL off: the game is over'
        marks = "12:00:20 VOXEL MARK kept off: 36 blast marks, left as the stock's: 40"
        goes = over.replace('the game is over', 'its world goes')              # what it says when the mission's world is let go (2026-12-24)
        for ledger, says in (([*LEDGER, goes], judge.YES), ([*LEDGER, goes, marks], judge.YES), ([*LEDGER[:3], goes, *LEDGER[3:]], judge.NO),
                             ([*LEDGER, goes, '12:00:21 VOXEL shown n=1 frame=9'], judge.NO),
                             ([*LEDGER, over], judge.YES), ([*LEDGER, over, marks], judge.YES),              # the last word of it, with the marks' own
                             ([*LEDGER[:3], over, *LEDGER[3:]], judge.NO), ([*LEDGER[:3], over, marks, *LEDGER[3:]], judge.NO),        # said while it was played
                             ([*LEDGER, over, marks, '12:00:21 VOXEL shown n=1 frame=9'], judge.NO),
                             ([*LEDGER, over.replace('the game is over', 'guest 2 cannot have voxel buildings'), marks], judge.NO)):
            got = self.verdicts(ledger=ledger)
            self.assertEqual([got[i].answer for i in ('idle', 'refused')], [says] * 2, [got[i].line() for i in ('idle', 'refused')])

    def test_the_light_between_two_photos_is_no_missing_house(self) -> None:
        y, x = np.mgrid[0:200, 0:320]
        view_ = np.stack([90 + 60 * np.sin(x / 9), 110 + 40 * np.cos(y / 7), 120 + 30 * np.sin((x + y) / 11)], axis=2).astype(np.uint8)
        darker = np.rint(view_ * np.array([.7, .72, .75])).astype(np.uint8)
        gone = darker.copy()
        gone[60:120, 80:200] = 200                                             # a house in the middle of it left out: the sky behind
        box = (0., 0., 1., 1.)
        self.assertGreater(judge.changed(view_, darker, box), .05)
        self.assertLess(judge.changed(view_, judge.relit(darker, view_, box), box), .01)
        self.assertGreater(judge.changed(view_, judge.relit(gone, view_, box), box), .05)

    def test_a_staircase_of_cells_is_no_break(self) -> None:
        self.assertEqual(self.verdicts()['look'].answer, judge.YES)
        plain, _ = self.break_photos()
        y, x = np.mgrid[0:200, 0:320] // 10 * 10
        cells = plain.copy()
        cells[np.abs(x - 160) * .8 + np.abs(y - 100) < 45] = 40
        self.assertEqual(self.verdicts(seen={'acc-after': cells})['look'].answer, judge.NO)
        self.assertEqual(self.verdicts(seen={'acc-after': plain})['look'].answer, judge.NODATA)
        # Of 190 m of fronts 93 were on the photo: no answer was ever had of it (2026-12-25).
        self.assertEqual(self.verdicts(('box fronts x0=0.1000 y0=0.2000 x1=0.9000', 'box fronts x0=-0.5202 y0=0.2000 x1=1.5202'))['look'].answer, judge.NODATA)

    def test_right_angles(self) -> None:
        plain, slanted = self.break_photos()
        stairs = plain.copy()
        stairs[60:140, 100:220] = 40
        whole = (0., 0., 1., 1.)
        self.assertGreater(judge.right_angles(plain, stairs, whole), .9)
        self.assertLess(judge.right_angles(plain, slanted, whole), .2)
        self.assertNotEqual(judge.right_angles(plain, plain, whole), judge.right_angles(plain, plain, whole))   # NaN: no edge


if __name__ == '__main__':
    sys.exit(unittest.main())
