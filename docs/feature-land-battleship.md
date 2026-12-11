# 陆地战舰

测试场任务包的「陆地战舰」使用 M045 平原，沿原生移动要塞路线入场。玩家从舰体侧面拦截，舰桥是可攻击的核心区域。任务通过独立的资源名和任务目录加载，可与原版要塞同时存在。

## 构建与安装

在本项目的 Python 环境里运行以下命令。输入为这艘战舰的已贴图 GLB。可从附件解压 13 张原始 DDS 并通过 `--dds` 指定，构建时转为带 mip 的 2K 颜色贴图。

```powershell
python tools/make_land_battleship.py build <模型.glb> --dds <贴图目录> --out <输出目录>
python tools/make_land_battleship.py check <输出目录>
python tools/make_land_battleship.py install <输出目录>
```

安装使用已有的测试场任务包和文件归属登记。关闭游戏后执行 `python tools/make_land_battleship.py uninstall` 可卸载这一关和它的私有资源。模型和生成的包保存在本地。

## 对象契约

- 468 米级舰体保留源比例，在一个 MRAB 中保存近距网格和两级 LOD。矩形碰撞沿甲板和履带布置。碰撞层使用原生 SHKT，舰桥核心单独有碰撞体。
- 移动沿用 MovingFortress 的 CAS 根运动，舰体跳过原版步行要塞起立和行走时的上下起伏。履带随舰体前进。
- 三座主炮从源网格按连通件拆分。每座由原生 Battery 单独瞄准和开火。舰首、舰尾各四个垂发点，每个点的配置为一次连发 32 枚。
- 原生移动要塞在构造阶段会启动指定序号的材质播放器。保留其播放器表，即使这些轨道的原版材质名在舰体上没有对应材质。空表会在生成时触发 EDF.dll 0x6DC844。
