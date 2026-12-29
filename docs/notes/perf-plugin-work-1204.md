# 12 月 4 日压力测试的插件与原版开销

决策项 `pr440a`、`pr440-f6aaddc7`、`leftover-r64-vanillaopt`。使用 2026-12-04 归档的已有采样，游戏文件与场景均未重跑。六场测试期间，其他进程持续占用 16 核中的约 14–15 核。以下数字描述当时的争用环境。

## 锁点遍历

当前 12 个源文件直接调用 `VisitEnemiesOf` 共 21 处。分别为 barrage 1、carrierlaser 1、edf41mother401 1、floatgun 2、gravity 2、gravitygun 1、map 1、mapcmd 3、npcai 3、runeblade_melee 4、runeblade_proj 1、shield 1。它们与 heli 内的即时遍历都经过 `ForEachEnemyOf`。炮手按步缓存的正常读路径独立于现场遍历，只有回退才进入该入口。

| 场景 | 游戏线程栈 | 命中现场遍历 | 抽样折算 ms/帧 | 单个样本对应 ms/帧 |
|---|---:|---:|---:|---:|
| M001 | 141 | 0 | — | 0.104 |
| RM015 | 124 | 0 | — | 0.167 |
| stress:30 | 859 | 6 | 1.687 | 0.281 |
| stress:100 | 522 | 2 | 1.899 | 0.949 |

全部 8 个命中来自士兵 `Think → Gather → VisitEnemiesOf`。该路径在 `world.frame != GameFrame()` 时收集一次，供该模拟步后续士兵复用。在 stress:100，单个样本代表的时间已超过决策阈值 0.5 ms/帧，且命中的都是已有缓存的收集过程。M001 窗口平均 0 个敌人。旧日志不能判定共享快照能节省多少工作，本版保留即时读取与炮手按步索引。

新加的 `Debug=1, PerfProbe=1` 日志按完成的外层现场遍历累计 QPC 墙钟时间，包括访客回调。游戏线程与其余线程分列，嵌套遍历只计一次。后续正常 perfrun 报告会自动给出游戏线程的 `walk / game` 行；读这个值时还要考虑一次必需的遍历及回调的工作。

## 模拟步与显示帧

新探针按函数名分别记录 33 个共享 tick 注册入口、52 个逐车入口和 `KeyConfigTick`。每行包含调用次数、区间总耗时、同一窗口的显示帧数和模拟步数。perfrun 依实际分母汇总，未被调用的区间照计。计时包含下游工作；现场遍历和登记入口之间会重叠。独立挂钩继续由已有的栈采样或专用计时覆盖。

已有 `PERF NPCMT` 直接计时如下，单位 ms/步。

| 场景 | gather | decide | 原版 Think | apply |
|---|---:|---:|---:|---:|
| M001 | 0.081 | 0.000 | 0.016 | 0.011 |
| RM015 | 0.067 | 0.000 | 0.015 | 0.009 |
| stress:30 | 2.135 | 2.976 | 2.844 | 4.870 |
| stress:100 | 4.582 | 8.849 | 11.296 | 16.738 |

重场景中命中频繁的士兵选敌、移动、载具输入和对象更新都参与模拟。采样没有定位到可安全迁移且占有足够开销的纯显示入口。本版维持 tick 调用顺序。原始汇总 `plugin Think=0` 来自当时未解析符号的栈统计，直接计时见上表。

## 原版热点逐项决定

| 项目 | 现有依据与本版处理 |
|---|---|
| 场景命令录制 | stress:100 录制 19.59 ms/帧，模拟步进 465.76 ms/帧。已有 RecordThread 实验同步移交活动场景，模拟仍等待，保持已撤回状态。 |
| 模型遍历 | stress:100 平均 5,680 次 mesh draw/帧。场景提交仍读活动对象和资源寿命，已有线程化实验未证明模型遍历能安全独立运行。保留现有提交顺序。 |
| Umbra 可见性 | stress:100 平均 3,671 个可见对象，遮挡查询读取 1.151 ms/帧；主循环的 resolve 项在此窗口按 0.00 ms 显示。保留既有时钟优化和包围盒/查询顺序。 |
| AI、对象与物理并行 | `NpcParallelThink` 已有并行决定及串行应用，stress:100 的 25,142 次影子核对无差异。保留 `ObjectUpdateMT` 的现有屏障，既有前后对照在优化计划的 11 月 28 日章节。 |
| 骨骼 | 原版骨骼子树的 AVX 合成已核对 3,600 次逐字节一致。192 骨骼夹具中位 53.63 → 31.04 ms/十万次。stress:100 调色板 13.461 ms/帧发生于渲染线程；物理、镜头和渲染共享写入次序，维持当前实现。 |
| Havok 调度 | stress:100 的碰撞图在对象更新前构建 21.24 ms/次，更新后 0.13 ms/次。前段 mode-0 等待 12.485 ms/build。在全机争用下这些耗时包含等待，保留现有线程数和图派发。 |
| xgs 调度 | stress:100 的采样估算对象更新等池 2.22 ms/步、预更新等池 1.90 ms/步；原生池共用单槽任务描述。维持现有派发及同步点。 |
| 音效 | 发动机声历史和待播放爆炸音层已按实际占用分配。本次采样没有原版混音与回调的独立墙钟数据，维持音频调度。 |
| 粒子阈值 | stress:100 普查平均 160.0 个 LineParticleObject、85.2 个 ParticleObject。数量本身不能给出减少特效的收益。本版维持原阈值。 |

原版对照数据与历史实现见[优化计划](../plans/plan-2026-11-24-optimization.md)、[对象并行](../re/object-update-mt-re.md)和 [Havok 图计时](../re/havok-mt-re.md)。

## 已有游戏线程样本的函数清单

源数据位于 `stress-20261204-160627-84548/stress/legs/<场景>/{stacks.txt,metrics.json,report.md}`。DLL 的 SHA-256 为 `78b45698c0634ccfbfc0c598e21ae8419f2abedc21f5ffaafb355bbc4016201e`，归档 PDB 的 GUID 为 `3e18954d-8b6d-414b-a5ad-331d18093cbe`、age 6。利用 `tools/perf_report.py` 的 `Plugins.func` 还原该 DLL 的符号，并按函数起始 RVA 去重。同一栈中的递归调用只计一次。表内每格为命中次数 × 场景平均帧时间 ÷ 游戏线程样本数 ÷ 平均每帧模拟步数，单位 ms/步，包含下层调用。显示等待等逐帧函数的对应值仅为按步数摊销，不能据此判断函数在哪个时钟运行。短函数、内联体和未走到的入口可能没有独立栈帧；空格表示没有命中。表中省略测量探针自身。

<details><summary>展开四个场景中采到的全部 EDF6VehicleCrew 函数</summary>

| 函数 | 起始 RVA | M001 | RM015 | stress:30 | stress:100 |
|---|---|---:|---:|---:|---:|
| `crew::ThinkHook<0>` | `2d1e10` | 0.275 | 0.508 | 13.684 | 50.635 |
| `crew::Think` | `301470` | 0.275 | 0.338 | 10.778 | 40.191 |
| `crew::UpdateObject` | `3f9cf0` | 0.826 | 1.692 | 13.309 | 28.166 |
| `crew::Drive` | `2e9540` |  |  | 4.874 | 16.456 |
| `edf::Readable` | `52a110` | 0.138 | 0.169 | 5.342 | 15.823 |
| `crew::FrameHook` | `3cd650` | 0.413 | 0.338 | 4.780 | 12.975 |
| `crew::FrameHook` | `3d2800` | 0.413 | 0.338 | 4.780 | 12.975 |
| `crew::FrameHook` | `3d8780` | 0.413 | 0.338 | 4.780 | 12.975 |
| `crew::mt::Fork` | `2eca20` |  |  | 2.249 | 10.760 |
| `crew::MoveTo` | `2f2730` |  |  | 3.374 | 10.443 |
| `crew::InputHook<1>` | `10fd0` |  |  | 6.561 | 9.810 |
| `crew::workers::Run` | `1ee930` |  |  | 1.968 | 9.494 |
| `crew::modules::GuardedVehicle` | `190a0` |  |  | 5.061 | 8.228 |
| `crew::modules::RunVehicle` | `19250` |  |  | 5.061 | 8.228 |
| `crew::workers::Call` | `1ee550` |  |  | 1.125 | 7.912 |
| `crew::workers::Drain` | `1ee600` |  |  | 1.125 | 7.912 |
| `crew::mt::Decide` | `2e8d70` |  |  | 1.125 | 7.912 |
| `crew::objmt::Engine::Flush` | `400d00` |  | 0.169 | 5.061 | 7.595 |
| `crew::Mobility` | `2f1ca0` |  |  | 1.406 | 6.329 |
| `crew::soldier::ZwType` | `3cc250` |  |  | 1.406 | 6.329 |
| `crew::PickRow<'crew::mt::Decide'::'10'::<lambda_1> >` | `2d9e20` |  |  | 0.750 | 6.329 |
| `npc::grid::PickTarget<...>` | `2da540` |  |  | 0.750 | 6.329 |
| `crew::navmesh::Walk` | `310e00` |  |  | 0.750 | 6.329 |
| `npc::grid::Grid::NearFirstUntil<...>` | `2d8cf0` |  |  | 0.656 | 6.329 |
| `crew::NpcGunnersInput` | `2f41e0` |  |  | 3.936 | 6.013 |
| `crew::NearestEnemyThisStep` | `2cf80` |  |  | 3.561 | 6.013 |
| `crew::RecordHook` | `3f19f0` | 0.275 | 1.353 | 3.187 | 5.063 |
| `crew::GunnerUsable` | `2eea10` |  |  | 2.343 | 5.063 |
| `crew::SeatLays` | `31dad0` |  |  | 1.781 | 4.747 |
| `crew::HullClear` | `2ef380` |  |  | 0.281 | 4.747 |
| `'npc::grid::PickTarget<...>::operator()` | `2e27b0` |  |  | 0.375 | 4.431 |
| `crew::LayerRay` | `2b780` |  |  | 0.281 | 4.431 |
| `crew::ObjectRay` | `2d4f0` |  |  | 0.281 | 4.431 |
| `crew::GateHit` | `401160` |  | 0.169 | 2.905 | 4.114 |
| `crew::Gather` | `2ee3f0` | 0.275 | 0.338 | 1.781 | 4.114 |
| `crew::CastRay` | `22610` |  | 0.169 | 1.874 | 3.798 |
| `crew::objmt::Engine::Register` | `401c60` |  |  | 1.781 | 3.798 |
| `crew::InputHook<12>` | `137f0` |  |  | 1.593 | 3.798 |
| `crew::ReadGuns` | `31d4d0` |  |  | 1.406 | 3.798 |
| `crew::objmt::Commit` | `400440` |  | 0.169 | 4.311 | 3.165 |
| `crew::DamageHook` | `1e4690` |  |  | 1.874 | 3.165 |
| `crew::Navigate<npc::navigation::BasicState<1536> >` | `30a570` |  |  | 1.781 | 3.165 |
| `npc::navigation::Navigate<...>` | `30a6f0` |  |  | 1.781 | 3.165 |
| `npc::navigation::WalkEdge<...>` | `30e700` |  |  | 1.781 | 3.165 |
| `crew::GroundNavigate` | `30f9f0` |  |  | 1.781 | 3.165 |
| `npc::navigation::Search<...>` | `30d280` |  |  | 1.687 | 3.165 |
| `crew::SettleHook` | `1e6900` |  |  | 1.781 | 2.848 |
| `mapfloor::Floor<...>` | `1c280` |  |  | 0.656 | 2.848 |
| `mapfloor::Walk<...>` | `1db40` |  |  | 0.656 | 2.848 |
| `crew::FloorHit` | `25fa0` |  |  | 0.656 | 2.848 |
| `crew::MapFloorRay` | `2c1c0` |  |  | 0.656 | 2.848 |
| `crew::PickWalk` | `3f8970` |  | 0.169 | 0.937 | 2.532 |
| `crew::TryUpdateBranch` | `3f25a0` |  |  | 0.844 | 2.532 |
| `crew::UpdateBranch` | `3f2620` |  |  | 0.844 | 2.532 |
| `crew::PerfTick` | `16730` | 0.138 |  | 0.375 | 2.532 |
| `crew::SharedFrameTick` | `17910` | 0.138 |  | 0.375 | 2.532 |
| `crew::FrameEndHook` | `3eae90` | 10.045 | 12.349 | 1.874 | 2.215 |
| `crew::FenceWait` | `3e1760` | 9.770 | 12.011 | 1.874 | 2.215 |
| `crew::native_bones::ApplyAvx` | `3f2660` |  |  | 0.750 | 2.215 |
| `crew::perfcensus::Sample` | `3e7760` | 0.138 |  | 0.375 | 2.215 |
| `crew::perfcensus::WalkTeam` | `3e7bb0` | 0.138 |  | 0.375 | 2.215 |
| `crew::PickTarget` | `2f8e60` |  |  | 0.375 | 2.215 |
| `crew::SearchHook` | `2958e0` |  |  | 0.937 | 1.899 |
| `''crew::Navigate<...>::operator()` | `30f200` |  |  | 0.562 | 1.899 |
| `crew::perfcensus::CountTeam` | `3e6ce0` | 0.138 |  | 0.375 | 1.899 |
| `crew::perfcensus::SgoHash` | `3e7960` | 0.138 |  | 0.281 | 1.899 |
| `crew::WeaponFile` | `10aae0` |  |  | 0.281 | 1.899 |
| `npc::grid::Grid::NearFirstUntil<...>` | `2d8840` |  |  | 0.281 | 1.899 |
| `crew::PickRow<'crew::PickRowNow'::'2'::<lambda_1> >` | `2d9cb0` |  |  | 0.281 | 1.899 |
| `npc::grid::PickTarget<...>` | `2d9fd0` |  |  | 0.281 | 1.899 |
| `'npc::grid::PickTarget<...>::operator()` | `2e2580` |  |  | 0.281 | 1.899 |
| `crew::PickRowNow` | `2f8e30` |  |  | 0.281 | 1.899 |
| `crew::RowPull` | `2fc130` |  |  | 0.187 | 1.899 |
| `crew::BulletCast` | `3fb1c0` |  |  | 0.937 | 1.582 |
| `crew::jet::AddBodyHook` | `58ad0` |  |  | 0.844 | 1.582 |
| `crew::weaponmount::AxisPivot` | `156a30` |  |  | 0.656 | 1.582 |
| `crew::ChassisSetLinVel` | `146d40` |  |  | 0.469 | 1.582 |
| `crew::CheckSupportHook` | `146db0` |  |  | 0.469 | 1.582 |
| `crew::InputHook<0>` | `12150` |  |  | 0.375 | 1.582 |
| `rubble::Pass<'crew::MarkRubble'::'2'::<lambda_1> >` | `146590` |  |  | 0.375 | 1.582 |
| `crew::HeavyChassis` | `147390` |  |  | 0.375 | 1.582 |
| `crew::MarkRubble` | `147620` |  |  | 0.375 | 1.582 |
| `crew::NoteRubble` | `1477f0` |  |  | 0.375 | 1.582 |
| `crew::target_grid::Rd<unsigned char>` | `3f6150` |  |  | 0.375 | 1.582 |
| `crew::WeighWorld` | `303110` |  |  | 0.281 | 1.582 |
| `crew::WorldTaskProbe<0>` | `447c90` |  |  | 0.281 | 1.582 |
| `crew::MaybeLayer` | `13db30` |  |  | 0.656 | 1.266 |
| `crew::ShieldLetsThrough` | `13de30` |  |  | 0.656 | 1.266 |
| `crew::TeamPullFor` | `31e600` |  |  | 0.656 | 1.266 |
| `crew::VisitLockPoints` | `37870` |  |  | 0.656 | 1.266 |
| `crew::HpOf` | `31caa0` |  |  | 0.562 | 1.266 |
| `npc::grid::Grid::AnyInSpan<...>` | `2d4820` |  |  | 0.281 | 1.266 |
| `crew::KeyTarget` | `1e53d0` |  |  | 0.187 | 1.266 |
| `crew::ArmsOf` | `2e4120` |  |  | 0.187 | 1.266 |
| `crew::objmt::Compute` | `4006f0` |  |  | 0.187 | 1.266 |
| `crew::objmt::Engine::Guarded` | `4012b0` |  |  | 0.187 | 1.266 |
| `edf::WorldGravity` | `52ca30` |  |  | 0.094 | 1.266 |
| `crew::Expand` | `3fbcf0` |  |  | 1.406 | 0.949 |
| `crew::MapRay` | `2c2f0` |  | 0.169 | 1.218 | 0.949 |
| `stepobj::Lookup` | `52ba20` | 0.550 | 0.338 | 0.937 | 0.949 |
| `stepobj::Trusted` | `52bde0` | 0.550 | 0.338 | 0.844 | 0.949 |
| `crew::target_grid::Index::Build` | `3f7910` |  | 0.169 | 0.562 | 0.949 |
| `crew::TargetThisFrame` | `1ed460` |  |  | 0.469 | 0.949 |
| `crew::Step` | `1754d0` |  |  | 0.375 | 0.949 |
| `crew::VehicleSoundAt` | `175fc0` |  |  | 0.375 | 0.949 |
| `crew::WastedOnEveryShooter` | `1ede80` |  |  | 0.375 | 0.949 |
| `crew::IndexPicks<'crew::Gather'::'2'::<lambda_1> >` | `2d81e0` |  |  | 0.375 | 0.949 |
| `crew::Judge` | `31cc70` |  |  | 0.375 | 0.949 |
| `crew::FrameRelease` | `44b990` |  |  | 0.375 | 0.949 |
| `npc::grid::Grid::NearFirstUntil<...>` | `3f5b90` |  |  | 0.281 | 0.949 |
| `crew::target_grid::Index::Query` | `3f8cc0` |  |  | 0.281 | 0.949 |
| `crew::RouteStart` | `2fc040` |  |  | 0.187 | 0.949 |
| `crew::mt::CopyAnchor` | `2e8670` |  |  | 0.094 | 0.949 |
| `_fdtest_inline` | `55a0c0` |  |  | 0.094 | 0.949 |
| `crew::FlatOf` | `3fc380` |  |  | 1.406 | 0.633 |
| `crew::modules::GuardedTick` | `19080` | 0.138 | 0.169 | 0.937 | 0.633 |
| `crew::modules::RunTicks` | `19170` | 0.138 | 0.169 | 0.937 | 0.633 |
| `crew::TacticalPick` | `31db70` |  |  | 0.844 | 0.633 |
| `crew::WalkStep` | `31bf10` |  |  | 0.750 | 0.633 |
| `crew::Consider` | `31c8d0` |  |  | 0.750 | 0.633 |
| `crew::ForEachEnemyOf<'crew::VisitEnemiesOf'::'2'::<lambda_1> >` | `1c680` |  |  | 0.562 | 0.633 |
| `crew::VisitEnemiesOf` | `37840` |  |  | 0.562 | 0.633 |
| `atan2f_fma` | `55b640` |  |  | 0.375 | 0.633 |
| `crew::MoveIntent` | `165360` |  |  | 0.187 | 0.633 |
| `edf::AsyncKey` | `215e0` |  |  | 0.187 | 0.633 |
| `crew::UmbraObjectMatrix` | `2c6ca0` |  |  | 0.187 | 0.633 |
| `crew::Huddle` | `2ef0e0` |  |  | 0.187 | 0.633 |
| `crew::navmesh::ReadCorners` | `310990` |  |  | 0.187 | 0.633 |
| `crew::thermal::FootDown` | `44c2e0` |  |  | 0.187 | 0.633 |
| `crew::thermal::Tick` | `44d400` |  |  | 0.187 | 0.633 |
| `crew::thermal::TickNative` | `44d450` |  |  | 0.187 | 0.633 |
| `crew::thermal::TickPlayer` | `44d550` |  |  | 0.187 | 0.633 |
| `edf::Pages` | `529d70` |  |  | 0.187 | 0.633 |
| `crew::Look` | `2f1210` |  |  | 0.094 | 0.633 |
| `crew::tactical::StakeFire` | `2ff8b0` |  |  | 0.094 | 0.633 |
| `crew::ThreatsNear` | `301c60` |  |  | 0.094 | 0.633 |
| `npc::navigation::OutsideCircle<...>` | `30bbb0` |  |  | 0.094 | 0.633 |
| `'''crew::Navigate<...>::operator()` | `30f420` |  |  | 0.094 | 0.633 |
| `crew::FriendVisit` | `2d1c20` |  |  |  | 0.633 |
| `crew::Evade` | `2eb470` |  |  |  | 0.633 |
| `edf::logfile::Line` | `528c00` |  |  |  | 0.633 |
| `common_vsprintf<__crt_stdio_output::format_validation_base,char>` | `53859c` |  |  |  | 0.633 |
| `__crt_stdio_output::output_processor<...>::process` | `53cc6c` |  |  |  | 0.633 |
| `__crt_stdio_output::output_processor<...>::state_case_type` | `53e5f4` |  |  |  | 0.633 |
| `__crt_stdio_output::output_processor<...>::type_case_a` | `53fe7c` |  |  |  | 0.633 |
| `__stdio_common_vsnprintf_s` | `541830` |  |  |  | 0.633 |
| `fp_format_f` | `558c5c` |  |  |  | 0.633 |
| `__acrt_fp_format` | `5590f0` |  |  |  | 0.633 |
| `crew::Log` | `ce80` |  |  |  | 0.633 |
| `crew::PointsThisStep` | `2f960` |  |  | 0.937 | 0.316 |
| `crew::SearchHook<1>` | `31bf20` |  |  | 0.656 | 0.316 |
| `crew::WindowClose` | `402780` |  |  | 0.656 | 0.316 |
| `crew::weaponmount::BoneIndex` | `cdd20` |  |  | 0.375 | 0.316 |
| `crew::MapHumanFrame` | `1c0f50` | 0.550 | 0.169 | 0.281 | 0.316 |
| `crew::navmesh::Slide` | `310b70` |  |  | 0.281 | 0.316 |
| `crew::PromptHook` | `17140` | 0.138 |  | 0.187 | 0.316 |
| `crew::TwinPairOf` | `10aa50` |  |  | 0.187 | 0.316 |
| `crew::TwinBarrelFrame` | `162630` |  |  | 0.187 | 0.316 |
| `crew::TurretStep` | `175be0` |  |  | 0.187 | 0.316 |
| `npc::grid::Grid::AnyInCapsule<...>` | `2d3850` |  |  | 0.187 | 0.316 |
| `npc::grid::ShotClear<...>` | `2dbcf0` |  |  | 0.187 | 0.316 |
| `crew::ShotClearNow` | `2fdd90` |  |  | 0.187 | 0.316 |
| `crew::NpcPostInput` | `306180` |  |  | 0.187 | 0.316 |
| `crew::SearchHook<0>` | `31c240` |  |  | 0.187 | 0.316 |
| `crew::target_grid::Rd<float>` | `3f6170` |  |  | 0.187 | 0.316 |
| `crew::ComputeBox` | `3fb820` |  |  | 0.187 | 0.316 |
| `crew::FillBox` | `3fc050` |  |  | 0.187 | 0.316 |
| `crew::Bearer` | `13d500` |  |  | 0.094 | 0.316 |
| `crew::GatherLayers` | `13d600` |  |  | 0.094 | 0.316 |
| `crew::BodyMark` | `145370` |  |  | 0.094 | 0.316 |
| `crew::BodyOf` | `1453d0` |  |  | 0.094 | 0.316 |
| `crew::EngineStep` | `1718c0` |  |  | 0.094 | 0.316 |
| `crew::AreaHook` | `1e4020` |  |  | 0.094 | 0.316 |
| `crew::SpawnHook` | `1e6a50` |  |  | 0.094 | 0.316 |
| `crew::HoldFireOf` | `20aa00` |  |  | 0.094 | 0.316 |
| `crew::UnitHoldsFire` | `20ab90` |  |  | 0.094 | 0.316 |
| `crew::MedicShotHook` | `2c640` |  |  | 0.094 | 0.316 |
| `npc::grid::Grid::AnyInBox<...>` | `2d2e90` |  |  | 0.094 | 0.316 |
| `crew::tactical::BuildWeights<'crew::WeighWorld'::'6'::<lambda_1> >` | `2d7a40` |  |  | 0.094 | 0.316 |
| `'crew::WeighWorld'::'6'::<lambda_1>::operator()` | `2e1ff0` |  |  | 0.094 | 0.316 |
| `crew::mt::AddClear` | `2e30d0` |  |  | 0.094 | 0.316 |
| `npc::Shot::BlocksLine` | `2e5d70` |  |  | 0.094 | 0.316 |
| `npc::grid::Grid::CellZ` | `2e7760` |  |  | 0.094 | 0.316 |
| `crew::Entry` | `2eae00` |  |  | 0.094 | 0.316 |
| `crew::FindSoldier` | `2ec660` |  |  | 0.094 | 0.316 |
| `crew::HoldFireQ` | `2eee90` |  |  | 0.094 | 0.316 |
| `crew::KeptHold` | `2f0970` |  |  | 0.094 | 0.316 |
| `crew::TopNpc` | `302090` |  |  | 0.094 | 0.316 |
| `crew::navmesh::Hold` | `3101e0` |  |  | 0.094 | 0.316 |
| `npc::navmesh::Usable` | `310d40` |  |  | 0.094 | 0.316 |
| `stepobj::Period` | `52bb90` |  |  | 0.094 | 0.316 |
| `crew::weaponmount::AxisBone` | `cdba0` |  |  | 0.094 | 0.316 |
| `crew::audio::CloseLoop` | `de9a0` |  |  | 0.094 | 0.316 |
| `stepobj::Once<bool,bool (__cdecl*)(void) noexcept>` | `13ef0` |  |  |  | 0.316 |
| `crew::PayloadFrame` | `15e8a0` |  |  |  | 0.316 |
| `crew::CloseLoops` | `171660` |  |  |  | 0.316 |
| `crew::CloseVoices` | `171710` |  |  |  | 0.316 |
| `crew::Forget` | `172af0` |  |  |  | 0.316 |
| `crew::Frame` | `172d10` |  |  |  | 0.316 |
| `crew::TeamObjects` | `17d20` |  |  |  | 0.316 |
| `crew::TagRound` | `1e70e0` |  |  |  | 0.316 |
| `crew::KindOf` | `1ec430` |  |  |  | 0.316 |
| `crew::PeekFeedback` | `1ec890` |  |  |  | 0.316 |
| `crew::WastedFirePeek` | `1edac0` |  |  |  | 0.316 |
| `crew::WastedFirePeekFor` | `1edaf0` |  |  |  | 0.316 |
| `crew::DreadnoughtInput` | `2bb730` |  |  |  | 0.316 |
| `crew::IsDreadnought` | `2bdcb0` |  |  |  | 0.316 |
| `crew::OutOfReach` | `2c6c20` |  |  |  | 0.316 |
| `crew::IsOnlineAuthority` | `2c83e0` |  |  |  | 0.316 |
| `crew::Read` | `2c8860` |  |  |  | 0.316 |
| `crew::IsSalvoWeapon` | `2cf7a0` |  |  |  | 0.316 |
| `crew::ShotHook` | `2d0450` |  |  |  | 0.316 |
| `crew::Room<void const *>` | `2db920` |  |  |  | 0.316 |
| `crew::tactical::WeighRows<...>` | `2dcb50` |  |  |  | 0.316 |
| `std::_Insertion_sort_unchecked<int *,std::less<void> >` | `2dec40` |  |  |  | 0.316 |
| `std::_Sort_unchecked<int *,std::less<void> >` | `2e0010` |  |  |  | 0.316 |
| `'crew::mt::Decide'::'10'::<lambda_1>::operator()` | `2e2510` |  |  |  | 0.316 |
| `crew::EnemyRow` | `2eaac0` |  |  |  | 0.316 |
| `crew::IsSoldierClassLive` | `2f0310` |  |  |  | 0.316 |
| `crew::Live` | `2f0bb0` |  |  |  | 0.316 |
| `crew::NpcRideAlongTick` | `2f5f90` |  |  |  | 0.316 |
| `crew::StuckClimb` | `300080` |  |  |  | 0.316 |
| `crew::expand_cull::FlatGroup::Cut<crew::Gather &>` | `3f9fd0` |  |  |  | 0.316 |
| `edf::IsAnyPlayer` | `52ac80` |  |  |  | 0.316 |
| `log2f` | `551ea0` |  |  |  | 0.316 |
| `_get_fpsr` | `55b2f0` |  |  |  | 0.316 |
| `__acrt_fp_strflt_to_string` | `563dac` |  |  |  | 0.316 |
| `__acrt_fltout` | `563ebc` |  |  |  | 0.316 |
| `_controlfp_s` | `567540` |  |  |  | 0.316 |
| `common_control87` | `5681b0` |  |  |  | 0.316 |
| `crew::engine::Hear` | `d1770` |  |  |  | 0.316 |
| `crew::audio::Hear` | `e3ab0` |  |  |  | 0.316 |
| `crew::audio::Place` | `e89f0` |  |  |  | 0.316 |
| `crew::NpcPayloadSelect` | `15ddb0` |  |  | 0.562 |  |
| `crew::CrewMainGun` | `2e8850` |  |  | 0.562 |  |
| `crew::NpcPayloadPick` | `15d7b0` |  |  | 0.469 |  |
| `crew::DriverPayloadAim` | `2ea5c0` |  |  | 0.469 |  |
| `crew::IndexWorld` | `2ef640` |  |  | 0.469 |  |
| `edf::MeanMuzzle` | `52c350` |  |  | 0.469 |  |
| `edf::IsPlayer` | `52ad10` | 0.550 | 0.338 | 0.375 |  |
| `crew::Frame` | `1bf410` | 0.275 |  | 0.281 |  |
| `crew::PlayerEjectTick` | `101e40` | 0.138 |  | 0.281 |  |
| `crew::Down` | `1bec60` | 0.138 |  | 0.281 |  |
| `crew::ReadToggles` | `1c1db0` | 0.138 |  | 0.281 |  |
| `crew::HailTick` | `fcdd0` | 0.138 |  | 0.281 |  |
| `crew::KeyDown` | `feeb0` | 0.138 |  | 0.281 |  |
| `npc::grid::Grid::Build<'crew::IndexWorld'::'2'::<lambda_1> >` | `2d5b20` |  |  | 0.281 |  |
| `edf::SeatCount` | `52af00` |  |  | 0.281 |  |
| `crew::CameraPlayer` | `1caf80` | 0.550 | 0.338 | 0.187 |  |
| `stepobj::Copy` | `52b650` | 0.550 | 0.338 | 0.187 |  |
| `stepobj::CopyList` | `52b7c0` | 0.550 | 0.338 | 0.187 |  |
| `stepobj::CopyUnderLock` | `52b900` | 0.550 | 0.338 | 0.187 |  |
| `crew::CameraSubmitHook` | `1caff0` | 0.275 | 0.338 | 0.187 |  |
| `crew::CaptureRenderCamera` | `1cb090` | 0.275 | 0.338 | 0.187 |  |
| `crew::scopelens::ProjectHook` | `457070` | 0.275 | 0.338 | 0.187 |  |
| `crew::SpecOf` | `10a670` |  |  | 0.187 |  |
| `crew::NpcOwnWeaponsFire` | `15d600` |  |  | 0.187 |  |
| `crew::ReadSeat` | `160330` |  |  | 0.187 |  |
| `std::_Partition_by_median_guess_unchecked<float *,std::less<void> >` | `1bd050` |  |  | 0.187 |  |
| `crew::SupportDispatchTick` | `215630` |  |  | 0.187 |  |
| `std::nth_element<...>` | `2e0c80` |  |  | 0.187 |  |
| `crew::AimOf` | `2e3da0` |  |  | 0.187 |  |
| `npc::grid::Grid::Body` | `2e6fd0` |  |  | 0.187 |  |
| `crew::StockTarget` | `2fff70` |  |  | 0.187 |  |
| `crew::SeaProbe` | `32cb0` |  |  | 0.187 |  |
| `crew::VolumeGuard` | `3ea740` |  |  | 0.187 |  |
| `npc::grid::Grid::AnyInSpan<...>` | `3f4fc0` |  |  | 0.187 |  |
| `edf::BallisticArc` | `52be80` |  |  | 0.187 |  |
| `wcslen` | `542420` |  |  | 0.187 |  |
| `crew::FormationTick` | `2ee0e0` | 0.275 | 0.169 | 0.094 |  |
| `crew::KeyHeld` | `2f0a70` | 0.275 | 0.169 | 0.094 |  |
| `crew::gpufx::Tick` | `469c70` |  | 0.169 | 0.094 |  |
| `crew::gpufx::TickNative` | `469cd0` |  | 0.169 | 0.094 |  |
| `crew::RecordLin` | `147900` |  |  | 0.094 |  |
| `std::_Atomic_reinterpret_as<__int64,unsigned __int64>` | `147b0` |  |  | 0.094 |  |
| `crew::Crew` | `14cb0` |  |  | 0.094 |  |
| `crew::GameContentId` | `14f050` |  |  | 0.094 |  |
| `crew::AutoTurretSteers` | `153fe0` |  |  | 0.094 |  |
| `crew::StockHudFrame` | `1586f0` |  |  | 0.094 |  |
| `crew::NativeAlternates` | `15d360` |  |  | 0.094 |  |
| `crew::NpcWeaponCandidate` | `15e140` |  |  | 0.094 |  |
| `crew::SendPick` | `1617a0` |  |  | 0.094 |  |
| `crew::SeatSwitchFrame` | `163c70` |  |  | 0.094 |  |
| `crew::AimHook` | `167aa0` |  |  | 0.094 |  |
| `crew::GunStep` | `173010` |  |  | 0.094 |  |
| `crew::Hold` | `173ad0` |  |  | 0.094 |  |
| `crew::Presets` | `174510` |  |  | 0.094 |  |
| `crew::Voices` | `1761a0` |  |  | 0.094 |  |
| `crew::Hold` | `1b9db0` |  |  | 0.094 |  |
| `crew::StepHook` | `1bb890` |  |  | 0.094 |  |
| `crew::Wanted` | `1bbab0` |  |  | 0.094 |  |
| `crew::VerdictOf` | `1ed6f0` |  |  | 0.094 |  |
| `crew::WastedFire` | `1ed8c0` |  |  | 0.094 |  |
| `crew::SupportPointsTick` | `21ae10` |  |  | 0.094 |  |
| `crew::TeamScore` | `21b440` |  |  | 0.094 |  |
| `std::vector<float,std::allocator<float> >::_Insert_counted_range<float const *>` | `25e5e0` |  |  | 0.094 |  |
| `crew::HeliReap` | `298a0` |  |  | 0.094 |  |
| `npc::grid::Grid::Build<'crew::IndexWorld'::'2'::<lambda_2> >` | `2d7000` |  |  | 0.094 |  |
| `npc::AimError` | `2e3ad0` |  |  | 0.094 |  |
| `crew::GunnerAirTarget` | `2ee920` |  |  | 0.094 |  |
| `crew::IsSoldierClass` | `2f02c0` |  |  | 0.094 |  |
| `crew::RouteHull` | `2fc010` |  |  | 0.094 |  |
| `crew::ShotClearOf` | `2fde40` |  |  | 0.094 |  |
| `crew::ShotOk` | `2fdfe0` |  |  | 0.094 |  |
| `crew::mt::Ticks` | `301e90` |  |  | 0.094 |  |
| `crew::Veto` | `302900` |  |  | 0.094 |  |
| `crew::Channel` | `3053f0` |  |  | 0.094 |  |
| `crew::FamilyOf` | `305be0` |  |  | 0.094 |  |
| `crew::StockDriving` | `307cb0` |  |  | 0.094 |  |
| `npc::navigation::Coast<npc::navigation::BasicState<1536> >` | `309480` |  |  | 0.094 |  |
| `npc::navigation::Fresh<npc::navigation::BasicState<1536> >` | `309710` |  |  | 0.094 |  |
| `'crew::Navigate<...>::operator()` | `30ef20` |  |  | 0.094 |  |
| `crew::GroundCoast` | `30f890` |  |  | 0.094 |  |
| `crew::MissionCrewQuietTick` | `312760` |  |  | 0.094 |  |
| `crew::QuietCrew` | `3128d0` |  |  | 0.094 |  |
| `crew::MissionCrewVehicleFrame` | `31b980` |  |  | 0.094 |  |
| `crew::LockPoint` | `31d460` |  |  | 0.094 |  |
| `crew::RuinVehicle` | `329510` |  |  | 0.094 |  |
| `crew::ZwVehicleTick` | `32ade0` |  |  | 0.094 |  |
| `crew::perfcensus::Find` | `3e6db0` |  |  | 0.094 |  |
| `crew::CopyMotionRow` | `3f2f70` |  |  | 0.094 |  |
| `crew::MotionIndexOf` | `3f4050` |  |  | 0.094 |  |
| `crew::target_grid::Index::Link` | `3f8730` |  |  | 0.094 |  |
| `crew::objmt::PendingSet::Contains` | `400bb0` |  |  | 0.094 |  |
| `swprintf_s<192>` | `437f80` |  |  | 0.094 |  |
| `crew::PublishView` | `43aae0` |  |  | 0.094 |  |
| `crew::PvpFrame` | `43b1f0` |  |  | 0.094 |  |
| `crew::gpufx::BuildGlows` | `45f800` |  |  | 0.094 |  |
| `crew::gpufx::WalkGlows` | `46b9e0` |  |  | 0.094 |  |
| `crew::Build` | `483100` |  |  | 0.094 |  |
| `crew::Pose` | `483d00` |  |  | 0.094 |  |
| `crew::PoseLocked` | `483d80` |  |  | 0.094 |  |
| `edf::SeatRider` | `52af60` |  |  | 0.094 |  |
| `std::_Atomic_address_as<__int64,std::_Atomic_padded<void const * const *> >` | `52b420` |  |  | 0.094 |  |
| `edf::Dot3` | `52c020` |  |  | 0.094 |  |
| `edf::MuzzleFrame` | `52c5a0` |  |  | 0.094 |  |
| `__security_check_cookie` | `530630` |  |  | 0.094 |  |
| `common_vsprintf<__crt_stdio_output::format_validation_base,wchar_t>` | `53874c` |  |  | 0.094 |  |
| `__crt_stdio_output::output_processor<...>::process` | `53d344` |  |  | 0.094 |  |
| `__stdio_common_vswprintf_s` | `54217c` |  |  | 0.094 |  |
| `__ascii_wcsnicmp` | `5428b0` |  |  | 0.094 |  |
| `_wcsnicmp` | `542920` |  |  | 0.094 |  |
| `remainderf` | `5496e0` |  |  | 0.094 |  |
| `floorf_sse41` | `55e110` |  |  | 0.094 |  |
| `atan2_fma` | `560180` |  |  | 0.094 |  |
| `crew::LoftedWeapon` | `cc470` |  |  | 0.094 |  |
| `crew::Pose` | `cc520` |  |  | 0.094 |  |
| `crew::PoseHook` | `cc5f0` |  |  | 0.094 |  |
| `crew::Rockets` | `cce40` |  |  | 0.094 |  |
| `crew::Place` | `d4a10` |  |  | 0.094 |  |
| `crew::soundplace::Place` | `d4a70` |  |  | 0.094 |  |
| `crew::SoundAt` | `d5320` |  |  | 0.094 |  |
| `crew::UpdateHook` | `15a2d0` | 0.138 | 0.338 |  |  |
| `crew::VehicleUpdate` | `15a310` | 0.138 | 0.338 |  |  |
| `crew::TickWait` | `3e1d50` | 2.752 | 0.169 |  |  |
| `crew::PlayerLane` | `2f95f0` |  | 0.169 |  |  |
| `crew::FollowInputDevice` | `3c06b0` |  | 0.169 |  |  |
| `crew::InputFocusHook` | `3c0bc0` |  | 0.169 |  |  |
| `crew::MixedPlayers` | `3c1d10` |  | 0.169 |  |  |
| `crew::RestoreFrame` | `3ec940` |  | 0.169 |  |  |
| `crew::RestoreAll` | `3efe40` |  | 0.169 |  |  |
| `npc::grid::Grid::Build<'crew::target_grid::Index::Build'::'5'::<lambda_1> >` | `3f50c0` |  | 0.169 |  |  |
| `edf::Query` | `529fa0` |  | 0.169 |  |  |
| `edf::ReadableByRegion` | `52a360` |  | 0.169 |  |  |
| `crew::CamStepHook` | `1796a0` | 0.275 |  |  |  |
| `crew::CamStepHook` | `1bdde0` | 0.275 |  |  |  |
| `crew::CamStepHook` | `1c2ee0` | 0.275 |  |  |  |
| `crew::CamStepHook` | `1c99f0` | 0.275 |  |  |  |
| `crew::CameraAfterNative` | `1ca3a0` | 0.275 |  |  |  |
| `crew::CameraStepHook` | `3eac30` | 0.275 |  |  |  |
| `crew::FileOf` | `109cd0` | 0.138 |  |  |  |

</details>
