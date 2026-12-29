# Phase 0：插件能否在地图加载后往 Havok 世界加静态碰撞体 / 运行时换地形碰撞块

调查日期 2026-11-29。所有地址都是 EDF.dll 的 RVA（镜像基址 0x180000000，Steam 版 TimeDateStamp 0x678CCB46）。
标记含义：
- **[H] 已证实（汇编证据）**：亲自读过汇编或交叉引用。
- **[推断]**：由结构或旁证得出，还没逐条读汇编确认。

## 结论速览

| 问题 | 结论 | 置信度 |
|---|---|---|
| 能否在地图加载后加静态体 | 能。走游戏自己的 `World::CreateBody 0x11AC750`，地图块也是这么建的 | H |
| 挂钩点 | Preload_Fmex vtable slot 0（attach，0x153EB0）。`src/bigworld.cpp` 已经 hook 它，每个地图块各触发一次，在游戏线程 | H |
| 地形用的碰撞层 | layer 17（0x11），filterInfo = 0x11，group / subsystem / dont-collide 都是 0 | H |
| 移除 body | Body::RemoveFromWorld 0x11B1710 → write slot 16（0xDAE1B0，LtRemoveBodies）；销毁走 slot 12（0xDA8B00，LtDestroyBodies） | H（Body 析构时自动销毁：0x11B0820） |
| 原地换 shape | hknpWorld write slot 34 = setBodyShape（0xE51380），EDF 包装是 0x11B1AA0 / 0x11B1A70 | H |
| 可复用的现有 hook | bigworld.cpp（slot 0 attach）、fieldshare.cpp（slot 2 dtor）、havok_props（hknpEventDispatcher） | H |

## 1. 游戏自己建 body 的路径

### 1.1 hknpWorld 接口（hknp 2020.1）

- hknpWorld 对象 +0x18 是写接口（vtable 0x18BC740），+0x20 是读接口（vtable 0x18BC9C0）。[H]
- 判定方法：每个槽里的计时器字符串，以及发出的 API 命令 id `0x00XX0200`。[H]

| 写接口槽位 | RVA | 证据 | 语义 |
|---|---|---|---|
| 11 | 0xDA5FB0 | "TtAllocateBody" | createBody(iface, hknpBodyId* out, const hknpBodyCinfo*, …) |
| 12 | 0xDA8B00 | "LtDestroyBodies"，命令 2 | destroyBodies(ids, num) |
| 13 | 0xDA58F0 | 以 (&id, 1, …) 调 slot 14 | addBody(iface, id, flags r8d, r9d) |
| 14 | 0xDA5170 | "LtAddBodies"，命令 1 | addBodies(ids, num, flags, activation) |
| 15 | 0xDA72A0 | "TtCommitAddBodies"，命令 0x32 | commitAddBodies |
| 16 | 0xDAE1B0 | "LtRemoveBodies"，命令 3 | removeBodies |
| 18–27 | — | 命令 7–0x11 | setPosition / orientation / velocities / impulse / motionType |
| 34 | 0xE51380 | 命令 0x160200 | **setBodyShape(iface rcx, u32 bodyId edx, const hknpShape* r8, u8 r9d)** |
| 35 | — | 命令 0x1A | setBodyCollisionFilterInfo |

### 1.2 EDF 包装 `xgs::havok::World::CreateBody` 0x11AC750 [H]

签名：

```
void World::CreateBody(World* rcx, shared_ptr<Body>* rdx_out, BodyCreateInfo* r8_desc)
```

- `World*` 取 `*(image+0x20B2958) + 0x10`，hknpWorld* 在 `World+0x58`。地图 attach 0x17D2A0 就是这么取的。
- 执行过程：
  1. 从 desc+0x10 拷出 hknpBodyCinfo。
  2. Material：desc+0x180 的 shared_ptr 非空就直接用；否则按 desc+0xC0 用 0x11ACCD0 新建。
  3. MotionProperties：desc+0x190 非空就用；否则按 desc+0x110 用 0x11ACF60 新建。
  4. 写 cinfo+0x14 materialId = Material+0x18，cinfo+0x88 motionPropertiesId = MP+0x18。
  5. 调 write slot 11 createBody（调用点 0x11ACA49）。
  6. `desc+0 != 0` 时接着调 slot 13 addBody(id, 1)（0x11ACA67）。
  7. 分配 0x110 字节的 Body（ctor 0x11B0580），经 vtable +0x168 设 body 属性 key 0x8001 = Body*。
- Body 对象：+0xF0 是 bodyId（ctor 先写 0xFFFFFF，再写真实 id）；+0x100 是 World*。[H，0x11B05F1 / 0x11B061A / 0x11B0621]
- 共 21 个调用方，例如 0x108EB0、0x17D644（地图）、0x2FA7B0、0x5E7DE7、0x7C76C1。游戏任务进行中会在游戏线程上随时建 body，所以运行期加 body 是原生用法。[H]

### 1.3 BodyCreateInfo（ctor 0x11B0780）[H]

| 偏移 | 内容 |
|---|---|
| +0x00 | u8/int，ctor 置 1 = 立即加入世界（0 = 只创建不 add） |
| +0x10 | hknpBodyCinfo（0xA8，ctor 0xDA0A10） |
| +0xC0 | material 描述（ctor 0xDD0270） |
| +0x110 | motion properties 描述（ctor 0xDCFA10(…, 1)） |
| +0x180 | shared_ptr<Material>，ctor 清零 |
| +0x190 | shared_ptr<MotionProperties>，ctor 清零 |
| +0x1A0 | shared_ptr，ctor 清零 |

setter：
- 0x11B1880 SetFilterInfo：写 `[desc+0x20]`，即 cinfo+0x10。[H] 16 个调用方，多数传 0x1060xx 桩函数的返回值。
- 0x11B1B50 SetTransform：desc+0x40 = mat+0x30（位置）；desc+0x50 = 由 0x98BF30 转换的四元数。[H]
- 0x11B1B70 经 0xDA0690 把 box / AABB 形状写进 desc+0x10。[推断]

参考调用方 0x108DB0 的顺序 [H]：
1. ctor
2. 写 shape（用 0x978F20 addRef）
3. SetTransform
4. `desc+0 = 0`
5. SetFilterInfo(param_5)
6. CreateBody

### 1.4 hknpBodyCinfo（0xA8），默认值来自 0xDA0A10 [H]

| 偏移 | 字段 | 默认值 |
|---|---|---|
| +0x00 | shape* | — |
| +0x08 | reservedBodyId | — |
| +0x10 | u32 collisionFilterInfo | — |
| +0x14 | u16 materialId | — |
| +0x16 | u8 qualityId | 0xFF |
| +0x18 | name | — |
| +0x20 | userData | — |
| +0x30 | position | — |
| +0x40 | orientation | 单位四元数 |
| +0x50 / +0x60 | 速度 | — |
| +0x70 | — | -1.0f |
| +0x88 | u16 motionPropertiesId | 0xFFFF |
| +0x8C | — | 0xFFFFFF |
| +0x90 | — | 0x7FFFFFFF |

### 1.5 地图块现在怎么建 body [H]

1. **ctor 阶段**（Preload_Fmex ctor 0x1527D0）：
   - 0x152E91：调 0x18DD30，在 MAD 里找 `<model>hkt`。
   - 0x152EA7：调 0x106120，即 0xD929F0(0x11, 0, 0, 0)，得到 filterInfo = 0x11。
   - 接着调 0x13F400(physData, obj+0x1240, obj+0x1200 世界矩阵, r9d = filterInfo)，按文件里的 cinfo 生成 body 条目；然后调 0x17EAC0。
   - 文件里自带的层位会在这里被覆盖，与 pylib/shkt_check.py 的注释一致。
2. **attach 阶段**（vtable slot 0 = 0x153EB0）：
   - 0x153EB0 → 0x17DD40 → 对每个条目调 0x17D2A0。
   - 0x17D2A0 用 0x11B0780 建 desc，拷入条目 +0 的 0xA8 cinfo，设 desc+0x180 / +0x190，再调 CreateBody（0x17D644）。
   - 得到的句柄经 0x17CD80 存进 entry+0x80。
   - 条目链表在 havok_Body(obj+0x1240)+0xA8，个数在 +0xB0；每个节点 +0x10 指向条目。
3. 地图路径**不用** hknpPhysicsSystem。0xDD5F40 只被 hknpRagdoll 用。[H]

## 2. 挂钩点：地图加载完成

- **每个地图块**：Preload_Fmex vtable（0x176BF88）slot 0 = 0x153EB0（attach）。
  - `src/bigworld.cpp` 的 AttachHook 已经换掉这个槽：先调 nextAttach，再记日志。[H]
  - 在 nextAttach 返回后，本块的 body 已全部 CreateBody + addBody。在这里给本块追加衬底体、按块注册碰撞块，时机和线程都与原版一致。[H，线程是游戏线程，见 docs/re/havok-mt-re.md]
- **块卸载**：同一 vtable 的 slot 2 dtor = 0x153E50，`src/fieldshare.cpp` 已 hook。在这里释放 / 移除我们追加的 body，生命周期与地图块严格绑定。[H]
- 「全图加载完」的单一时刻：可以用 mission.cpp 的 MissionStart 作为全局点。[推断] 但按块挂在 attach 上更贴合大地图流式加载（bigworld 会按距离动态加载 / 卸载块），推荐用 attach + dtor 这一对。
- 物理步进 System::update 0x1198DA0 在游戏线程同步执行（两次 step：0x1199359 / 0x1199479），对象 Update 夹在两次 step 之间。从 attach hook 或对象 Update 里调写接口不会和 step 并发。[H]

## 3. 碰撞层

- filterInfo 位布局（0xD929F0(layer, group, sub, dont)）[H]：
  - bit 0–4：layer
  - bit 5–9：subsystem
  - bit 10–14：dont-collide
  - bit 15–30：group
- 地形 = layer 17，filterInfo 0x11。[H]
- 按 `src/edf41_hitlayer.h` 的 kEdf6Pairs（取自 CollisionFilter ctor 0x105510）[H]：
  - layer 17 与 1, 2, 3, 4, 6, 7, 8, 9, 10, 12, 21, 22, 23, 24, 27, 28 相撞。
  - 包括子弹对地查询层 12、地图射线层 22。
  - 不与 13（范围伤害查询）、11（子弹对物体）相撞。
- 其它固定层桩函数：0x1060B0 = layer 24，0x106160 = layer 6；其它 Preload 类用 0x1060C0 / 0x106110 / 0x106120。[H]
- 对 A3 衬底体的含义 [推断]：
  - 用 0x11，角色、载具、子弹、射线都会挡住，和真实地形完全一致。
  - 如果只想托住穿地的角色和载具、不想挡子弹和射线，可以另选只含角色 / 载具层的层号。这需要逐层核对 kEdf6Pairs，等方案定了再查。

## 4. 移除与换 shape

- **Body::RemoveFromWorld 0x11B1710**：走 write slot 16（0xDAE1B0，LtRemoveBodies）。[H，出自 docs/re/gravity-re.md 包装表]
- **其它 Body 包装** [H]：
  - AddToWorld 0x11B0940
  - IsInWorld 0x17E720
  - GetShape 0x11B15E0
  - Get / SetFilterInfo 0x11B1240 / 0x11B1840
  - SetPosition 0x11B1A00
  - SetMotionType 0x11B1960
- **销毁**：write slot 12（0xDA8B00）。游戏删除 body 也走这个循环（docs/re/havok-mt-re.md）。[H]
  - 最后一个 shared_ptr<Body> 释放时，Body 析构是否自动 remove + destroy：没逐条读 Body vtable 析构。**会**（2026-12-23，H）：控制块 `0x11ADC60` → `0x11B0820`，拥有标志（`+0xF8` 位 1）置位时经写接口 `+0x60` 销毁。
  - 实现时插件应自己持有 shared_ptr，在块 dtor 里显式 RemoveFromWorld 后再释放，不依赖这个推断。
- **setBodyShape**（write slot 34，0xE51380）[H]：
  1. 比较 body+0x78，shape 相同就直接返回。
  2. 生成命令 0x160200。
  3. 用 0x978F20 给旧 shape 加引用（延迟释放）。
  4. 调 0xDE9630(body, newShape) 更新 broadphase / AABB / 质量。
  5. 调 vtable +0x178。
- **EDF 包装**：两者都尾跳 slot 34，r9d = 0。[H]
  - 0x11B1AA0(Body*, const hknpShape*)：原版调用点 0x11B8AB4、0x11B9864。
  - 0x11B1A70(Body*, hkRefPtr<hknpShape>*)：先解引用。
- 地形破坏方案 D 有两种做法，都可行 [H]：
  - (a) 每块是独立静态 body，破坏时对该 body 调 setBodyShape 换成新压缩网格；
  - (b) RemoveFromWorld + 新建 body。
  - (a) 一次调用就完成，不改 bodyId，更省事。
  - 新 shape 怎么生成（hknpCompressedMeshShape 运行时构建，vtable 0x18BBB58，相关函数 0xE07910 / 0xE07AC0）**不在本次范围**，需要另查构建函数。[unknown]

## 5. 让新 body 成为静态体

- hknpBody+0x54 bit0 = static，motionId 在 +0x80。[H，gravity-re]
- 地图 attach 把条目里的 desc+0x180 / +0x190（material / motion properties 的 shared_ptr）拷进 desc。bigworld-re.md §2 已记录：不拷的话 CreateBody 会按 desc+0x110 新建 motion properties，body 会变成动态体。
- 推荐做法 [推断，需实测核]：从同一块的任一 map 条目复制这两个 shared_ptr（引用计数 +1），cinfo+0x80 motionId 保持静态（地图 cinfo 的值）。
- 更稳妥的做法：直接拿一份地图 cinfo 作为模板，只改 shape / position / orientation。

## 6. 可复用的现有 hook / 代码

- `src/bigworld.cpp`：Preload_Fmex slot 0 attach（kFmexAttach 0x153EB0，签名 `48 81 C1 40 12 00 00 E9 84 9E 02 00`）；havok_Body ctor 0x17C9F0，body 列表 +0xB8（个数 +0xC0）。
- `src/fieldshare.cpp`：Preload_Fmex slot 2 dtor 0x153E50。
- `src/havok_props*.{cpp,h}`：hknpEventDispatcher 索引补丁，kPhysicsSystem 全局 0x20B30A0。
- `src/heli.h`：MapFloorRay / MapGroundNear 地面射线（调研时经 exit_ground.h 使用，该头现已并入 `src/ground_snap.h` 的 Correct），可用来量衬底体该放的深度。
- `src/edf41_hitlayer.h`：层对表。

## 7. 未决 / 下一步

1. ~~Body 析构是否自动 remove + destroy~~：会，见上（H）。
2. 0x13F400 / 0x17EAC0 的完整参数含义：只确认了 r9d = filterInfo、rdx = havok_Body、r8 = 世界矩阵。
3. 运行时构建凸体 / 压缩网格 shape 的函数（0xDA0690 只是 box / AABB 的线索）。[unknown]
4. 衬底体的层选择（是否挡子弹和射线）属于玩法取舍，等实现时按需定。
