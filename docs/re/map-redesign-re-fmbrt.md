# 阶段 0：FMB 运行时 / 地形材质 / 爆炸入口 / 建筑占地（为层 D 地形破坏服务）

EDF.dll TimeDateStamp 0x678CCB46，地址都是 RVA。只做了静态逆向（`vanilla-code/vanilla.py show|c|refs|vtable` + 原版汇编），外加对本机 `Mods/MAP` 三个 FMB 的只读统计。没有开游戏。
标注：**[H]** = 有汇编证据或逐字节数据；**[M]** = 由代码结构或数据推出；**[L]** = 推测。

---

## 0. 先说结论（会影响方案的几条）

1. **地块没有固定大小，原版很多地图的渲染网格也不是 1 m。** 方案 §1.3 和 docs/notes/map-collision.md 说「渲染约 1 m」，这是把 1 m 的 splat（贴图混合权重）网格当成了几何精度。实测：
   - `IG_HEIGEN601_ENKEIRIGHT.FMB`：128 个 leaf，每个 leaf 只有 3~4 个顶点，leaf 边长 125 m，顶点间距约 60 m；
   - `IG_HEIGEN507_2`（平原主地面）：468 个 leaf，共 4821 个顶点（docs/notes/fmb-format.md [H]）；
   - `IG_DESERT508.FMB`：256 个 leaf，每个约 4189 个顶点，leaf 边长约 158 m，顶点间距约 2.4 m（不规则网格）；
   - 我们自己生成的 `SK_*_FLD2MGRID.FMB`（fmb_build）：leaf 为 80 m 见方，21×21 个顶点，间距 4 m。
   所以在平原这类粗网格上，**只靠「改已有顶点高度」挖不出 1 m 级的坑**（动一个顶点，整块 125 m 三角形都会跟着倾斜）。要么把受影响的 leaf 重新细分（新 VB 和 IB 的大小都会变），要么只在密网格地图上做。另外，平原外圈 enkei 的渲染高度和碰撞高度差为 0.0000 m（docs/notes/map-collision.md），「碰撞比渲染粗导致单位看着陷进地里」这条推断在平原外圈不成立，A1 前需要重新核实。
2. **GPU 缓冲都可以更新**：VB、IB 和 splat 结构化缓冲都是 `D3D11_USAGE_DEFAULT`、CPUAccessFlags=0，能用 `UpdateSubresource` 改，不能 `Map`（Map 需要 DYNAMIC 或 STAGING）。大小变化时只能新建缓冲替换。
3. **TerrainShare 和挖坑直接冲突**：同一个 FMB 的所有摆放实例都通过 `L+0xF8` 画 donor 那一份几何。改 donor 的 VB，坑会同时出现在大地图所有副本的同一位置。层 D 必须对被挖的 chunk 做写时复制（给该实例单独建 VB、IB 和 splat，把 `L+0xF8` 指回自己），不能原地改共享缓冲。
4. **CPU 端不保留顶点**：kind 2（压缩）leaf 解码出的 payload 在 GPU 缓冲建好后立刻释放；kind 1 原样使用 FMB 文件字节。插件需要自己留一份 CPU 副本（自己解码 FMB，或钩 0x10D8A0 时拷一份）。
5. **爆炸入口可以钩**：`0x542860`（`GameDamageInfo::ApplyAreaDamage` 的实际施加函数）是所有范围伤害的汇合点，入口处 rcx=GDI，从中可以拿到爆心 +0x30、半径 xmm3 / +0x58、伤害 +0x50、标志 +0x60。它也会被「有尺寸的直击」调用，要靠标志 0x02 过滤。
6. **FMB 里没有语义化的材质**：只有「贴图层下标 + 每格四角权重」。土、岩、混凝土要按地图配一张「层 → 硬度」表（map.json），或者从碰撞的每图元材质下标推（它的含义未知）。
7. **建筑占地用离线数据最稳**：mapb 记录给出位置和旋转，def 给出类别和耐久，mapo 给出模型和 hkt 名，用模型或碰撞的 AABB 变换后就是 footprint。由安装器或插件在加载时从文件算出，各端结果相同，适合联机。

---

## 1. FMB 运行时

### 1.1 加载链 [H]
| RVA | 作用 |
|---|---|
| `0x152E1A`（Preload_Fmex ctor 0x1527D0 内） | 调 FieldRender::Initialize `0x10E8B0(fr=obj+0x10D8, device, fmb, param)` |
| `0x10E8B0` | 校验 `'FMB\0'` / 0x110，每个 chunk 投一个任务（`_Do_call` 0x1106A0 → `0x10C7B0`） |
| `0x10C7B0` | 每个 chunk：kind 2 → `0x3F810` 取大小 + `0x3F6B0` 解码（`0x10C905`/`0x10C929`），然后 `0x10D8A0`；kind 1 → 直接 `0x10D8A0`（`0x10C9A0`）；kind 0 → 0x50 字节的空节点块 |
| `0x10C946..0x10C986` | **解码缓冲在 0x10D8A0 返回后就 `0x12D85EC` 释放** [H] |
| `0x10D8A0(device=rdx, payload=r8, out=r9)` | 建一个 leaf 的 GPU 对象（见 1.2） |
| `0x10EE90` | chunk 渲染对象 slot 1（draw），通过 `L+0xF8` 读几何（fieldshare.cpp 注释 + 本次核对） |

### 1.2 chunk 块与 GPU 缓冲 [H]
- chunk = make_shared 块 0x1A0（`0x10D8D7 mov ecx,0x1A0`），数据 L = 块+0x10；`0x10D929` 把 L 清零 0x190。
- `L+0x30`：渲染对象（`0x11B2400` 构造）。
- `L+0x140`：VB 包装对象。`0x10DAA2 call 0x115F970(rcx=L+0x140, rdx=device, r8d=nverts(payload+0x20), r9d=0x18 stride, [rsp+20]=payload+payload[0x24])`。
- `L+0x168..0x187`：mesh 数组（vector，元素步长 0xA0，`0x10DBF0 add r12,0xA0`）。每个 mesh：
  - `+0x08` IB（`0x10DB7C call 0x115FDC0(mesh+8, device, nindex, indices)`，u16，ByteWidth = n×2）；
  - `+0x00` = mesh record +0（flag 2），`+0x30..+0x4F` = mesh record `+0x0C..+0x2B` 的 32 字节网格常量（`0x10DB87..0x10DB95`）；
  - `+0x50` splat 结构化缓冲（`0x1116820(…, stride 0x50, count = rec+0x2C, data)`）；
  - `+0x78` layer map 缓冲（`0x1116820(…, stride 0x10, count = rec+0x30, data)`）。
- **D3D11_BUFFER_DESC**（栈上填写后交给 `0x113F520`，它调 `[device_wrapper+0x80]` 即 ID3D11Device 的 vtable+0x18 = CreateBuffer，见 `0x113F53C..0x113F54F`）：
  - VB（`0x115F9B4..0x115F9BC`）：ByteWidth = stride×count，**Usage=0 (DEFAULT)**，BindFlags=1 (VERTEX)，CPUAccessFlags=0，MiscFlags=0。
  - IB（`0x115FDDD..0x115FDF8`）：ByteWidth = 2n，Usage=0，BindFlags=2 (INDEX)，CPU=0。
  - splat / layer map（`0x1116853..0x111686B`）：Usage=0，BindFlags=0x88 (SRV | UAV)，CPU=0，MiscFlags=0x40 (BUFFER_STRUCTURED)，StructureByteStride=0x50 / 0x10。
- 缓冲包装对象（VB 为例）：wrapper+0x08 → 内层对象（0x28 字节，`0x115F9E0`）：内层+0 = ID3D11Buffer*（`0x113F5A2`），+0x18 ByteWidth（`0x113F5AE`），+0x20 count，+0x24 stride（`0x115FAB1`/`0x115FAB9`）；wrapper+0x18 = device 包装，wrapper+0x20 = 成功时为内层指针。
- draw `0x10EE90`：`[r13+8]` = ID3D11DeviceContext*；`0x10F8CE call [rax+0x60]` = DrawIndexed（slot 12），IndexCount = `[[mesh+0x28]+0x28]`，**每帧从缓冲对象读取** [H 读取；字段含义 M]。所以换成更大的 IB 并写对计数，画出来的就是新的三角形数 [M]。

### 1.3 顶点格式 [H]
stride 0x18：`f32 pos[3] + f32 normal[3]`（`0x10DA95 mov r9d,0x18`；docs/notes/fmb-format.md 逐字节往返）。没有 UV，贴图坐标由 shader 按**模型空间** xz 和层平铺尺寸算出（2026-12-14 更正：原写「世界 xz」不对；splat 下标 = (模型空间 xz − `g_mass_origin`) / `g_mass_size_xz`，件移动后贴图跟着走，见 [streamworld-re.md](streamworld-re.md) §1.3）。index 是 u16 三角形列表，所以单个 leaf 最多 65535 个顶点。

### 1.4 地块大小（实测，只读 `Mods/MAP`）[H 数据]
| 文件 | leaf 数 | 每 leaf 顶点 | leaf 边长 | 顶点间距 | splat 网格 |
|---|---|---|---|---|---|
| IG_DESERT508 | 256 | 4090~4221 | ~158 m | ~2.4 m（不规则） | 1 m，159×159 |
| IG_HEIGEN601_ENKEIRIGHT | 128 | 3~4 | 125 m | ~60 m | 1 m，126×125 |
| SK_HEIGEN02_FLD2MGRID（我们生成） | 625 | 441 | 80 m | 4 m | 4 m，20×20 |

没有固定的 chunk 大小：每个文件自己的后序 AABB 二叉树决定（docs/notes/fmb-format.md）。方案里「32 m 分块、0.5 m 高度增量格」只能是插件自己的逻辑网格，和 FMB leaf 不对齐。

### 1.5 运行时改顶点：可行，但有前提 [推断，基于 1.2 的 H]
- 同尺寸改高度：在渲染线程调 `ID3D11DeviceContext::UpdateSubresource(内层 ID3D11Buffer, 0, box, 新顶点, …)` 即可，USAGE_DEFAULT 缓冲允许这样做。immediate context 可以从 device（renderer `0x2136FF0`+0x80，frame_pacing.cpp 已在用）`GetImmediateContext` 取得，也可以用 draw 里的 `[r13+8]`。immediate context 不是线程安全的：游戏线程算好结果，交给渲染线程去写（gpufx 已有「游戏线程发布 → 渲染线程取用」的模式）。
- 需要的 CPU 副本：kind 2 解码后的 payload 已被释放（1.1），插件要么自己从 FMB 解码（`pylib/fmb.py` 的逻辑），要么钩 `0x10D8A0` 时拷下顶点数组。
- 粗网格（平原）要细分：新顶点数和索引数都会变，只能新建 VB、IB（用游戏的 `0x115F970` / `0x115FDC0` 建包装对象，或者自己 CreateBuffer 后替换内层对象），并在渲染线程外的安全点替换 `L+0x140` 和 mesh+0x08，同时考虑旧缓冲的生命周期（可能还有帧在用）[L]。splat 网格是 1 m 一格、以 mesh 原点为基准，细分到 1 m 时正好和 splat 对齐，所以贴图权重不用重做 [M]。
- 包围盒：leaf 的 `L+0x10/+0x20` 盒和 umbra OBB `L+0xB0..0xEF`（在 Initialize 时注册）都按原顶点算得很紧。坑底低于 leaf 最低点时，盒子不包含坑底，视线只看到坑底那一小块时可能被剔除。最深 1 m 影响很小，但严格做法是给盒子留 1 m 余量（fieldshare 的 CopyChunk 已经示范了怎么写 OBB）[L]。
- TerrainShare：副本的 `L+0xF8` 指向 donor 的 L（fieldshare.cpp `CopyChunk`）。改 donor 缓冲会影响所有副本，所以必须写时复制（结论 3）。TerrainShare=0 时每个实例各有一份缓冲。
- 碰撞不在 FMB 里：地形碰撞是 MAD 中每个 FMB 一个 `hknpCompoundShape`，由若干 `hknpCompressedMeshShape` 组成（docs/notes/map-collision.md），在 Preload_Fmex 按名字建体（`0x152E91`）。方案说「换掉该块的碰撞体」，那就要在运行时往 compound 里换或加实例，或者另建静态体。这个本次没有逆向，属于 A3 / A4 的待核项。

## 2. 地形材质信息

- **FMB 渲染层 [H]**：尾部层表（header+0x10，`0x10CE70` 解析成 0x50 字节一条的层记录）每层只记录颜色、乘数、法线贴图的 **slice 下标** 和平铺朝向（fmb_build.layer_table），**没有材质名或类别**。每个 mesh 有一个 layer map（16 个 slot → 全局层下标，0xFF 表示不用），以及 1 m（或 4 m）一格的 splat 记录：每格四个角的 RGBA8 权重，每个角的权重和为 254；byte0 是一个 0..2 的小值，含义未知（推测与密度或草有关）[L]。两者在 GPU 上都是可更新的结构化缓冲（1.2）。
- **用法**：「某点属于哪种材质」= 该格权重最大的层 → 该层的贴图 slice → 每张地图配一张「slice / 层 → 硬度等级」表（map.json）。FMB 没有语义，表只能人为指定 [M]。
- **碰撞材质 [M]**：碰撞的每个图元带一个材质下标（`primitiveDataRuns`，hkcms_build 里取值 0..5，对应地形的 `hknpMaterialPalette`）。它的含义没有核实（docs/notes/edf41-sk-terrain.md 原话：value meanings are not known）。DESERT508 的 MAD 里还出现了 `hkpNamedMeshMaterial` / `namedMaterials` 这类旧格式类型名，可能带材质名，未解析 [L]。子弹打地面时的特效（土还是火花）是否依赖这个下标也未查。如果它真的区分土和岩，可以作为第二来源。
- mapb def 的「类别」（+0x00）只适用于建筑和石头对象，不适用于地形。

## 3. 爆炸入口

### 3.1 函数与调用约定 [H]
| RVA | 签名 / 作用 |
|---|---|
| `0x542490` | `ApplyAreaDamage(GDI* rcx, Flag* rdx 返回, hitSet* r8, float xmm3 半径, u32 [rsp+20] filterInfo, SceneObject* [rsp+28] ignore)`：做球查询（`0x11A70B0`），再调 0x542860（docs/re/decoy-blast-re.md、gravity-re.md 已核对） |
| `0x542670` | 同上，但半径取 `GDI+0x58`（`0x5426BD movss xmm6,[rdi+0x58]`），r9=ignore；`0x54279A` 调 `0x11A70B0` 做球查询（中心 `GDI+0x30`），`0x5427BF` 调 0x542860 |
| **`0x542860`** | 实际施加：`(GDI* rcx, Flag* rdx, hitSet* r8, xmm3 半径, [rsp+20] filterInfo, [rsp+28] ignore, [rsp+30] 查询结果/收集器)`。`0x5429B9` 把 GDI 复制到栈上，逐个命中体 `0x11AD2E0` 取 body → `0x108200` 取 SceneObject → `0x542FD4 call 0x541FF0` 入局部队列 → `0x54301D call 0x543920` 同步结算 |

0x542860 共有 5 个调用点（`refs`）：`0x23250E`（子弹命中，xmm3 = `core+0xBE0` 命中尺寸，**不一定是爆炸**）、`0x429DD7`（某敌人动作，半径写进 GDI+0x58 再传）、`0x5425D6`（0x542490）、`0x5427BF`（0x542670）、`0x543326`（xmm3 = GDI+0x58，所在函数由 `0x44BB16` 调用）。0x542490 有 16 处入边，0x542670 有 8 处。

### 3.2 GDI 字段（子弹里 = core+0x730）[H 写入点，含义见 docs/re/decoy-blast-re.md §1.2]
- `+0x10/+0x18` 攻击者 weak_ptr；`+0x24` 攻击方队伍；**`+0x30` 爆心（vec4，w=1）**；`+0x40` 冲击方向；**`+0x50` 伤害**；`+0x54` 命中尺寸；**`+0x58` 爆炸半径（AmmoExplosion）**；**`+0x60` u16 标志**：0x02 = 爆炸弹（AmmoExplosion > 1e-6），0x01 = 破坏建筑（半径 ≥ 3 m，或 `is_break_building`），0x04 = 强制破坏，0x20 = 不做敌我过滤；`0x542B67` / `0x542E4D` 另外还检查 0x1000 位（含义未定）。

### 3.3 地图建筑怎么挨这一下 [H]
`0x543920` 对每个目标依次调 vtable +0x50 / +0x48 / +0x58（`0x543ACE/ADE/AEE`）。MapObject_Base 的 vtable `0x176A650`：slot 9（+0x48）= `0x127160` → 在 `0x127200` 附近 `call [rax+0x68]` = slot 13 `0x1267A0`：耐久 `obj+0x19C` 减去 GDI+0x50。只有标志 0x01，或类别 `*(obj+0x1C8)` ∈ {2,4,5,6} 时才扣（`0x1268C1`，docs/re/drill-re.md §3.2），之后由 `0x126EF0` 判倒塌。

### 3.4 插件钩点建议 [M]
- **钩 `0x542860` 入口**（5 个调用点都会经过，覆盖子弹爆炸、到期爆炸、脚本、敌人动作）：取 `GDI+0x30` 作爆心，半径取 xmm3（0x542670 / 0x543326 路径下它等于 GDI+0x58），威力取 `GDI+0x50`。**过滤**：`(GDI+0x60 & 0x02) != 0` 或 `GDI+0x58 > 0`，以排除 0x23250E 的「有尺寸直击」。是否也排除 MapNoDamage（标志 0x01 被清掉的弹，比如玻尔斯近炸弹）属于产品取舍，建议照样挖坑或者按 0x01 区分。
- 调用发生在游戏更新线程，同一帧同步完成（damage-stats-re.md §1.4）。挖坑计算放在这里，结果交给渲染线程写缓冲。
- 已有钩子 [H，src/damagestats.cpp:42-43,480]：damagestats 用 RedirectCall 改写了 0x542860 的 3 个调用点 `0x23250E / 0x5425D6 / 0x5427BF`（会串到 `areaNext`），**没有动函数头**，也没有覆盖 `0x429DD7` / `0x543326`。地形挖坑有两种接法：(a) 在函数头 `0x542860` 挂入口钩子（5 个调用点全覆盖，与 damagestats 的调用点改写互不冲突）；(b) 沿用 damagestats 的调用点链，但那样会漏掉 2 个调用点。推荐 (a)，写代码时核对函数头字节。
- 备选：`EffectGenUtil::Explosion 0x2E5ED0`（size = 半径/5）和 `Explosion_Big 0x2E7A30`（size = 半径/70）是**视觉**爆炸，gpufx 已经在钩。它们拿不到伤害值，而且纯特效也会触发，不建议作为挖坑依据。
- 联机：每个客户端是否都会对同一颗弹执行 0x542860（各自模拟子弹）还是只有房主执行，本次没有查 [L]。方案写的是「只同步爆炸事件」，如果各端都会本地执行 0x542860，就要选定由谁产生事件（比如只认房主侧的），避免重复挖坑。

## 4. 建筑（mapb 记录）的位置与占地

- **离线数据 [H 格式，docs/notes/map-format.md]**：mapb 记录 0x48 字节：+0x04 位置 xyz，+0x10 旋转 xyz（度），+0x00 指向 def（0x3C 字节：+0x00 类别，+0x0C 名字如 `.mosb` / `.fmep`，+0x18 耐久）。mapo 每条记录一个 0x1C 字节的 entry，+0x10/+0x14 是模型名 `…_gr.mdb` 和碰撞名 `….hkt`。footprint = 把该模型或 hkt 的 AABB 用记录的位置和旋转变换到世界坐标后取 xz 投影 [M]。pylib/bigmap.py 已经能解析 mapb 和 mapo，hkt AABB 可以用 hktag 读出。安装器可以为每张地图离线生成「不可破坏多边形」列表，写进 map.json 或插件数据。各端结果确定一致。
- **运行时 [M]**：地图对象类型是 MapObject_Structure（.mosb，slot 13 `0x142E70`）、MapObject_Model 等，基类 vtable `0x176A650`，耐久 `obj+0x19C/+0x198`，def `obj+0x1C8`；BuildingObject（ctor `0x7C7C20`）的 Body 在 `obj+0x190`，碰撞层 15/17（docs/re/gravity-re.md、raycast-re.md）。加载器的每条记录对应一个 16 字节槽，在 `loader+0x120[idx]`（0x11E1E0），但 loader 的全局入口本次没有追。原版的 `MapObjectDestroy4(name,flags) 0x1B71F0` → `0x1BD050` 是按 RMPA 形状做物理查询来找对象，**不是**对象表，可以作为「运行时按区域查建筑体」的参考 [M]。
- 建议用离线方案：用 mapb 的位置和旋转加模型 AABB，在安装期算出 footprint，不依赖运行时对象是否存活。楼塌了以后底座照样保护，符合方案「楼底座不可破坏」的要求。

## 5. 未覆盖 / 待核
- draw 中 `[[mesh+0x28]+0x28]` 的确切含义（IB 内层对象的 count 字段偏移；VB 内层对象是 +0x20）。
- 替换 VB、IB 的安全时机（渲染线程是否正持有引用，旧缓冲何时释放）。
- 运行时修改地形碰撞（compound 实例增删、hknp API 位置）：本次未做，属于 A3 / A4。
- 碰撞材质下标 0..5 的含义，以及 hkpNamedMeshMaterial 的名字。
- 联机时 0x542860 在每个客户端是否都会执行。
- 0x542860 函数头目前没有被钩（只有 damagestats 改写了调用点），但新钩子需要和 damagestats 的 AreaHook 一起实测执行顺序。

## 6. 插件实现：挖坑在游戏线程与重绘线程的分工（2026-12-01）

- 实机第 4 轮（build cc800757）单次挖坑占游戏线程 15–188 ms。分解（`plugin_runA.log` 计时）：主耗时是取地面高度 `Surface`——每个样点、每个下沉点都线性扫整片叶子（城市块地面 mesh 约 2.4 万三角形、跨整张图），约 0.34 ms/点；其次是整叶复制重切（`Rebuild` / `RebuildMdb`）。
- 现在：
  - `terraindig::SurfaceIndex`（`src/terrain_destruct_logic.h`）把叶子三角形按 x/z 均匀格分桶，在载入线程建好（城市块在首次解析时建）；结果与 `SurfaceOn` 逐位相同（`tests/terrain_destruct_test.cpp` `TestSurfaceIndex`）。
  - 状态（depths、托底场样点、地面 mesh 实例开关）仍在游戏线程同步改，各机同一时刻一致；联机的 Digest / Snapshot / 哈希不变。
  - 重绘交给一个后台线程：游戏线程按 FIFO 发「深度增量」和「重绘某叶」，线程维护每个放置的 depths 镜像，按它重切；游戏线程每 tick 在 `kPublishBudgetMs`（2 ms）内发布最新一代的结果（旧代、放置已重置 / 离开的结果丢弃，按 `Placed::epoch` 与每叶 `gens` 判）。
  - 地面 mesh 实例的射线（`DisableGroundOver`）排队，每 tick 在 `kRayBudgetMs`（1 ms）内做，做时核对该点仍挖着。
  - 叶子重切超过 `kMaxVertices`：不再拒掉整个事件（拒掉要等重切做完才知道，重切已不在游戏线程），状态照挖、该叶保留上一次的画面并记一行。逻辑状态各机仍一致，只差画面。
- 日志：事件行带「%.2f ms on the game thread」，首次解析带「resolved in %.1f ms」，`Debug=1` 时每次发布带工作线程耗时和发布耗时。
