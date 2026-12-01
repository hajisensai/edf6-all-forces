# 旧版 Havok 地图碰撞（2014 / 2015 hkp）→ 2020 hknp：游戏自己的迁移规则

用途：`pylib/hkp_legacy.py` 在安装时把 EDF4.1（hk_2014 二进制 tagfile）和 EDF5（hk_2015 TAG0）地图的 `collision.hkt`
转成 EDF6 原版地图同款的 Havok 2020 `hknpPhysicsSceneData`，让 `tools/make_map_underlay.py`（托底场）和
`tools/make_destruct_data.py`（可挖地块）能处理这 11 张图。转换照抄游戏自带的 Havok 迁移
`hkpPhysicsMigrationUtils` 0x160B950（ragdoll 加载 0x11A5270 遇到 `hkpPhysicsData` 时调用）的规则，下面是依据。RVA 均为 Steam 版 `EDF.dll`（0x678CCB46），汇编以
`vanilla-code` 索引为准。

## 加载路径与格式无关

- 地图碰撞：0x9908A0 → 0xF0A220 → `hkRootLevelContainer::findVariant` 0xF09810，按类型找 `hknpPhysicsSceneData`；
  路径上没有按地图名 / 来源分支，所以转好的 MAD 走的就是原版地图的路。地图加载 0x18C5E0 只在 0x18CB31 找
  `hknpPhysicsSceneData`，结果在 0x18CB4B 不判空直接用：未转换的 2014 / 2015 MAD 必崩。插件曾在 0x18CB31 挂运行时
  迁移钩子（`src/legacymap.cpp`），安装期转换上线后实机第四轮确认全部旧图都走 2020 文件、钩子从未迁移过，
  2026-12-01 删除（拍板台 pr467-8a9f3460）；安装器对每张旧图无条件转换、转不了就报错，不留未转换的 MAD。
- 场景装载 0x17D2A0：逐个 `bodyCinfo` 原样复制（含 position / orientation，`plVar4[6..9]`），
  `materialId`、`motionPropertiesId` 置 0xFFFF（统一用共享材质 / 运动属性，文件里的值不读）；形状里三角形
  material 值为 0xFFFF 时编解码器 0x11B8800 直接返回；λ 0x183000 把形状属性 0xF201 字符串哈希进 userData，
  迁移不写这个属性，转换也不写。

## 刚体（0x160B5B0 / 0x160ABC0，ctor 0xDA0A10）

| hknp 字段 | 来源 |
|---|---|
| name | hkpRigidBody+0xB8 |
| collisionFilterInfo | rb+0x4C |
| position / orientation | 运动状态 rb+0x1A0 / rb+0x1E0 |
| motionType | 跳表 0x160D170：hkp 5（FIXED）→ 0 静态，4（KEYFRAMED）→ 1，其余 → 2 动态（带 hkp 质量） |
| qualityId | 0xFF |
| flags / userData | 0 |
| 形状为空的刚体 | 跳过 |

原版地图静态体 qualityId 为 0、动态体为 3 并带 `hknpRefMassDistribution`；迁移写 0xFF、不带质量分布，转换跟迁移。

## 形状（0x160BE90）

- shrink 关闭（0x160BEF3）：凸体顶点原样，hkp 的 convex radius 保留。
- sphere → `hknpSphereShape`；box / convexVertices / cylinder → 凸包构建 0xDB61A0（1 点退化成球、2 点胶囊、3 点三角）。
- ConvexTranslate / ConvexTransform：变换烘进顶点。
- List / StaticCompound → `hknpCompoundShape`；MOPP → 子形状。
- extended / storage mesh → `hknpCompressedMeshShape`，三角 material 0xFFFF。
- **迁移丢掉的**：hkpTransformShape（14）、hkpCompressedMeshShape（15）、高度场返回 NULL，整块或子块丢弃。
  IG_DESERT508 的 370 个 compressed mesh 现在运行时没有碰撞；转换把它们保留下来（`Report.dropped_by_migration`）。

## 转换比迁移多做的（2020 构建器的限制）

- 凸包 >252 顶点 / 单面 >255 / 面索引 >65535：沿最长轴在顶点中位数处切开，边与平面的交点补进两半，递归；
  并集精确等于原凸包（`split_hull`，Qhull 体积核对）。只出现在 4.1 城市图的 22 个车辆刚体。
- 零厚度、半径 0 的静态凸体（2014 能建，2020 构建器拒绝）：多边形扇形三角化，进该刚体的网格。
- 原版 45 张图约 3.8 万个凸体里没有两面平板、最大 114 顶点：以上两种只来自旧格式。

## 不变量检查

`hkp_legacy.verify(hkt, out)`（`tests/test_hkp_legacy.py` 对真实文件跑）：刚体数与顺序、name、filter、motionType、
qualityId、位姿（float32）、动态质量；球心与半径；每个凸块落在同半径的某个原凸体内（加入后 Qhull 体积不增）且
凸块总体积等于原凸体总体积；三角形数、面积与包围盒（网格量化容差）。
