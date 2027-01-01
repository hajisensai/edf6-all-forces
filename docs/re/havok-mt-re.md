# Havok（hknp）多线程：会跑到 worker 线程上的游戏 / 插件代码

目标：打开 hknp 多线程（往 `hkDefaultTaskQueue` 挂 `hkCpuThreadPool` worker）之前，穷举所有会因此换到 worker 线程上执行的游戏代码与插件钩子，逐个说明写了哪些共享状态、能否并发、最小串行化手段。
所有地址都是 RVA（ImageBase `0x180000000`），针对 Steam 版 `EDF.dll`（TimeDateStamp `0x678CCB46`）。全部来自静态反汇编，**没有启动游戏**。
可信度标注：**已验证** = 反汇编或交叉引用直接看到；**推测** = 由结构推断，还要靠运行时确认。

## 1. 结论先说

1. 世界级回调早就串行了：所有 hknp 事件订阅者、world signal 订阅者，都只在三个单实例的世界级任务里被派发——PostCollide、PreSolve、PostSolve。另外还有不在 step 内、游戏线程上的 `hknpInternalCommandProcessor` 立即派发。
   - 每个任务一次只有一个实例（`[task+0x10]=1`）。
   - 图执行期间，游戏线程停在 `0x9EDDB0` 里，要么自己执行任务，要么等待。
   - 所以打开多线程以后，这些回调**彼此之间仍然不重叠，也不和游戏线程的游戏逻辑重叠**。变化只有两点：执行线程的身份变了；可能和同一张图里**没有排序约束**的其它 Havok 任务并发（见 §7 残余风险）。
   - 结论：**回调之间不需要加锁**。必须保持三个世界级任务是单实例。「三者同一时刻最多一个在跑」在静态上只证到一半（§7 第 1 条：合并进来的子图与 PostCollide / PreSolve 的先后定不了），由 `Debug=1` 时的世界级任务探针（§12）在实机上确认。
2. 真正新增的并行面有两块：
   - 第一块是 narrowphase / solver 的并行任务，会调用游戏注册的 collision modifier。两个游戏自定义 modifier 只写 per-pair 的参数、对共享状态只读（§4），**安全**。
   - 第二块是 `MTQueryQueue@havok@xgs` 的批量查询。它和物理 step 共用同一个队列，挂上 worker 以后，**物理 step 之外的查询批次也会并行跑在 worker 上**（§5）。其中游戏的 collector 是每个查询条目各自独占的，插件没有钩到这条路径。
3. `hknpEventMergeAndDispatcher` 的 `+0x78` / `+0x80` **不是**多线程延迟机制，帮不上忙（§6）。
4. Havok 内存分配在 worker 上可用：线程上下文按线程懒创建，worker 入口也会主动设置（§8）。
5. reset 路径 `0x118F0A0` 不先 close 就释放 pool 和 queue。挂上 worker 以后必须补上「close → 等 worker 退出 → 释放」的顺序（§9）。
6. 插件（`src/`、`autoturret/`）里**只有两处**代码会在 worker 上执行：
   - `src/physics.cpp` 的 vertical contact cave：只读，外加 `std::atomic<float>` 和 SEH，安全；
   - `src/edf41robo.cpp` 借用游戏的 `RagdollDefaultContactCallback`，写插件自己分配的组件，它被世界级任务串行，安全。

   其余插件钩子都在游戏线程上，或者在同步查询里（§10）。

## 2. 任务图入口与阶段

| 项 | 地址 | 说明 | 可信度 |
|---|---|---|---|
| holder 全局 | `0x20B30A0` | `[G+8]` 是 pool（vtable `0x1AFED80`），`[G+0x20]` 是 queue（vtable `0x182EC50`，子对象 vtable `0x182EC80`，在 `q+0x18`） | 已验证 |
| processTaskQueue | pool vtable slot 4 = `0x130FE20` | worker 主循环；看到 closed 标志就在 `0xA0FBFB` 退出 | 已验证 |
| worker 线程入口初始化 | `0x13102B0` | 先 `0x983010(ecx=[0x213AC78], rdx=线程序号)` 写 TLS 上下文槽，再按需建 monitor stream（`0x97E1D0`） | 已验证 |
| 模拟对象 | `world+0x4C8` | `hknpMultithreadedSimulation`（vtable `0x18C1A28`）：collide 任务由 `0xE7E570` 构建，solve 任务由 `0xE82390` 构建。单线程版 vtable `0x18BCDB8`（`0xE78D10` / `0xE79F50`）本游戏没有用到 | 已验证 |
| 世界级持久任务 | 在 `0xE7D0C0` 创建 | PostCollideTask `sim+0x6A8`（vt `0x18C1D08`，process `0xE819F0`→`0xDAC840`）；PreSolveTask `sim+0x6B8`（vt `0x18C1CA0`，`0xE81C40`→`0xDAD360`）；PostSolveTask `sim+0x6D0`（vt `0x18C21C0`，`0xE81AB0`→`0xDACA60`）。三者都写了 `[task+0x10]=1`（单实例） | 已验证 |
| 图的边 | `graph+0x328` 是 word 对数组，数量在 `+0x330` | PostCollide 句柄存在 `+0x4D6`，前驱是 `+0x4CA`、`+0x4D4`（`0xE7FC5F` / `0xE7FCDB` / `0xE7FD5A`）；PreSolve 存在 `+0x4D8`，前驱是 `+0x4D6`；PostSolve 存在 `+0x4E0`，前驱是 `+0x4DC` | 边已验证；「其余所有并行任务都排在世界级任务之前」**推测** |

各阶段做什么：

| 阶段 | 函数 | 线程 | 做什么 |
|---|---|---|---|
| PreCollide | `0xDACD80`（由 `0xDAAD40` 在 processGraph 之前调用） | **游戏线程**（不进图） | `preCollideSignal world+0x858`，经 `0xDAA010` 触发 |
| collide（narrowphase） | `0xE7E570` 构建的并行任务 | 任意线程，可并行 | 调用 collision modifier / filter（§4） |
| PostCollide | `0xDAC840` | 任意**单个**线程 | `TtDispatchCommands`：`0xE781D0(world+0x990, stream, dispatcher=world+0x980)` 派发事件；然后 `TtPostCollideSignal world+0x860`，经 `0xDA9F60` 触发 |
| PreSolve | `0xDAD360` | 任意单个线程 | `preSolveSignal world+0x868`；在 `0xDAD672` 再执行一次 `0xE781D0` 派发 |
| solve | `0xE82390` 构建的并行任务 | 任意线程，可并行 | 调用 Jacobian / contact modifier（MassChanger，§4） |
| PostSolve | `0xDACA60` | 任意单个线程 | `0xE77830`；dispatcher vt+0x28（slot 5 = `0xE76B70`，合并派发）在 `0xDACB99..0xDACBA3`；`postSolveSignal world+0x870`；`TtCopyContactCaches`；`TtClearSimulationContext` |
| step 之外的立即事件 | `hknpInternalCommandProcessor` slot 3 = `0xE68820` | 游戏线程 | 在 `0xE68AA4` 调 `[world+0x980]->vt+0x18` |

hkSignal 的机制（已验证）：

- slot 对象布局：`+0` vtable（基类 `hkSlot` 的 vtable 是 `0x17683C0`），`+8` 是 next 指针并带 flags，`+0x10` 是 object，`+0x18` 是成员函数。
- 触发循环用 `call [vt+0x18]` 调用 slot；回收 slot 用 `call [vt]`，`edx=1`。
- 事件 signal 的触发函数 `0xE75F50` 只被 dispatcher 的三个函数调用：`0xE75D30`、`0xE76850`、`0xE76B70`。
- 取 per-body signal 用 `0xDAB920(world, eventType, bodyId)`，`bodyId=0xFFFFFF` 表示全局；另有 `0xE76120` / `0xE76180`。

## 3. 会在 worker 上执行的游戏回调（串行于世界级任务）

所有事件订阅者都是 `hkSignal2<EventHandlerInput, Event>` 的 slot。它们由 PostCollide 或 PreSolve 的命令派发、或 PostSolve 的合并派发触发；用 `0xE781D0` 派发的事件取决于事件类型，两个阶段都可能出现。
下表的「共享写」来自 `scanw.py` 的 BFS（直接调用闭包，扫 rip-relative 写、锁、导入函数），只覆盖**直接调用**，虚调用目标单独列出。

| RVA | 名称 | 共享写 | 结论 |
|---|---|---|---|
| `0x1351C0` | MapDestruction GlobalSlot（全局事件类型 `0x1B`，在 app init `0x704FFD` 经 `0x11C580` 订阅） | `0x135B56` 处 `dec [0x20B2BD4]`（经 `0x135A30`）；破坏状态（游戏对象） | 已串行，安全；`dec` 不是原子操作，必须保持单实例 |
| `0x135170` | MapObject_CrashModel | 自身对象；malloc / free | 安全 |
| `0x2C5B60` | ShellCase_RB | 自身对象（播音 / 状态） | 安全 |
| `0x328280` | DeiroiFootParts_Base | 自身对象 | 安全 |
| `0x34A5E0` | EDF6_Berserker_Equipment_Bomb | `0xFF5918` 处 `inc [0x20F4C68]`，`0xFF5D1C` 处 `dec`（计数器） | 已串行，安全 |
| `0x3679A0` | EDF6_GiantDangoLarge | 经 `0x541FF0` 把伤害**入队**；`0x50BC0` 是 EnterCriticalSection 的 scoped lock | 安全 |
| `0x3A7A00`、`0x3A4480` | EDF6_Merman | `0x3A4480` 同上，伤害入队并加锁 | 安全 |
| `0x42D070` | Ball@GiantDango | 自身对象 | 安全 |
| `0x51EE10` | UfoMother511 ContactLisner | 自身对象 | 安全 |
| `0x567100` | HeavyArmor | 自身对象 | 安全 |
| `0x5E85A0`、`0x5E8590` | Transporter_Container | 自身对象 | 安全 |
| `0x5ED6C0`、`0x5ED5B0` | ContactLisnerBase::Lisner | 自身对象，加上虚调用派生类 | 安全（派生类**推测**同类） |
| `0x5F21B0` | RigidBodyContactProcedure | 虚调用 procedure：VehicleSeHelper ContactPlaySe、RigidBodyContactSelfDamage、Begaruta、LandingPlaySe（播音 / 伤害入队） | 已串行，安全；播音线程安全性同今天（**推测**） |
| `0x62EA70` | VehicleBase | 自身载具对象 | 安全 |
| `0x643F50` | BegartaCtrlWalk | 自身对象 | 安全 |
| `0x652B30` | VehicleHelicopterBase | 自身对象；`0x50BC0` 加锁 | 安全 |
| `0x6CE6E0` | FlyingCharacterControl | 自身对象 | 安全 |
| `0x6DAC10` | CharacterControl_Cling@xgs | 虚调用 Callback（InsectBase 等）→ `0x4A8B40` → 在 `0x4A8D2B` 调 `0x541FF0`（伤害入队，`0x50BC0` 加锁） | 安全 |
| `0x6EC450` | RagdollDefaultContactCallback | 组件冷却；播音 `0x7B4510` / `0x7A8CD0` | 已串行，安全 |
| `0x6F1220` | RigidBodyContactDamageControl（`0x6F0EA0` / `0x6F0F70` 经 `0x6F0A20` / `0x6F0AC0` 注册；析构 `0x6F0C30` / `0x6F0D70` 注销） | 伤害入队 `0x541FF0`，`0x50BC0` 加锁 | 安全 |
| `0x7C79F0` | BoxObject | 自身对象 | 安全 |
| `0x11AFE68` | TriggerVolumeBase@xgs | 触发器状态（自身对象） | 安全 |
| `0x11B94F0` | CharacterControl_Walk@xgs | 自带自旋锁（`0x11B95A2`，失败时 Sleep） | 安全 |
| `0x11DFD40` | hknpCharacterRigidBody@custom（事件类型 1） | 角色刚体自身 | 安全 |
| `0x11AEA30` | xgs World::Initialize lambda_7（全局事件 `0xD`）slot 3 | `ret 0`，空操作 | 安全 |

world signal 订阅者：

| RVA | 名称 | 阶段 / 线程 | 结论 |
|---|---|---|---|
| `0x11DFF90` | custom char RB preCollide（`+0x858`，在 `0x11DDD20` 订阅） | 游戏线程 | 不变 |
| `0x11DFD50` | custom char RB postCollide（`+0x860`） | PostCollide 任务（worker 或游戏线程） | 已串行，安全；内部有插件 cave（§10） |
| `0x11DFF70` | custom char RB postSolve（`+0x870`） | PostSolve 任务 | 已串行，安全 |
| `0x1DC240` | MissionContext::CreateSceneObject 的 body add/remove lambda | add / remove body 时 | 只在游戏线程增删 body，不受影响；如果有回调在任务里增删 body，就跟着进那个任务（仍然串行） |
| `0x772560`、`0x7725F0` | UniqueKeyHolder::OnHavokBegin lambda | 同上 | 同上 |
| — | World::Initialize lambda 1..6 | 库 / buffer signal | **未逐个审**，推测在游戏线程 |

伤害链（已验证）：

- `0x541FF0` 遍历 pending-hit 列表（步长 `0xA0`）去重，再用 `0x124190` 追加一条，**只入队**。
- 真正结算在游戏线程 `0x543920`，之后才走 `ApplyDamage 0x547C30`。从 step 的任务入口出发，BFS **没有**到达 `0x547C30`。
- 因此 `src/damagestats.cpp` 的 `0x547C30` 钩子以及它的 `thread_local sourceStack/sourceDepth`（`damagestats.cpp:218-219`）都不会在 worker 上跑。

全部回调的 BFS 闭包里，只有一个函数用临界区：`0x50BC0`（`mov [rcx],rdx; call EnterCriticalSection`，即 scoped lock 构造）。其余能看到的只有 malloc / free（CRT，线程安全）、引用计数原子操作、`__RTDynamicCast` 和 sqrtf。

## 4. 并行的 narrowphase / solver 代码（真正并发）

modifier 在 `0x704F20` 经 `0xDD3E00` 注册，共三个：Havok 原版 FlipBackface、sandlot_custom FlipBackface、MassChangerModifier。

| RVA | 名称 | 共享写 | 结论 |
|---|---|---|---|
| `0x1064A0` / `0x106770` / `0x1064B0` | `sandlot_custom::hknpFlipBackfaceCollisionModifier`（vt `0x17E89E8`）slot 1（返回 6）、3、5 | 只读：全局 shape 函数表 `[0x20F1930]`（shape type×0x100+0xA8，`call r10`）；调用 Havok `0x989580` / `0xD9A1A0`。唯一的写是 per-pair manifold 参数 `or [[r14]+0x2C],0x100` | 可并发，**安全**；`0xD9A1A0` 没有深审（Havok 库函数） |
| `0x5F0860` | MassChangerModifier slot 3 | 只读 `[0x20B2958]`（xgs world）、`0x11AD2E0`（world vt+0x68 isValid、vt+0xE8 取属性 `0x8001`）、`__RTDynamicCast`、`0x11B1240`；写只落在 per-pair jacobian `[arg7+0xC0/+0xD0/+0x95]` | 可并发，**安全**——前提是游戏线程在 step 期间不改那几个属性；step 期间游戏线程停着，成立 |
| `0x1063F0` / `0x1062A0` / `0x106370` | BroadPhaseConfig@sandlot_custom | 纯函数，只写 out 参数 | 安全 |
| — | `hknpGroupCollisionFilterBase<Config<4,4,4,16>>`（vt `0x1761BA8`） | Havok 模板（`0xD93xxx`），只读 | 安全 |
| `0x11B8800` | hknpUFMShapeTagCodec（vt `0x1AE3388`） | **未审** | 推测只读 |

## 5. MTQueryQueue@havok@xgs：step 之外的并行查询

- 查询批次投到同一个队列 `[G+0x20]+0x18`（已验证）。投递方：
  - `0x11BE590`（flush）。由 `0x11BEBE0` 调用，System::update 在 `0x11991AF`、`0x11992E0`、`0x11994E3`、`0x1199603` 调它。
  - `0x11A7AC0`（射线批）和 `0x11A8E40`（形状批），由 `0x237CF0` 调用（`0x238053` / `0x2382DA`），`0x237CF0` 又由 `0x704EB0` 调用。
- 投递方用 `pool->getNumThreads()+1` 作为任务个数，构造 `hknpCollisionQueryTask`（构造 `0x1607ED0`，process `0x16080B0`），再经 `[q]+0xA8` 执行 processGraph，返回后由 `0x11BE100` 在游戏线程做后处理。
  - 当前 worker 数为 0，这些批次全在游戏线程上跑。挂上 worker 以后，它们会被 N+1 个线程**同时**处理，不在物理 step 里。
- 用户查询命令：
  - CastRayToBodiesCommand@xgs：execute `0x11AA7D0` → `0x11A77C0`；
  - CastShapeToBodies：`0x11AA800` → `0x11A8A90`。
  - 静态扫描（`reach_11a77c0` / `reach_11a8a90` / `reach_16080b0`）只看到 Havok 引用计数原子操作，**没有全局写**。
- BulletControl 的批量查询（已验证）：
  - 射线批条目 `+0x10` = `bullet+0x8F0`。这个 collector 的 vtable 在构造 `0x22FF25` 处设为 `0x1768B28`（hknpCollisionQueryCollector）。
  - 形状批条目 `+0x10` = `[bullet+0x990]`，构造时为空，之后另行分配；它的类**未识别**。
  - 这两个 collector 都是每颗子弹各自独占，一个条目只会被一个任务实例处理（**推测**，基于 hknpCollisionQueryTask 按条目分片）。
- 另有 `0x11A8000`：在 `0x11A848C` 读持有者，`0x11A84DA` 构造 hknpCollisionQueryTask，`0x11A8534` 调 processGraph，`0x11A897E` 调 `0x11A8A90`，用的也是这个队列。**无引用（静态）**：整个映像里没有 rel32 调用 / 跳转、没有绝对地址（函数指针 / vtable），唯一出现它 RVA 的是 `.pdata` 的展开表项（`0x2224F98`），按死代码处理。
- 结论：只读世界加上独占 collector，**可并发**。前提是批次执行期间没有别的线程改 hknp 世界；今天游戏线程也是停在 processGraph 里等，所以这一点不变。

## 6. hknpEventMergeAndDispatcher 的 `+0x78` / `+0x80`

已验证：

- 派生类的 exec `0xE76850` 把类型字 `[ev+4]==0` 的事件（trigger 类 enter / exit，计 ±1）暂存进 `+0x80` 数组（每项 0x24 字节，扩容函数 `0xE76520`）。
- PostSolve 里 slot 5（`0xE76B70`）统一派发：计数为正给状态 0，为负给 1；为零的跳过，除非 `+0x78` 置位（此时给状态 2）。
- `+0x78` 只在构造 `0xE76655` 处写成 0。

结论：这只是**同一帧内 begin / end 事件的对冲合并**。合并在 PostSolve 任务里完成，派发线程和其它事件一样，是任意的单个线程。它既不把派发推迟到游戏线程，也不提供跨线程缓冲，**对多线程没有帮助**。不要指望靠置 `+0x78` 把回调挪回主线程。

## 7. 残余风险与实现前补审的结论

1. **图的边是否完备**。实现时把任务图静态导出了一遍（`tests/havok_mt_audit.py` 第 6 项，`graph()` 线性跟踪 addTask `0x9EC400` / `0x9EC4F0` / `0x9EC630` / `0x9EC6E0` 返回的句柄流到 `graph+0x328` 的 word 对）：
   - collide 图（`0xE7E570`）新建 18 个任务，30 条边全部解析出来，外部输入只有 `+0x4C8` / `+0x4CA` / `+0x4CC`。**18 个任务全都是 PostCollide（`sim+0x6A8`，句柄 `+0x4D6`）的祖先**（已验证）。所以 PostCollide 运行时，本步的 narrowphase 任务已经全部结束。
   - solve 图（`0xE82390`）：PreSolve（`+0x4D8`）以 `+0x4D6` 为前驱；求解任务在 PreSolve 之后、汇合到 `+0x4DA`；`+0x4DA` → `+0x4DC` → PostSolve（`+0x4E0`）（已验证）。
   - `0xE82AC7` 的 `0x9ECCE0` **不是子图**（已验证，审计第 9 项）：它按句柄取节点表项（`[graph+0x18]` 每项 0x18 字节）的 `+0x10`，为空时经调用者给的分配器 vt+0x10 分配 8 字节，返回该指针；不加任务、不加边、不写图的任何字段。
   - `0xE823F5` 的 `0x9EC7A0` 把子图（`r14+0x190`，只在 `r12==0` 且 `[[r14+0x10]+0x118]==0` 时合并）的任务表、`+0x3B8` 引用表、`+0x328` 边表整段追加进主图，并在 `0x9EC9B7` / `0x9EC9BB` 把复制来的每条边两端加上基数；**不在子图与主图之间加边**（已验证，审计第 9 项）。随后 `+0x4DA` = 基数 + `[[r14+0x6D8]+0x62]`（子图里的出口节点），只有 `+0x4DA → +0x4DC → PostSolve` 这条出边。
   - 所以：子图里能到达出口节点的任务都排在 PostSolve 之前；但子图与 collide 任务、PostCollide、PreSolve 之间**静态上没有任何排序**——子图的根没有前驱，可能和它们同时跑。子图由谁建、里面是什么任务没有追到（**未验证**）。它若只含 Havok 的求解 / 积分任务（只碰 per-body 数据），与世界级回调并发也不涉及游戏代码；若含会派发事件的任务，回调就可能和世界级任务重叠，`0x1351C0` 的非原子 `dec [0x20B2BD4]`、`0x34A5E0` 的 `inc/dec [0x20F4C68]` 这类全局计数就会有数据竞争。
   - 实机核对：`Debug=1` 时插件给三个世界级任务的 process（vtable 槽 6，`0xE819F0` / `0xE81C40` / `0xE81AB0`）包一层只计数的探针（§12），记录同一时刻在跑的个数峰值与重叠次数。实测要求峰值始终为 1、重叠为 0；出现重叠就说明子图里有和世界级任务并发的派发路径，必须先把它追清楚再谈默认开。
2. 回调在 worker 上调用非线程安全的游戏子系统（音频、特效、对象创建）。游戏线程在整个图执行期间停在 `0x9EDDB0`，所以回调和游戏线程代码互斥，和 AI 线程、渲染线程、CRI 线程的交叠与今天完全相同，变化只是 thread id。thread id 会造成差别的只有三类，逐一核对过：
   - TLS：见下面第 3 条，没有游戏自己的 thread_local（已验证）。
   - `GetCurrentThreadId`：`0x6D3C0` / `0x6D3F0` 是 debug owner 跟踪，不阻塞；其余是 render / CRI / CRT。
   - **可重入锁的所有者**：如果游戏线程在步进期间持有某个 CRITICAL_SECTION，回调在游戏线程上重入同一把锁今天能过，换到 worker 上就会死锁。System::update `0x1198DA0` 里唯一的临界区是 `0x1199006` 的 scoped lock（`0x50BC0` = EnterCriticalSection），在 `0x119908B` 由 `0x50BE0`（LeaveCriticalSection）释放，到两次步进 `0x1199359` / `0x1199479` 之间没有再加锁，函数里也没有别的锁导入；上一层 `0x705530`（帧函数，`0x705715` 调 System::update）里也没有锁导入、没有调 `0x50BC0`（已验证；System::update 部分由审计第 5 项守着）。再往上的主循环没有查（推测不在锁里跑帧）。`CharacterControl_Walk` 的自旋锁 `0x11B95A2` 本来就不可重入，换线程不改变什么。
   - 音频 `0x7B4510` → `0x7AA8C0` → `0x7ABE30` 是游戏自己的播放请求，只在回调里被调用（PostCollide / PreSolve / PostSolve 任务串行），和游戏线程互斥；CRI 侧本来就有自己的服务线程。音频换线程身份后的行为放进实机待测项（§13）。
3. TLS：游戏范围内用 `gs:[0x58]` 的 57 个函数全部属于两种模式之一——(a) MSVC magic static 的 epoch（TLS+0x20），(b) Havok monitor stream（TLS+8，看 `+0x24` 是否已初始化，`0x97E1D0` 懒创建）。**没有发现**游戏自己的 thread_local 状态（已验证）。
4. 补审完的两项（已验证）：
   - 形状批 collector `[bullet+0x990]`：在 `0x235929` 经 `0x230770` 赋值，是 `std::shared_ptr`（控制块 vtable `0x179E1A0` = `_Ref_count<hknpClosestHitCollector>`，另一支 `0x179E178` = `_Ref_count<hknpAllHitsCollector>`），collector 本身是 Havok 原版类（`hknpClosestHitCollector` vt `0x1768B78` 在 `0x2357F9` 写入），每颗子弹各自一个，只写自身。
   - `hknpUFMShapeTagCodec`（vt `0x1AE3388`）：槽 3 `0xDF9DE0` 是 `ret 0`；槽 4 decode `0x11B8800` 只读 `this+0x20` 的表，写只落在 out 参数 `[r9]` / `[r9+4]` / `[r9+8]`（审计第 7 项）。纯函数，可并发。
5. 仍未逐个审：World::Initialize lambda 1..6（库 / buffer signal，推测在游戏线程），以及 §5 里同一批次内同一颗子弹是否可能出现两次（推测不会，一颗子弹每帧一条）。

## 8. Havok 内存与 TLS 在 worker 上

已验证：

- `0x97A6B0`（Havok 分配入口）取 `TLS[0x213A670]` 块，检查 `+0x24` 是否已初始化（未初始化时调 CRT 的 `0x12D922C` 做 TLS 初始化）。
- 然后取 `+8` 处的线程上下文；为空就调 `0x97E1D0(0,1)` 懒创建并回写。
- 最后 `jmp [[[ctx]+0x58]]+8`，即经线程上下文里的 allocator 分配。
- worker 入口 `0x13102B0` 在进主循环前调 `0x983010`，走的是同样的懒创建路径，并把线程序号写入 `ctx+0x10+idx*8`。

所以 worker 上第一次分配就会建好自己的上下文，**能用**。底层堆（`ctx+0x58` 指向的 allocator）是否线程安全属于 Havok 自身的设计（推测是线程安全的 hkMemoryRouter heap），没有反汇编验证。

## 9. reset `0x118F0A0` 与析构 `0x118EC70` 的退出顺序

已验证：

- 析构 `0x118EC70` 的顺序：
  1. `0x118ECB5` / `0x118ECB8` 先 close：`q+0x18` vt+0x68 = `0xA15050`，置 `+0x348` / `+0x360`；
  2. `0x118ED07` 释放 pool；
  3. `0x118ED19` 释放 queue。
- pool 析构 `0x130F670` 在 `[pool+0x155]!=0` 时会等待 `[pool+0x148]`。
- worker 看到 closed 后从 `0xA0FBFB` 退出。
- reset `0x118F0A0` **没有 close**，直接在 `0x118F114` / `0x118F121` 释放 pool，在 `0x118F12B` / `0x118F138` 释放 queue。worker 数为 0 时不出问题；挂上 worker 以后，worker 可能仍在 queue 上等待，就会出现 use-after-free 或者挂死。

最小修正：

- reset 和退出路径都按「`0xA15050` close → pool vt+0x40（`0x1310630`，waitForCompletion，清 `+0x154` / `+0x155` / `+0x140`）→ 再调 `0x118F0A0`」的顺序执行。
- 修补点要么一起打，要么都不打，每处都先核对指纹。实际实现（§12）用了三处：步进前唯一调用空函数的 `0x119932F` 改成每帧接队列（两次步进 `0x1199359` / `0x1199479` 都在它之后，不用分别改），两个 teardown 调用点 `0x70E38E`、`0x70FEC6` 改成先 close + 等待。
- 挂 worker 前核对 vtable（pool `0x1AFED80`、queue `0x182EC50` / `0x182EC80`），传给 pool 的是完整 queue 指针，不是 `+0x18` 的子对象。

## 10. 插件钩子逐个排查

做法：把 `src/` 和 `autoturret/` 里出现的全部 RVA 常量，和上面每个入口的 BFS 闭包取交集（`plugx.py`）。交集里只有签名或锚点（`Matches` / `memcmp`），以及下面两处真正会执行的代码。

| 钩子 | 运行线程 | 共享写 | 结论 |
|---|---|---|---|
| `src/physics.cpp`：在 `0x11DDFD0` 内 `0x11DE049` 处打的 code cave（custom character vertical contact），由 postCollide `0x11DFD50` 到达 | **PostCollide 任务（可能在 worker）** | 无：只读，`VerticalContactMaxImpulse` 读 `std::atomic<float> stepDt`，带 SEH | 安全 |
| `src/physics.cpp`：CheckSupportHook，替换 vtable 槽 `0x1AE4D50`（checkSupport `0x11DE5B0`） | 游戏线程（character 更新） | 只写 atomic `stepDt` | 安全 |
| `src/edf41robo.cpp:294-329`：经 `0x6E3A60` 把游戏回调 `0x6EC450` 挂到 signal `0xDAB920(world,2,id)`，组件是插件 `new unsigned char[0x100]` 分配的 | **事件派发任务（可能在 worker）** | 插件自己的组件（冷却） | 已串行，安全；组件释放必须在游戏线程注销之后（注销在 step 之外，成立） |
| `src/jet_hooks.cpp`：替换 CustomCollector@BulletControl 的 vtable 槽 `0x179E128`（addBody `0x232AA0`） | 同步宽相查询 `0x11A70B0`，由 `0x233CB0` 在 `0x234334` 以 `bullet+0x800` 调用；**不在任务里** | 无变化 | 不受影响 |
| `src/splitmissile.cpp`、`src/heli.cpp`：复制 vtable `0x1768B78`、替换 addHit，经 `0x11A7EE0` 同步射线（栈上 collector） | 调用线程（游戏线程）；`0x11A7EE0` 不投任务队列 | 栈上 | 不受影响 |
| `src/damagestats.cpp`：`0x547C30` 头部钩子、`0x232702` / `0x23426F` / `0x23250E` / `0x5425D6` / `0x5427BF` 的调用点 | 游戏线程（结算阶段） | `thread_local sourceStack` | 不受影响（step 里只入队，见 §3） |
| `src/boarding.cpp`：`0x230EA6` 处调用 `0x541FF0` 的调用点钩子 | 子弹命中路径，游戏线程 | — | 不受影响；contact 回调走的是别的调用点 |
| `src/enemy_control_pvp_native.cpp` / `enemy_control_native.cpp`：按对象克隆敌人**主** vtable（COL 偏移 0），换槽 4 / 5 / 7 / 14 | 游戏线程（敌人更新） | — | 不在 Havok 回调里，见下 |
| `src/proteus.cpp` `0x11B95EB`、`src/vehsound.cpp` `0x7B4510`、`src/enemy_control_native_look_extra.cpp` `0x52F71` / `0x52FAE`、`src/sidecar.cpp` `0x114251`、autoturret 的 `0x231D97..0x2349D0` | — | — | 只是签名、锚点或文档引用，不是钩子 |

克隆的敌人 vtable 槽逐个核对（已验证，审计第 10 项）：

- 槽 7（AI）在 System::update 的 `0x1199131` / `0x119930B` 调，槽 4（输入）在 `0x1199261` 调，都在步进前的 `0x119932F` 之前；槽 5（Update）在 `0x119940D` 调，夹在两次步进 `0x1199359` / `0x1199479` 之间，是 System::update 自己的直接虚调用，不在任何任务里。全在游戏线程。
- 槽 14（目标选择）由 `GameObjectBase::Update 0x54BE40` 在 `0x54C010` / `0x54C1DD` 调；`0x54BE40` 由各派生类的槽 5 直接调（如 InsectBase `0x4A981A`），因此也只在 `0x119940D` 这条游戏线程路径上。
- `CharacterControl_Cling@xgs` 的回调虚调用到的 InsectBase 一族 `0x4A8B40`（DragonSmall、GiantAnt(EX)、GiantBee(EX)、GiantSpider(EX)、InsectBase）只出现在对象 `+0x5C0` 的**次级** vtable（COL 偏移 `0x5C0`）的槽 4，不是插件克隆的主 vtable；插件的 `Class()` 只认 COL 偏移 0 的主表。
- 从 §3 / §4 全部 37 个回调、世界级任务与 modifier 入口出发的直接调用闭包（审计里约 300 个函数）不含 34 个敌人档案主 vtable 槽 4 / 5 / 7 / 14 的原函数，也不含 `0x54BE40`。

所以这些插件槽函数不会在 worker 上执行，`enemy_control_*.cpp` 里的 `thread_local Scope*` 只会在游戏线程上被读，worker 上为空值的情形不会出现。虚调用的闭包没有穷举（只跟了上面这条 Cling 路径和直接调用）；新增回调路径时按同样方法重审。

插件钩子的「非游戏线程」守卫：没有给每个钩子单独加，而是在回调唯一的执行场所——三个世界级任务——上加了 `Debug=1` 的探针（§12），它同时统计这些任务跑在非游戏线程上的次数；插件自己会在 worker 上跑的代码只有上表两处，都已核对。

## 11. 推荐的串行化与上线条件

- 回调之间**不加锁**。前提是三个世界级任务保持单实例（`[task+0x10]=1`），这是任务对象自带的属性，不要去改。
- 新的并发面（narrowphase / solver modifier、MTQueryQueue）都只做只读加 per-item 写，不需要额外串行化。
- 必须做的：
  - §9 的 teardown 顺序，和打开一起打（§12）；
  - 挂 worker 前核对 vtable；
  - 世界级任务探针（`Debug=1`，§12）：实测时确认三者同一时刻最多一个；§10 已逐个确认会在 worker 上跑的插件代码只有两处且都安全，其余钩子（含克隆的敌人 vtable 槽）都不在物理任务里；新加的钩子若落在物理回调里，按 §3 / §10 的方法重审。
- **默认开**（ini `HavokMultithread=1`，`Config::havokMultithread=true`）：§13 的实测（帧时间 A/B、进出任务 20 次 + 系统重启路径 3 次、探针 0 重叠、正常退出）都过了之后改的；联机对比与音效逐项对比还没做，见 §13 末尾。

## 附：扫描脚本

扫描脚本都在会话 scratchpad 里，没有入库，按需重写：

- `rtti.py`：枚举全部 `.?AV` / `.?AU` 类和它们的 vtable；
- `subs.py`：hkSignal 订阅点；
- `fires.py`：signal 触发点；
- `scanw.py`：直接调用 BFS，收集写、锁、TLS、导入函数；
- `plugx.py`：插件常量和 BFS 闭包取交集。

## 12. 实现（`src/havok_mt.cpp`、`src/havok_mt_logic.h`）

ini `HavokMultithread`（默认 1，实测见 §13；安装后每次原版物理复位时重新读取）。普通启动为 0 时什么都不改，日志 `HAVOKMT off`。开发测试 `LivePerf=1` 预装钩子，复位后按新值决定是否接队列。

插件启动时（`src/plugin.cpp`，`InstallPhysics()` 之后）先核对，任何一项不符就一处不改、记一行 `HAVOKMT refused: …`：

- 三个调用点前后 12 字节（`mov rcx,[rip→0x20B30A0]; call rel32`）和它们原来的目标；
- 6 段函数指纹：`0x118F270`（`ret 0`）、processTaskQueue `0x130FE20`、waitForCompletion `0x1310630`、close `0xA15050` 的开头，复位 `0x118F110..0x118F13D`（先放 pool 再放 queue、中间没有 close），析构 `0x118ECAD`（自带 vt+0x68 close）；
- 四个 vtable 槽：pool `0x1AFED80` 槽 4 / 8 / 10 = `0x130FE20` / `0x1310630` / `0x130FF70`，队列子对象 `0x182EC80` 槽 13 = `0xA15050`。

然后改写三个 rel32（`RedirectCall`，经近处 12 字节 thunk 调到插件函数），**先**改两个复位调用点，**最后**改步进前的调用点；任何一处失败就把已改的按原字节写回（全有或全无）：

| 调用点 | 原来 | 现在（游戏线程） |
|---|---|---|
| `0x119932F`（System::update，两次步进之前） | `call 0x118F270`（`ret 0`） | `BeforeStep(holder)`：读 holder / pool / queue，核对三个 vtable；`[pool+0x140]` 为空、worker 数 > 0、队列没关时调 `0x130FE20(pool, queue)`（完整 queue 指针），日志 `HAVOKMT N worker threads process the physics task queue` |
| `0x70E38E`、`0x70FEC6` | `call 0x118F0A0`（复位） | `BeforeReset(holder)`：`[pool+0x140]` 非空且 vtable 都对时 `0xA15050(queue+0x18)` close → `0x1310630(pool)` 等每个 worker 退出 process（清 `+0x140` / `+0x154` / `+0x155` / `[queue+0x380]`），日志 `HAVOKMT reset: queue … closed and the workers back in X ms`；然后调原来的 `0x118F0A0` |

每帧的决策是纯函数 `DecideStep`（`havok_mt_logic.h`）：已接上 → 不动；接着别的队列（`foreign`）、记着这个队列却没在处理（`stale`，插件不会留下这种状态：waitForCompletion 两者一起清）、vtable 不认得、没有 worker、队列已关 → 不接；读 holder / pool / queue 出访问异常记作 `unreadable`。每种情况只记一次日志。复位会新建 pool 和 queue（`0x118F185` / `0x118F1E7`），新 pool 没接队列，下一帧 `BeforeStep` 再接，所以每次复位日志里应该是一对 `reset … closed` / `… process the physics task queue (attach #n)`。

正常析构 `0x118EC70` 自己在 `0x118ECB8` close，再释放 pool（pool 析构等 worker 退出），不需要改。只有 `0x118EB67`（持有者构造）调用的 `0x118F2E0` 也会建 pool / queue，那时都还是空的；`0x118F8B0` / `0x118F930` 没有任何引用（审计第 4 项）。

装三个调用点有一处失败时，已改的按原字节写回，并释放 `RedirectCall` 为它分配的近处 thunk 页（从改写后的 rel32 解出地址，`VirtualFree`）。

世界级任务探针（`Debug=1` 且多线程装上时才装；只是诊断，装不上只记 `HAVOKMT world task probe refused`，不影响多线程本身）：三个世界级任务 vtable（`0x18C1D08` / `0x18C1CA0` / `0x18C21C0`，RTTI `hknpPostCollideTask` / `hknpPreSolveTask` / `hknpPostSolveTask`）的槽 6 process（`0xE819F0` / `0xE81C40` / `0xE81AB0`，各只有这一处绝对引用、没有 rel32 调用，只用 rcx / rdx 与影子区）全换或全不换成包装：原子计数「同一时刻在跑的个数」、峰值、重叠次数、跑在非游戏线程上的次数（游戏线程 id 由 `BeforeStep` 每帧记下），按四个寄存器参数原样转发给原函数。包装在 worker 上不写日志；游戏线程在第一次出现重叠后的下一帧记 `HAVOKMT world tasks OVERLAPPED: …`，每次复位记 `HAVOKMT world tasks so far: N runs, M on worker threads, K overlapping, at most P at once`。

worker 空闲时睡在信号量上（mode 0 的处理循环 `0xA0F4F0`：`0xA0FC3B` LeaveCriticalSection → `0x9EAE60` WaitForSingleObject(INFINITE) → EnterCriticalSection），不自旋。

插件自己在物理任务里跑的代码只有 `src/physics.cpp` 的 vertical contact cave（只读、`std::atomic<float>`、SEH）和 `src/edf41robo.cpp` 借用的 `RagdollDefaultContactCallback`（写插件自己的组件，被世界级任务串行），都不用改（§10）。

### 离线验证

- `tests/havok_mt_test.cpp`（ctest `havok_mt`）：调用点字节解码、`CallBytes` 往返与 rel32 边界、指纹里决定顺序的字段与常量一致、`DecideStep` / `ResetNeedsDetach` 每个分支。
- `tests/havok_mt_audit.py`（ctest `havok_mt_native`，要 `EDF6_NATIVE_DLL`）：§12 的全部字节与 vtable 槽、RTTI 名；探针的三个 vtable 槽、引用唯一、不读栈参数（第 8 项）；`0x9ECCE0` / `0x9EC7A0` 的合并语义（第 9 项）；克隆敌人 vtable 槽的调用点与回调闭包（第 10 项）；`0x118F270` / `0x118F0A0` 的 rel32 引用恰好是表里的调用点、没有绝对地址引用；复位与析构的顺序、setNumThreads 的 close → wait → reopen → processTaskQueue；持有者全局只在三处被写；System::update 步进期间不持锁；任务图（§7 第 1 条）；codec。带反向检查。
- `tests/havok_mt_sim.py`（ctest `havok_mt_sim`，要 `EDF6_NATIVE_DLL` 与 unicorn，缺一个就跳过）：CI 没有 `EDF.dll`（`build.yml` 不设 `EDF6_NATIVE_DLL`，所有 native 审计在 CI 上都跳过），往 CI 装 unicorn 也跑不起来；它是本机回归，改 `BeforeReset`、复位站点或 `havok_mt_logic.h` 的常量时要在设了 `EDF6_NATIVE_DLL`、PYTHONPATH 带 unicorn 的环境里手动跑一遍。真 EDF.dll 代码在 unicorn 下跑——改写后的调用点经 12 字节 thunk 进桩时 rcx = holder、返回后栈平衡；processTaskQueue 在 3 个 worker 的假 pool 上写对字段、唤醒每个 worker；close 在锁内置位并唤醒每个睡着的 worker；waitForCompletion 等 3 次并清字段；之后 pool 析构不再等。反向：接上而不 close，pool 析构一上来就等 3 次 worker（真机上等不到，就是死锁）。

## 13. 实机待测项（主会话做）

ini 改 `HavokMultithread=1`、保持 `Debug=1`。装 DLL 前核对日志里 `HAVOKMT on` 与 `HAVOKMT world task probe on`，进关卡后有 `HAVOKMT 15 worker threads process the physics task queue`（worker 数随 CPU 线程数）。A/B 用 `HavokMultithread=0/1`。

1. **帧时间**：stress-1 / 10 / 30 / 100 各跑一段，记录平均与 99% 帧时间。预期 stress-100 每帧省 8–13 ms、stress-30 省 3–6 ms。
2. **havok_update 占比**：同一场景下 System::update（`0x1198DA0`）每帧耗时与占帧比例；看 worker 是否真的分到任务（任务管理器 / ETW 里 15 个 worker 线程在步进期间有 CPU 时间）。
3. **任务切换 50 次无死锁**：反复进出任务 / 重开，每次日志应成对出现 `HAVOKMT reset: … closed and the workers back in X ms`（X 应在毫秒以内）和下一次 `attach #n`；任何一次卡住就是复位顺序还有漏洞。退出游戏（回主菜单、直接关窗口）同样不能挂住。
4. **worker 空闲时 CPU**：暂停 / 菜单 / 过场时 15 个 worker 应睡着（占用接近 0）；不应出现自旋占满核。
5. **联机影响**：两台机器一开一关、都开，看物理对象（尸体、碎片、集装箱、载具）表现与同步是否和原版一样；hknp 多线程求解的结果是否和单线程逐位一致没有验证，房主 / 客人各算各的物理对象可能出现比原版更大的分歧。
6. **回调换线程**：碰撞音效（载具撞击、弹壳落地、布娃娃落地）、碰撞伤害（`RigidBodyContactDamageControl`、巨型单位挤压）、地图破坏、EDF4.1 机器人（edf41robo）的接触冷却，与原版逐项对比，留意崩溃、丢声、重复伤害。
7. **世界级任务探针**：每次复位的 `HAVOKMT world tasks so far` 行里 `overlapping` 必须是 0、`at most 1 at once`，`on worker threads` 应大于 0（说明回调确实换到了 worker）；任何一行 `OVERLAPPED` 都是阻断项（§7 第 1 条：`0x9EC7A0` 合并的子图与 PostCollide / PreSolve 没有静态排序）。实测中出现回调期间的随机崩溃或物理状态错乱时也优先怀疑这里（`HavokMultithread=0` 能消失即是）。
8. 测完把数据（帧时间表、50 次切换的日志摘录、探针行、联机对比结论）写进本节，再把 ini 与 `Config` 默认改成 1。

### 实测结果（2026-11-08，16 线程机器，压测树：本分支 + #324/#325/#326/#329/#330）

日志：`HAVOKMT on` → 进关卡 `HAVOKMT 7 worker threads process the physics task queue (… attach #1)`（这台机器上池给出 7 个 worker）。

帧时间 A/B（`perfrun stress:N --ini HavokMultithread=0/1`，同一 DLL，清洁窗口 20 s；怪的数量随刷怪进度略有出入）：

| 档位 | 关 | 开 | havok_update 每帧 |
|---|---|---|---|
| stress:1 | 16.70 ms | 16.70 ms（顶在 60 fps，最差 5 s 中位 29.0 → 24.9 ms） | 7.3% → 5.5% |
| stress:10 | 16.96 ms | 16.83 ms | 21.0% → 12.8% |
| stress:30 | 63.26 ms（15.8 fps） | 47.87 ms（20.9 fps） | 约 15 → 5 ms |
| stress:100 | 124.39 ms（8.0 fps） | 108.20 ms（9.2 fps） | 约 18 → 9 ms |

进出任务（tests/autopilot `cycle`：游戏线程上 `MissionMgr::End(ABORT)`，与暂停菜单撤退同一调用，再直接进同一任务；docs/re/mission-cycle-re.md）：
- `--cycle 20`：20 次 `HAVOKMT reset: … closed and the workers back in 0.03–0.42 ms (detach #1..#20)`、21 次 attach，`world tasks so far: 42896 runs, 25873 on worker threads, 0 overlapping, at most 1 at once`，正常退出。复位都经 `0x70E38E`（任务结束时脚本 `FreeResourceGroup(SCENE)`）。
- `--cycle 3 --cycle-reboot`（`ReBoot` → `SystemReset`，`0x70FEC6`）：3 次复位 0.04–0.08 ms，0 重叠，正常退出。`SystemReset` 在任务结束的复位之后才到，那时 worker 已经离开队列，所以它那一处只是核对后放行。
- 所有压测与循环都是关窗口正常退出（析构 `0x118EC70` 自带 close），没有一次挂住。

还没做的：联机两台机器一开一关 / 都开的对比（第 5 项；单机一侧的对比做了一轮，见下节「阶段 A」：RM015 无接触场景下没看到差异，但求解器的多线程路径（接触 / 堆叠 / 布娃娃）没覆盖到，开关是否影响分歧还不能下结论，碰撞密集场景还要补），碰撞音效与伤害的逐项对比（第 6 项），以及暂停时 worker 的 CPU（第 4 项，压测的线程表里空闲 worker 各在 2–4% 一核以内，没有自旋占满）。

### 第 5 项阶段 A：单机物理确定性对比（net-10，2026-11-24）

问题：hknp 多线程求解与单线程求解是否逐位一致；不一致的话，开着多线程的房主 / 客人各算各的物理对象，会不会比原版分歧更大。阶段 A 先在一台机器上不联网比较：同一任务、同一输入（无输入）跑多次，比较 ST-ST、MT-MT、ST-MT 三组的差。

探针（只在测试插件 EDF6Autopilot 里，`tests/autopilot/physics_probe.cpp`，`drive.py run ... --cmd "probe physics [TICKS]"`）：
- 挂 `Application::OnWorldStepBegin`（vtable 槽 `EDF+0x17E91E0`，`0x705A60`），每个场景 tick 在游戏线程上调一次；该 tick 的物理步是 System::Update（`0x1198DA0`）后面同步调的，固定步长 1/60（`0x1198DF6` 从 `0x179F358` 装 xmm6，两处 step 调用 `0x1199359` / `0x1199479` 都传 xmm3=xmm6），墙钟只影响每帧跑几个 tick，不影响每个 tick 算什么。
- 读 hknpWorld（`*(System+0x68)+0x20`，vtable `0x18BC9C0`）的 body 数组（`+0x18`，0xB0 一个）与 motion 数组（`+0x158`，0x80 一个）：每个活着的非静态 body 的位置（body `+0x30`）、线速度（motion `+0x60`）、flags（`+0x54`：1 静态、2 动态、4 keyframed、8 活跃），归属对象经 BodyToObject（`0x108260`）取其 vtable RVA。
- 对齐：任务开始后第一个有活 body 的 tick 记作 t=0（场景加载完；加载耗时按墙钟走，每次不同），之后按场景 tick 对齐。每 10 tick 一行全体 body（索引、flags、位置、速度字节）的 FNV-1a 哈希，每 60 tick 每个 body 一行数值。`gaps=0` 说明每个 tick 都采到了。
- 一次启动采多次：任务结束（`cycle` 撤退）后探针重新挂起，下一次进同一任务再从 t=0 采，一次启动内每次进任务各出一段 `PHYS start pass=K .. PHYS end`。
- 离线对比：`python tools/physics_probe_compare.py ST=a.log MT=b.log`（每段一个 run，两两比较：首个哈希不同的 tick、同索引同归属 body 的位移差中位 / P95 / 均值 / 最大，末行 tick 的中位 / P95 / >1 m 个数 / 有差的个数，再按组汇总和比值）。

做法与核对：
- RM015，难度 1，不发任何输入；每个开关值各启动一次游戏，每次启动内 `--cycle 3 --cycle-stay 135` 进同一任务 3 次，每次采 6000 tick（100 s 游戏时间）。ST 一次启动（15:03，`HAVOKMT off`），MT 一次启动（15:11，`HAVOKMT on` → `7 worker threads ... attach #1/#2/#3`，`world tasks ... 0 overlapping, at most 1 at once`）。
- 两次启动装的都是本分支合入 origin/main 后的构建（`534fd7ef`）：EDF6VehicleCrew `72387347…f9bb6`、EDF6AutoTurret `15d6efd4…f3aa`、EDF6Autopilot `19cc3925…7580`；日志 loading 行 `build 534fd7ef50, 25126400 bytes`，写入时间就是 drive.py 放置的时间（06:03:04 / 06:11:47 UTC）。测后游戏目录两个 DLL 逐字节还原为原来的 `a504c194…9442` / `e06c6849…5eba`。
- 6 段都是 6001 tick、`gaps=0`、137 个活 body（101 动态、36 keyframed），归属完全对得上（unmatched 0）。

结果（15 对两两比较，每对 101 个行 tick × 137 body = 13837 个对比）：

| 组 | 对数 | 位移差中位 | P95 | 均值（各对的中位） | 末行有差的 body | 末行 >1 m |
|---|---|---|---|---|---|---|
| ST-ST | 3 | 0 | 0 | 0.0801 m | 4 | 3.0 |
| MT-MT | 3 | 0 | 0 | 0.0768 m | 4 | 3.7 |
| ST-MT | 9 | 0 | 0 | 0.0720 m | 4 | 3.4 |

- 15 对里有位置 / 速度差的永远是同一组 4 个 body（索引 4102 / 4140 / 4178 / 4216，归属 `0x17CDF28` AssultSoldier，即场景里由 AI 驱动走动的友军士兵），每对都从行 tick 720 起出现差，末行差 0.08–15 m。其余 133 个 body 在全部 15 对、全部 101 个行 tick 上位置和速度逐位相同，ST-MT 也一样；但这 133 个全是 keyframed body（36 个，位置由脚本 / 动画给）或全程静止的动态 body（97 个），求解器不会改它们，所以它们逐位相同说明不了多线程求解是否确定。
- 哈希在 t=40–390 就不同，原因是另外 4 个 body（4121 / 4159 / 4197 / 4235，同样归属 AssultSoldier，位置一直在原点、速度 0）的活跃位（flags bit 3）在不同次里不同；位置速度不受影响，ST-ST 同样出现（17–87 处）。
- 比值：中位和 P95 在同开关组里都是 0，比值无意义；均值比 ST-MT / max(ST-ST, MT-MT) = 0.898，但这个均值只来自那 4 个 AI 士兵的走位差（ST-ST 同样有），与物理求解无关，不能当作判据的证据。

结论：
- **RM015 无接触场景下没看到差异；求解器多线程路径（接触 / 堆叠 / 布娃娃）没覆盖到，房间级是否统一开关还不能下结论。**
- 唯一有差的是 4 个 AI 驱动的士兵，ST-ST 同样有差，所以与多线程开关无关；差从哪来是推测：AI 决策用了不受物理控制的状态（随机数 / 计时之类），没有核实。
- 证据的局限：
  - 逐位相同的 133 个 body 全是 keyframed 或全程静止的 body，求解器不改它们，测不出多线程求解是否确定。
  - 每个开关值只启动一次游戏，同一启动内的 3 段不是独立样本（共享进程状态、加载顺序和线程池）。
  - MT 那次启动的日志只给了 `world tasks ... 0 overlapping, at most 1 at once`，没给 `on worker threads` 计数，没法证明这段时间物理任务确实在 worker 上跑（§13 第 7 项要求它大于 0）。
- 要下结论，需要一个不靠输入、又能稳定压到接触 / 堆叠 / 布娃娃的场景，每个开关值多次独立启动，并确认 `on worker threads` > 0。

- 补测 M001（友军打蚂蚁，想借尸体布娃娃）：`drive.py run M001` 本机 6 次里 5 次「no game window in 150 s」（游戏进程没起来；同一时段 RM015 每次都起得来，原因没查，记为后续），只有 MT 那次启动成功（15:29，`HAVOKMT on`、7 worker、0 overlapping；同一构建，测后两个 DLL 逐字节还原），3 段分别采到 4674 / 5733 / 2037 tick（重度场景帧率低，135 s 的停留先到）。148 个活 body（140 动态、8 keyframed）里真正动过的只有 10 个：6 个 AssultSoldier（`0x17CDF28`，路程 70–83 m）和 4 个 `0x17D4D20` 的 keyframed body（4–6 m），这 10 个在 MT-MT 三对里全部有差（末行有差 5–6 个、>1 m 4 个，均值 0.14 m），其余 138 个逐位相同。蚂蚁不在 hknp body 表里（角色不是刚体），135 s 内也没有出现布娃娃尸体。所以 M001 同样压不到求解器的接触路径，ST 那次没再重开（重开也只多一组同样只有 AI 在动的数据）。

控制住的：同一构建、同一任务与难度、无输入、按场景 tick 对齐（固定 1/60 步）、每开关同一次启动内 3 段、其他已装插件（Coop、ClearLoot、VehicleImpact 等）两种设置下相同。没控制住的：游戏内 AI 的随机性（上述 4 个士兵）、加载耗时（按墙钟，不影响对齐）、启动内第 1 段与重进的第 2 / 3 段的游戏全局状态不同（三组每组都含两种，结论不受影响）。

阶段 B（还没做）：两台机器 / 两个账号联机，房主 / 客人一开一关与都开，看同一物理对象在两端的位置差与原版比；需要两台机器，本机做不了。


## 2026-11-26 · 原生任务图直接计时

`PerfProbe=1` 在 `0x11AD780` 内给 `0x11AD814 → 0xDAF820` 和 `0x11AD827 → 0xDAFA30` 分别计时。报告中的 build / finish 是原生调用的完整耗时，含任务执行和当前线程等待。每个固定模拟 tick 从 `0x1199359` 和 `0x1199479` 各进入一次这段代码，两个调用分列在对象更新前后。两个压测窗口都测到每个 tick 的 build 和 finish 各调用两次。

同一 DLL、同一 `stress:30` 场景分别启动一次，记录到敌群后暖机 15 秒，再按各次原生调用汇总。实验用原生池接口在队列挂接前把 7 个 worker 降到 4 个。

| Worker 数 | 模拟 tick | 平均敌 / 友 | Build（均值 / 最坏，ms） | Finish（均值 / 最坏，ms） | 平均帧时间（ms） |
|---:|---:|---:|---:|---:|---:|
| 7 | 360 | 1190 / 662 | 2.16 / 10.29 | 0.54 / 4.25 | 125.54 |
| 4 | 288 | 1436 / 662 | 2.16 / 8.61 | 0.54 / 3.36 | 104.55 |

两段调用合计约 5.40 毫秒/模拟 tick。在每帧 3 tick 的窗口约为 16.2 毫秒/帧。两组敌群规模不同，也只各启动一次，整帧差异无法归因于 worker 数。实验线程上限已移除，正式配置继续使用原生池的线程数。下一项是拆分对象更新前后的两次步进，再按任务类型区分碰撞计算和等待。


分轮探针补测：`System::update` 的两处调用分别从 `system+0x10` 和 `system+0x130` 取包装对象。按调用点标记前后阶段即可复用原图计时。`stress:10` 有效样本平均 417 敌、242 友，前段 build / finish 各 298 次，合计 449.574 ms。后段各 298 次，合计 40.936 ms。对象更新前一段占 91.7% 的任务图样本时间。下一项集中测前段 build 内的任务图构造、队列处理和等待。


前段碰撞图的分解使用三个边界。`0xDAF931 → 0xDAAD40` 覆盖构图和 PreCollide 处理。`0xDAF9BB`、`0xDAF9E0` 原样调用队列的 `+0xA8` 槽，测到从提交、执行到返回的总时间。默认队列 mode 0 从 `0xA15AF0` 进入 `0xA0F4F0`，其中 `0xA0FC48 → 0x9EAE60` 是 `WaitForSingleObject`。报告单列这个系统等待及 mode 0 的覆盖率。等待时间包含在调度总时长里，可能与其他 worker 有效计算重叠。探针只记录对象更新前的 build，原有集成和步进路径沿用原版分派。


`#418` 合入后的 `stress:30` 实机用 DLL `649189fc21a39d11`。清洁窗口平均 1,396 敌、662 友。298 次前段 build 平均 3.74 ms，构图和 PreCollide 占 0.458 ms，调度到图结束占 3.281 ms。298 次调度全部走默认队列 mode 0。主线程在这段时间内调用 1,378 次 `WaitForSingleObject`，平均每步累计等 2.169 ms，占调度时间约 66%。前段 finish 0.95 ms，后段 build / finish 是 0.11 / 0.04 ms。

队列执行和图收尾占前段 build 的约 88%，优先把耗时定位到具体碰撞任务。系统等待可能与 worker 执行重合，下一项按任务类型找压住图完成的工作，并记录该任务的依赖、运行线程和结束时间。实机共 100 个有效 PERF 帧，平均 101.03 ms，约 29.7 模拟步/s。游戏正常退出，原 DLL 和配置逐字节还原，租约已释放。


### 碰撞任务归因的入口

mode 0 队列在 `0xA0FE5D` 暂存出队记录，`0xA0FE70` 从记录 `+0x58` 取执行对象，`0xA0FE77` 经执行对象的 vtable `+0x10` 调用。碰撞图构造器里的 RTTI 锚点包括 `ProcessNarrowPhaseGridTask`（`0x18C1A58`，process `0xECB1E0`）、`ProcessNarrowPhasePairsTask`（`0x18C4E78`，`0xEB5F90`）、`FinalizeNarrowPhasePairsTask`（`0x18C1AD8`，`0xECCA60`）和 `PrepareNarrowPhaseTask`（`0x18C56F8`，`0xEC82D0`）。对前次 `stress:30` 原始栈按 PE 展开链归类，只命中 5 个 PostCollide、1 个 ProcessNarrowPhaseGrid 和 1 个 PrepareNarrowPhase，采样量不足以排序。按首段图的任务记录和依赖配对，再取执行起止时刻，可以区别最晚结束的任务、总工作量和主线程等待。


`PerfProbe=2` 每 16 次前段 mode 0 图调度采一张。图节点来自 `graph+0x18` 的 24 字节记录，依赖来自 `graph+0x328` 的前驱和后继索引。图在发布到队列前取快照，`0xA0FE74` 同时核对执行对象和原生队列记录。多个图节点可以共用同一个执行对象。每个采样节点记录首个回调起点、最后结束、总时长、worker 回调数，以及 worker 回调和主线程事件等待的重叠。并行回调的时长可以相加，重叠总量可以超过主线程等待。报表只对节点齐全且未丢事件的图显示最后完成的可观测依赖链。缓冲在启用任务追踪时分配。


重压复测使用 DLL fc09642844c71906，平均 1,458 敌、662 友。清洁窗口里 25/25 张追踪图覆盖所有有执行对象的节点，PostCollide 在这 25 张图里均最后结束，也均在 worker 执行。回调合计 57.26 ms，全部落在主线程的事件等待区间内，约占该批图 64.86 ms 主线程等待的 88%。ProcessNarrowPhaseGrid 的回调累计 61.69 ms，其中 0.07 ms 与主线程等待重叠。这里的回调时间是各调用的经过时间，包含调度与抢占，并行的调用计时可以重叠。

原始栈中有 9 个 PostCollide 样本，其中 8 个在 0xDAC932 → 0xE781D0 的碰撞事件派发内，1 个在 0xDA9F60 的 PostCollide 信号。事件派发的样本进入 0x6DACC8 和 0x11B94F0 的角色接触路径。原生法线整理与接触点选择的局部候选在 20,000 组差分中一致，50 万次基准的增量在噪声附近，法线候选多轮变慢，已撤回。后续优先把 0xE781D0 内的事件数量、回调注册类型和处理时间对上，定位重复派发与昂贵的接触回调。实机两轮均正常退出，原游戏 DLL 和配置逐字节还原。


### PostCollide 派发分解

PerfProbe=2 在原有抽样图的 PostCollide 节点内计时 0xDAC932 的命令流派发和 0xDACA04 的世界信号。命令类型取记录 +3；悬挂在事件分派信号上的监听器按事件 +4 的类型和实际虚表回调 RVA 归并。一个事件可投递到多个监听器。回调时间按嵌套调用的经过时间统计，和命令派发时间有关联。只在采样节点执行期间记录，其他调用保留原来的参数和分派。


以主干 5915a2e0 为底的重压基线完整采到 36 张图。145,056 条命令都是类型 4。命令流派发合计 72.95 ms，世界信号合计 1.63 ms。标准 MemberSlot 适配器在运行时按指纹识别，统计实际成员函数。CharacterControl_Cling（0x6DAC10）共执行 100,311 次，耗时 25.21 ms；CharacterControl_Walk（0x11B94F0）共执行 72,326 次，耗时 10.56 ms。所有监听器均进入了统计。

Cling 的 0x6DAC96 与 0x6DACEF 按同一事件侧编号从同一世界查找同一个刚体。两次之间的 0xDD2480 只取世界的 body 和 motion 数据并解码流形到栈缓冲；下层的 0xDD4230 通过数学辅助函数计算接触点，没有修改刚体映射。现在把第一次查询留在原有的栈槽 [rsp+0x30]，保留原有拒绝条件和结果寄存器。引擎指令仿真覆盖两侧、阶段 0/1/2/3/4/5/255 与刚体禁用标志；有效事件保留同一刚体与同一流形，查询由两次减到一次。


固定输入的私有 PE 夹具直接调用 0x11AD2E0 的原版查询。刚体表含 64 条，五对批次交替运行，每批 200 万个输入，两种调用次数返回同一指针。每输入两次查询的中位耗时为 8.903 ns，一次查询是 4.594 ns。这项数字来自查询夹具。

优化版实机确认四处原生计算改动全部启用，重压场景完成并恢复 DLL 和配置。两轮实机的平均敌人数分别为 1,999 和 1,580，帧耗时为 78.99 和 118.62 ms。第二轮 Cling、Walk、伤害和角色刚体回调均持续变慢。这两轮用于验证路径和运行，整帧收益仍待同负载对照。仿真含 40 项，合并后九项定向 CTest 均通过，含车辆音效的录制和回放。


0xE782CB 的命令范围遍历现在按块维护局部游标，并用命令类型选取原来的分派器及虚函数。回调返回后再取记录长度。跨块时按范围剩余条数限制下一个块，保持原版的空块退出及预取。遇到延迟记录时构造单条范围，仍由原版负责复制及分配。诊断模式继续按同一命令类型计数。

固定夹具以原版 0xE776F0 为基线，校验了跨块、空块、截断范围、回调修改长度、延迟记录的字节和计数，以及诊断计数。3,920 条命令一批，五组交替测试的中位数为 2.904 → 2.101 ns/条，独立回归重测为 2.931 → 2.118 ns/条。该夹具衡量命令流遍历与分派。九项相关回归通过。


重压实机使用 DLL 4e33f21254ec49c6，启动确认原生优化 5/5。平均 1,967 敌、662 友的采样窗中，33 张图共记录 132,833 条类型 4 命令。原版监听回调仍进入统计，未触及统计容量。任务结束后按租约恢复 DLL 和配置。

这轮平均帧耗时 85.26 ms。采样里对象更新约占 30.85 ms/帧，插件 ThinkHook 约占 16.07 ms/帧，其调用链中有地面导航和地图射线。下一轮优先量化这两处的共享查询机会。命令流优化的 28% 来自同输入夹具，实机样本用于验证启用、命令计数和运行。

### 角色接触流形的刚体与运动数据

Cling、另一条角色接触监听器和 Walk 分别在 0x6DACD0、0x6F127A、0x11B9552 调用 0xDD2480。压缩流形需要先验证两个刚体，再按同样的编号查两次刚体和两次运动表。已识别标准 hknpWorld 时，校验一侧包含代际信息的完整编号后直接保留该刚体行，再从连续运动表取运动记录，省去六次虚调用。现有流形指针直接返回，失效编号返回空，未知世界或变更过的虚表槽走原版。接触点解码仍调用原生 0xDD4230，每个回调在自己的输出缓冲中独立解码。

私有 EDF.dll 映射的三个重定向入口各对照 6,000 组输入，覆盖编号过期、刚体禁用、运动索引、世界标志、流形存储和原版回退。返回指针与缓冲区逐字节一致，15 项相关 CTest 通过。同输入每批 50 万次解码，每轮取五次交替测量的中位数。四轮的配对耗时中位降幅为一点 13.8%、四点 10.5%。一点有一轮持平，四点四轮均变快。该计时衡量解码内核。

最终 DLL 3cf9eeac05b184ef 在 stress:30 平均 1,865 敌、662 友，启动确认原生路径 13/13。29 张完整图记录 112,227 条接触命令，平均帧时间 64.69 ms。该场用于实机验收，需同负载对照才能归因整帧收益。进程正常退出，原 DLL 和配置逐字节恢复。

## 2026-12-14 · 陆上战舰的独立地形采样

原版要塞更新 0x4C72F0 在 0x4C732D 传入根矩阵。EDF6LandBattleship 在这里为友方战舰修正地形姿态。steel-seat-check 的附加栈采样中，经过这个更新入口的 62 个游戏线程样本有 52 个经过该调用点，其中可见战舰插件进入 Havok 的地图射线。按返回地址看起来像骨架传播，实际包含了插件的地形计算。

### 依赖和调度

先用原来的 16 个接触点确定船体，再做原生骨架更新。只有船体已落到地面采样阶段时，才能用父骨骼矩阵准备四根车轴的 144 点。每轴 9 行，每行 4 点。保留全部点、原射线起终点、层 0x16 和跳过移动物体的规则。重复索引、索引失效、某根车轴会读前面车轴刚写的姿态，都走串行路径。创建时两处入口也保留串行。

主插件通过 EDF6VehicleCrew_LandshipGroundV1 同步接收点数组。仅允许在游戏线程、对象更新窗口、原生 Havok 线程池已接管当前队列且队列未关闭时运行。先提交窗口中暂存的碰撞代理写入。主插件或接口缺失、配置关闭、协议指纹不符时使用原版逐点查询。两端共用 native/landship_ground.h，传入的版本化记录只包含坐标、高度和命中标志。

0x11A7AC0 以 0x70 为步长，每个条目 +0x18 到 +0x2F 留给原生填充，条目 +8 加入原生图。hknpCollisionQueryTask::process 在 0x1608216 按 16 位类型分发，类型 9 进入 0x16082AD，把偏移减回 8 后调用条目的虚表槽 1。这里一次送入 36 行。每个任务使用独立的栈上射线和结果，继承调用线程的 MXCSR，完成后恢复。原生队列已有的物理线程与调用者分工，未创建额外常驻线程。没有把游戏对象更新或姿态写入移交给物理线程。

原生 processGraph 返回后检查每行是否执行完成。主线程按原次序求车轴倾角、支撑高度及局部和世界姿态。任何一行不完整即停用并由串行路径重算。Debug 每 64 批进行一次抽查，PerfProbe=2 时所有点逐位比较，核对时采用串行结果。一旦发现差异就停用该路径。异步工作不跨越本次函数返回或重置边界。

### 复测

见[钢铁洪流记录](../notes/steel-tide-solve.md)。时间包含图调度及汇合，串行对照在同一批之后重复查询所有点。原先某点失败会提前结束该车轴，完整复算计时不能直接当成任意地形的收益。测试覆盖当前 Steam 版和这张地图，未验证其他版本、双机或所有地形。

## 14. worker 数（2026-12-15，`HavokWorkers`）

原版 worker 数 = 物理核数 − 1：`0x118F1A9` 取 hkHardwareInfo（`0x20B8470`）`+0x18`（`RelationProcessorCore` 条数）减 1，8 核 16 线程机器上是 7 个（日志 `HAVOKMT 7 worker threads ...` 实证）。上文 §13 里「15 个 worker」的说法是错的。任务图的形状与 worker 数无关，Havok 每线程静态表容量 32（worker ≤ 31）。`HavokWorkers=N` 在步进前经原版 setNumThreads `0x130FF70` 热切换，0 = 原版：插件从没改过线程数时 `HavokWorkers=0` 什么都不做（不经逻辑核数上限截断、不调 setNumThreads）；改过之后再设回 0 才调一次 setNumThreads 恢复原版数。论证、上限与超订分析见 [scene-pool-re.md](scene-pool-re.md) §5。

## 15. 物理长步与静止刚体的只读观察

仅在调试、普通性能探针和战斗测量同时启用时记录写接口事件。对应设置为 `Debug=1`、`PerfProbe=1`、`PerfCombat=1`。采集不会改变激活模式、质量、碰撞层或求解频率。

### 成对命令与复合形状

`PERF PHYSBURST PAIR` 按包含代次的两个刚体编号累计最长范围内的成对命令，交换两侧仍算同一对。频次是事件数。范围前缀不完整、表满后的未知对和没能取得计数表的范围由 `PERF PHYSBURST TALLY` 另行标记。

`PERF BURST COMPOUND` 来自活动碰撞缓存。两侧刚体代次须匹配，形状种类与分发值须为 11 和 3。复合实例数取形状 +0x50 的有符号 32 位值，包围盒取刚体 +0x60，层号和碰撞组取刚体 +0x8C。只列出盒相交的前八对，按实例数乘积降序，同分按槽位升序。固定翼使用插件自己的派发表，不在原版 RTTI 地址范围内。普查按同一派发表识别独立固定翼，保留其 SGO。对象相等在采集时比较完整指针，避免日志中的短标签相同导致误判。包围盒相交和高乘积用于选出调查对象，实际接触与耗时仍需单独取证。

### 唤醒观察

Steam 构建 17055427 的 hknpWorld 写接口位于 +0x18。虚表 0x18BC740 的 21、22、24、25、26、41 号槽按同一次安装处理。0xE4E780 接收冲量和作用点两个向量及第五个模式参数。0xDAF260 转入 0xDAFF20，模式 0 才计为激活。工作线程只更新带轮次的计数，不保留游戏对象。控制台中的写入者为本模块内返回地址的 RVA，每个被跟踪的刚体最多保留四个，不能用其出现次数还原逐次调用链。

0xDAFFF7 至 0xDB0075 用刚体 +0x80 索引休眠记录。管理器在世界 +0x728，数组在管理器 +0x388，长度在 +0x390，每条记录 0x20 字节。记录 +0x0B 的 0xFF 走特殊分支。记录 +0x10 用于休眠岛索引，负值不参与同岛判断。0xE48030 移除活动运动体时会改写另一条运动记录 +0x4C，所以该字段是活动求解槽，不能当作岛编号。一个运动体可对应多个刚体，同岛计数按运动体去重。

### 读取结果

用 `python -B tools/body_report.py <日志文件>` 检查现有记录。旧构建没有新字段时会标明缺测。每次暴涨只取开始和保持快照中乘积最高的一对，结束快照用于比较缓存数量。休眠统计排除不足 60 步的样本，同类活物和已死亡或无主的对象分开计数。每轮每组只计一次总数，未出现的轮次计零。同类不同 SGO 合并。

需要为后续实验选择路线时，附加 `--require-sim02`。单局实战观察记录应覆盖至少 300 秒，至少 200 条 WAKE 记录，且无故障或缺失证据。报告中的候选类别和估计不修改任何游戏设置。
