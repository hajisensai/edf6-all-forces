# 安装器预生成资源库（pylib/prebuilt.py）

## 为什么

首次安装的大头是「资产组」生成（`installer.build_assets`：载具瞄具、战机、无畏舰、C-130、各 X-Morph 单位、大地图……几十组），
全在玩家电脑上从 Root.cpk + 模型包现算。它们是纯函数：同一游戏版本（只支持 `EDF.dll` 0x678CCB46）、同一份模型包、
同一份生成代码，结果在每台机器上都一样。所以没必要每个玩家各算一遍：算一次，放到测试站，玩家直接下载。

## 怎么做

- **键**：`prebuilt.key` = sha256(生成器 recipe + 输入（模型文件按内容哈希；Root.cpk 只看游戏版本戳与大小，不看本机路径 / 时间戳）
  + ini 设置（如无畏舰机库模块）+ Python / numpy 版本 + 游戏版本)。任何一项不同就是另一个键，查不到就本机生成，
  不会拿到「差不多」的文件。原生 DLL 不进键：`edf6native` 的每个函数都与 Python 参考实现逐字节相同（tests/test_native_*.py），
  否则同一份代码的 nightly 与正式版构建会因 DLL 重新链接而永远对不上。
- **存储**（测试站 R2，`testhub/src/worker.js`）：`/prebuilt/<key>.json` 是索引（每个文件的相对路径、sha256、大小），
  `/prebuilt/blob/<sha256>` 是单个文件（zlib）。公开只读、`immutable` 缓存；写入只限开发者账号，且只写一次。
  文件按内容寻址，版本之间没变的文件不重复上传、不重复存。
- **安装**（`installer.download_assets`）：本机缓存不是最新的组，先按键并行下载（3 组 × 8 个文件同时），每个文件校验 sha256；
  下到的组直接走原来的写入流程（ledger、buildcache 记录都不变），没下到的（键不在、网络不通、文件损坏）照常本机生成。
  `EDF6_PREBUILT=0` 关闭下载；测试（设了 `EDF6_INSTALL_CACHE`）从不访问测试站。
- **填充**（`installer seed` / `tools/seed_prebuilt.py`）：必须由**发布出去的那个安装器 exe** 在有游戏的机器上跑：
  它的 recipe 与运行环境就是玩家的。`seed` 只读游戏、不写游戏目录：算出每组的键，测试站已有的跳过，没有的生成并上传。
  `tools/seed_prebuilt.py` 下载 `nightly` / `test` 频道的最新安装器并对它跑 `seed`，已经填过的版本跳过，适合每小时跑一次的计划任务。
  正式版（推 `vX.Y.Z` 标签构建）与同一提交的 nightly 键相同，不用单独填。

## 没覆盖的

键里的设置只有 ini 默认值会被预先填充（`seed` 用随插件发布的 ini）；改过机库模块等设置的玩家，那几组仍在本机生成。
