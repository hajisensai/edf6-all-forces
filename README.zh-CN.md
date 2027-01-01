# EDF6 全军出击

[English](README.md) · [日本語](README.ja.md) · **简体中文**

《地球防卫军 6》（Steam 版）的 mod：让 NPC 真正参战。他们会自己上车、开直升机和战机、坐炮手位开火；你可以随时顶替任何一个座位，也可以打开地图像玩 RTS 一样指挥他们。

**[下载安装器](https://edf6.fushi.moe/download/installer.exe)** · [下载页（ZIP、联机整合包）](https://edf6.fushi.moe/download) · [GitHub 备用下载](https://github.com/hajisensai/edf6-all-forces/releases/latest) · [功能手册](docs/manual/README.md)

## 有什么

- **NPC 乘员**：你下车后，附近的 NPC 会接手空载具继续打；你一上车，他们就让出座位。
- **空军**：NPC 驾驶的战斗机、攻击机、炮舰机、直升机和空中航母，大多数你也能亲自开。
- **地图指挥**：按 `M` 看全场，框选小队和载具，下达移动、集火、上车、驻守等命令，消耗 pt 呼叫支援。
- **新载具**：喀秋莎、自行榴弹炮、钻头战车、四联装火神防空车、沙扎比、500 米长的无畏舰等。
- **原版载具改造**：防空车和玻尔斯自动瞄准，坦克副炮由 NPC 炮手操作，普罗透斯和尼克斯重做操控。
- **旧作内容**：EDF5 战役（本篇和两个 DLC），以及 EDF6 里没有的 EDF5 / EDF4.1 武器。
- **视角与界面**：步行第一人称、战争雷霆式炮塔镜头、高视角、载具状态和伤害统计。

游戏内文字跟随游戏的语言设置：简体中文、繁体中文、英文、日文。

部分功能只做过离线检查，还没有在游戏里完整验证，手册里对应的条目会注明。

## 安装

需要 Steam 版 EDF6，并先在游戏目录装好 [EDFModLoader](https://github.com/BlueAmulet/EDFModLoader)。不需要 Python。

1. 退出游戏，运行[安装器](https://edf6.fushi.moe/download/installer.exe)，点「立即安装全军出击」。
2. 等它完成。载具模型、武器表和地图要用你本机的游戏文件生成，首次安装较慢，之后更新只重做有变化的部分。
3. 照常从 Steam 启动游戏。

启用 EDF5 战役时，如果本机没有 EDF4.1，安装器会另外下载约 3.5 GB 素材，请在系统盘预留 8 GB。

- **更新**：退出游戏，运行新版安装器。已有的设置会保留。
- **卸载**：安装器里选「卸载全军出击」。
- **临时玩原版**：双击游戏目录里的 `原版启动.cmd`。原版和 mod 的存档是分开的。

各选项的细节见[安装手册](docs/manual/install.md)。

## 常用按键

下表默认列出键鼠操作，有手柄快捷键的会单独标明。用手柄驾驶 OBJ279 时，坐进驾驶位，向前推左摇杆即可前进。

| 按键 | 作用 |
|---|---|
| `M`（手柄 `Back`） | 打开地图，指挥 NPC、呼叫支援 |
| `Q` | 标记敌人或地点；长按取消 |
| `U` | 切换小队编队 |
| `V` | 第一人称 |
| `F` | 在载具里换座位 |
| `C`（按住） | 坐载具时自由观察 |
| `L` | 载具高视角 |
| `F2`（手柄 `L3+R3`） | 在基地或联机房间打开整备 |

键盘按键在游戏的「设置 → 按键设置」末尾的「插件：…」几页里改。其他设置在 `Mods/Plugins/EDF6VehicleCrew.ini`，每项都有中文说明，多数改动保存后约 1 秒生效。

## 联机

房间里所有人都要装**同一版本**的本 mod 和联机插件 [EDF6Coop](https://github.com/hajisensai/edf-coop-stable)，版本不符会被拒绝进房。最省事的办法是都用[下载页](https://edf6.fushi.moe/download)上的联机整合包。

## 遇到问题

- **功能没有生效**：在安装器里运行「检查安装状态」。插件只支持当前 Steam 版的 `EDF.dll`，游戏更新后可能停用，日志里会有一行 `REFUSED`。
- **报告问题**：用安装器里的「反馈问题」，它会附上日志和版本；也可以提 [Issue](https://github.com/hajisensai/edf6-all-forces/issues)。
- **和其他第一人称 mod 同装**：先看[已知限制](docs/manual/camera.md)。

## 从源码构建

需要 Windows、Visual Studio C++ 工具链（含 CMake 和 Ninja）、Python 3.12、Rust stable（x64 MSVC）。

```bat
build.cmd
python tools\installer.py install
```

第一条编译两个插件，输出到 `build/Mods/Plugins/`；第二条把它们装进本机游戏。只想验证安装链时运行 `python tools/selftest.py`。

| 目录 | 内容 |
|---|---|
| `src/` | 主插件 `EDF6VehicleCrew` |
| `autoturret/` | 自动瞄准插件 `EDF6AutoTurret`（[说明](autoturret/README.zh-CN.md)） |
| `common/`、`native/` | 两个插件共用的库；安装器用的原生加速库 |
| `tools/`、`pylib/` | 安装器、资源生成器、离线检查；共用的 Python 库 |
| `edf5campaign/`、`edf5port/`、`edf41port/` | 旧作战役和武器的移植数据 |
| `models/`、`assets/`、`data/`、`worldmap/`、`i18n/` | 模型、音效、数据清单、世界地图、翻译 |
| `tests/`、`guards/`、`testrange/`、`sim/` | 测试、源码守卫、游戏内测试场、数值平衡模拟 |
| `testhub/` | 测试站 [edf6.fushi.moe](https://edf6.fushi.moe) |
| `docs/` | [文档索引](docs/README.md)：功能手册、逆向笔记、方案、反馈记录 |

改代码前先看 [CLAUDE.md](CLAUDE.md) 里的约定和[源码导览](docs/manual/source-map.md)。

## 许可与致谢

本项目的源代码以 [GNU 通用公共许可证第 3 版或任意更新版本（GPL-3.0-or-later）](LICENSE) 开源（Copyright (C) 2026 hajisensai），`autoturret/` 相同（[autoturret/LICENSE](autoturret/LICENSE)）：可以自由使用、修改和再分发，但分发修改版或编译产物时必须同样以 GPL 公开完整源代码。本项目不提供任何担保。2026-12-16 之前发布的版本曾以 MIT 授权，已发布的副本仍按 MIT。GPL 只覆盖本项目作者自己写的代码与文档；下列第三方内容按各自的许可证使用，版权归原作者：

| 内容 | 位置 | 许可 |
|---|---|---|
| EDFModLoader 插件接口 `PluginAPI.h` | `third_party/EDFModLoader/` | MIT |
| Recast（导航网格） | `third_party/recastnavigation/` | zlib |
| EDF6 WeaponLimit v1.0（AnonymousHello，武器记录扩容的做法，已改写移植，不含原代码） | `third_party/EDF6WeaponLimit/LICENSE` | MIT |
| edf6-cpk（Root.cpk 读取） | `pylib/LICENSE.edf6-cpk` | Unlicense（公有领域） |
| EDF6 SHKT Editor（Ktaro，移植为 Python） | `pylib/LICENSE.edf6-shkt-editor` | MIT |
| EfsBufferPool（Ktaro） | `pylib/LICENSE.EfsBufferPool` | MIT |
| 空袭兵载具 / 炮台模型（Sketchfab） | 各 `models/<文件夹>/LICENSE.txt` | CC BY 4.0 等，作者与链接见各文件 |
| 座舱模型与照片贴图（Sketchfab、Poly Pizza、Wikimedia Commons） | `models/cockpits/CREDITS_*.txt` | CC BY / CC BY-SA / CC0 / 公有领域，逐项见各文件 |
| 安装器打包的 Python 库 | 发布包内 `THIRD-PARTY-NOTICES.txt`（`tools/build_release.py` 生成） | 各库自带许可 |

安装时现场生成、不在仓库里的模型包素材（如 FlightGear 的 C-130，GPL v2）按其原许可使用，来源写在对应的说明与生成脚本里。

《地球防卫军》（EARTH DEFENSE FORCE）系列的名称、游戏程序与游戏资源的权利属于 D3 PUBLISHER 与 SANDLOT。本项目是非官方的玩家自制 mod，与上述公司无关，也未获其认可；仓库不分发游戏本体文件，运行需要自行购买的正版游戏（Steam 版）。`edf5port/`、`edf41port/` 等移植目录里来自原作的内容不在 GPL 授权范围内，版权归原权利人。

感谢 inbeida 通关 EDF4.1 全部离线任务，并整理了详细的英文问题报告。
