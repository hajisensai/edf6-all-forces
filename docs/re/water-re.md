# EDF6 water detection - static RE notes (EDF.dll TimeDateStamp 0x678CCB46)

H = read from code, M = strong inference, L = guess. Static only, game never run.

## Chain (H)
1. Map loader 0x121470: for each entry in map+0x160 (count map+0x170, stride 0x30; +0x10 quat, +0x20 pos, +0 shape ref)
   calls 0x5A9B20(MoveAreaManager*, transform, &shape)  [0x122987].
2. 0x5A9B20 builds a trigger-body wrapper (alloc 0x78, ctor 0x100350, vtable 0x179F218), creates the body
   (0x11B88D0), sets filter = layer 25 (0x106140 -> 0xD929F0(0x19)) via 0x11B1840(bodyHandle, filter, 1),
   0x11B0940(bodyHandle), then push_back node{+0x10 area, +0x18 refcnt} into std::list at mgr+0x30 (size mgr+0x38).
3. MoveAreaManager (RTTI .?AVMoveAreaManager@@, vtable 0x17D3970). Singleton: mgr = *(u64*)(image+0x20B2998) - 8
   (0x11BD90 / 0x1229C8). Slot 4 = 0x5AA140 per-frame water update.
4. 0x5AA140: for each area: for each overlapping body id (area+0x08 = u32*, area+0x10 = count):
   obj = 0x108260(id) dyncast GameObjectBase; compute obj AABB; vertical ray at obj.x/z from
   aabbTop+0.1 to aabbBottom-0.1, cast ONLY against the water body:
     0x11A7480(g+0x10, hknpClosestHitCollector*, EdfRayInput*{from,to,filter=0}, const u32* bodyIds, int count=1)
     bodyId = *(u32*)(*(area+0x58) + 0xF0)
   hit -> send message 0x10000025 with payload float = collector+0x34 (hit y = water surface y).
5. Receivers: HumanBase OnMessage 0x572810 (0x5728FE): human+0x118C = surfaceY, human+0x1187 = 1.
   0x572DF0: human+0x1188 = +0x1187 (in water this frame); splash/sound 0x7B4510 on entry when falling;
   if surfaceY - human.y(+0x94) > 1.5 (const 0x1769100) -> swim state (HumanBase slot 73 0x57B470, writes +0x5D0 = 0xC).
   Also heli 0x652E70, car 0x673850, monster 0x3A4940 react to 0x10000025.

## Layers
Layer 25 collides with {1,2,3,6,7} only; layer 22 (map ray) does not -> explains seabed hit on M082.

## Other
- 0x1082E0 returns low byte of hit shape userData (debug print 0x102979 "userData=0x%x").
  SoundPreset 0x7B3840 maps surface sound names soil/grass/metal/water to slots +0x30..+0x60 (water = 4th, M).
  Whether the seabed shape carries a "water" userData is unknown (L).
- No water plane / WaterHeight / sea string in EDF.dll (ASCII + UTF-16 searched).

## Cars in water, CarBase suspension (2026-11-29, V5 Object 760; asm-checked)
- Car OnMessage slot 9 0x673850 takes 0x10000025 into 0x5CBC80 (struct at veh+0x1BF0, its first float the SGO's
  `car_base_submerge_height`, V505 1.4): when submerge + body y <= surface it sends the car damage 0x10000000 of
  2 x veh+0x2F4, i.e. the hull dies (H). The water body is a layer-25 trigger, so nothing holds a car up: it sinks to
  the seabed and dies there (H, with the layer table above).
- CarBase pre-update 0x673A40 (the step at 0x6746B5) drives the chassis body veh+0x1698 by Havok
  SetLinearVelocity 0x11B18F0 / GetLinearVelocity 0x11B1300 (H). The suspension is 0x67B560: per wheel a shape cast
  0x11A8750 (cast mode 1, `car_base_cast_mode`) or ray cast 0x11A7480 against the map, so water is never met (H).
- Wheel records: veh+0x1720 array, +0x1730 count, 0xE0 each (H): +0x00 type (1 shape cast), +0x08 shape, +0x10 enabled,
  +0x14 bone (-1: the chassis matrix veh+0x16B0), +0x20 local hardpoint, +0x30 local direction (down), +0x40 most length,
  +0x44 rest length, +0x48 stiffness, +0x4C / +0x50 damping (picked by the sign of the relative velocity), +0x54 length now
  (clamped to [0, +0x40]), +0x58 last frame's, +0x5C radius, +0x60, +0x64 drive, +0x65 steer, +0x80 contact, +0x90 its
  normal, +0xB0 its point, +0xC0 impulse, +0xD0 applied. Spring = ((+0x44 - len) x +0x48 - damp x relVel) / 60, clamped
  by veh+0x1740 when veh+0x1738 is set (H). 0x663840 zeroes the impulses in some states (veh+0x19C0) (M).
- `car_base_wheel` reader 0x679500..0x679E85: [1] direction -> +0x30 (normalised); [2] scales it into the hardpoint
  +0x20; [3] -> +0x44 rest (and +0x54 / +0x58 start there); [4] + rest -> +0x40 most; [5] -> +0x48; [6] / [7] -> +0x4C /
  +0x50 (each 2 x value x a stiffness term, so damping ratios: M); [8] -> +0x5C; [9] -> +0x60; [10] -> +0x64; [11] -> +0x65
  (H for the stores; the meaning of [5..9] M). V505's rows: [-0.3, 0.6, 0.0, 5.8, 0.2, 0.2, 0.4, 0.2]: travel 0, a wheel
  can only compress from its rest.
- No stock amphibious player class (DropBoat512 is an enemy's). The plugin's V5: a longer rest / travel in its SGO
  (pylib/zw_vehicles.py V5_RIDE) and, over water (SeaAt above), its chassis velocity / spin written by src/zw_hover.cpp.
