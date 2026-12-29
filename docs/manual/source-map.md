# 源码导览

## 源码

- `src/plugin.cpp`：入口、配置、日志、代码签名检查。
- `src/crew.cpp`：NPC 上车（Vehicle_RideAi）、顶替（slot 49 FindSeat + 上车提示访问器）、每帧入口（slot 55 串接）。
- `src/heli.cpp`：直升机自动驾驶。
- `src/playerjet.cpp`：玩家驾驶的战斗机 / 攻击机飞控（`docs/re/player-jet-re.md`）。
- `src/vehicleram.cpp`：地面载具的撞击伤害（部件、速度、接触、伤害；公式和部件表在 `src/vehicleram.h`，`tools/vehicle_ram_check.cpp` 离线核对；`docs/re/vehicle-ram-re.md`）。
- `src/drill.cpp`：钻头战车的钻头（转速、旋转、热量与击杀降温、近战伤害、钻开建筑、回旋镖发射；`docs/re/drill-re.md`）。
- `src/sidecar.cpp`：边三轮摩托的边车射手（站在边车上用自己的武器）、车身保持水平、玩家坐边车时替玩家开车（`docs/re/sidecar-re.md`）。
- `src/launcher.cpp`：喀秋莎的落点显示（CCIP）和高抛瞄准（按镜头看的地面点算发射架仰角），弹道模型与离线验证见 `pylib/ballistics.py` 和 `autoturret/docs/re-notes.md`「Rounds in flight」。
- `src/katyusha.cpp`：喀秋莎发射架的姿态（只抬发射架、不动镜头）和伸缩液压杆，逆向笔记见 `autoturret/docs/re-notes.md`「The Katyusha's camera and pose」。
- `src/turretcam.cpp`：坐车时的镜头（战争雷霆式炮塔镜头、观察键、镜头摆放和高视角的位置；替换游戏每帧取的两个镜头目标点，游戏照常做缓动和碰撞），数学在 `src/turretcam.h`（`tools/turret_cam_check.cpp` 离线核对炮塔指令和摆放），镜头逆向见 `docs/re/camera-re.md`。
- `src/highcam.cpp`：高视角的开关（哪些车有、按键、提示）。
- `src/mapcmd.cpp`：在地图上指挥插件的 NPC 单位（鼠标指针、Ctrl 框选 / 单击选择、驻守 / 跟随 / 解除、驻守队形；纯逻辑在 `src/mapcmd_logic.h`，`tools/map_cmd_check.cpp` 离线核对）。
- `src/map.cpp`：地图（M 键：玩家镜头升到空中、平移 / 转向 / 缩放，打开期间保持玩家输入，收集地图上要标的单位和任务目标点），镜头与网格的数学在 `src/map_cam.h`（`tools/map_cam_check.cpp` 离线核对），叠加层在 `src/hud.cpp` 的 `MapScreen`，逆向与设计见 `docs/re/camera-re.md` §7。
- `src/nix.cpp`：尼克斯的上下半身分离（腿转向时上半身在世界里保持朝向，`NixTorsoTwist`），逆向见 `docs/re/nix-re.md`，离线验算 `tools/nix_twist_check.cpp`。
- `src/primer.cpp`：星导者生物（敌人：百足龙虫、蜻蜓空优机，`docs/plans/primer-plan.md`）；`src/primer_pose.h` 它们的骨骼动作（插件和离线模拟 `tools/primer_pose_sim.cpp` 共用）；`pylib/centipede_model.py`、`pylib/dragonfly_model.py` 模型（`pylib/procmesh.py` 共用的生成器）；`pylib/model_view.py` 离线看模型。
- `src/jet.cpp`：战斗机飞控与运行时生成；`src/airstrike.cpp`：空袭接管与呼叫武器（`src/calls.inc` 由 `tools/gen_calls.py` 生成）；`tools/make_jets.py`：生成战斗机 SGO（`pylib/vcobjects.py`）。
- `src/boarding.cpp`：登车狙击枪（`docs/re/boarding-re.md`）。
- `src/debug_spawn.cpp`：调试召唤（ini `DebugSpawn`，默认关闭；目录、菜单和放置点在 `src/debug_spawn.h`，逆向依据 `docs/notes/debug-spawn.md`）。
- `src/loadout.cpp`：测试场强制装备（`docs/re/loadout-re.md` 是逆向笔记，`docs/data/weapons.csv` 是武器 ID 表）。
- `docs/re/re-notes.md`：上车门槛与座位函数的逆向笔记；`docs/re/heli-input-re.md`：直升机输入块的逆向笔记。
- 构建：`build.cmd`（MSVC x64 + Ninja，RelWithDebInfo），产物输出到 `build/Mods/Plugins/`。
- `tools/`：安装链（`installer.py` 安装器、`calls.py` 呼叫武器数据、`call_weapons.py`、`make_jets.py`、`make_sub.py`、`build_release.py`、`selftest.py`）和逆向用的小工具。
- `pylib/`：`tools/` 和 `testrange/` 共用的 Python 库：读 `Root.cpk`（`cpk.py`、`crilayla.py`、`rootcpk.py`，edf6-cpk 部分的许可见 `pylib/LICENSE.edf6-cpk`）、SGO 读写（`sgo.py`）与 DSGO 读写（`dsgo.py`）、模型（`mdb.py`、`mdb_jet.py`、`jet_models.py`）、生成的载具（`vcobjects.py`）、生成文件的归属登记（`ledger.py`）与原子写入、运行中检测（`modfiles.py`）；Havok 物理文件的对象图读写（`hkfile.py`）、形状 / 质量 / 树（`hkshape.py`）、贴模型的凸块（`model_pieces.py`）与 SHKT / 车辆参数检查（`shkt_check.py`、`vehicle_check.py`，`tools/check_shkt.py`），移植自 EDF6 SHKT Editor（MIT，见 `pylib/LICENSE.edf6-shkt-editor` 与 `docs/notes/model-pipeline-2026-10-20.md`）。
- `testrange/`：测试场启动器（`gen.py` 生成脚本，`catalog.py` 是测试场与 M 地图「摆放」 / 调试召唤共用的载具与敌人清单）。
- `probe/`：早期调研用的任务脚本探针（用 CreateFriend 生成直升机），已不需要，也未安装。

## Shader SGO 编辑工具

`tools/shader_edit.py` 能读取散装 SGO 或直接从 `DX11.cpk` 导出模型和地形着色器，支持 DXBC、汇编和 HLSL 工作流。按 technique、pass 和阶段选择要编辑的槽位，再生成独立的 SGO。命令和依赖见 [Shader SGO 编辑说明](../notes/shader-sgo.md)。
