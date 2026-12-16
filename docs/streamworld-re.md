# 试炼场的流式地形

## 地图与安装

普通测试场选择 M045 平原时，以及新品测试场，使用独立的 `AF_STREAM_RANGE`。普通战役和对战预设保留原地图。运行时从 `Mods/MAP/AF_STREAM_RANGE.STREAM` 识别地块池，地图文件由 `pylib/streamworld.py` 从玩家的游戏归档生成，安装和卸载由 `testrange/gen.py` 通过独立的 streamworld 归属记录管理。

每块边长 1024 米，网格间距 4 米。30 个槽位共用地形采样规则，绘制与碰撞使用同一份高度数据。出生点先铺，随后根据人物、载具、视野和移动方向加载周边地块。普通测试场的原版摆放点重定位到平整区域，保留朝向。试炼地图的碰撞体和改动由地块池维护，不参与静态地图二次烘焙。

## 运行范围

地形按坐标生成，地块离开后可以回收再用。运行中的可达范围仍受 Havok 物理窗口限制。半宽为 6000 米时，完整地块覆盖两轴各 −5120 到 +5120 米，移动范围还留有边缘余量。此版本没有在行进中重置物理原点。地面改动按块回放，网络协议为 TDIG 9，房间协议 57。

## 验证

- `tools/streamworld_check.cpp` 验证高度、接缝、地块调度、地形改动和重复生成。
- `tests/streamworld_net_test.cpp` 验证房间内的同步、重传和中途加入。
- `tests/autopilot/drive.py` 在新品测试场运行 `probe streamworld racetrack dist=21500 speed=375 slots=16 digs=2 tow=1`，检查日志中的 STREAMWORLD、SWDROP、SWJUMP、SWTOW 和 SWRUN。跑道里程是累计路程。
- 日志中的物理窗口、地块加载延迟和现场落地检查需结合具体机器判读。
