# 刻印剑士外观与动作（RB-LOOK）

对应总清单 `docs/plans/plan-2026-11-28-zero-worldline-gear.md` §2 开头：一战风格以太联军军官制服加短披风，飞行时背后和脚下浮出刻印光阵；以太蓝紫光痕、命中点小刻印光阵，所有武器共用一套光阵贴图和光痕材质。

代码：
- `tools/make_runeblade_fx.py`：共用光阵和光痕（工具绘制，不用外部素材）。
- `tools/make_runeblade_look.py`：模型来源 `MODEL`、动作选择 `MOTIONS`（每个动作对应哪些原版 CAS 状态、显示哪些特效）。
- `tools/make_zw_classes.py`：把特效文件并进剑士的文件（`files_of`、`ASSETS` 标 `generated`、`build`），由同一套 ledger（`zwclass`）安装和卸载。
- 测试：`tests/zw_classes_test.py`。有游戏时，逐个自检特效档，并核对 `MOTIONS` 里的每个状态都在原版 CAS 里。

## 1. 模型：仍用占位（未交付）

现状：战斗 / 菜单 SGO 和 CustomColor 仍是游骑兵的（`ASSETS` 标 `placeholder`），`make_runeblade_look.MODEL = None`。

2026-11-28 按 `sketchfab-models.md` 搜过 Sketchfab，条件是可下载，按点赞排序。关键词：`ww1 officer`、`world war 1 officer rigged`、`ww1 officer cape`、`steampunk officer cape rigged`、`military officer greatcoat cape`。没有合适的：
- 结果大多是道具或扫描件（军帽、夹克扫描 111 万面、骑兵雕塑 132 万面）。
- 唯一的人形是 `Afrika korps officer`（uid `719093edec5a40a9a2267d7b16f31281`，作者 Tomrs，约 9.7k 面），但它是二战制服、没有骨骼、没有披风。
- 没有找到任何带骨骼的一战军官，也没有带披风的。

即使找到模型也接不上，缺的是整条人形管线：
1. glb → EDF6 玩家 MDB，要蒙皮到游骑兵骨架上（`EDF6ArmySoldier.cas` 的骨骼名、逆绑定矩阵），4 个外观，带 LOD。
   - 仓库现有的 `pylib/mdb.py graft_skinned` 只接武器类蒙皮件。
   - 可以参考 `pylib/xm_rig.py` / `xm_infantry.py`，它们把 X-Morph 步兵绑到 AssultSoldier 上。
2. 披风是次级动画：EDF6 的玩家没有布料，只能做成刚性分段骨挂在背骨上，或者烘进 CAS。
3. 菜单 SGO（`MENUOBJECT`）与战斗 SGO 共用同一个模型（统一模型文件的规定）。
4. 下载的文件放 `D:\APP\edf6-models\<目录>\`，附 `SOURCE.txt`，并加进 `build_release.py RELEASE_MODELS` 和分享包 `EXTERNAL_MODELS`。

下一步可以换关键词再搜（`officer rigged mixamo`、`victorian soldier rigged`、`ww1 soldier rigged`），找一个带骨骼的普通一战士兵，披风和肩章另外建模。也可以请维护者提供模型。

## 2. 共用特效（已做：工具生成，随剑士文件安装）

所有特效共用两套贴图，每套各一张线条图和一张光晕图（DXT1，带 mip 和 `.lod`）：

| 贴图 | 尺寸 | 内容 |
|---|---|---|
| `zw_rune_circle_lines/glow.dds` | 1024² | 刻印光阵：双圈、符文带、60/12 刻度（刻时）、七芒星和 7 个小圈（七星）、内圈符文、中心印 |
| `zw_rune_trail_lines/glow.dds` | 512² | 光痕：沿 u 从尾到头，中心细白芯，外面是宽的蓝紫光带；尾端淡出 |

材质沿用终极打击魔法阵那一套（`pylib/magic_circle.py`）：
- 原版母舰屏障材质 `snd_BeamShield`。light0 是线条颜色、刃口偏白，light1 是光晕颜色、蓝紫。
- 两面四边形挂在 FarEventObject 上，不带 ragdoll。

每个变体是一个 `Mods/OBJECT/ZW_RUNE_<变体>.MRAB` + `.SGO`。变体之间只有颜色强度和基准尺寸不同；各武器要的尺寸由插件生成对象后按 scale 调。

| 变体 | 基准尺寸 | 用途 |
|---|---|---|
| FOOT | 2.6 m | 踏阵：起飞和每次踏阵时脚下的光阵 |
| BACK | 2.0 m | 飞行时背后的光阵；居合架势 |
| HIT | 1.2 m | 命中点的小刻印光阵（所有武器） |
| BURST | 12 m | 坠星落地冲击波、骑枪刺中、炮击信标落点 |
| TRAIL | 4 × 0.5 m | 光痕（x 为长）：刀弧、枪尾、弹道 |

缺口（归各武器模块和踏阵模块，本模块不做）：
- 插件里还没有生成和放置这些对象的代码。做法照 `src/ultimate.cpp` 的魔法阵：房主权威，走 `plugin_net` 通道广播「在哪、多大、哪个变体、朝向」，客人本地生成。
- 光痕现在是一张直条四边形，还不是沿刀弧走的拖尾网格。要贴合刀弧，需要插件逐帧拉伸或旋转多段，或者新做带 UV 的弧形网格。
- 原版斩击弹（SlashWave / EfsBullet）自带的特效没换掉。换成光痕材质需要逆向它们的特效引用（efarc），这一步留给 M1 / M2 模块。
- 表盘刻印（M5 敌人身上那种）、北斗七星排布（R3）复用同一张光阵贴图，由插件排布多个 HIT。

## 3. 动作（已做：自有 CAS + MAB 事件，离线核对）

剑士工厂保持 AssultSoldier（`src/soldier_factory.h`）。它的身体改播自己的 CAS `OBJECT/ZW_RUNEBLADE.CAS`（`app:/Object/ZW_RuneBlade.cas`），由 `tools/make_runeblade_look.py` 从 Root.cpk 现场生成：游骑兵 `EDF6ArmySoldier.cas` 原样保留，再嫁接剑兵 `EDF6HeavyArmor.cas` 的近战姿态和右手近战状态，片段带真实骨骼轨道。战斗 SGO 4 个、支援兵 SGO 2 个的 `animation_model` [1] 指向这份 CAS，[2] 的 MAB 补上嫁接片段的事件轨道。由 `make_zw_classes.build` 接入，ASSETS 记为 'generated'。为什么这样做、依据哪些逆向结论，见 motion.md §6。

嫁接内容（2026-11-28 用本机 Root.cpk 生成并核对）：

- main：剑兵 `base_*`（所有剑兵武器的 BaseAnimation 姿态：站、走、跑、跳、推进跳、落地、受击等）和右手近战状态 `hammer_* / pile_* / sword_*_r`。去掉 `_r` 后缀是因为游骑兵单槽没有后缀（motion.md §6.1）。它们转移到的状态一起带上，共 78 个。另把 `base_dash` / `base_dash_end` 别名到游骑兵的 `assault_dash(_end)`：剑兵没有冲刺状态，而 AssultSoldier 的冲刺会按 `<BaseAnimation>_dash` 去取。
- weapon：剑兵 `weapon_r` 里锤 / 枪的 aim / change / reload / charge 共 12 个状态。
- CANM：新增 109 个片段，带全部轨道和关键帧。剑兵专有骨骼（armsFlip、chain*、backWeapon*、arm_ik_*、aux_leg_* 等 22 根）的轨道丢掉。原有 638 个片段的数据逐字节不变。
- MAB：每个片段对应一条事件轨道，顺序与片段一致（638 → 747）。新轨道照搬剑兵 MAB 的「武器 発射 / キャンセル（weapon_set 0）」以及 se / voice 事件。剑兵专有的「ブースター」丢掉，因为 SoldierBase 没有这个事件的处理。

| 动作 | player | 状态 |
|---|---|---|
| M1 三段连斩 | main | hammer_swing → hammer_swingUp → hammer_turnSwing |
| M1 空中急坠下劈 | main | hammer_jumpKnock |
| M2 蓄力突刺 | main | pile_swing1、pile_swingH1（ZW_RuneLance01 的 Weapon_Swing 条目）、pile_dashH1 / H2 |
| M3 双刃乱舞（近身部分） | main | hammer_turnSwing、hammer_turnImpact |
| M4 地面横扫 / 空中下砸 | main | hammer_swing、hammer_KnockRoller / hammer_jumpKnock、hammer_knockH |
| M5 架势 / 拔刀 | weapon / main | hammer_charge、aim_hammer / hammer_swingK、hammer_turnImpact |
| 踏阵 起跳 | main | base_jump_start、base_jump_up(_f)；推进跳 base_high_jump_* |
| 踏阵 下落 / 落地 | main | base_jump_fall、base_jump_land |
| 近战持武器移动 | main | base_stand、base_walk_f、base_run_f、base_dash |
| R1 / R2 持枪 | weapon | aim、assault_recoil1、assault_reload1（原状态） |

现有 zw 近战行（ZW_RuneSaber / Hammer / Iai / Ring / Lance）引用的动画名，在这份 CAS 里全部有。`hammer_change1` / `pile_change1` 由代码补 `_up` / `_down` 后缀，与游骑兵 `assault_change1` 的约定相同。`tests/zw_classes_test.py` 有游戏时检查三件事：`missing_motions` 为空；6 个身体 SGO 都播这份 CAS；它们的 MAB 轨道与 CAS 片段一一对应、顺序相同。

**还没做 / 未验证：**

- 全部没有实机测试。剑兵片段套在游骑兵骨架上的观感、无后缀假设、去掉 ブースター 之后 pile_dash 有没有位移、手臂 IK 被丢后握持是否正常，都要实机看（motion.md §6.4）。
- 踏阵本身由插件发起。插件若要在空中踏阵时按名播放 `base_high_jump_start`，需要一个状态播放挂钩，本模块没做。
- 菜单预览 SGO 仍是游骑兵原样，播原 CAS。

## 4. 联机

特效对象只在本机显示。生成由房主权威的事件驱动，走 `plugin_net` 通道，由各武器 / 踏阵模块注册，不加 Receive* 链。资源属于安装包内容，全员同版本，不做缺失回退：缺文件就记一行日志，该特效不生成。
