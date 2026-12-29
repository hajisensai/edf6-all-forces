# #148 昆虫刚体位置变 NaN（Cling 着地探测吃到非有限命中）逆向笔记

置信度记号：H = 汇编 / 转储 / 实机日志直接证实；M = 由多条证据推出；L = 推测。

## 1. 结论

- **写入方（H，实机）**：`CharacterControl_Cling::Update 0x6DB200` 的着地探测分支，在 `0x6DB51C` 调 `0x11B1A00`（只设刚体位置）写入 NaN。
  NANWRITE 两次实测（`edf41mp02:1`，`ObjectUpdateMT=1` 是 GiantAnt step 14931，`ObjectUpdateMT=0` 是 GiantSpider step 6247）
  都是这个调用点，栈 `6DB521 ← 4A923D（InsectBase 每帧调 Update）← 1199264 ← 70571A ← 11A3009 ← 70341C ← 6FF47F`，
  写入那一刻 `ctrl+0x50`（附着法线）= NaN，`ctrl+0x60` 有限，`+0x70=1 +0x73=0`（处于着地、本步无接触 → 走探测分支）。
  插件对象多线程关掉照样出现：OBJMT 不是原因（H）。
- **NaN 来源（M，排除法）**：探测分支里 `ctrl+0x50` 直接取收集器保存的命中法线（`0x6DB413`），
  之后只做「平方和非 0 才归一化」（`0x6DB434 ucomiss / jp / je`）。有限的法线在任何 MXCSR 下都归一化不出 NaN
  （平方和 > 0 → sqrt > 0；平方和溢出为 inf → 分量 / inf = 0；平方和为 0 或被 DAZ/FTZ 冲成 0 → 跳过归一化），
  只有原始法线本身含 NaN / inf 时才会得到 NaN。收集器的表面过滤（`ctrl+0xC0`，`Function<bool(Body*, const Vector&)>`）只读法线。
  所以 NaN 法线来自 Havok 最近点查询 `0x11AA560`（world vt+0x1C0）返回的 `hknpCollisionResult` 本身。
- **为什么 Havok 会给 NaN 法线（L）**：两次蜘蛛都在同一地点（(45.4,12.2,-52.1) 与 (44.6,13.8,-51.4)），蚂蚁在 (-15.9,12.7,192.7)，
  像是地图碰撞网格在这些位置有退化三角形（面积为 0，平面法线 0/0）。修复后的 `CLING hit dropped` 日志会带命中点、法线、
  fraction 和命中刚体 id，可据此确认。
- **后果链（H，hang.dmp）**：NaN 位置的昆虫仍算活着 → 音频线程的 3D 声像函数 `0x101F1EC` 拿到 NaN 方位角，
  在 `0x101F9B9..0x101F9D3` 的角度回绕循环（`while(x < -180) x += 360`，`comiss / jb`）里永不退出，
  并持有音频临界区 `EDF+0x20F4B70` → 游戏线程在 `0x1084B8E`（经 `0xFF5918`）等这把锁，整局卡死；
  不卡死时则是激光瞄准射线扫到 NaN 刚体，在 `hknpCompoundShape` 遍历 `0xDC9B90` 崩溃（玩家 #148）。

## 2. 修复（PR，`src/cling_hit.cpp`）

包一层 FitTargetCollector 的 add-hit（vtable `0x17E74C8` 槽 4，原函数 `0x6DBC90`）：命中点或法线的 xyz 有任一非有限值时，
这条命中不交给原版收集器（与原版 `0xD93980` 拒收 NaN fraction 的处理一致），同一查询里的其它命中照常参与「取最近」；
一条可用命中都没有时，Update 走原版自己的「没有地面」分支 `0x6DB527`（`+0x70=0`，`+0x75` 置位时附着法线复位为 (0,1,0)），
下一帧重力落下后重新探测。零长度法线是有限值，仍按原版处理（不归一化，位置 = 命中点）。
不在射线、音频或 NaN 刚体上做过滤：NaN 根本不再写进刚体。

## 3. 新确认的结构与函数

| 地址 / 偏移 | 含义 | 置信度 |
|---|---|---|
| `0x11B1A00` | `xgs::havok::Body` 只设位置：float4 → double，调 world vt+0x90 | H |
| `0x11B15B0` / `0x11B1300` | Body 取位置（getBody(id)+0x30）/ 取线速度 | H |
| `0xDAB170`（world vt+0x80） | getBody：`[world+0x18] + (id & 0xFFFFFF) * 0xB0` | H |
| `0xDABA20`（world vt+0xF8） | getMotion：`[world+0x158] + id * 0x80` | H |
| hknpBody `+0x30` / `+0x80` | 平移 / motionId | H |
| hknpMotion `+0x00` / `+0x10..0x27` / `+0x60` | 朝向四元数 / 质心（3 个 double）/ 线速度 | H |
| Body 包装 `+0xF0` / `+0x100 → +0x58` | body id / world | H |
| `0x11AA560` | world 最近点（球）查询：输入 位置 float4、半径 `+0x10`、过滤信息 `+0x14`，调 world vt+0x1C0 | H |
| FitTargetCollector（vtable `0x17E74C8`，只在 `0x6DB3AA` 构造） | 槽 4 `0x6DBC90` = add-hit（先过表面过滤再交 `0xD93980`）；`+0x0C` 命中数、`+0x10` 当前最近 fraction、`+0x30` 点、`+0x40` 法线、`+0xA0` 发起的 Cling 控制器 | H |
| `0xD93980` | 保留最近命中：hit `+0x20` fraction 小于当前最近才整份复制（hit +0x00..+0x6F → collector +0x30..） | H |
| hknpCollisionResult | `+0x00` 点、`+0x10` 法线、`+0x20` fraction、`+0x48` 命中 body id | H |
| Cling `+0xC0` | `ut::Function<bool(Body*, const Vector&)>` 表面过滤，默认 InvalidHolder（vtable `0x17E7500`），槽 5 = 是否有效、槽 1 = 调用 | H |
| Cling Update 探测分支 | `0x6DB32A`（`+0x70=1` 且 `+0x73=0` 且 `+0xB8=0`）→ 半径 `+0xB0 + +0xB4` 查询 → 有命中：`+0x50` = 命中法线（非零才归一化）、位置 = 点 + 法线 × `+0xB0` × 常量、`0x6DB51C` 写入；无命中：`0x6DB527` | H |
| `0x101F1EC` | 3D 声像计算（按声道数 1/2/4/5/6/8 选表），`0x101F9B9` 方位角回绕循环遇 NaN 不终止 | H |
| `EDF+0x20F4B70` | 音频临界区（游戏线程 `0xFF5918 → 0x1084B8E` 获取） | H |
| GiantSpider `obj+0x1CF0` | 状态机（切换 `0x43AE30`；状态 `0x43BC10` 刚体贴骨骼 `*(obj+0x1D30)+0xE0`、`0x43CCC0` 纯偏航重建矩阵、`0x43CAF0` 下落） | M |
