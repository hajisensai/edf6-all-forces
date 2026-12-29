# 载具炮声：战雷分层、距离混音与环绕声道（2026-11-26）

## 用户原话

- 「烟不够劲，让他抄抄战雷的」「还有炮声呼啸声什么的」「怎么做的好怎么来。提交没事」
- 「分层和距离混音，环绕声道之类的记得做好」
- 环绕声道：「这个如果麻烦的话就算了，不麻烦就实现吧」
- 「现有的喷气机、车辆声 该优化就优化，做的并不是很好」

本文只讲声音。烟的部分不在这一段。

## 素材

- 来源是 Gaijin 官方给 mod 作者的 FMOD 工程 `GaijinEntertainment/fmod_studio_warthunder_for_modders`，提交 `07fd12ef`。处理脚本是 `tools/wt_sound.py`，产物在 `assets/sound/wt/`：299 个 WAV，共 110.94 MiB（上限 120 MB），另有 `SOURCE.md`。其中引擎 65 个、39.49 MiB（引擎单独上限 40 MB），来自战雷游戏自带的 `sound/aircraft_engines.assets.bank` 和 `sound/tanks_engines.assets.bank`（vgmstream 解出，给 mod 作者的工程里没有引擎录音）。用户允许把它们提交进仓库。
- 处理方法如下：
  - 转成 48 kHz 16 位 PCM，保留原声道数（低频层、远处层、掠过声、炮塔和装填混成单声道，清单见 `wt_sound.MONO`），加 20 Hz 高通。
  - **不逐个文件拉响度**。FMOD 事件里的 dB 值是按素材之间原本的相对电平定的。只在整套素材的峰值超过 0.98 时，所有文件统一乘同一个增益，本次是 0.680167。
  - 开头不切，同一事件的各层按开头对齐。尾部低于 -60 dBFS 的部分切掉。循环（`turret_loop`）整段保留，不切尾不淡出。
  - 引擎另成一套：全部混成单声道，整套一个增益（0.668010，峰值 0.9），不逐个拉响度；循环把末尾 100 ms 等功率交叉淡入开头，首尾无缝（`--check` 查接缝和 40 MB 上限）。
- 安装器把素材放进 `Mods/Plugins/EDF6VehicleCrew_wt/<组名>_<i>.wav`。插件启动时逐组读取，缺任何一个文件就记一行 `SOUND vehicles: N War Thunder recording(s) missing ... the install is broken`，缺文件的那一组不出声。没有回退到旧音效的分支。
- `python -I tools/wt_sound.py --check` 检查登记表和已提交文件是否一致，不需要源工程，由 ctest 跑。

## 分层事件（`src/sound_event.h`，离线检查 `tools/sound_event_check.cpp`）

一次开炮是一个事件，由若干层组成。每一层包括：录音组、层增益、增益随距离的曲线、低通截止频率随距离的曲线、相对开炮的起始延迟、是否只送 LFE。

`Hear(e, d)` 计算每层的线性增益：事件增益 + Premaster 曲线 + 层增益 + 层的距离曲线。低于 -60 dB 的层丢弃。

`vehsound.cpp` 的 `PlayEvent` 负责播放：
- 每层的变体从本组里轮换（`Rotation`），不会连续两次用同一个。
- 每层延迟「距离 / 声速 + 层自身起始」后播放。
- 扩散度按事件的 sound size 计算，多普勒只取一半。

各口径对应的事件：
- 75–105 mm 炮（`Bore::medium`）：`kMedium`，用 75 mm KwK 40。
- 120 mm 坦克炮（`tank`）：`kTank`，用 122 mm D-25T。
- 超重炮（`heavy`）：`kHeavy`，用 128 mm PaK 44。
- 榴弹炮（`howitzer`）：`kHowitzer`，用 150 mm sFH 18。
- 样板机炮（GDF-005、BMPT）：`Autocannon(口径, 秒)`，见下面「机炮」。
- 电磁炮、火箭、导弹、其余机关炮、榴弹发射器：仍用原来的合成声，WT 工程里没有对应素材。

机枪（`Bore::mg`）每发子弹播一次 `round` 事件（近、远两个 grain 同时播），停火时播一次 `last` 尾音。射击间隔少于 4 帧的用 MG42 素材，其余用 M2。原来的连射循环和 `kClipBurstTail` 不再用于机枪。弹壳雨循环保留。

联机：别的机器开的炮仍由 `vmix::RemoteShot`（`+0x1544` 计数）判定为开火，走同一个 `PlayEvent`，所以远端开炮也是分层声。

### 数值来源

**取自 FMOD 元数据**（`*_ai` 事件，即别人开炮时听到的版本）：
- 事件 master：75 mm +2.5，其余 +2。
- Shot 模块：轨道 +3，曲线 0 m +6 → 700 m -80，模块 master -6。各层：
  - Audio1：75 mm +3，其余 +6。
  - middle：75 mm -3，其余 0。
  - body：0，122 mm 从 0.6 s 起，128/150 mm 从 0.8 s 起。
  - EQ 截止：0 m 22 kHz → 1000 m 20 Hz。
- Bump：75 mm 轨道 +9、master -2；大口径轨道 +6、Audio1 +3。曲线 0 m -80 → 98.39 m 0。
- Close：+3，曲线 0 m +8 → 700 m -80，EQ 与 Shot 相同。150 mm 的轨道 +10。
- Far：+6，曲线 0 m -80 → 93.22 m +8 → 2000 m -80。150 mm 的轨道 +4。
- Premaster：0 m 0 → 500 m -6 → 2000 m -80。总线 cannons -6。`weapon_ai` 及以下的总线没算。
- Spatialiser：sound size 14 m，最小扩散 40°，多普勒 50 %。
- 玩家自己开炮的事件，层值按 player frame 计（75 mm 加 +6，大口径加 +9）：
  - bass：75 mm -10，122 mm -8（从 0.2 s 起）。
  - metal：0 m → 10 m 为 -5/-15（75 mm，从 0.2 s 起）、-2/-12（122 mm，从 0.15 s 起）。
  - 榴弹炮机构声：-20/-24（从 0.45 s 起）。
  - tail：75 mm -3（从 0.5 s 起），122 mm -6（从 0.6 s 起）。
- 机枪：
  - close：-12，曲线 0 m +4 → 300 m -80，EQ 22 kHz → 2.6 kHz@200.565 m。
  - far：M2 -16、MG42 -18，平 +10，EQ 22 kHz → 3.5 kHz@1 km → 2.6 kHz@2 km。
  - Premaster +5，曲线 0 m +2 → 500 m -4 → 2000 m -80。尾音再 -6，MG42 的 last_far 额外 +6。
  - 总线 mguns +6。grain 长 0.105 s，所以每发一个 grain。

**我们自己定的（经验值）**，都在 `sound_event.h` 里标了 `Ours`：
- `kTrimDb = -6`：整体余量，让近处最响的层约在满刻度。
- 近距层的淡出距离。WT 只给玩家自己的炮播这些层，而且只在 0 m 处：bass 到 150 m 淡完，metal 和机构声到 40 m 淡完。
- tail 在任何距离都播，不随距离衰减（开阔地的回声远处也听得到）。
- `sub` 层：WT 没有这一层（它的 spatialiser 把整个事件以 -18 dB 送 LFE）。我们用 cannons_sub 录音单独送 LFE，-6 dB，曲线 0 m 0 → 300 m -12 → 1000 m -80。
- WT 不做滤波的层（Bump、Far、bass、metal、tail）加空气低通：0 m 16 kHz → 2500 m 1.2 kHz。
- 截止频率在两个曲线点之间按几何插值（Hz 取对数）。FMOD 编辑器里的插值方式没核实，这是假设。
- **500 m 以外**（`kHold`）的处理：保持 500 m 处 WT 的混音比例，整体按 1/d 衰减（每倍距离 -6 dB），低通仍按真实距离算。原因：WT 的 Premaster 加 Far 曲线到 2000 m 是 -80 dB，大约 900–1000 m 外就几乎听不到。这适合战雷的战场，但 EDF 的交战距离到 2500 m（`vmix::kFarAt`），1 km 外的炮应该还能听到。
- 128 mm 和 150 mm 的近距层沿用 122 mm 的值。75 mm 没有 body_mid 层，素材里没有。
- 机枪按射速选 MG42 / M2（WT 没有加特林），阈值 4 帧。机枪的 spatialiser 抄 cannons 的，因为元数据视图里没有机枪事件的 spatialiser。
- FMOD 的 panBlend 没复刻。

## 机炮（样板，2026-12-25）

只对 `gun_punch.h` 的 `punch::Sample` 武器启用，其余炮走原来的路径，数值不变。

**样板车原来落在哪一档**（按生成的武器数据核对）：
- GDF-005：弹药类是 `GrenadeBullet01_MapNoDamage`，间隔 6 帧，双管同时开火，被认成**榴弹发射器**（`Bore::grenade`），不是机关炮。
- BMPT 的 HE 和 AP：`SolidBullet01`，每管 12 帧，两管交替（约 6 帧一发），是 `Bore::autocannon`。
- 布莱克 01/02/03/04（含 L）：`Bore::tank`，已有完整的 `kTank`，不改。01S / 02S 穿甲弹用 `SolidBullet01Rail`，被认成**电磁炮**，放的是合成放电声，但它们是火药炮。

`vmix::PowderBore` 只对样板武器改正这两处：榴弹发射器 → 机关炮，电磁炮 → 坦克炮（`kTank`，层值不动）。

**一发的分层**（`sound_event.h` 的 `Autocannon`）：WT 工程没有机炮素材，用两侧的录音拼。口径在 12.7 mm 与 75 mm 之间按对数取位置 t，两边等功率混合，音高按口径比的幂移动，没有分档。
- 炸裂：`m2_close`（随 t 减）+ `shot_mid`（随 t 增）。
- 炮身低频：`ex_sub`，-18+22t dB。同一录音再单独送 LFE。`cannons_sub`、`bass` 的起音在 80 ms 以后，赶不上 0.1 s 一发，所以不用。
- 机械：`dull_small`，开炮后 0.03 s，约 40 m 内。
- 远处：`m2_far`，100 m 起到满。
- 停火回响（`AutocannonTail`）：`tail_mid` + `m2_last_close` / `m2_last_far`，各播 1.8 s。

**连射**（`src/autocannon_burst.h`）：
- 一辆车的样板机炮合成一个声源。同一帧或相隔不超过 2 帧的炮管合成一声，按功率相加（双管 +3 dB）。
- 每发播放时长 = 到下一发的时间 × 1.3，末尾 40 % 淡出（`src/shot_cut.h`）。
- 停火后只放一次回响，不足 5 发按发数减小，半秒内不重复放。

**离线测量**（`tools/autocannon_render.cpp`，20 次齐射，限幅器之前；峰值取 12 组变体里最高的；WAV 写到 `tmp/autocannon/`，不入库）：

| 炮 | 距离 | 改前/后 | 立体声峰值 | 5.1 峰值 | LKFS | <200 Hz | >2 kHz | 起音 10-90 % | 到半峰 | 最多声部 |
|---|---|---|---|---|---|---|---|---|---|---|
| GDF-005（38.1 mm） | 12 m | 前 | 1.059 | 1.235 | -8.8 | 84.1 % | 0.5 % | 3.4 ms | 1.3 ms | 22 |
| | | 后 | 0.844 | 0.527 | -10.2 | 69.2 % | 5.8 % | 18.5 ms | 3.7 ms | 12 |
| | 50 m | 前 | 0.423 | 0.565 | -16.8 | 84.1 % | 0.5 % | 3.4 ms | 1.3 ms | 22 |
| | | 后 | 0.494 | 0.413 | -15.6 | 70.5 % | 5.3 % | 12.0 ms | 3.6 ms | 10 |
| | 200 m | 前 | 0.106 | 0.147 | -28.9 | 84.2 % | 0.5 % | 3.4 ms | 1.3 ms | 22 |
| | | 后 | 0.342 | 0.413 | -23.4 | 85.5 % | 1.1 % | 14.8 ms | 14.5 ms | 8 |
| BMPT HE（32.4 mm） | 12 m | 前 | 0.612 | 0.714 | -15.2 | 90.8 % | 3.9 % | 1.1 ms | 0.0 ms | 13 |
| | | 后 | 0.670 | 0.449 | -13.6 | 70.4 % | 5.5 % | 14.2 ms | 3.5 ms | 15 |
| | 50 m | 前 | 0.245 | 0.326 | -23.2 | 90.9 % | 3.9 % | 1.1 ms | 0.0 ms | 13 |
| | | 后 | 0.393 | 0.314 | -19.2 | 70.5 % | 5.3 % | 17.9 ms | 3.5 ms | 13 |
| BMPT AP（35.1 mm） | 12 m | 前 | 0.612 | 0.714 | -15.2 | 90.8 % | 3.9 % | 1.1 ms | 0.0 ms | 13 |
| | | 后 | 0.678 | 0.465 | -13.4 | 70.4 % | 5.8 % | 14.9 ms | 3.6 ms | 15 |

- 3–600 m 全部不超过满刻度，最高是 GDF-005 在 3 m 的 0.995。改前 GDF-005 近处超过 1，靠限幅器压。
- 声部最多 15 个，池子是 160 个。
- 响度：BMPT 各距离都升高（12 m +1.6 到 +1.8 LU，50 m +4 LU 以上）；GDF-005 在 3 m 高 0.4 LU、50 m 高 1.2 LU，但 12 m 低 1.4 LU（换来不削波）。
- 低频占比比改前低，2 kHz 以上占比升高；起音比合成声慢，因为录音本身 4 ms 才起来，且之后电平持平。
- 只改口径（单管，12 m，5.1）：20 / 25 / 30 / 35 / 40 mm 的 100 Hz 以下电平为 -21.8 / -17.7 / -16.4 / -15.1 / -14.4 dB，单调上升。

以上是渲染测量。渲染器用线性重采样，低通是近似，没有经过 XAudio2，也没人听过。层电平、幂次都是经验值。

## 环绕声道（`src/surround.h`，离线检查 `tools/surround_check.cpp`）

- 按主输出声道的 channel mask 建扬声器布局：2.0 / 2.1 / quad / 5.1 / 7.1。设备没报 mask 时按声道数取常见布局。
- 点声源在左右相邻的两个扬声器之间做等功率平移。扩散度大（近处、体积大）时向所有扬声器均摊，总功率不变。
- LFE 只接收标了 `sub` 的层，其余层一点都不送。没有 LFE 声道时，`sub` 层均摊到所有扬声器，不丢。
- 立体声录音当成两个声源，按扩散度分开。
- 立体声输出时，后方有一段 300° 的空档，按声源的横向分量折算，正左、正右都是满偏。
- 喷气机、沙扎比、Q 标记、终极技等所有走 `jetaudio` 的声音都用同一套矩阵。

## 播放端（`src/jetaudio.cpp`）

- 低通改为一极滤波。XAudio2 的 SVF 低通在 rate/6 以上就封顶了，近处会发闷。
- 一次性声音的 voice 从 64 个加到 160 个，因为一发炮最多 11 层。`vehsound` 的待播队列从 96 加到 256。
- 主输出挂了 XAPOFX 的 `FXMasteringLimiter`（默认 release 和 loudness），防止多门炮的层叠加后削波。启动日志 `SOUND XAudio2 up: ... limiter on` 显示是否挂上了。

## 爆炸（`src/blastsound.cpp`，ini `ExplosionVolume`）

- 接管点：原版每发炮弹的爆炸声是它自己的 AmmoHitSe 预设（core+0xA70），由 0x7B4510 播放。8 个调用点（命中 0x2325EE、到时 / 定时引爆 0x23FB84 / 0x264BEF / 0x28E9CD、SolidExp 和炸弹 0x297283 / 0x297D6D / 0x297FA3、尾跳 0x233BCA）改指 `ExplodeSe`。有爆炸的弹（core+0xAF4 的 0x10、爆炸半径 core+0x788 / AmmoExplosion core+0xA20 大于 0）不放原版声，改放我们的；普通子弹、空预设、模块没武装（关掉、音量 0、声音没做好、这一帧没有监听者）、出错都走原版。不会出现「原版被拿掉但没有替代」或「两份都响」。
- 分档按爆炸半径：< 3 m `kBlastSmall`（explosion_ground_20_37），3–8 m `kBlastMid`（explosion_ground），8–16 m `kBlastBig`（art_explosion_ground），≥ 16 m `kBlastHeavy`（bomb_explosion_ground）。各层的增益、距离曲线、起始延迟、Premaster（到 5000 m）、spatialiser 的 sound size / min extent 都抄 WT 元数据，数值逐条写在 `sound_event.h` 的注释里。
- 标「ours」的（WT 元数据里没有，自己定的）：远处回声尾巴 `ex_tail`、只送 LFE 的隆隆 `ex_sub`（WT 是把整个事件按 -12 / -8 dB 送 LFE）、距离 EQ 用低通近似、重磅档的 master 0、小档和重磅档的 voice 上限、各档 `life`。
- 声音放在爆炸点，按 距离 / 340 m/s 延迟，每档有 voice 预算（最多 N 个在 life 秒内起播、cooldown 内不再起）。

## 掠过与来袭（`src/blastsound.cpp` `Flyby`，ini `FlybyVolume`）

- 每帧在游戏线程遍历一次子弹系统的链表（`*(EDF+0x20B32F0)`，哨兵 `*(sys+8)`，节点 +0x10 是 core；来源 0x704EB0 → 0x237CF0，`docs/re/bullet-pass-re.md`）。读 core 的位置 +0xB80、速度 +0xB90、加速度 +0xBA0、寿命帧 +0xAF8、爆炸半径；按 vtable 分子弹 / 炮弹 / 下落弹 / 炸弹。一帧最多走 4096 个。
- **掠过**（WT `bullet_passby` / `shell_whiz`）：算出这一帧内到达最近点、且最近距离 ≤ 120 m 的弹（已飞不到 30 m 的不算，免得自己开枪就响）。按爆炸半径分四个口径：步枪弹（无爆炸）、< 3 m 轻、3–8 m 中、≥ 8 m 重，对应 WT 的 0–31 / 31–65 / 65–140 / 140–400 mm。每档最多三四层：crack（超音速爆裂，≥ 600 m/s，中口径 ≥ 400 m/s）、bypass、whiz，中重口径另加 shell_whiz。层组增益抄 WT：crack +6、bypass 0、whiz −14、shell_whiz −7.26；shell_whiz 的距离曲线 0 m 0 / 10.5 m −6 / 20 m −80 抄 WT。每层的触发概率抄 WT（0.5 / 0.705 / 0.695 / 1）。预算：maxVoices 4、cooldown 50 ms（WT）、life 1.5 s（ours）。在最近点播放，延迟 = 到最近点的时间 + 距离 / 340。
  - ours：crack / bypass / whiz 的距离曲线 `kMiss`（0 m 0 / 20 m −6 / 120 m −30；WT 的 passby 曲线是按它自己的 3D 衰减，这里没有）、每档各层的层增益（表在 `sound_event.h` `kPassRifle` .. `kPassHeavy`）、口径按爆炸半径换算。
- **来袭**（WT `art_shells_incoming` / `bombs_incoming`）：下落陡（竖直速度 < −0.5 × 水平速度）、有爆炸半径（炸弹不要求）的弹，按当前速度和加速度解二次方程算落到耳朵高度的时间和落点；落点在 300 m 内、离落地不到 2.3 s（炮弹）/ 2.0 s（炸弹，= 素材长度）时播一次。电平：master +6、模块 +4、组 +6、art bus −16（炸弹另 +6 GainEffect）；距离曲线 0 m 0 → 600.28 m −80，EQ 22 kHz → 103.1 m 12 kHz → 400 m 1.6 kHz，按落点距离算；70 % 概率；maxVoices 炮弹 4 / 炸弹 1，cooldown 200 ms，都抄 WT。同一发 4 s 内只判一次。声音放在弹当前位置。
  - ours：300 m 的判定半径、陡度阈值、提前量用素材长度。

## 命中装甲 / 跳弹 / 未击穿（`src/blastsound.cpp` `HitSeen`，ini `ExplosionVolume`；逆向见 `docs/re/hit-sound-re.md`）

- 接管点：每发弹的命中都由 0x230CA0 记录（参数里有被击物体的 body id、命中点、面法线）。4 个调用点（飞行步 0x2321B0 的 0x23238F / 0x23256D，首帧扫掠 0x233CB0 的 0x23403B / 0x234210）改指 `HitSeen`：先跑原版记录，再用 0x108260 取物体，按 RTTI 层级查装甲白名单（载具、机器人及其装备、运输船、移动要塞、UFO / 母舰 / 时间船及其部件、德洛伊、无人机、轰炸机、发电塔、哨戒炮、诱饵等 35 个类，按 vtable 缓存）。
- 普通弹（SolidBullet01 / Rail，或没有爆炸半径的 SolidExp / Grenade）打到装甲：
  - 按类定口径：SolidBullet01 是子弹，其余是重弹（EDF 没有口径字段）。
  - 按 AmmoIsPenetration（core+0xAF4 0x100）定击穿；按入射角定跳弹：|cos| < 0.26（偏离法线约 75°，ours）且没击穿。
  - 子弹 → `hit_mgun`（跳弹 `rico_mgun`）；重弹 → `hit_big_unpierce`（跳弹 `rico`，击穿 `hit_pierce`）。
  - 飞行步里命中后，同一次调用会在 0x2325EE 放原版 AmmoHitSe（一帧一次；条件 0x400 置位、0x20 清、击穿 0x100 清或带 0x4、core+0xB04 ≠ 3）。`HitSeen` 按同一条件给这发弹打标，`Take` 见标就拿掉原版那一声：原版命中声和我们的只响一个。首帧扫掠那两处后面没有原版命中声，只放我们的。
- 爆炸弹打到装甲：爆炸照旧（kBlast*），按档在上面叠 `hit_small_unpierce`（小档）/ `hit_aphe_mid`（中档）/ `hit_aphe_big`（大档、重磅档）的冲击层和远处层。
- 数值抄 WT：hit_mgun master −4、tank_hit_bullet −6 +10、0 m 0 → 500 m −80、0–200 m 触发、maxVoices 4；rico_mgun +3.84 半音、bullet_whiz 曲线 0 / 11.7 m −3.9 / 23.5 m −11.2 / 60.9 m −16.3 / 98.4 m −80；unpierce gain −22、冲击层 −5 +10、0 m +6 → 23.8 m −2 → 47.7 m −11.6 → 124 m −16.8 → 200.8 m −80、dull 层 0.18 / 0.2 s 起、−6 半音；hit_big master +6 gain −16、冲击层 0 → 99.5 m −2.9 → 500 m −80、远处层 0.19 s 起 −80 → 100 m +10 → 500 m −80；spatialiser 4 m / 80°；maxVoices 3。
  - ours：EQ 用低通近似（22 kHz → 500 m 4 kHz）、跳弹角阈值、rico 两层的距离曲线、pierce 借用 unpierce 的数值（WT 的 hit_ap 是车内玩家自己被击穿的声音）、各类的 cooldown 和 life。
- 不接管的：没有物体（打地面、建筑：原版地面材质声照旧）、物体不在白名单（虫、人、步兵）、激光 / 火焰 / 导弹等别的弹类、模块没武装、出错。被击目标自己的受击声（UFO 0x52E110 / 0x5038D0、移动要塞 0x4C60E0 在伤害够大或死亡时放自己的预设）是目标的反应，不是弹的命中声，保留。

## 炮塔与装填（`src/jetaudio.cpp` `kWtFor`）

- 原来合成的 `turret`（炮塔转动循环）、`turret_stop`、`reload_breech_open`、`reload_eject`、`reload_load`、`reload_shell_ram`、`reload_close` 换成 WT 录音：`turret_turn_loop_1`、`turret_klank_01..03`、`reloading_open` / `reloading_eject_shell` / `reloading_insert_projectile`（推弹和分装的推弹丸共用）/ `reloading_close` 各 4 个变体。
- 这些 clip 不是 FMOD 事件，没有 WT 的 dB 可抄；载具的混音是按各 clip 的 `kClipPeak` 定的，所以一组按一个增益拉到那个峰值（ours）。单发轮流用变体，循环用第一个（插件拷一份已调好电平的）。
- 玩家自己放的 `EDF6VehicleCrew_veh_<名字>.wav` 仍然优先。组没读到时（启动日志那一行 missing）这个 clip 不出声，不回到合成音。
- 时机、音量组（`VehicleTurretVolume` / `VehicleReloadVolume`）、转速调音高都不变，ini 键的含义不变。
- `reload_charge`（装药模块）、`reload_primer`（底火）WT 素材里没有对应的，仍是合成音。已在 War Thunder 全部 bank（`D:\Steam\steamapps\common\War Thunder\sound\*.bank`，含 masterbank.strings）按名字扫过 primer / propellant / powder / charge：只有步兵语音的 melee_charge、海战的 depth_charges 和 KV-220 引擎的 charger loop，坦克装填只有 open / eject / insert / close 和若干枪械的 reload。

## 联机

- 远端玩家开炮：沿用第一段的路径（`vehsound` 按收到的射击计数补射击声，走同一套事件）。
- 爆炸、掠过、来袭：远端玩家的弹在本机是游戏自己的副本，走同样的命中 / 引爆调用，也在同一条子弹链表里。所以听到的一样，不加任何消息。
- 喷气机引擎的油门杆（`src/jet_lever_net.cpp`，线格式与节流 `src/jet_lever_protocol.h`，离线测试 `tests/jet_lever_net_test.cpp`）：
  - 已注册的喷气机（原版任务里 NPC 开的、玩家开的）只有一台机器在跑（`OnlineRunsHere`），别的机器上是原生同步的副本，没有插件飞控，也就没有油门杆。由跑它的那台机器把杆发出去：NPC 的取飞控的杆（`wing_engine.h`），玩家的取油门。插件自己造的未注册副本（呼叫来的战机）每台机器各自飞、各有各的杆，不发。
  - 通道 `AFJL`（`plugin_net.h` 注册表，`support_net.cpp` 注册），状态消息（`StateStream::jetLever`，键 = 发送方的槽位；不可靠、只留最新）。44 字节：魔数、版本、喷气机的 NetId、杆量化成 1 字节（保留加力：> 0.95 的杆量化后仍 > 0.95）、标志（旋翼 / 停着 / 没人开）。
  - 发送节流：杆变化 ≥ 6/255 且距上次 ≥ 100 ms 才发；加力点燃 / 熄灭、标志变化立刻发；不变时每秒一次心跳。新成员进房时下一帧全部重发。3.5 s 没收到就当没听到。
  - 收方只认跑它的那台机器发来的：座位 0 是玩家就要求是那个玩家的机器，否则必须是房主。
  - 收方的引擎声（`jetsound.cpp`）、加力和尾焰（`JetFlames`）都读同步来的杆。原来按速度和加速度估油门、≥ 240 m/s 开加力的那段已删掉。没收到杆的有人坐的喷气机只放怠速，不估。
  - 房间协议升到 22（`mod_room.h`），旧版本进不了房。

## 引擎（`src/sound_engine.h`，离线检查 `tools/sound_engine_check.cpp`；播放 `src/jetsound.cpp`、`src/vehsound.cpp`）

原来插件合成的喷气机轰鸣 / 涡轮啸叫（含 `_jet.wav` 替换）、坦克 / 轻车 / 摩托引擎的 idle / load 两层和履带声全部删掉，换成战雷的分层引擎。不叠加：两套不会同时响。ini 的 `JetSoundVolume`、`VehicleEngineVolume` 含义不变，仍是这两类的音量。

**模型**：一个引擎是一个事件，事件由若干组组成，每组是若干条循环录音（每条一个 XAudio2 声道，`jetaudio` 的 `OpenWtLoop`）。
- 每层在自己的参数（rpm、负荷、加力、车速）区间内交叉淡入淡出，音高随参数走（FMOD autopitch）。
- 组的增益随距离、指向锥角（声源正前 0°、正后 180°）和参数变化；组可以有随锥角 / 参数的音高。
- 参数越过某点时放一次性声：柴油的负荷切换、涡轮泄压、汽油的轰油门 / 收油、加力点火、履带停下、轮子起步。
- 层的增益高于 -60 dB 才开声道，低于 -66 dB 才关（不抖）。

**数值来源**：`GaijinEntertainment/fmod_studio_warthunder_for_modders` 的元数据——
- 喷气机：`Master/aircraft/engines/engine05_ej200_WEP`（自己飞的）、`engine05_ej200_WEP_ai` 与嵌套的 `engine_jet_far_ai`（别的飞机）。组：后向（idle / max）、侧向（idle / max）、加力（涡轮啸叫组在 PC 版里被排除，见「飞过、风声和机体」），AI 另有 moan、rip_air、远处低频 / 高频层与接近声。
- 地面：`Master/ground/engines/abrams`（燃气轮机）、`leo2a5`（柴油）、`m8`（汽油），`tracks_heavy` / `tracks_wheels`（自己的履带 / 轮子），`tracks_ai_heavy` / `tracks_ai_wheels` 与 `ai/abrams`、`ai/leo2a5`、`ai/m8`（别人的）。
- 抄的是各 sheet 的区间与淡入淡出、乐器音量 / 音高 / autopitch、组的 GainEffect 与音高自动化（Distance、EventConeAngle、参数）、spatialiser 的最小 / 最大距离与多普勒比例、各 master 与 bus。逐条写在 `sound_engine.h` 注释里。

**谁听哪个事件**（战雷的分法）：本机玩家坐在里面（任何座位）的那辆用玩家事件（自己的距离曲线就是混音）；其他一律用 AI 事件（NPC 和联机的其他玩家；FMOD 的反比衰减夹在 min / max 之间，再乘它的距离曲线）。上下车换事件时关掉旧声道。

**参数从哪来（ours）**：
- 地面载具：CarBase 的引擎（`0x676370` 那条）按车类名查 `engine::kDrives` 选燃气轮机 / 柴油 / 汽油和履带 / 轮子：505（Blacker）、601、603 防空车是燃气轮机（像 M1），403、404（泰坦）、510 Maser 是履带柴油，402 火箭车是轮式柴油，`Car` 类是汽油，503 / 511 摩托是汽油双缸、音高 ×1.25（按车类名分，ours）。
  - rpm 0..100：车速经变速箱换算（各挡顶速按 0.7 倍递减，88 升挡、40 降挡；起步离合打滑不低于 20 + 60 × 油门；停着回怠速 5；换挡瞬间负荷掉一下）。倒车（沿车头方向的速度往后超过 1 km/h）照战雷只用 1 个倒挡：传动比按顶速的 0.75 算，整段倒车都在这一挡，离合打滑下限和 1 挡一样，所以转速偏高；进出倒挡算一次换挡，负荷掉一下。刹车（往前走着拉后杆）仍走前进挡往下降。燃气轮机没有挡，rpm 跟油门（和保持的车速）走，带涡轮迟滞。
  - 负荷 = 原版引擎自己的油门 `+0x1A80`。履带速度加上转向（`kTrackHalf × 转角速度`），原地转向也有履带声。
  - 驾驶位有人时引擎起转、离开时停转（柴油停机放 `di_off`）。没人开但还在滑行时，履带 / 轮子仍按车速响。
- 喷气机：rpm 800 怠速 .. 2600 军推 .. 2750 加力，按油门 spool（约 4 s 从怠速到满）；加力份额（wep）点燃 / 熄灭各有过渡，点燃时放 `jet_ab_start`。
  - 自己飞：玩家飞行状态的油门 / 加力；停着（速度 < 3）怠速。
  - NPC：插件自己的飞控（`src/wing_engine.h`，`JetSteer` 每帧调用，离线检查 `tools/wing_engine_check.cpp`）。和玩家战机同一套油门语义：0..1 是满推力的份额，0.55 维持平飞巡航，> 0.95 开加力。
    - 油门杆每秒最多走 1.5，跟随飞控这一帧真正下的推力指令：按 v² 算的阻力份额（巡航时 0.55），加上逼近目标速度所用的推力（稳定爬升 / 转弯时就是它们吃掉的部分）。
    - 推力指令饱和就开加力：加速冲向攻击速度、陡爬升（60°）、持续 5 g 转弯、带转弯追击（229 / 235 m/s）。平飞保持攻击速度、快速巡航不再加速、俯冲减速时熄火。不按速度门槛判断。
    - 同一根油门杆也驱动尾焰（`JetFlames`）。
  - 旋翼起飞的插件喷气机（不是原版直升机，原版直升机不动）：功率取 Hover 的 power，悬停不掉到怠速。
  - 联机时别的机器跑的（已注册的 NPC 战机、别的玩家开的）：读跑它的机器同步来的油门杆（见「联机」），加力同一个阈值；没收到时有人坐只放怠速，不按速度估。
  - AI 事件的 rpm 表只到 2400，玩家的范围线性映射过去。

**空间化**：
- 声速延迟：每台记最近 640 帧（10 s）的位置 / 速度 / 机头 / 参数，按「传播时间 = 样本年龄」取当时的样本来发声（推迟时间），远处的飞机先看到后听到。
- 多普勒按事件的比例（喷气机 AI 按锥角），扩散度 `surround::SpreadAt`，空气低通按距离，左右 / 前后走 `surround.h` 的输出矩阵（立体声到 7.1）。
- 地面声源放在车体中心后 2 m、上 1 m 的引擎舱。

**电平（ours）**：`kTrimDb = -2`，按录音实测定（`Hear` 出来的各层增益乘各录音 RMS，骑乘镜头 14 m、在后方）：
- 自己的坦克满负荷比同距离 75 mm 炮声的前 0.3 s 低 14 dB，怠速低 22 dB；
- 自己的喷气机满功率在后方 15 m 比 75 mm 炮声低 16 dB。
- 战雷数据里自己飞机开加力时后向 max 层压低 6 dB、换成加力层，所以总响度和军推差不多、音色变了（不是更响）。

**日志**：`Debug=1` 时自己的载具、`Debug=2` 时所有载具每 2 s 一行 `SOUND jet ...` / `SOUND vehicle ...`：类名、事件（own / ai）、引擎种类、挡位、rpm、负荷、车速、距离、锥角、延迟、每层增益、开着的声道数和全插件的循环声道数。载具行还带沿车头的有符号车速、驾驶员此刻在踩油门 / 刹车 / 松杆（driving / braking / coasting，按座位 0 的左摇杆 Y 对比行驶方向），倒挡记作 `gear R`；刹车、开动、松杆或进出倒挡时立即补记一行（带 `now: brake` 之类，最快 250 ms 一行），不只靠 2 s 采样，因为一次刹车通常不到 2 s 就结束。

**实机（2026-11-26，`Debug=2`，build eec80a5259，测试场后台 autopilot）**：
- 自己的 403 怠速：diesel，3 声道，引擎层 0.118 / 0.106 / … / 0.043，14 m、锥角 168、延迟 0.05 s。
- AI 404：4 挡 rpm 78 负荷 0.40、38 km/h，履带层 0.074；2 挡 rpm 83 负荷 1.00、20 km/h。AI 轿车（Grape）汽油机怠速；柴油换挡 one-shot 触发 108 次。
- 没人坐的 403：`on 0.00`、0 声道（熄火不出声）。
- 自己的 403 行驶（ini `TestDriveCycle=1`：插件按固定循环写驾驶位油门，因为后台 autopilot 按 W 开不动坦克）：
  - 满油门：1 挡 rpm 52 负荷 0.97、8 km/h → 4 挡 rpm 83、43 km/h → 5 挡 rpm 61→68、45→50 km/h。换挡 one-shot 97 / 98 每挡触发一次。
  - 引擎层随 rpm 交叉：怠速层 0.119 / 0.107 → 0，高负荷层 0.169 / 0.141 → 0.215 / 0.209。
  - 履带层随车速切换：8 km/h 低速层 0.336，43–50 km/h 中速层 0.166 → 0.237。
  - 40% 巡航：负荷 0.72，降挡 5→4→3，20–25 km/h，低速履带层 0.472。
- AI 战机 rpm 1884→2277：270 m 延迟 0.81 s、多普勒 0.82；1924 m 延迟 5.67 s（≈340 m/s）；411 m 多普勒 0.93。每架 1–5 声道，全插件循环 20–25 个。
- 自己的战机：停机 rpm 800，3 声道；点火 one-shot 在 16 m（0.126）；W 推油门约 4 s 内 rpm 1567→2575→2750、wep 1.00，95 m/s 起飞，满功率 4–5 声道；松开后 wep 0.23→0、rpm 2600→2157，后向加力层 0.117→0、军推层 0.451→0.525。

## 引擎的混音（`src/jet_mix.h`，离线检查 `tools/jet_mix_check.cpp`、`tools/jetsound_check.cpp`；2026-11-27）

用户原话（2026-11-27）：「这个声音你照抄战雷怎么实现的吧，飞机的声音好怪。而且怎么突然有声，突然没声，距离限制这么死吗」。

分层、交叉淡化、按转速变调、声速延迟、多普勒在上一节已经照战雷做了；「突然有声 / 突然没声」出在这些层之上的混音，有四个原因：

1. 声道在飞机第一次被看到的那一帧就按满音量打开、在它消失的那一帧（删除、坠毁、发动机关、200 ms 没更新）按满音量销毁，没有淡入淡出。战雷（FMOD）的事件启停有 AHDSR 包络，不会满音量开关。
2. 飞机消失时，它的声音其实还在路上（2 km 外要 5.9 s），但声道当场被关，后面延迟的那段声音整段丢掉。
3. AI 事件的 1/d 衰减只到最大距离 3000 m，之后**保持不变**：8 km 外的飞机和 3 km 时一样响（约 -44 dB），直到被删除那一刻突然没了；新刷出来的远处支援机也是突然出现。FMOD 在最大距离外直接剔除事件，我们这里改成继续 1/d、再平滑收到 0。
4. 先到先得：32 个条目、256 个声道谁先来谁占，近处新来的飞机可能因为满了而完全没声，远处的反而占着。战雷（FMOD）是每个事件限最多实例数、按音量抢最小的那个，虚拟声道按可听度排。

现在（`Mix`，每帧一次把所有飞机放在一起混）：

- **淡入淡出**（`Presence`、smoothstep 形状）：新听到的飞机 `JetSoundFade`（默认 1.5 s）从 0 升到它的音量；被排出或消失的同样淡出到 0 再关声道。坠毁的按 0.25 s（爆炸盖着）。
- **声音传到再淡出**（`Caught`）：消失的飞机继续按它的轨迹播放，直到最后一个样本的声音到达镜头，再淡出、释放条目。
- **远距离**（`FarGain`）：AI 定位曲线的末端（2504 m；2026-11-27 前是 3000 m）以外继续 1/d（与那里连续），从 `JetSoundFar` 的一半（默认 4 km）开始余弦收到 `JetSoundFar`（默认 8 km）处为 0。离线算出满推力机尾方向的 AI 音量：100 m 0.834、1 km 0.023、3 km 0.0075、6 km 0.0019，相邻 1 m 最大变化 1.3%；整个事件的声道飞近时约 6.5 km 开、飞远时约 7.0 km 关（开关阈值不同，同一距离不会来回抖）。
- **全部发声**（2026-11-27 起；之前固定 32 个条目、默认只混最响的 12 架）：每架飞机一个条目，来一架在堆上建一个（不进镜像），没有架数上限，只受声道池限制（见下节「声道的上限」）。
- **按响度排名**（`Rank`）：只在两种情况下起作用。一是 ini 显式设了 `JetSoundMostHeard`（大于 0）：只混最响的那么多架。二是声道池不够用：每帧按「此刻听到的音量」（淡入前）从响到轻排，每架按它真正要开的层数占声道，放得下的进，放不下的跳过、让给后面层数少的。已在听的有 +3 dB 余量（差不多响时不来回换）；没排进的淡出。声道池（1024）用完时，新来的飞机占用「已排出、已淡完、比它远 1.41 倍以上」的最远那架的条目。

ini（热重载，改了下一帧生效，可在一局里来回对比）：

| 键 | 默认 | 作用 |
| --- | --- | --- |
| `JetSoundFade` | 1.5 | 淡入 / 淡出秒数；0 = 旧行为（当场开关） |
| `JetSoundFar` | 8000 | 远处收到 0 的距离（m）；0 = 旧行为（3 km 外保持不变） |
| `JetSoundMostHeard` | 0 | 0 = 全部发声（只受声道池限制）；1–1024 = 只混最响的这么多架 |

联机：混音全在本机做，客机上的飞机（本机飞的 NPC，或经 `jet_lever_net` 听到油门的登记机）走同一个 `Mix`，客机也有。

### 试听点（实机，`Debug=1`）

一局里改 ini 对比即可，不用重开游戏：

- 召一批支援机，站着看它们从远处飞来、飞走：`JetSoundFade=0` / `JetSoundFar=0`（旧）对比默认值。旧的应能听到远处保持不变的底噪、刷出 / 删除时的跳变；新的应从远处渐渐出现、渐渐消失。
- 一架飞机在 1–2 km 外被击落或回收：看到消失后还应听到几秒（声音在路上），然后淡出。日志：`SOUND jet ai: not seen for … ms, heard on …`、`its last sound heard (… m), fading out`。
- 空中十几架时把 `JetSoundMostHeard` 改成 2：只剩最近的两架，近处来一架时日志有 `ranked in` / `ranked out, fading`，不应有咔嗒声；改回 0 应全部重新淡入。
- `Debug=2` 时每架每 2 s 一行，含 `far`（远距离增益）、`presence`（淡入程度）、`ranked out` / `gone`。

## 声道的上限（`src/jetaudio.h` `kLoopPool`，实测 `tools/jet_voice_bench.cpp`；2026-11-27）

用户原话（2026-11-27）：「同时发声的名额有 32 个，全发声不行吗，为什么非得 32 个，电脑这么垃圾吗」。

32 是插件自己的表大小，不是机器或 XAudio2 的限制，已去掉。XAudio2 本身没有固定的声道数上限，代价只是 CPU。实测方法：走插件自己的播放路径（`jetaudio.cpp`：同一个引擎、主声道和限幅器，`OpenWtLoop` 开、每帧按 `SetLoop` 设音调 / 低通 / 位置），同时开 N 个战雷满推机尾录音（`jet_max_rear_1.wav`，单声道 48 kHz）的循环声道，各跑 3 s。

机器：Ryzen 7 9800X3D（16 逻辑核）。全部创建成功，全程 0 次爆音（glitch）。

| 声道数 | XAudio2 音频线程占用 | 每帧设参（游戏线程） |
| ---: | ---: | ---: |
| 64 | 1.3% | 约 25 µs |
| 128 | 2.8% | 57–81 µs |
| 256 | 4.2–4.5% | 81–102 µs |
| 512 | 7.5–8% | 155 µs |
| 1024 | 14.0% | 277–301 µs |
| 2048 | 27.3% | 500–573 µs |

（2048 那行是临时把池子改成 2048 测的；音频线程占用取自 `IXAudio2::GetPerformanceData`，是 XAudio2 处理线程占一个核的比例。）

定的值：

- 声道池 `kLoopPool` = 1024（喷气机、载具引擎、炮塔共用）：1024 个声道时音频线程占一个核的 14%、每帧设参约 0.3 ms，弱一半的 CPU 也还有余量；再往上到 2048 时音频线程占到四分之一个核，游戏线程每帧多 0.5 ms，没必要。一架飞机实际开 1–4 层（远处只剩 1–2 层；离线检查 40 架在 1–4.9 km 时共 57 个声道），1024 足够全场几百架同时发声。
- `JetSoundMostHeard` 默认 0 = 全部发声。池子满了才按响度排（见上节），这时最轻的那几架让出声道，而不是先来先占。
- 重跑：`cmake --build build --target jet_voice_bench`，在仓库根目录运行 `build\jet_voice_bench.exe [秒数]`（要有音频输出设备，不是 ctest）。

## 飞过、风声和机体（`src/jet_air.h`，播放 `src/jetsound.cpp`，离线检查 `tools/jetsound_check.cpp`；2026-11-27）

用户原话（2026-11-27）：「声音『怪』 加飞过时的呼啸声和风声 都抄战雷的」。

### 引擎层逐项对照战雷（`sound_engine.h`）

战雷工程里一部分轨道 / 效果挂了 `excludedPlatforms` = `{79817437-9e34-4b5a-8618-959c7e404103}`。这个平台是 PC：只出现在被排除轨道里的录音，提取出来的 PC 版 bank 里一条都没有。所以 PC 版游戏里这些东西不存在，照抄时也要去掉。

| 项 | 改前（64ddb7be） | 现在（战雷 PC） |
| --- | --- | --- |
| AI 距离衰减 | FMOD 1/d，100–3000 m | 没有 rolloff（min/max 只是参数范围）；premaster 定位预设的距离曲线 0 m +10、496 m +4、2504 m -10 dB |
| AI bus | -20 | aircraft_jet -14、engines_ai -14，is_enemy 友军 -2 |
| AI 侧向组 side_ai | 0 dB | +8，低通随距离 22 kHz → 3 km 处 20 Hz |
| AI 前向 moan | 按 rpm、0 dB | 按 speed_relative 150/200–800、+6，不随 rpm 变调 |
| AI rip_air（加力轰鸣） | 0 dB，按速度份额 | +10，按 speed_relative |
| AI 远处层 | far_low、far 同组 +7 | 分组：far_low +7（随负荷变调）、far +7 随机 ±4.5 半音、approach +11。远处事件的 GainEffect -26 在 PC 上排除，本轮中途误加过，已去掉 |
| AI 主音高 / 方向 | 无 | 随机 6.5 半音；按听者朝向 0° 0 dB、180° +4 dB |
| 玩家涡轮组 rear_（5 层） | 有 | PC 上排除，删除 |
| 玩家主 Multiband EQ 低通 | （中途加过） | PC 上排除，不用 |
| 玩家多普勒 | 固定 0.54 | 按锥角 0° 30%、180° 60% |
| 玩家后向组 | 0 | -2（zoom 0：机外视角） |
| 玩家侧向 / 加力组 | 无过载项 | 随过载（g）增益 |
| -80 dB | 无 | 单条曲线 ≤ -80 dB 才静音，总和不截断（不然 1266 m 处有 6% 的台阶） |

总电平（ours）：各 bus 到 outside 的总和都放在 `kJetTrimDb = kTrimDb - 6` 之下，所以自己的飞机仍是之前实测的 -22 dB，别的声音按战雷的比例跟它对齐。

### 新加的层

- **飞过呼啸**（`jet_plane_passby`，bus passbys -18、事件 +6）：
  - 近 / 中 / 远三轨。近轨在时间线 0.4 s 处起，按距离 0.42 m -3 dB、300 m -10 dB；中轨 -6；远轨（尾音）-2。
  - 600 km/h 以上加 passby_jet_close（两份相加，-0 / -3 dB）。
  - 最多同时 3 个（战雷 maxVoices）。满了抢最远的那个，但只在它比新来的远时抢。
  - 录音轮流选变体，单声道，空间扩散按 sound size 10 m、最小 120°。
- **压低**（混音快照 `engines_ai`）：
  - 呼啸响着时，除自己以外的飞机引擎 -23 dB × 强度（attack 0.5 s、保持到 2 s、release 0.5 s），取最深的那个。
- **风声**（`wind`，bus noises -32 / aircraft +10 / engines -4，事件 -6）：
  - 自己的飞机才有。`wind_low` / `wind_hi_4` 按速度份额交叉（16.98–89.57%）。
  - 增益随速度份额走（0% -19.5 dB → 100% 0 dB）。
  - 再乘空速曲线：150 km/h -80、575 -6、1000 km/h 0 dB。
- **机体震颤**（`vibration_overload`，同一 bus，事件 -14）：
  - 自己的飞机才有。1 g 以下无声，1 g 到 8 g 渐强到满。

### 我们自己定的（ours）

- 飞过的触发：
  - 只对别的飞机：在听、没消失，与镜头的相对速度至少 300 km/h。
  - 按直线外推最近点：最近距离 < 300 m，且 0.8 s 内到达时开始。
  - 每过一次只响一次，过了最近点才重新待命。
- 风声 / 震颤的参数：
  - 战雷的 wind 参数 `speed`（0..100）当成「最高速的百分比」，`distance`（150..1000）当成空速 km/h。
  - 过载按机体加速度 + 重力算 g，平滑 0.2；1 g 到 8 g 映射到参数 0..1。
- 低通（`JetSoundWtLowpass`）：
  - 有战雷低通的层用它的截止频率（对数插值）；没有的用插件按距离变闷。
- speed_relative：按「声源对镜头的相对速度，m/s」喂（战雷表 0..800），单位没有文档。
- `JetSoundAirVolume`：风声 / 震颤的倍数，默认 1 = 战雷原值。原值在机外视角下比引擎小约 39 dB，听不见（离线 A/B：`player_B_air_only` -54.5 dBFS 对引擎 -15.5 dBFS）。战雷里风声主要在座舱视角听，那时引擎被座舱快照压低；插件只有机外视角。

### 没做的 / 不知道的

- 没做：
  - 各组的 shelf / 高通、premaster 的 EQ 与 ThreeEQ（马赫）、engines bus 的压缩器。
  - 玩家的 N1_ 组（PC 排除）和 on_ground（跑道上，录音没提取）。
  - 飞过录音的立体声：素材是单声道。
  - 声速延迟只用在引擎上：飞过按镜头此刻看到的位置触发和定位。

### ini（热重载，一局里来回切）

| 键 | 默认 | 作用 |
| --- | --- | --- |
| `JetSoundPassby` | 1 | 飞过呼啸 |
| `JetSoundPassbyDuck` | 1 | 呼啸时压低别的飞机引擎 23 dB |
| `JetSoundWind` | 1 | 自己飞机的风声 |
| `JetSoundOverload` | 1 | 自己飞机拉过载的机体震颤 |
| `JetSoundAirVolume` | 1.0 | 风声 / 震颤倍数（0–30，ours） |
| `JetSoundWtLowpass` | 1 | 0 = 只按距离统一变闷（之前的做法） |

### 离线 A/B

- 命令：`python tools/jetsound_ab.py [--old <rev>]`（默认 A = 64ddb7be 的 `sound_engine.h`）。
- 输出：`build/jetsound_ab/*.wav` 和 `README.txt`，所有文件用同一个增益，可以直接比响度。
- 场景：
  - `ai_distance`：50 m–6 km，机尾方向。
  - `ai_angle`：300 m，锥角 0–180°。
  - `ai_rpm`：200 m 侧面，怠速到满推。
  - `player`：追尾镜头 15 m，怠速 → 军推 → 加力，450 → 1100 km/h，4 g / 8 g。
  - 三组 `flyby_*`：50 m / 150 m 外，900 / 450 km/h。
  - B 另有 `_B_engine_only`（不带呼啸 / 风声）和 `_B_air_only`（只有呼啸或风声）。
- 混音是简化的：单声道，线性重采样，单极低通，不做声速延迟。

机尾方向满推的 AI（A / B，dBFS rms）：

| 距离 | A | B |
| --- | --- | --- |
| 50 m | -13.1 | -12.9 |
| 300 m | -26.5 | -21.4 |
| 1000 m | -39.8 | -36.1 |
| 2000 m | -44.5 | -41.1 |
| 3000 m | -49.6 | -47.4 |
| 6000 m | -60.2 | -58.7 |

### 试听点（实机）

- 站着看一批支援机从头顶 / 身边 50–300 m 飞过：
  - 呼啸应在最近点前后响起，引擎同时被压低一下。
  - `JetSoundPassby=0`、`JetSoundPassbyDuck=0` 分别对比。
- 自己开战机加速到 900 km/h 以上，再拉 5 g 以上：
  - 默认（`JetSoundAirVolume=1`）基本听不到风声和震颤，这是战雷的原混音。
  - 调到 10–30 听音色。定不定一个非 1 的默认值要实机听过再决定。
- 远处 1–3 km 的 AI 机群：B 比 A 响 3–5 dB（定位曲线代替 1/d），2.5 km 外开始按 1/d 收。
- 自己的飞机从机头方向听：涡轮啸叫组没了，音色比之前少一层高频，确认不「怪」。

## 没做的

- 原版直升机的旋翼声不换（保持原版）。

## 实机数据：炮声 / 命中 / 爆炸（Debug=1，2026-11-26）

Debug 日志的两种行：`SOUND event <名>: N layer(s) at D m; first gain … side … front … spread … rate … cutoff … Hz; matrix [...] (N ch)`（同名每 2 s 至多一行）与每 5 s 一行的 `SOUND stats 5 s: one-shots started X dropped Y, busy peak P/160; loops open O peak Q/96, none free Z; limiter on|off, N ch; 名=次数 ...`。计数里：`stock_hit_kept` 是原版命中声真的起播（预设有 bank），`stock_hit_taken` / `stock_blast_taken` 是被我们顶替的，`stock_silent` / `stock_silent_armour` 是原版预设本来就没声音（后者是命中装甲、只响我们的），`stock_se` 是全部原版预设起播（0x7AA8C0 探针），`stock_se_held` 是载具扣住的预设仍起播（应为 0）。

- 第一轮（测试场狂战士波次 + 3 辆 NPC 403 + 3 队士兵，`tools/perfrun.py swarm:e602_berserker:4:12:0.3`，120 s，DLL sha256 836b6fc0…，日志 loading 行 build 4b0eacb451 与之相符）：
  - 挂钩：`HOOK blast sound=1 (8/8)`、`HOOK armour hit sound=1 (4/4)`、`HOOK stock sound probe (Debug) 4/4`；`War Thunder's: 78 of 78 groups`。
  - 出现的事件：12mm_m2_ai / _last（NPC 机枪）、hit_mgun 53、rico_mgun 9、hit_pierce 8、passby 2、turret_loop 16 / turret_stop 14、reload_insert 31。
  - 27 个 5 s 窗口：one-shots dropped 全 0，busy 峰值 ≤ 5/160，loops 峰值 9/96、none free 全 0，限幅器 on（2 声道）；`stock_se_held` 全程 0。
  - 这一轮坦克只开了同轴机枪、场上没有爆炸弹：主炮、爆炸、来袭、装甲上的爆炸层没有触发，留给下一轮（坦克炮击 + 火箭 / 榴弹，打狂战士）。
  - 发现计数错位：`Take` 先看预设有没有 bank 再取标记，没声音的原版预设被记成 `stock_hit_kept`、标记留着过期，`stock_hit_taken` 恒为 0，证明不了「不两个都响」。已改成先取标记、再分「真起播」和「本来没声音」计数（见上一段）。
- 第二轮（一次启动两段：`perfrun "blast:e602_berserker:4:12:0.3,warm=40" "blast,warm=30"`，各 90 s；DLL sha256 a2dff479…，loading 行 build 64dace3607 相符；两段约 58 fps）：
  - 狂战士段 15 个窗口合计：hit_mgun 217、rico_mgun 15、hit_aphe_big 22（喀秋莎火箭打在狂战士上：爆炸上叠装甲层）、art_explosion_ground 40、`stock_blast_taken` 112、`stock_silent_armour` 855、`stock_hit_taken` 0、`stock_hit_kept` 0。
  - 蚂蚁段：hit_mgun 394、rico_mgun 76（打到友军载具）、art_explosion_ground 22、passby 1、`stock_blast_taken` 64、`stock_hit_kept` 374（蚂蚁不是装甲：原版命中声照响，正确）、`stock_silent` 4467、`stock_silent_armour` 889、`stock_hit_taken` 0。
  - 不双响：命中装甲的 1744 次里，原版预设全是「本来没声音」（`stock_silent_armour`），只响我们的；没有一次「原版真起播又被标成我们的」（`stock_hit_kept` 只出现在非装甲命中上）。爆炸：被顶替的 176 次原版爆炸声都没有起播，我们响 62 次，其余被爆炸预算丢掉（`kBlastBudget`：每档同时在响的至多 6 / 4 / 4 / 3 个，各有冷却与寿命；喀秋莎一次齐射十几发落在同一处），没有双响。
  - 声部：one-shots dropped 全 0，busy 峰值 93 / 118 of 160，loops 峰值 38/96、none free 0，限幅器 on（2 声道）。`stock_se_held` 0。
  - 没触发的：战雷主炮事件（这几段的 NPC 坦克是 403 电磁炮：`Bore::rail` 走插件自己的电磁炮声 `Report`，没有战雷事件；那条路原来不记 Debug，已补 `report_rail` / `report_other`）、榴弹炮（伤害统计里 NPC 榴弹炮一发没开）、来袭（喀秋莎火箭弹道平，没有陡落到耳边 300 m 内的弹）、hit_aphe_mid。
- 第三轮（测试场自定义方案 wtfx，只用已装载具：玩家坐停放的泰坦 `TestBoardVehicle=404_Tank`，进任务 20 s 起每 9 s 开一炮；狂战士波次；友军 PzH2000×2、X-Morph 中型自行火炮×2、插件榴弹炮、突击虎、X-Morph 中型坦克×2、BMPT；120 s 29 个窗口；DLL build ad369a8917，loading 行相符）：
  - 战雷主炮事件触发了：泰坦主炮 `128mm_pak44_ai` 10 次（9 层，47 m，矩阵 [0.30 0.31]），NPC 榴弹炮 `150mm_sfh_18_ai` 41 次（8 层）；装填 reload_open 10 / insert 18 / close 9，炮塔 turret_loop 43 / stop 42，passby 153。
  - 爆炸：bomb_explosion_ground 47、art_explosion_ground 3、explosion_ground 2，`stock_blast_taken` 54；hit_aphe_big 20（`stock_silent_armour` 44），`stock_hit_taken` 0、`stock_hit_kept` 0：不双响。
  - 声部：dropped 0，busy 峰值 66/160，loops 40/96、none free 0，限幅器 on。
  - 没触发：来袭（41 次榴弹炮齐射、14 处爆炸落在耳边 300 m 内，一次也没过「陡落」条件；插件榴弹炮 240 m/s，按 g≈14.4 m/s² 低伸弹道要 3 km 以上落角才过 26.6°，所以加了 Debug 计数 `incoming_flat_under10deg` / `_under20deg` / `_under27deg` / `incoming_no_burst` / `incoming_rolled_out` / `incoming_over_budget`，下一轮看落角分布再定）、hit_aphe_mid（3–8 m 的爆炸只有 2 次且不在装甲上：所有友军都是 603_Flak 车体，中型坦克和 BMPT 整局没有开火记录）。
  - 顺带查出：`KindOf` 漏了 GrenadeBullet01_MapNoDamage（0x17A16E8，近炸高爆弹）和 RocketBullet01_LowLight（0x17A39A8），这两类弹没有掠过声和来袭声；已补（docs/re/hit-sound-re.md）。

- 第四轮（wtfx2：泰坦玩家 + 狂战士波次；友军 Flak 88×2、镇魂炮、EMP 中、PzH2000×2、插件榴弹炮、喀秋莎；29 个 5 s 窗口；DLL build 78a7dccc55，代码同 15527696，loading 行相符）：
  - 主炮 `128mm_pak44_ai` 10、`150mm_sfh_18_ai` 51；爆炸 explosion_ground 122、art_explosion_ground 61、bomb_explosion_ground 53，`stock_blast_taken` 436；hit_aphe_big 39，hit_mgun 137、rico_mgun 14；`stock_hit_taken` / `stock_hit_kept` 都是 0：不双响。
  - 声部：dropped 0，busy 峰值 143/160，loops 35/96、none free 0，限幅器 on。
  - 来袭：落在耳边 300 m 内、2.3 s 内落地的候选 87 发，**全部**落角 < 10°（`incoming_flat_under10deg` 87，10°–27° 两档都是 0）。这些是近距离平射：目标都在几百米内，榴弹炮的武器不是 lofted 标记，走低弧；按 240 m/s 算，低弧要 3.2 km 外落角才陡过 26.6°。落角分布在 10° 以下和 26.6° 以上之间没有样本，阈值放到 10°–27° 之间任何位置都不改变结果，放到 10° 以下就会给平射弹放炮弹来袭声，所以条件（陡于 26.6°）不改。测试场方案没法把炮兵放到离耳边 3 km 外再把弹落到耳边，来袭在实机仍未触发。
  - hit_aphe_mid 0 的根因：`Strike`（装甲命中）自己的弹类清单漏了 GrenadeBullet01_MapNoDamage，Flak 88 的 7 m 近炸高爆弹打在狂战士上只出 explosion_ground。已改成和 `KindOf` 共用 `ShellClass`，并加 Debug 计数 `armour_shell_no_hit_se`（高爆弹打在装甲上但原版这一下不放命中声，所以爆炸不带装甲层）。
- 电磁炮的 `report_rail` 计数改由离线用例 `vehsound_gun`（`tests/vehsound_gun_test.cpp`）验证，不再等实机：把生产代码 `src/vehsound.cpp` 整份编进去，只替换读游戏的函数和发声函数，用假的 403（电磁炮 FireInterval 180、伤害 600、`SolidBullet01Rail`）逐帧走 `VehicleSound`。断言：口径判成 `Bore::rail`、没有战雷事件；每发一次 `report_rail`、近 / 远片段按 340 m/s 的传播延迟播放；同一帧看两次、装填、没开火都不计；联机收到的射击计数（+0x1544）算一发；两门电磁炮同一帧开火只出一声；2 km 外仍有远片段；20 m 内有充电和就绪声；`VehicleGunVolume=0` / `VehicleSound=0` 时原版 FireSe 原样写回。变异核对：删掉 `Report` 里的 Note 后 22 项中 9 项变红。它覆盖不到的只有两点：游戏里 403 的武器字段是否真是这些值（`vsound_check` 已按原版数值查过口径），以及 NPC 会不会真的开主炮（AI 行为，与音效无关）。

- 第五轮（wtfx3 = wtfx2 + 一辆 403 电磁炮坦克；29 个窗口；DLL build 867701c7eb，loading 行相符）：
  - report_rail 25（插件电磁炮声，如 31 m 1 层、矩阵 [0.73 0.35]）；主炮 128mm_pak44_ai 10、150mm_sfh_18_ai 55，12mm_m2_ai 950；hit_pierce 15、hit_mgun 425、rico_mgun 84，hit_aphe_big 27；`stock_silent_armour` 1003，`stock_hit_taken` / `stock_hit_kept` 0：不双响。
  - 声部：dropped 0，busy 峰值 109/160，loops 41/96、none free 0，限幅器 on。
  - 来袭候选 43 发，仍全部 < 10°。
  - hit_aphe_mid 仍 0，`armour_shell_no_hit_se` 也是 0：Flak 88 的高爆弹是近炸弹（在目标附近引爆），这一轮没有一发撞上装甲留下命中记录（否则这两个计数必有其一），打在近旁按普通爆炸出 explosion_ground（64），这和 WT 一致（近旁的高爆爆炸不放命中装甲声）。这组武器里没有 3–8 m 半径又撞击引爆的弹，hit_aphe_mid 和 hit_aphe_big 走同一条路径（只是半径档不同，`ArmourEvent` 离线检查覆盖），实机没触发到。

## 没验证的

- 引擎混音（2026-11-27，「引擎的混音」）没在游戏里试听：淡入淡出时长、8 km 收尾和 12 架上限都只有离线数据；「声音怪」的音色本身离线无从判断。坦克 / 轻车的 AI 事件 1000 m 外同样保持不变，这次没改。
- 没在游戏里试听（只有上面的日志数据）：各口径的音量平衡、近距层淡出距离、500 m 外 1/d 衰减的手感、机枪 grain 的连贯性。
- 真实 5.1 / 7.1 设备上的方位，以及 `FXMasteringLimiter` 在用户机器上能否挂上（看日志）。
- 联机时远端开炮、爆炸、掠过的覆盖：只确认了代码路径相同，没实测。
- 来袭没在实机触发过（见第四轮）；掠过的触发频率、来袭提前量的手感、炮塔 / 装填按峰值对齐后的响度都没试听。
- 自己坦克的刹车 / 倒车、NPC 战机的加力：只在日志里核对过（eng_live4，build 8e1b51dbfc，`Debug=2`），没试听。坦克每轮「brake / reverse」一开始就补记 `braking, now: brake`（20 km/h、3 挡），约 0.6 s 刹到 1 km/h，再过 0.25 s 记 `gear R … now: into reverse`；倒车全程 R 挡，rpm 80→90、最高 50 km/h；下一轮起步记 `now: out of reverse`（1 挡、4 km/h）。三架 AI fighter 各 70 行：wep 大于 0.5 的分别有 60 / 59 / 62 行（rpm 2400、700–825 km/h），收油门时 wep 落到 0、rpm 回 800，也就是 AI 大部分时间开着加力。停住时会停在 R 挡怠速，直到下次往前开。
- 联机同步油门杆：只有离线测试（量化、节流、线格式，`tests/jet_lever_net_test.cpp`），没在两台机器上实测过收发、加力和尾焰。
- `turret_turn_loop_1` 的首尾接缝只看了样点连续（首 953、尾 1346，同向），没试听。
