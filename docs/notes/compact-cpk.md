# EDF6 本地资源包去重

用源码目录中的 Python 3 运行。只处理本机 Steam 原包，勿分发游戏资源。保留每个新包旁边的同名 .cpk.recovery。
它含原始目录、对齐填充和完整原包的 SHA-256，必须配合对应的新包才能还原，不能修复损坏的资源。

## 启动器

安装全军出击后，在启动器首页勾选「优化地图和模型占用的磁盘空间」立即开始。原包默认未勾选。
选项反映游戏目录中的真实文件状态。启动、安装和升级均不会自动勾选。取消勾选会验证并还原原包。
处理前退出游戏，处理时不要在 Steam 更新或校验。每次只生成一个临时包，还原最大的包约需 22 GiB 空闲空间。
中断后可继续处理剩余包，或选择「还原已优化的资源包」。已经验证的包不重复生成。

Windows 启动器在同卷临时文件上完成去重后，调用系统 compact.exe 的 LZX 模式，再逐字节还原验证。
需要支持 WOF 的 NTFS 卷。已有共享包时可点「继续无损压缩（NTFS）」单独升级，无须先还原。
显示的节省量包含文件系统压缩收益，文件逻辑长度不变。以下命令行 pack 仅做归档去重。

## 生成、验证与恢复

在独立输出目录运行，以下命令假定原包在 stock，新包在 compact，还原目标在 restored，三个目录已创建。

```powershell
python tools/compact_cpk.py pack stock/Chunk02.cpk compact/Chunk02.cpk
python tools/compact_cpk.py verify compact/Chunk02.cpk
python tools/compact_cpk.py restore compact/Chunk02.cpk restored/Chunk02.cpk
```

Root.cpk 和 Chunk01.cpk 同理。输出文件必须不存在。失败时 .partial 不能用作游戏文件。
pack 在发布输出前重建整个原包并核对 SHA-256。verify 只读，不保存重建结果。restore 在校验通过后才改为目标名。
替换游戏目录文件须先取得游戏队列且确认游戏已关闭。请在 Steam 更新、校验或使用不支持共享范围的旧安装器前还原。
Steam 可能覆盖新包。若已经更新，不能把旧恢复索引套在新版上。

## 布局

仅适用于经验证的 EDF6 Steam 包。EDF.dll 0x69980 起的连续读取路径要求非 HD 数据紧接表头且顺序不变。
HD 路径 0x6B2DC 单独 seek 读取，使用低 32 位。按重叠收益分组，每组物理跨度小于 1900 MiB。
每份 RAB 仍有独立的完整逻辑范围，范围可相交，公共 HD 成员只写一次。完整相同的档案复用同一起点。
材质名、模型、贴图内容和画质均不改。CPK 的 TOC 和文件 CRC 开关关闭，原 CRC 字段仅作旧值保留。
恢复验证覆盖所有成员、非 RAB 数据、原始元数据和尾部。安装器按 .recovery 和头标记识别新包，读取时重建连续 RAB。
第三方工具直接按 FileSize 抽取会把重叠范围一起抽出，占用更多内存和空间。勿对新包再次 pack。

实测全军出击离线 RM015（模组覆盖地图）、M001（Root）和 M028（Chunk02）。
不承诺无模组模式、所有关卡、联机以及旧安装器兼容性。
