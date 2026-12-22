# EDF6 Shader SGO 编辑

`tools/shader_edit.py` 支持 Steam 版 `DX11.cpk` 中 `SHADER/DX11` 和 `MAP/SHADER/DX11` 的小端 SGO 0x102，也能读取从包内提取的同格式散装文件。原版包内扫描到 485 个文件、2,237 个 `vs_5_0` 和 2,237 个 `ps_5_0` 槽位。工具从原始包只读提取，并把回包结果写到指定的新路径。

## 导出与回包

`list` 列出归档路径。`inspect` 输出每个槽位的 ID、数组路径、阶段、字节码偏移和 SHA-256。路径如 `["Deferred", 0, 4]` 对应 Deferred 的第一个 pass 的像素着色器。ID 以当前源文件的成员顺序编号，换源后请重新查看。

```powershell
$cpk = 'D:/steam/steamapps/common/EARTH DEFENSE FORCE 6/DX11.cpk'
$member = 'SHADER/DX11/SND_MECH.SGO'
$decompiler = 'D:/Tools/3Dmigoto/cmd_Decompiler.exe'

python -B tools/shader_edit.py list $cpk
python -B tools/shader_edit.py inspect $member --archive $cpk
python -B tools/shader_edit.py extract $member tmp/mech-shader --archive $cpk --id 1 --asm --decompiler $decompiler
# 编辑 tmp/mech-shader/0001.ps_5_0.hlsl
python -B tools/shader_edit.py repack $member tmp/SND_MECH_EDIT.SGO --archive $cpk --hlsl 1 tmp/mech-shader/0001.ps_5_0.hlsl
```

- 使用散装 SGO 时，省略 `--archive`，把源参数改为该文件路径。省略 `--id` 会导出所有槽位。`manifest.json` 记录源文件哈希和已导出的文件。
- HLSL 编译和 `extract --asm` 使用 Windows 的 `d3dcompiler_47.dll`。编译目标随槽位确定，入口默认 `main`，可用 `--entry` 指定。准备好已编译字节码时使用 `--dxbc ID FILE`。
- 默认使用 3Dmigoto 命令行发布包 `cmd_Decompiler-1.3.16.zip` 反编译 HLSL 和回编汇编。保留包内的 EXE 和 DLL 在同一目录。[3Dmigoto 发布页](https://github.com/bo3b/3Dmigoto/releases/tag/1.3.16)
- 已有 HlslDecompiler 可执行文件时，可用 `extract ... --decompiler PATH --decompiler-kind hlsl-decompiler` 试另一个 HLSL 后端。[HlslDecompiler 项目](https://github.com/AndresTraks/HlslDecompiler)
- 反编译结果是从字节码恢复的 HLSL。遇到无法反编译的槽位，工具仍会导出 DXBC 和请求的汇编，在清单里记录失败并返回非零退出码。可以编辑 `.asm` 里的指令，再用 `repack SOURCE OUTPUT --asm ID FILE --assembler PATH` 回包。保留原有输入、输出和资源声明。
- `--hlsl`、`--dxbc` 和 `--asm` 都可重复，用于同一次回包里的不同 ID。原文件和已有输出文件由工具保留。省略所有替换参数会写出与源文件逐字节相同的 SGO。

## 文件布局与兼容检查

引擎通过 SGO 的 technique 和 pass 查找着色器。原版可以让多个槽位指向同一段 DXBC。只编辑一个槽位时，回包会拆开共享引用。它保留原 SGO 的节点顺序、字符串池和填充内容，重新计算 raw 节点和字符串偏移，并维持 16 字节的 raw 区对齐。

回包保留原 DXBC 的反射区和输入输出签名，使用新程序和统计区并重算校验和。检查项包括目标阶段、签名、资源绑定和常量缓冲区大小。原来的纹理及常量绑定位置仍由游戏决定，编辑时要保留数据解释和常量布局。汇编路径另会比较声明指令。离线通过这些检查后，仍需在游戏里看对应 pass 的画面。

已有 EDF4.1 材质专用补丁继续由安装器和原测试使用。它的规则与素材覆盖范围见 [EDF4.1 材质与着色器契约](edf41-material-shader-contract.md)。
