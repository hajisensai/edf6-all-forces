# 每帧入口归类

[归类表](../../src/tick_class.h)只记录拆分依据，不改变调用顺序、运行线程或执行频率。
[模块表](../../src/module_table.h)在编译时按顺序逐项核对 `kTicks` 和 `kVehicleSteps`。
增删、改名或调序时，同步修改对应的归类表和下表。名称取自 `PROFILE_WRAPPED` 或
`PROFILE_DIRECT` 的 `#fn`，保留命名空间。两表分别核对，例如 `JetSoundTick` 在两处各有一行。
编译报错里 `TicksClassified<21>`、`VehicleStepsClassified<21>` 的数字就是第一处对不上的行，从 1 数起。

## 成本与取舍

以下均为 2026-12-31 `PERF PLUGIN` 的平均耗时，单位为 ms/步，采集于插件浪费修复合入前。
这些数值是历史基线，不能当作可节省的时间。

| 场景 | 合计 | 主要成本 |
|---|---:|---|
| bench 共用任务 | 2.165 | GpuFx 1.234、StreamWorld 0.436、AntBurrow 0.246，三项占约 88% |
| 钢铁洪流共用任务 | 1.209 | StreamWorld 0.435、BlastWave 0.249、GpuFx 0.167、BlastPresent 0.103、BlastEffects 0.071 |
| 钢铁洪流载具步 | 3.526 | JetVehicle 1.70、NpcGunnersInput 0.464、SoundStep 0.222 |

其余几十项空闲时各自不超过 0.04 ms，移到工作线程只会增加同步点。没有发现无人使用的入口。
只在测试时工作的几项空闲成本低于 0.004 ms，保留这些入口。
名字里带 Probe、Debug 的不一定是测试专用：`BigWorldProbe` 每局放宽活动范围、抬高天空，
`DebugSpawnTick` 还负责地图「摆放」的按需载入和 4.1 母舰地下特效的释放，都不能停。

| 类别 | 判断依据 |
|---|---|
| `kDelete` | 可删。目前没有符合条件的入口。 |
| `kChange` | 输入改变时才重算。下表给出谁标记变化、怎样检测漏标。 |
| `kWorker` | 主体可移到工作线程，读取活对象或写回结果仍由模拟线程负责。 |
| `kMain` | 影响玩法、联机、输入或引擎句柄，入口留在模拟线程。 |
| `kDevIdle` | 仅在 `Debug=1` 或测试探针请求时工作。 |

### 两处保留原位的工作

- **BlastWave** 的传播求解已有后台线程，剩下的 Havok 射线不能交给通用作业池，结算也必须按序进行。搬走最多省约 0.25 ms，却会让冲击波晚一步到达，改变玩法，因此不搬。
- **对象表复制**发生在录制期间的 `stepobj::PrepareTable`。随后的模拟步会复用这份表，挪动复制时机仍要付出同样的成本。

## 共用任务（kTickRows）

| 名 | 类 | 成本来源 | 触发或脏标记，由谁置位 | 漏置位怎样发现 |
|---|---|---|---|---|
| loadtime::Frame | kMain | 载入计时 | 无 | — |
| frame::UnderPlayerTick | kMain | 玩家脚下射线 | 无 | — |
| frame::ExitGroundWatchTick | kMain | 下车落地修正 | 无 | — |
| RescueTick | kMain | 海上救援 | 无 | — |
| WarnTick | kMain | 告警判定，供 HUD | 无 | — |
| ThermalTick | kMain | 热成像开关与名单 0.030 | 无 | — |
| TickContinuousLaser | kMain | 伤害 | 无 | — |
| TickFortressAA | kMain | 开火 | 无 | — |
| TickAntBurrow | kChange | 地表采样叠加弹坑 0.246 | 没有脏标记：每个弹坑落下时写进子格采样（提交 405f54978），之后只读采样 | `tests/streamworld_fringe_test.cpp` 与逐坑重算对照 |
| GpuFxTick | kWorker | 单位遍历与光追骨骼收集约 90% | 尚未拆分；可并行读字段，折叠留在模拟线程 | 拆分时与旧实现逐位对照 |
| PvpFrame | kMain | 联机状态 0.018 | 无 | — |
| EnemyControlFrame | kMain | 输入 | 无 | — |
| EnemyControlNetworkFrame | kMain | 联机 0.011 | 无 | — |
| HudPublish | kMain | 0.014，以后写 Ui 段 | 无 | — |
| BigWorldProbe | kMain | 每局放宽活动范围、抬高天空，之后只剩地面采样日志 | 无 | — |
| PlayAreaTick | kMain | 边界墙 | 无 | — |
| SupportDispatchTick | kMain | 生成单位 0.016 | 无 | — |
| ZwVehicleGearTick | kMain | 生成单位 | 无 | — |
| VehiclerStartTick | kMain | 生成单位 | 无 | — |
| PlayerEjectTick | kMain | 玩家 | 无 | — |
| ViewDiagTick | kMain | 自带墙钟间隔，诊断 | 无 | — |
| BoardingTick | kMain | 登乘 | 无 | — |
| DebugSpawnTick | kMain | 生成菜单、按需载入、地下特效释放 | 无 | — |
| UltimateTick | kMain | 伤害与演出混在一起 | 无 | — |
| BlackholeTick | kMain | 同上 | 无 | — |
| BarrageTick | kMain | 发射子弹 | 无 | — |
| AndryushaTick | kMain | 引信 | 无 | — |
| SupportPointsTick | kMain | 点数 | 无 | — |
| SupportWarningTick | kMain | 地面警示 | 无 | — |
| insects::Tick | kMain | 虫类效果 | 无 | — |
| GravityTick | kMain | 抛掷、伤害 | 无 | — |
| JetSoundTick | kMain | 听者与声音 | 无 | — |
| WindTick | kMain | 声音 0.021 | 无 | — |
| BlastSoundTick | kMain | 声音 0.014～0.041 | 无 | — |
| MapCommandQueueTick | kMain | 命令 | 无 | — |
| StreamWorldTick | kWorker | 队伍名单遍历为主 0.436 | 尚未拆分；可并行读字段，折叠留在模拟线程 | 拆分时与旧实现逐字段对照 |
| TerrainDestructTick | kMain | 挖坑与联机；求值已有后台 0.028～0.052 | 无 | — |
| BlastPresentTick | kMain | 0.103，消费爆炸事件 | 无 | — |
| BlastWaveTick | kMain | 传播射线与结算 0.249，见下 | 无 | — |
| BlastEffectsTick | kMain | 0.071，消费爆炸事件 | 无 | — |
| AmmoBallisticsTick | kMain | 引信、破片 0.037 | 无 | — |
| StreamWorldShiftTick | kDevIdle | 探针 | 无 | — |
| mappacks::Tick | kMain | 资源释放 | 无 | — |
| StreamWorldObjectsTick | kDevIdle | 探针 | 无 | — |
| StreamWorldPropsTick | kMain | 建拆物件 | 无 | — |
| GunPunchBenchTick | kDevIdle | 测试台 | 无 | — |
| BenchViewTick | kDevIdle | 测试台 | 无 | — |
| voxel::VoxelBuildingsTick | kMain | 挂接碰撞；建网格已在后台 | 无 | — |
| AuraTick | kMain | 数值加成 | 无 | — |
| CombinedArmsTick | kMain | 任务逻辑 | 无 | — |

## 载具步（kVehicleRows）

以下为钢铁洪流实测成本，全部没有脏标记。载具决策的并行化由载具决策方负责。

| 名 | 类 | 成本 | 来源 |
|---|---|---|---|
| GroundDriveInput | kMain | 0.035 | 读写活载具、输入或联机 |
| DrillInput | kMain | ≤0.022 | 读写活载具、输入或联机 |
| EmcInput | kMain | ≤0.022 | 读写活载具、输入或联机 |
| NpcPostInput | kMain | ≤0.022 | 读写活载具、输入或联机 |
| NpcGunnersInput | kMain | 0.464 | 找目标；归载具决策方 |
| DreadnoughtInput | kMain | ≤0.022 | 读写活载具、输入或联机 |
| SeatTurretsInput | kMain | ≤0.022 | 读写活载具、输入或联机 |
| GunPunchBenchInput | kDevIdle | ≤0.022 | 测试台 |
| EmplacementInput | kMain | ≤0.022 | 读写活载具、输入或联机 |
| JetSoundTick | kMain | 0.111 | 声音 |
| TurretCamFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| MechJumpFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| ProteusFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| HighCamFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| TraceSoundStep | kMain | ≤0.022 | 声音 |
| SoundStep | kMain | 0.222 | 声音命令 |
| EmcFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| EmcTick | kMain | ≤0.022 | 读写活载具、输入或联机 |
| SazabiSoundTick | kMain | ≤0.022 | 读写活载具、输入或联机 |
| frame::CrewVehicle | kMain | 0.098 | 读写活载具、输入或联机 |
| SeatSwitchFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| StabFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| frame::AimLinesVehicle | kMain | 0.145 | 读写活载具、输入或联机 |
| SightZoomStock | kMain | ≤0.022 | 读写活载具、输入或联机 |
| frame::JetReapVehicle | kMain | 0.119 | 读写活载具、输入或联机 |
| frame::HeliReapVehicle | kMain | ≤0.022 | 读写活载具、输入或联机 |
| PlayerJetFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| SazabiFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| DreadnoughtFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| frame::SubVehicle | kMain | ≤0.022 | 读写活载具、输入或联机 |
| JetVehicle | kMain | 1.70 | 飞机决策与运动；决策部分归载具决策方 |
| frame::HeliVehicle | kMain | 0.059 | 同 JetVehicle |
| HeliCueStep | kMain | ≤0.022 | 读写活载具、输入或联机 |
| frame::GroundVehicle | kMain | ≤0.022 | 同 JetVehicle |
| DrillFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| SidecarFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| AuraVehicleFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| VehicleShieldFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| VehicleRamFrame | kMain | 0.049 | 读写活载具、输入或联机 |
| HudSee | kMain | ≤0.022 | 读写活载具、输入或联机 |
| LauncherFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| AndryushaFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| PayloadFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| SeatTurretsFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| TwinBarrelFrame | kMain | 0.039 | 读写活载具、输入或联机 |
| HeliSightFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| StockHudFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| BargaAimFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| JetSound | kMain | 0.046 | 声音 |
| JetLeverFrame | kMain | ≤0.022 | 读写活载具、输入或联机 |
| LockSound | kMain | 0.091 | 声音 |
| frame::UnderVehicleStep | kMain | 0.053 | 读写活载具、输入或联机 |
| ShieldVehicle | kMain | 0.032 | 读写活载具、输入或联机 |
| NetProbe | kDevIdle | ≤0.022 | 只读联机诊断，`Debug=1` 才工作 |

## 表外入口

下列工作只在此记录，不参与模块表断言。前三项由 `crew.cpp` 的 `SharedFrameTick` 直接调用。

| 入口或计时项 | 成本（ms/步） | 处理方式 |
|---|---:|---|
| `PerfTick` | — | 每步计时并采样，每 5 秒汇总；日志只在调试时写 |
| `nanwatch::Tick` | — | 仅调试时工作 |
| `KeyConfigTick` | 0.005 | 按变化处理，自带比较，按键配置改变才重新发布 |
| 伤害观察（`DamageObservers`） | 0.107 | 归伤害方，计划改为消费扣血阶段事件 |
| 伤害数字（`DamageNumbers`） | 0.036 | 归伤害方，计划改为消费扣血阶段事件 |
| `renderrecord` 录制回调 | — | 五个回调槽归画面线程，分别为帧率、视距、枪械震动、测试台和第一人称 |
