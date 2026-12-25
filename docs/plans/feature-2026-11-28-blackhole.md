# 支援「黑洞」（2026-11-28）

参照 Small Magic 的「Singularity」效果做的新支援呼叫；只参照效果，代码和资源都不用它的。

## 流程（`src/blackhole_plan.h`，60 帧/秒）

| 帧 | 阶段 |
| --- | --- |
| 0–90 | 开启：gpufx 暗核（DarkCore，引力透镜）在标记点上空 `kHover`=16 米长出来，外圈符文盘、地上警告圈 |
| 90–630 | 吸引：每 `kPullGap` 帧做一次 `gravity::net::Radial(核心, kReach=70, PullSpeed<0)`，吸力从第 60 帧起约 2.5 秒内逐渐加到 `kPullMost`（吸引是**设定**向心速度而不是叠加：边缘 0.3 倍、核心全速，离核心越近越慢、在中心收住，横向只留一点旋涡，见 `gravity_logic.h RadialVelocity`；原先每次叠加速度不衰减，怪会冲过核心被甩出范围）；每 `kCrushGap`=30 帧在核心球（半径 `kCore`=18，碰到地面）内的两个种子点各炸一发 `edf41c::Blast`（半径 10） |
| 630–666 | 坍缩：吸力 ×1.5，核心收缩 |
| 666 | 爆发：向外 `Radial(+kFlingSpeed, kFlingReach)`，再炸一发 `kBurstRadius`=40 的 Blast，加上闪光、地裂焦痕、震屏和音效 |
| 666–786 | 余波，结束 |

- 伤害：`calls.py` 的 `damage=8000`，60% 平分给各次挤压，40% 给爆发（`CrushDamage` / `BurstDamage`）；子弹是呼叫者的，击杀也算呼叫者的，会破坏建筑。
- 价格：flat 9000 pt（`Call.pt`，和其它炮击一样是平的）。
- 特效没有预算上限；资源缺失时只记一行日志。

## 联机（`src/blackhole_net_protocol.h`，通道 `BHOL`）

- 和天罚一样：呼叫者那台机器发 `start`，演出期间每 `kKeepMs`=1 秒发一次 `keep`（`StateStream::blackholeKeep`，状态消息），结束时发 `end`。新进房的成员会马上收到一条 keep。
- 每台机器按「帧 + 中心 + 种子」自己播完整演出。吸引和伤害只在呼叫者那台机器上算：吸引经 `GRVT` 同步给别人，别的机器只画爆炸外观。
- 房间协议升到 30，旧版进不了新房间。

## 已知限制

- 吸引和爆发用 `kPulls`（`gravity_logic.h` 的 `kRadialEnemies|kRadialCorpses|kRadialVehicles`）：呼叫者的敌人、所有尸体、没有友方乘员的载具都会被吸；活着的友军、玩家（活的或尸体）、友方坐着的载具不吸；超过 `kMostLiftKg` 的不动。尸体和载具来自队伍管理器的集合（`docs/re/gravity-re.md` §13），一次最多 `kMostRadial`=64 个、取最近的。GRVT 升到 v5，`radial` 带掩码，各机器吸同样的种类。
- 支援栏里黑洞用的是卫星图标。
- 没有在实机上测过：吸引手感、挤压伤害、建筑倒塌（包括别的机器上是否同步倒塌）、gpufx 外观、联机回放和晚进房。
