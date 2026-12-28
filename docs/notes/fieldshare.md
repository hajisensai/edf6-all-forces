# 钢铁洪流地形内存核验

## 哪些数据可以共享

地图生成的顺序见 `tools/steel_tide.py` 的 `isolate_ground`、`tools/steel_airfield.py` 的
`clear_plants` 和 `pylib/streamworld_extend.py` 的 `extend`。机场会移除跑道下的植被并同步修改
MAPO 的高度数组。即使旧地面已经移到地下 40 km，原版 `0x140570` 仍从 FMB 表 2 和 MAPO 读取
地表植被。只比较地形网格就改写整个文件引用会改变树木和碰撞。

| 范围 | 条件和生命周期 |
|---|---|
| 安装时的重复预载 | 仅限钢铁洪流已完整接管、已停用且移除原碰撞组的地形。同一模型族内比较整个 FMB 的 SHA-256，包含植被。只改 MAPB 定义的模型名链接和已经没有引用的外部声明，保留其余加载顺序。 |
| 原版地面和机场地面的相同几何 | 仅限已知版本、完整串流平原、原版位置已停用、同场景同设备。逐一核对头、全部压缩叶和材质层的完整前缀。每个实例依然用自己的 FMB 初始化，保留植被表、世界矩阵、裁剪和原版释放路径。 |
| 同一个停用地面内的重复混合权重 | 仅拦截 `0x10DBBF` 的 80 字节步长输入。四边与中央分别核对签名。每个首次解码批次单独持有原生引用，只复用同设备、同元素数且全部权重相同的缓冲。每个叶子的顶点、索引、层表、格网原点和材质常量独立。原版初始化等待全部工作线程后释放临时引用。 |
| 活动地块 | 144 个活动槽的高度、地表、碰撞和修改仍独立，只有初始平面模板可共享。新地形、活动表面和未识别资源不进入停用地面缓存。 |

## 临时对照与正式重建

在项目根目录运行以下命令可在安装目录外生成一份临时地图。输入目录使用当前挂载的 MAP 目录。
工具校验 FRINGE、STREAM、MAD 和全部地块。候选文件与原文件只允许在已核实的名字链接和预载列表上有差异。

```powershell
python -B tools/stage_steel_terrain.py --map-dir "<Mods>/MAP" --out build/terrain-check/AF_STEELTIDE.MAC
```

实测由 `tools/combined_bench.py --shared-terrain` 自动生成、临时覆盖并还原。对照组使用相同的
插件、场景、画质和采样窗口，仅去掉该参数。核对两份 `run.json` 的 `nonmap_sha256`、插件和
引擎摘要、`shared_terrain.identical` 以及 `unrestored`。比较进程提交峰值，同时报告系统可用
提交额度和上限的变化。资源字节数、少执行的解码量与实际提交峰值分别计量。

正式重建使用原有安装器的串流扩展步骤。单图升级由持有游戏锁的安装流程调用
`install_streamworld.install_map`，撤销用 `rollback_map`。安装器从原图备份重建，校验模型指纹，
更新账本和地图清单。任一参与判定的 FMB 改动都会让旧暂存结果失效。不要把测试候选手动覆盖到正式安装。

## 离线检查

`tests/test_streamworld.py` 的 `ExtendedTables` 和 `tests/test_install_streamworld.py` 覆盖同长异内容、
活动摆放、残留碰撞、资源顺序、暂存来源变化和安装撤销。编译 `fieldshare_test` 后可运行无素材的
引用生命周期测试，也可以传入下列七个参数，使用原版 DLL 私有映射、WARP 和本机地形文件核对。

```powershell
$map = "<Mods>/MAP"
build/fieldshare_test.exe "<游戏目录>/EDF.dll" "$map/IG_HEIGEN507_2_EDF6DIG1.FMB" "$map/IG_HEIGEN507_2_EDF6DIG2.FMB" "$map/IG_HEIGEN601_ENKEIBOTTOM.FMB" "$map/IG_HEIGEN601_ENKEILEFT.FMB" "$map/IG_HEIGEN601_ENKEIRIGHT.FMB" "$map/IG_HEIGEN601_ENKEIUP.FMB"
```

实机日志中 `TERRAIN shared parked plain` 标识植被不同但几何相同的复用，
`TERRAIN parked splat arrays` 统计各文件实际复用的权重数组与字节。`races` 是 `reused` 的子集。
两个工作线程同时创建首份相同权重时，后发布的一方先取得已发布结果的独立强引用，再到锁外交还未发布的临时资源。
签名、设备、包装类型或数据不一致时保留原版独立分配。天气贴图另外检查原始 RAB 目录和原生表，
`unused groups ... skipped` 表明原版已提供所有键及高清配对。

## 低提交余量

`HDSTREAM scratch cumulative` 中 `bad_alloc` 统计原生 C++ 分配异常，`retries` 统计重试的读取，
`recovered` 统计成功恢复的读取，`foreign` 统计其余 C++ 异常。`private` 记录读取失败后由原版档案
接管的缓冲。原版扩容器可抛出 `std::bad_alloc`。同步读取完成后，`0x6B333` 先写出解码长度才调用解码器。
首次扩容失败或已确认读取完成后的分配失败可释放本场景闲置缓冲，再以同一成员的实际压缩长度重试一次。
重试不会跳过成员或改变像素。若重试仍失败，原版读取接口收到失败返回值，当前任务无法交付新的高清资源。
该路径不承诺在系统提交额度耗尽后仍能加载所有数据。

## 高清贴图读取与常驻资源

原版高清任务在 `0x11334F0` 把解码结果放进任务的 `+0x18` 向量。同步创建贴图和视图后，
`0x1133870` 通过 `+0x50` 和 `+0x70` 的独立持有者交付结果，原来的 CPU 向量要等完成列表销毁时才释放。
现在仅当同一任务、场景、归档和成员经过完整读取，原版创建调用成功一次，设备、资源、视图、
控制块与分配范围逐项吻合时，才由原分配器提前归还 CPU 存储。嵌套读取、缓存直接命中而未调用创建函数、
尺寸异常或任何校验失败均沿用原有寿命。纹理、视图与任务本身的释放顺序保持原样。

`HDSTREAM decoded release` 中 `cumulative_bytes` 是累计提前归还的字节数。`bytes_before_first_clear`
统计原版首次清理非空完成列表前已归还的字节，可定位加载瞬间的积压。两者都不能直接换算成整局提交峰值差。

部分武器和载具模型使用 `.RAB`。仅处理 OBJECT 和 WEAPON 直属目录中包含 TEXTURE、MODEL、
HD-TEXTURE 三个标准目录的这类模型包，且只考虑高清成员。只有解码后的完整 DDS 相同、设备相同、
单一压缩材质的视图和资源描述均合格时才能复用。保留每个名称、任务和持有者。`HDSTREAM share`
中的 `rab_checked`、`rab_reused` 和 `rab_bytes` 是 RAB 接收方在本批次中的统计，已计入总数。

以下离线检查不创建图形设备。第一条核对原版代码边界、原生替换函数和本机模型包目录，第二条读取当前
安装中所有标准模型 RAB，按重复存储长度筛选、解码并逐字节比较候选。该清单覆盖相互独立的任务，
重复字节数描述整个安装中的潜在复用量，实际共享只发生在同一批次内。

```powershell
build/hd_stream_test.exe --cpu-only "<游戏目录>/EDF.dll" "<Mods>/OBJECT/BG_TANK.RAB" "<Mods>/WEAPON/EDF6VC_COAX_GUN505.RAB"
python -B tests/hd_stream_archive_audit.py "<游戏目录>" --mods Mods
```
