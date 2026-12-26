# Additional vehicles · 额外载具包

The add-on includes the Land Battleship, its gun mounts and the companion plugin. It adds **Land Battleship Support** and **Steel Tide** to the EDF6 test range. The battleship is an allied support unit. The add-on builds the map, mission and navigation data locally from your copy of EDF6.

1. Install All Forces with the EDF6 test range and the real aircraft assets. Close the game.
2. From the **same** GitHub release, download `EDF6AllForces-…-tools.zip` and `EDF6AdditionalVehicles-….zip`. Extract the tools to an empty folder. Put the vehicle ZIP in that folder, next to the `tools` directory, and rename it `vehicles.zip`. Keep the vehicle ZIP compressed.
3. In that folder, use 64-bit Python 3.12 on Windows to run the commands below. Allow time for both navigation meshes to build.
4. Launch All Forces and open the test range. To remove the add-on, run `py -3.12 tools/make_land_battleship.py uninstall` with the game closed.

## 安装

陆地战舰作为友军支援单位登场。本包为 EDF6 测试场添加陆地战舰支援与钢铁洪流。地图、导航和任务文件从本机游戏生成。

先用主安装器装好 EDF6 测试场和真实战机资源，关闭游戏。从同一个 GitHub 版本下载工具包和额外载具包。解压 `EDF6AllForces-…-tools.zip` 到空目录，将 `EDF6AdditionalVehicles-….zip` 放在解压后的 `tools` 文件夹旁边，重命名为 `vehicles.zip`，保持压缩状态。在该目录使用 Windows 64 位 Python 3.12 执行以下命令。

```powershell
py -3.12 -m pip install numpy pillow scipy "shapely>=2.1,<3" packaging
py -3.12 tools/vehicle_pack.py install vehicles.zip
```

非默认路径可以在第二条命令末尾追加 `--game "D:\SteamLibrary\steamapps\common\EARTH DEFENSE FORCE 6"`。等待两份导航网格生成后从全军出击进入测试场。更换主版本时重新下载同版的两个包。卸载时关闭游戏并运行 `py -3.12 tools/make_land_battleship.py uninstall`。

## Release maintenance

Run `python tools/vehicle_pack.py seed <verified-bundle> <new-input.zip>` against a checked bundle of the current revision. This exports only the ship object files. Put the ZIP under `ci/release-models/<sha256>.zip` in the private input bucket and copy the printed size and digest to `data/landship-release-input.txt`. The release workflow verifies that input, audits the hull and its mounts, adds its own freshly built DLL, and checks the resulting ZIP. To verify without installing, run `python tools/vehicle_pack.py prepare vehicles.zip <new-directory>` on a machine with the test range installed.
