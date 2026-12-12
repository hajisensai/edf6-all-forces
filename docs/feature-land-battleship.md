# 陆地战舰支援

在全军出击的测试场任务包选择「陆地战舰支援」。玩家从我方战舰侧面出发，一同迎击三波入侵者。关卡使用 M045 平原和原生要塞路线。敌群全部消灭后结算。

动画版开场可自由移动。六架运输机分成三对，分别吊住舰首、中段和舰尾，以 36 米/秒飞越平原。第 12 秒脱钩时，飞机继续平飞，战舰继承水平速度，从 108 米高处自由下落。距落地约 40.5 米时，四组推进器点火，在 2.25 秒内减速，于第 18 秒着陆。随后战舰从两侧舱盖放飞三对 EDF 友军无人机，沿原路线推进。三座主炮使用 EDF 埃普西隆的电磁炮弹体和发射音效。

## 构建与安装

输入为一号舰 GR036 的完整高精度 GLB 和 AC8_LandBattleships.7z 的解压目录。构建器读取其中的 `anims/Live/Content` 和 `static/Live/Content/Vehicles/Ground/GR036_ldbs1/Model/SM_GR036_ldb1_Body_All.glb`。构建环境需要 NumPy、SciPy、Pillow 和项目的 edf6cmpl.dll。

空降版还读取同目录的 `Thruster/Model` 部件，以及项目模型库中的 `c130/transport.obj`、贴图和材质。运输机采用本地 FlightGear C-130 模型的原始尺寸。无人机调用全军出击的 `EDF6VC_JET_DRONE.SGO`。静态版本从地面开场。

```powershell
cmake --build build --target edf6cmpl EDF6LandBattleship
python tools/make_land_battleship.py build <模型.glb> --ac8 <解压目录> --out <输出目录>
python tools/make_land_battleship.py check <输出目录>
python tools/make_land_battleship.py install <输出目录>
```

安装使用已有的测试场任务包和文件归属登记。关闭游戏后执行 `python tools/make_land_battleship.py uninstall` 可卸载这一关和它的私有资源。模型和生成的包保存在本地。

## 对象契约

- 468 米级舰体保留源比例，在一个 MRAB 中保存近距网格和两级 LOD。矩形碰撞沿甲板和履带布置。碰撞层使用原生 SHKT，舰桥核心单独有碰撞体。
- M045 出生高度按履带下方的地面设置。初始化和行驶时用 16 个接地点拟合舰体高度、俯仰和侧倾。四组主履带各由一根独立骨骼控制，每组沿履带底面取 9 排点，分别测量左右履带的内外缘，求出支撑面并贴合坡度。行驶动画对整舰的额外抬升限制在 16 厘米以内，侧履带保留 15 厘米的悬挂行程，损毁动作使用原始曲线。
- 舰体使用原始高精度几何。动画包中的一号舰整舰网格仅有 13,119 个三角面，从它提取 13 组颜色、法线和表面参数贴图。EDF6 原生路线驱动位移，起步、行进起伏、8 组悬挂、28 扇舱盖和损毁姿态取自一号舰 PSA。舱盖时序映射到 EDF6 的起步、转弯、行驶和停车状态。
- 任务用 `CreateFriend` 登记战舰。三座主炮从源网格按连通件拆分。舰首、舰尾各四个垂发点，从 `vcobjects.store_sgo` 提取 EDF 齐射挂载中的制导子弹和垂发参数。脚本从每波存活敌人中为各挂点分配目标。原生 Battery 独立计时，每个挂点配置 32 枚。关卡在所有波次结束后按剩余敌方单位数结算。
- 原生 MovingFortress 在更新时按敌方编号重设挂点阵营。随任务安装的 `EDF6LandBattleship.dll` 在该调用点识别带 `edf6vc_land_battleship` 标记的我方舰体，让其挂点继承友军阵营。实体导弹容器传递锁定目标，弹体引用 EDF 的 `bullet_missile.rab`，碰撞按该模型拟合。
- 要塞炮台缺少车载武器提供的母弹姿态对象。直接使用 `MissileBullet02` 会在绘制时触发 EDF.dll 0x1100B90。这里从挂载的子弹配置中取出 `MissileBullet01` 直接发射，省去空中分裂阶段。
- 玩家使用旧版贴图时可替换为 `--dds <贴图目录>` 构建静态版。安装器只在游戏关闭后挂载全军出击配置，按任务清单校验资源，刷新时保留现有关卡和脚本。
- 原生移动要塞在构造阶段会启动指定序号的材质播放器。保留其播放器表，即使这些轨道的原版材质名在舰体上没有对应材质。空表会在生成时触发 EDF.dll 0x6DC844。
