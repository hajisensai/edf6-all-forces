# 坑挖到的装饰石与 FMB 长出物：逆向笔记

EDF.dll TimeDateStamp `0x678CCB46`，地址都是 RVA。H = 汇编逐条核过；M = 调用链核过、实际效果未实机看。
运行时代码在 `src/terrain_props.{h,cpp}`，接线在 `src/terrain_destruct.cpp` 的 `TakeProps`。DESTRUCT v12 的 props 格式见 `docs/notes/destruct-format.md`。

## 1. 生命周期

- (H) 任务脚本 `Main()` 调用 `Map(...)`，经 AS 绑定 `0x1B62A0` → `0x118A10` → `0x121470` → 加载器 `0x11A3F0`。每跑一次 `Mission()` 都走这条链，重试也一样，于是全部 MapObject、MapObject_Trees 和 FMB 长出物都会重新创建（Preload_Fmex 留在场景组里）。
- 推论 (M)：重试时被移除的东西由游戏原生恢复，插件只需在 `ResetTerrainDestruct` 和 `TerrainDestructSceneOver` 里清掉自己的「已移除」账。

## 2. 装饰石（mapb 记录的 `.mdx`）

- (H) 没有 HAS_ANIMATION 的走 `0x11A3F0` 的工厂 `0x111A70`，生成 `MapObject_Model`（vtable `0x176B6A8`）；有 HAS_ANIMATION 的走 `0x111110`，生成 `MapObject_AnimationModel`（vtable `0x176A3E8`）。两者的 slot 15 都是 `0x125A30`。
- (H) `0x119750` 按 mapb 记录顺序，往 `MapMgr(*(0x20B2990))+0x140` 追加一个 16 字节的弱引用，数量在 `+0x150`。`0x11E880` 按记录号直接下标访问它。锁定用 `0x113A70(out, entry)`。
- (H) MapObject_Base 的构造函数 `0x125C80`：
  - `+0x1A8` = 记录号（`0x125E26`，来自 desc+0x58）
  - `+0x190` = preload
  - `+0x198` / `+0x19C` = 耐久
  - `+0x188` = 已毁标志，只在构造时清零（`0x125D63`）
  - `+0x28` / `+0x30` = 弱 self
- (H) 强制破坏 slot 15 `0x125A30(obj, idx, gdi)`：
  - 只在 `+0x188` 未置位时执行一次，并置位 `+0x188`。
  - 调用 slot 14（Model 的是 `0x1409F0`），再调用 `0x1278F0` 处理联动物体。
  - `0x1409F0` 先问判定函数 `0x126EF0`；GDI `+0x60` 带 `&0xC` 时判定强制为真。判定为真后用 `0x17E0F0(preload+0x180)` 释放刚体；mapo 描述有碎块时，经 `0x118CD0` 排一个 CrashModel。
- (H) 插件照 `0x11E880` 对联动记录的做法来：GDI flags `|4` → slot 15 → `+0x19C=0` → `0xEC160(*(0x20B2AB8), record, 1)`。`0xEC160` 经 `0xEB8B0` → `0xF39A0` 把「已毁」广播给监听者。
- (M) 渲染上消失、留下 CrashModel 碎块，这一点要实机看。

## 3. FMB 长出物（GrowObjects）

- (H) `0x11A3F0` 先建一个 `MapObject_Trees` 容器：vtable `0x176BB40`，工厂 `0x111E30`，记录号 -1。之后对每个 Fmex 调用 `0x13FF40(fmex, trees)`：
  - 构造访问器 `MapObject_Fmex_GrowObjects`（vtable `0x176B610`，`visitor+8` = trees），再调 `0x140570`。
  - `0x140570` 对每个格子调用 slot 4（`0x176B630` → `0x140230`）。
  - (H) `0x140570` 只有两个调用点：`0x13FF5A`（这里）和 `0x13FFF1`（`0x13FF70`，草花，由草的初始化 `0x119E20` 调）。返回值没人用，整个跳过时两个调用者都照常收尾；真实地点就在这两处跳过（`streamworld-data.md` 4.10）。
- (H) `0x140230(visitor, typeRec, id(r8), x(xmm3), y, z, angle, …)`，其中 y、z、angle 在栈上 `+0x28`、`+0x30`、`+0x38`。
  - (M) 位置是「格子号加抖动乘格距加原点」，再乘 `fmex+0x60..0x90` 的矩阵，很可能就是世界坐标；物体的 y 还要加 `typeRec+0xC`。
- (H) 按扩展名生成：
  - `.mlb` → `MapObject_AnyObject`（make_shared 0x270，构造 `0x145060`，vtable `0x176BAE8`）
  - `.trb` → `MapObject_Tree`（0x200，构造 `0x145AD0`，vtable `0x176BA90`）
  - 两者都派生自 `MapObject_IAnyObject`，不是 MapObject_Base。物体矩阵在 `+0x10..+0x4F`，平移在 `+0x40`。
- (H) 登记函数 `0x1481F0(trees, -1, &shared)`：
  - 有刚体的（slot 3：Tree `+0xB0`，AnyObject `+0x120`；刚体 `+0x98` 非空）进哈希表，键 = `body+0x98 → +0xF0 & 0xFFFFFF`。
    - 表头 `+0x1E0`，链表哨兵 `*(+0x1E8)`，数量 `+0x1F0`，桶 `+0x1F8`，掩码 `+0x210`。
    - 节点布局：`{next, prev, +0x10 键, +0x18 物体, +0x20 强控制块}`。
  - 没有刚体的进 vector：data `+0x228`，size `+0x238`，16 字节一个强引用。
  - 记录号 ≥0 时（mapb 里的 `.trb` / `.mlb`），另存一个弱引用到 `+0x248[record]`。
- (H) 命中路径：Trees slot 13 `0x149840` 直接跳到 slot 14 `0x14AB20(trees, gdi)`。对每个 GDI 接触点（数组 `+0x78`，步长 0x30，数量 `+0x88`）：
  - 用 `id = contact+0x20 & 0xFFFFFF` 查哈希节点。
  - 只有物体 slot 4 返回真才继续：Tree 恒为 1，AnyObject 返回 `+0x51`。
  - 然后调用 `0x197AE0`，再调 slot 5（Tree 的 `0x14AA40` 设倒向，AnyObject 什么也不做）。
  - 把物体压进命中表 `+0x270`（数量 `+0x278`），从哈希表删掉节点，并置 `gdi+3 |= 1`。
- (H) Trees 下一次 slot 3 更新（`0x14B000`）时：
  - Tree：调 `0x148F70`（倒下、特效、音效），再 `0x17E0F0` 释放刚体，移到倒下表 `+0x260`。
  - 非 Tree：直接丢弃，引用归零后析构 (M)。
- (H) Trees slot 15 `0x14CE70` 按 `+0x248[record]` 走同一套逻辑。长出物的记录号是 -1，用不上它。

## 4. 插件的做法与限制

- GrowObjects slot 4 链式 hook：插件在 hook 里持有 Trees 的弱引用（取自它的弱 self）。
- 移除长出物：
  1. 在哈希表、倒下表、命中表和无刚体 vector 里，按 xz 找离锚点最近的物体，容差 0.30 m。
  2. 合成一个只带一个接触点的 GDI：ID 取节点键，中心取坑最深的样点（树往远离坑的方向倒）。
  3. AnyObject 临时把 `+0x51` 置 1，调用 slot 13 后还原。
  4. 以 `gdi+3 & 1` 作为生效的判据。
- 无刚体的长出物（vector `+0x228`）没有原生的移除路径，留在原地，并记一行 `NOT REMOVED` 日志。
- 需要实机确认：
  - 石头渲染消失、出现碎块（M）
  - 长出物锚点和根的 xz 偏差在容差内（M）
  - AnyObject 被丢弃后不再渲染（M）
  - 树的倒向（M）
