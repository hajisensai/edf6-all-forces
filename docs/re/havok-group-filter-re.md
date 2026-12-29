# Havok 组过滤器与机体包围盒（逆向笔记，2026-11-30）

只针对 Steam 版 `EDF.dll`（TimeDateStamp `0x678CCB46`），地址都是 RVA。结论以汇编为准，Ghidra 伪代码只作参考。

## 1. 碰撞过滤信息（32 位）

- `0xD929F0(layer ecx, group edx, sub r8, dont r9)` 负责拼装，结果是 `((group<<5 | dont)<<5 | sub)<<5 | layer`：
  - bit 0-4：层（layer）
  - bit 5-9：子系统号（sub）
  - bit 10-14：「不与哪个子系统相碰」（dont）
  - bit 15-30：系统组号（group）
- `0xD93700` 是组过滤器的 `isCollisionEnabled`。下面 r9 侧记作 a，r8 侧记作 b。
  - a、b 的组号相同（`(a^b) & 0x7FFF8000 == 0`）且不为 0 时：`a.dont == b.sub` 就不碰；否则当 `a.sub != b.dont` 时相碰。这种情况下**不查层表**。
  - 组号不同，或者组号为 0 时，查层表 `filter+0x24`：取第 `b.layer` 行的第 `a.layer` 位。
- `0x1061C0(rcx)` 分配新组号，rcx 是 CollisionFilter 包装 `*(image+0x20B2970)`，执行 `inc dword [[rcx+8]+0x20]` 后取低 16 位作为新组号。也就是说，组过滤器自带一个「下一个空闲系统组」计数器。
  - 布娃娃初始化 `0x6E69A0` 从这里取组号存到 `ragdoll+0x1D0`，再对每个部件调用 `0x106160`（层 6 + 组）和 `0x11B1840(part+0x50, info, 1)`。
  - `MapObject_CrashModel`（`0x12C2C0`）取一个组号存进 `obj+0x2B8`。
  - 载具的飞行刚体（`vehicle+0x1650`）不取组号，组号保持为 0。
- `u32 0x11B1240(body wrapper)` 读取过滤信息，即世界刚体的 `+0x8C`。
- `void 0x11B1840(body wrapper, u32 info, bool)` 写入过滤信息，走世界的 slot `0x118`。游戏自己写入时总是传 1。
- `0x1061A0` 重组 sub / dont，层和组保持不变。

### 插件用法

`src/jet_hooks.cpp ArsenalFamily` 把武库鸟母机和它的 M101 编进同一组，纯逻辑在 `src/collision_group_logic.h`，测试是 `tests/collision_group_test.cpp`：

- 整个家族共用一个从 `0x1061C0` 取的组号；过滤器指针变了（换了一局）就重新取。
- 每个飞行刚体：层保持不变，sub 设为 1，dont 设为 1。这样家族内两两不碰（母机对子机、子机对子机），对外仍按各自的层表。
- 已经属于别的组的刚体不动。
- 每台机器各自处理自己的副本（`crew::JetPropellers`，由 HeliFrame 调用），不需要联机消息。

`src/building_wreck_group_logic.h` 用同一条家族规则：一栋楼塌下来的所有碎块和下落中的部件共用一个组（docs/re/building-collapse-re.md §6.8）。游戏函数的调用在 `src/collision_group_native.h`。

## 2. 被射线命中的刚体有多大

`heli.cpp AircraftObstacleRay` 要判断「命中的是不是巨大敌人」。各家族之间**没有**统一的尺寸字段（见 `docs/re/gravity-re.md`：Humanoid 的胶囊是写死的，Insect 用 SGO 的 CollisionSetting，Monster 也是写死的）。所以直接量命中的那个刚体本身：

- 由 id 取刚体：`0x11AD2E0(world = *(image+0x20B2958)+0x10, id)`，用法同 `src/gravity.cpp kGetBody`。
- 取世界包围盒：`BodyWorldBox`（`src/body_box.cpp`），流程是 shape `0x11B15E0` 加 `0x20F1930` 表里的 calcAabb。游戏自己的直升机在 `0x64FC1A` 也做同样的检查。
- 判定：包围盒最大边长 ≥ `kBigBody`（12 m）就算巨大，与「命中点离对象根部多远」无关。纯逻辑在 `src/aircraft_obstacle_logic.h`。
