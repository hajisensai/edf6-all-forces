# 地图重构层 D：mdx 地面块（MDB 模型）运行时渲染逆向

静态逆向笔记，没有开游戏。地址都是 `EDF.dll` 的 RVA（Steam 版，TimeDateStamp `0x678CCB46`）。
- [证实]：汇编里直接看到的。
- [推断]：根据伪代码或结构推出来、但没有逐条对过汇编的，或需要实机确认的。

背景：城市图（NW_TRAINCITY、IG_HAIKYO603、NW_EUROPE01、XM_* 等）的地面不是 FMB 地块，而是 mapb 里 def type 3、扩展名 `.mdx` 的模型块，网格是 `<model>.mdb`，放在 `<MAP>.RAB` 里。对照文档：`docs/re/map-redesign-re-fmbrt.md`（FMB 路线）、`docs/notes/mdb-format.md`（MDB 文件格式）。

## 1. 加载链：mapb 的 mdx 记录 → 每个网格的 GPU 对象

1. [证实] 地图记录由 `0x1169B0` 按 def 扩展名选类，用到的字符串有：
   - `.mdx`：`0x1769F58`
   - `.fmb`：`0x1769F48`
   - `HAS_ANIMATION`：`0x1769F68`
   
   参数存在性检查是 `0x52880`（即 `0x52790 != -1`）。分两种情况：
   - 没有 `HAS_ANIMATION`：生成 `Preload_Model`。ctor 是 `0x1555A0`，分配 0x2C0，`_Ref_count_obj2<Preload_Model>` 的 vtable 是 `0x176A290`。
   - 有 `HAS_ANIMATION`：生成 `Preload_AnimationModel`。ctor 是 `0x14EC50`，分配 0x2A0，vtable 是 `0x176A268`。
   
   地面块一般走 `Preload_Model`。[推断]
2. [证实] `Preload_Model` 调用 `0x18DD30(container+0x60, out, name, type, cacheFlag)` 取模型持有者：
   - name 是 `<model>.mdb`（格式串 `0x176A8B0`），type 是 `L"mb"`（`0x176AB40`），cacheFlag 为 0。
   - 同一个函数也用于碰撞（`"hkt"`，`0x176AB48`）和 mab（`"mab"`，`0x176C118`）。
3. [证实] `0x18DD30` 的内部流程：
   - 先按名字哈希（`0x18F830`）查容器里的几张表（+0x28 是每个 key 一个 CriticalSection 的加锁表，另有 +0x68 / +0xA8）。
   - 没查到时，从归档的 `"Model"` 目录（`0x1790528`，经 container+0xE8 → +0x18）取 `sgm::res::ModelResource`（条目 +0x48）。
   - 然后新建 `Holder_Model`（分配 0x270，ctor `0x185020`）；如果 `0x187000` 返回真，就新建 `Holder_SkinningModel`（分配 0x290）。
   - cacheFlag==0 时，按名字哈希把持有者插进容器的表（尾部调用 `0x189690`）。
4. [证实] `sgm::res::ModelResource`（vtable `0x1A3AEB8`，对象 0x100 字节）：
   - 归档 `"Model"` 加载器在 `0x10FFCCC` 注册，Create 函数是 `0x1107DB0`。
   - Init 函数 `0x1108100(this, device, ctx, mdbData, …)` 依次做这些事：
     - MDB0 头检查：`0x1112080`
     - 名表 → this+0x70：`0x11120D0`
     - 材质：`0x110FA40`
     - 骨骼：`0x11085B0`
     - 然后每个 object 调一次 `0x1106360`，产出 0x30 字节的 object 记录，存在 vector this+0x30（数据指针在 +0x38）。
5. [证实] 每个 object 的每个 mesh 由 **`0x1106050(meshRec, device, p3, materialCtx, mdbMeshHeader)`** 构建，产出 0x70 字节的 mesh 记录，并分配一个 0x140 字节的几何对象。VB 和 IB 在这里创建：
   - `0x1106232`：`call 0x115F970(geom+0x00, device, hdr+0x14 顶点数, (short)hdr+0x10 步长, hdr+[hdr+0x1C] 顶点数据)`
   - `0x1106249`：`call 0x115FDC0(geom+0x28, device, hdr+0x20 索引数, hdr+[hdr+0x24] 索引数据)`
   
   数据指针直接指向 MDB 文件字节（mesh 头里的相对偏移加上头地址）。
6. [证实] `0x1106490` 和 `0x1106050` 的 VB/IB 构建段一模一样，但没有静态调用者。`0x115F970` 的其他调用者（`0x1156870`、`0x1156C60`、`0x1156DB0`、`0x1156F00`、`0x1157050`、`0x11571A0`、`0x1157FB0`、`0x1158800` 等）是通用 / 动态几何，与 MDB 无关。`0x1128ECB`、`0x117858C` 没有查看。
7. 缓冲区类型与 CPU 数据：
   - [推断]（与 FMB 路线同源，见 fmbrt 笔记）`0x115F970` / `0x115FDC0` 经 `0x113F520` 调 CreateBuffer，用 D3D11_USAGE_DEFAULT，不开 CPU 访问。
   - [推断] 建完之后 mesh 记录和几何对象都不再保留 CPU 顶点 / 索引指针：0x70 的 mesh 记录和 0x140 的几何对象里都没有指回文件数据的字段。
   - [未证实] MDB 文件缓冲在加载器返回后是否释放。归档分发 `0x110AD70`（loader 由 `call r14` 在 `0x110B272` 调用）没有静态引用，缓冲的生命周期没有追到。
   - 结论：**插件不能指望事后回读文件缓冲**，应该在 `0x1106050` 执行期间（参数 5 = mesh 头，此时文件字节一定有效）复制一份。

## 2. 每个 mesh 的运行时布局与每帧读取

**mesh 记录（0x70 字节），由 `0x1106050` 填写 [证实]：**

| 偏移 | 内容 |
|---|---|
| +0x01 | skin 标志（hdr flags[1]） |
| +0x04 | 材质索引 |
| +0x08 | 最大影响数（flags[2]） |
| +0x0A | u16 顶点步长（hdr+0x10） |
| +0x0C | layout 元素数 |
| +0x10 | 顶点数（hdr+0x14） |
| +0x14 | mesh_index（hdr+0x18） |
| +0x18 | **索引数（hdr+0x20）** |
| +0x1C | 0 |
| +0x20 / +0x30 / +0x40 | 按 pass 的 technique 指针（取自材质） |
| +0x50 / +0x58 | **几何对象的 shared_ptr**（+0x50 是控制块，+0x58 是对象） |
| +0x60 | 拓扑：`(flags[0]!=0)+4`。4 = TRIANGLELIST，5 = TRIANGLESTRIP |
| +0x68 | 材质指针 |

**几何对象（0x140 字节）[证实]：**

| 偏移 | 内容 |
|---|---|
| +0x00 | VB 包装（ctor `0x115F850`）。+0x20 是内层对象：+0 `ID3D11Buffer*`，+0x18 ByteWidth，+0x20 数量，+0x24 步长（内层布局与 FMB 相同 [推断]） |
| +0x28 | IB 包装（ctor `0x115FCE0`）。+0x48 是内层对象 |
| +0x50 | 3 个 0x30 字节的 input layout 槽，由 `0x115ED70` 按材质 shader 输入签名（`0x1146390`）创建 |
| +0x120 | 0x28 字节的 layout 元素描述 vector（数据在 +0x128，数量在 +0x138），由 `0x1106F10` 从 MDB layout 生成。每个元素：+8 语义名，+0x10 通道，+0x14 MDB 格式码，+0x18 偏移 |

**每帧绑定 `0x10FFAC0(meshRef*, gsCtx*, pass, variant, flag)` [证实]：**
- 读 `[meshRef]+0x58`（几何对象）。
- 取 layout `geom+0x50+pass*0x30`（variant≠0 时再加 +0x18），调 IASetInputLayout（ctx+8 vtable+0x88，缓存在 ctx+0x9C0）。
- `0x113E840(ctx, 0, geom+0x20)` 设置 VB：读内层 +0 的 buffer 和 +0x24 的步长，缓存在 ctx+0x400/0x500/0x580。
- `0x113E680(ctx, geom+0x48)` 设置 IB。
- 拓扑从 mesh+0x60 读，写到 ctx+0x1F8，并置 ctx+0x78 |= 8。
- 返回 technique 指针（失败返回 -1）。

**DrawIndexed 与索引数 [证实]：**
- `0x10FF4E0`（单个 mesh 绘制）：
  - `0x10FF522 mov r13d, [mesh+0x18]`
  - `0x10FF559` / `0x10FF5C4 call [vtbl+0x60]`。这是 ID3D11DeviceContext 第 12 项，即 **DrawIndexed(IndexCount=mesh+0x18, StartIndex=0, BaseVertex=0)**。
- `0x10FF620`（mesh 列表实例化绘制）：
  - `0x10FF6F2 mov r13d, [mesh+0x18]`
  - `0x10FF736` / `0x10FF7AE call [vtbl+0xA0]`。这是第 20 项，**DrawIndexedInstanced**，起始索引和 BaseVertex 都是 0。
- 第三个调用点 `0x11040B3`（片段 `0x110408E`）没有展开，按同一模式推断。[推断]
- 多 pass 循环里，每个 pass 先调 `0x1151330` 设置 shader，再调 `0x11597E0` 刷新状态。

**结论 [证实]：** 索引数**每帧**从 mesh 记录 +0x18 读取，不从 IB 内层读。VB 步长每帧从 VB 内层 +0x24 读，几何对象每帧经 mesh+0x58 取。所以 **mesh+0x50/+0x58 就是 FMB 那边 L+0xF8 的等价间接层**：
- 把 +0x58 换成新建的 0x140 几何对象（并同步 +0x50 控制块），再把 +0x18 改成新的索引数，就能整块换几何。
- 也可以保留几何对象，只换 VB/IB 内层对象。但 input layout 槽依附在几何对象上，新几何对象要么复制原对象的 layout 槽（ComPtr 需要 AddRef），要么复用原对象。[推断]
- 绘制从索引 0 开始、BaseVertex 为 0，没有子范围。新 IB 必须是完整的索引表。

## 3. 顶点格式

- [证实] 顶点字节原样上传，步长 = MDB 的 vertex size（hdr+0x10）。加载时**不做**格式转换，转换只体现在 input layout 描述里（元素 +0x14 保存原始 MDB 格式码）。
- [证实] position 的格式和偏移取自 MDB layout 条目（`docs/notes/mdb-format.md`：{format, offset, channel, nameRel}，语义名 `position`）。
- position **不一定是 float3**：样本 bomber501 是 half4（格式 7）。城市地面 mdx 实际是什么格式没有在本笔记里核实。[未证实]
  - 插件要按 layout 动态解码：格式 4 = float3，1 = float4，7 = half4。
  - 改顶点后要按原格式写回。
- [推断] rigid mesh 的顶点在骨骼局部空间（mdb-format.md）。挖坑要把世界坐标变到 mesh 局部：放置矩阵的逆，再乘骨骼 / object 变换的逆。
- [证实] 拓扑可能是 strip（+0x60 == 5）。改写索引时要么先展开成 list，同时把 mesh+0x60 改成 4；要么保持 strip 语义。

## 4. 共享、缓存与释放

- [证实] `Preload_Model` 用 cacheFlag=0 调 `0x18DD30`，同一张图的地图容器里同名 mdb 只有一个 Holder_Model。ModelResource 来自归档的 `"Model"` 表，本来就是一份。**同一 mdb 的所有放置共享同一组 mesh 记录和 GPU 几何。**
- [推断] 如果一个地面 mdx 在整张图里只放一次（城市大地块常见），直接改它的资源就等于只改这一处放置。被多次放置的块（重复街区）改资源会同时改所有副本，必须先拆开：给目标放置建一份私有 Holder / ModelResource，这条路很重，不推荐；或者接受"所有同名副本一起出坑"。放置次数要用 `pylib/bigmap.py` 对各图离线统计。[未证实]
- [证实] `Holder_Model` ctor `0x185020` 调 `0x11031E0(holder+0x38, 渲染器 0x2136FF0, 0x2139A90, resource)`，建 sgm ModelInstance：累加 resource+0x80，并经 `0x10FEE10` 为每个 object 建 0x70 记录。实例层持有资源的引用，绘制时取的是资源里的 mesh 记录。[推断]
- 释放：
  - [证实] ModelResource 析构是 `0x1107D20`（vtable 槽 0），依次释放 +0xB0、+0x90、+0x70、+0x50、+0x30（object 向量，含 mesh 记录和几何 shared_ptr）、+0x08，最后 free 0x100。
  - [推断] Holder_Model 析构槽是 `0x186910` / `0x186FF0`，随地图容器拆除（退出任务）释放。
  - 插件把 mesh+0x58 换成自己的几何对象后，资源析构会对 +0x50 控制块做 Release。新几何对象必须挂在一个合法的 `std::shared_ptr` 控制块上：用游戏自己的分配路径，仿 `0x1106050` 里 `0x12D85B0(0x10)` 建控制块那段；或者在资源析构前还原原指针。**推荐在资源析构前还原**，用一个钩子盯住地图卸载。[推断]

## 5. 从放置对象到资源 / mesh 列表

- [证实] 放置对象 `Preload_Model` 的渲染对象在 +0xC0（ctor `0x16E360`，矩阵由 `0x170A50` 设置）。之后依次调 `0x1705A0` / `0x171E10` / `0x170040` / `0x16E0B0(out, obj+0xC0, list, lod)` / `0x173450`（flags 0x10000000 或 0x4000000）挂入场景。
  - 用到的字符串有 `"DivideRenderType"`（`0x176C0C0`）和 `"CasterShadow_Enable"`（`0x176B3B8`）。
  - 碰撞由 `0x13F400(holder_collision, obj+0x180, matrix, …)` 放置。
- [证实] mapb 记录信息：obj+0x18 是 mapo 条目，obj+0x3C 是记录索引（`docs/notes/map-format.md`）。
- 推荐钩点：
  1. **`0x1106050`（mesh 构建）**：拿到 meshRec 指针和 MDB mesh 头。在这里复制顶点、索引、layout、步长、拓扑，并记下 `meshRec → (model 名, object, mesh)`。资源加载时还不知道放置，只能按资源记录。
  2. **`0x1555A0`（Preload_Model ctor）返回后**：拿到放置矩阵、mapb 记录索引，以及经 `0x18DD30` 得到的 Holder（再到 ModelResource）。用资源指针把放置和第 1 步的 mesh 表关联起来。
     - Holder → ModelResource 的确切字段偏移这次没有逐条核对（ctor 把 resource shared_ptr 传给 `0x11031E0`，后者保存在 holder+0x38 实例里）。实现时以 `0x18DD30` 返回的 holder 和 `0x11031E0` 的写入点为准再核一次。[未证实]

## 6. 后备方案：D3D11 层拦截 DrawIndexed

- [证实] 地面 mesh 的绘制最终走 `ctx->DrawIndexed`（vtbl+0x60）或 `DrawIndexedInstanced`（vtbl+0xA0），IndexCount 来自 mesh+0x18，起始索引为 0。
- 识别方法 [推断]：
  - 在 `0x1106050` 钩子里记下几何对象的 VB / IB 内层 `ID3D11Buffer*`（geom+0x20 → +0；geom+0x48 → +0）。
  - 在 D3D11 层（仿 `src/fp_skin_gpu.cpp`）用 IAGetVertexBuffers / IAGetIndexBuffer 比对 buffer 身份，命中后换成自己的 buffer 并改 IndexCount。
- 缺点：
  - 每次 draw 都多一次 COM 查询。
  - 实例化路径（vtbl+0xA0）一次可能画多个放置，无法区分单个放置。
  - 共享资源问题照样存在。
  
  所以只作后备。

## 结论

**推荐方案 [推断，需实机验证]：**
1. 钩 `0x1106050`：调用原函数后，从参数 5（MDB mesh 头）复制顶点字节（顶点数 × 步长）、u16 索引、layout（定位 position 的格式和偏移）、拓扑。按 meshRec 指针登记，并记录它属于哪个 ModelResource。
2. 钩 `0x1555A0` 返回后，记录放置矩阵和资源指针。离线或运行时统计每个资源的放置次数：只放一次的可以直接改；多次放置的，第一版按"同名副本一起改"处理，或者跳过。
3. 挖坑时在 CPU 副本上重新生成顶点 / 索引（strip 先展开成 list），调用 `0x115F970` / `0x115FDC0` 在**新的** 0x140 几何对象上建 DEFAULT VB/IB。input layout 槽复制原几何对象 +0x50 的三个槽，ComPtr 要 AddRef。
4. 在主线程的安全点（渲染命令提交之外，与 FMB 路线同一时机）替换 mesh+0x50/+0x58 和 mesh+0x18，必要时改 +0x10 和 +0x60。旧几何对象延迟到下一帧之后再释放。

**插件要保存的数据：**
- 每个 mesh：顶点字节、索引、步长、position 的偏移和格式、拓扑、原 +0x50/+0x58/+0x18/+0x60 的值（用于还原）。
- 每个放置：矩阵、对应的资源。

**风险：**
- 渲染线程竞态：`0x10FFAC0` 每帧读 +0x58，`0x10FF4E0` 读 +0x18，两者不是原子的一对。在渲染遍历期间换掉，可能出现"新 IB、旧计数"之类的越界绘制。必须在渲染线程不读的时间窗口里换，或者先换几何、后增大计数（计数只能由小到大，或者新 IB 不短于旧计数）。
- 释放时机：旧几何对象可能仍被已录制的命令或 ctx 缓存（ctx+0x400 / 0x9C0）引用。要延迟释放，并在资源析构前还原原指针，避免控制块被重复释放。
- 共享资源：多次放置的 mdb 会全体出坑。
- instancing：`0x10FF620` 的实例化路径一次画多个放置。

**仍需实机验证的点：**
- 城市地面 mdx 的 position 格式，以及各图每个地面 mdx 的放置次数。可以用 pylib 离线检查。
- MDB 文件缓冲在加载后是否释放（决定能否事后回读）。
- 地面 mdx 是走 `0x10FF4E0` 还是实例化的 `0x10FF620`。
- Holder → ModelResource 的字段偏移。
- 替换时机的线程归属。
- 资源析构时机：退出任务时是否必然经过 `0x1107D20`。
- 碰撞（hkt / `0x13F400`）是另一条线，本笔记不涉及。
