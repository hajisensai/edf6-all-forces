# 支援战机的机型模型（2026-11-08）

原话与决定：`docs/feedback/feedback-2026-11-08-fighter-models.md`。

## 1. 模型来源调研

| 来源 | 有什么飞机 | 结论 |
|---|---|---|
| EDF6 原版（Root.cpk / Chunk01 / Chunk02 的 OBJECT） | `BOMBER401`（飞翼轰炸机）、`BOMBER501`（含 `bomber501_2`）、`TRANSPORTER401`、`V508_TRANSPORT`、各种 `PD6xx` 无人机 | 没有战斗机 / 截击机 / 攻击机 / 炮艇机。现在的支援机就是这几架缩放来的 |
| EDF5（本机 `EARTH DEFENSE FORCE 5\Root.cpk`） | `BOMBER401`、`BOMBER501`、`TRANSPORTER401`、`V508_TRANSPORT` | 同上，没有新机型 |
| EDF4.1（本机 `Earth Defense Force 4.1\Root.cpk`，`edf41/` 素材包同源） | `BOMBER401`、`TRANSPORTER401`、`VEHICLE302_HELI` | 没有新机型 |
| `edf5port/` | 只有武器登记与资源 | 无飞机模型 |
| 模型包 `dreadnought/`（已在 `RELEASE_MODELS`，`tools/prep_dreadnought.py`，来源见其 `SOURCE.txt`：仓库所有者决定随 mod 发布） | 《Dreadnought》的 RespawnJet：Fighter、Defender、Bomber、Interceptor（插件已用作无畏舰机库舰载机） | **采用**：四种机型正好对应战斗机 / 多用途（防御）/ 攻击（轰炸）/ 截击 |
| 模型包 `xm_*`（X-Morph: Defense，已在 `RELEASE_MODELS`） | 战斗机、攻击机、重型攻击机、轰炸机（固定翼），炮艇（八旋翼直升机） | 已作为各自的「X-Morph」请求机型在用，挂载是 X-Morph 的；炮艇是旋翼机，不能当固定翼炮艇机绕圈飞 |

## 2. 机型对应

> 2026-12-11 起四种支援改飞现实机型（A-10 / 歼-20 / 米格-31 / 歼-16，标记 7073–7076），见 §9；本节与 §3–§5 是 DN 外形时的记录。

| 支援（`kLaunchRows` 的 JetRole） | 新机体 | 模型 | 标记 | SGO |
|---|---|---|---|---|
| 对地攻击机 strike（含 DN 轰炸机·出击） | `Body::supStrike` | DN Bomber（27.6 × 22.9 m） | 7061 | `EDF6VC_DN_SUPPORT_STRIKE.SGO` |
| 制空战斗机 fighter（含 DN 战斗机·出击） | `Body::supFighter` | DN Fighter（28.9 × 17.7 m） | 7062 | `EDF6VC_DN_SUPPORT_FIGHTER.SGO` |
| 截击机 interceptor | `Body::supInterceptor` | DN Interceptor（17.5 × 30.2 m） | 7063 | `EDF6VC_DN_SUPPORT_INTERCEPTOR.SGO` |
| 多用途机 multirole（含 DN 防御者战斗机·出击） | `Body::supMultirole` | DN Defender（30.1 × 18.0 m） | 7064 | `EDF6VC_DN_SUPPORT_MULTIROLE.SGO` |

- 每架的耐久、挂载、净重与原来的同类机完全一样（`pylib/vcobjects.py` `SUPPORT_JETS`：从 `JETS['edf6tr_jet_<role>_mission']` 取，
  `JET_MASSES` 同值，支援战前配置 `kVehicleBodies` 的载重上限因此不变），飞法按原 `kKinds` 的角色。
- 为什么不直接让支援飞无畏舰舰载机（`Body::dn*`）：那四个机体是 `crewless`（机库无人放飞），支援机是真实机组驾驶；同一标记只能有一种
  模型与一套无人 / 有人属性。所以另起 4 个机体、4 个标记（7061–7064），SGO 由 `tools/make_dreadnought.py` 用同一份模型档案
  （`EDF6VC_DN_<MODEL>.MRAB`）生成，不重复打包模型。
- 原来的 `Body::strike / fighter / interceptor / multirole`（`EDF6VC_JET_*.SGO`，bomber 外形）保留给：玩家停放 / 请求的「·自驾」孪生机、
  测试场、接管与接机；这些不是「支援」，不在本次范围。

## 3. 碰撞、挂点、尾焰、座舱

- **碰撞**：SGO 的 `ragdoll` 指向该模型的 `EDF6VC_DN_<MODEL>_AIRFRAME.SHKT`（`pylib/aircraft_collision.py` 按模型实测），刚体框是整机框
  （`vcobjects.jet_sgo` 的 airframe 分支），与机库舰载机同一套；`make_dreadnought.check` 校验。
- **挂点**：武器全挂在 `body`（`jet_weapon_bones` 没有该模型的挂架时的规则，同机库舰载机）；`check` 校验每根武器骨骼都在模型里。
- **尾焰**：四个 DN 模型原来没有喷口骨骼（舰载机一直没有尾焰）。本次按模型网格实测排气口，写进 `pylib/jet_models.py` 的 `NOZZLE_EXITS`，
  `pylib/dreadnought_model.py` `NOZZLED` 在建模时加 `nozzle_<i>` 骨骼（`src/exhaust_nozzles.h FindNozzles` 按名字读，机库舰载机同样受益）：
  - Fighter：脊背两侧两个八角形喷口，口缘 z −7.6，中心 (±3.65, 2.31)，直径 1.43 m；
  - Interceptor（原作 "Booster"）：中线尾部一个推进器，12 边形端面 z −15.1，中心 (0, 6.16)，直径 0.97 m；
  - Bomber：两翼后缘高处两个大八角形喷口，z −10.77，中心 (±7.71, 7.59)，直径 3.39 m；
  - Defender：翼尖两个引擎吊舱的斜后端，中心 (±14.11, 1.04, −7.76)，直径 1.94 m（吊舱端面是斜面，判断依据是侧视图里的深色吊舱，**需实机确认观感**）。
  `make_dreadnought.check` 对每个舰载机档案跑 `jet_models.check_nozzle_bones`（骨骼与实测一致、可逆、不改蒙皮）。
- **座舱**：DN 模型没有座舱件（机库舰载机也没有），玩家登上支援机时没有第一人称座舱内饰。插件的 F-16 座舱（`pylib/cockpit_fits_plugin.py`）
  需要在每个模型里找机内空间，DN 战机是实心外壳，没有可放座舱的空腔；未做，列入待办。

## 4. 安装与缺模型

- 模型包的 `dreadnought/` 已在 `tools/build_release.py` `RELEASE_MODELS` 和分享包 `models-required.json` 的校验里；不需要新增模型文件夹。
- 没有模型文件夹时 `make_dreadnought` 不写任何 DN 文件（安装器一行提示，现在也说明这四种支援不出动）；插件在**规划阶段**就拒绝这四种支援
  （`src/support_dispatch.cpp`：`SupportAircraftReady` 为假时日志写出缺的 SGO、地图上提示「模型包缺失」），不花 pt、不退回旧外形。
  CI 的 nightly 安装包不带模型包，所以 nightly 单独安装时这四种支援不可用（与无畏舰、X-Morph 相同）。

## 5. 联机

每台机器按计划自己造支援机（`PrepareSupportAircraft`）。旧版会造 bomber 外形、标记 7001–7004 的机体，新版造 7061–7064：房间协议从 7 升到 8
（`src/mod_room.h`），旧版不能进新版房间。

## 6. 炮舰机、伞兵运输机换成 C-130；空中航母换成 Helicarrier（2026-11-10）

维护者原话（`docs/feedback/feedback-2026-11-10-support-plane-models.md`）：「没有模型来源的支援机型 直接去网站上拿呗，不用管授权」。

| 支援 | 现在 | 模型 |
|---|---|---|
| 炮舰机 gunship（`EDF6VC_CALL_GUNSHIP[_F]`、C-130 炮艇机·出击 `EDF6VC_CALL_SORTIE_GUIDED`） | **AC-130**：新机体 `Body::c130Gunship`，标记 **7065**，`EDF6VC_C130_GUNSHIP.SGO` | 模型包 `c130/gunship.obj` |
| 伞兵运输机 transportPlane | **C-130**：`Body::transportPlane` 改用 `EDF6VC_C130_TRANSPORT.SGO`，标记由 7001 改为 **7066** | 模型包 `c130/transport.obj` |
| 空中航母 carrier / 自爆 / 人偶无人机母舰 | **Helicarrier**：新机体 `Body::supCarrier` / `supBlastCarrier` / `supDollCarrier`，标记 **7067 / 7068 / 7069**，`EDF6VC_HELICARRIER[_BLAST\|_DOLL].SGO` | 模型包 `helicarrier/helicarrier.obj`，见 6.4 |

### 6.1 来源

- FlightGear FGAddon 的 Lockheed C-130 Hercules：`https://svn.code.sf.net/p/flightgear/fgaddon/trunk/Aircraft/C130`（svn 直链，不用登录，
  2026-11-10 下载到 `D:\APP\edf6-models\downloads\flightgear_c130`），GPL v2（随模型复制 `COPYING`），`c130/SOURCE.txt` 记了来源与改动。
  机体 `Models/c130.ac` + `texture.png`、螺旋桨 `Models/Propellers/propeller.ac`，炮舰机的火炮取它自带的 AC-130 内饰
  `Models/Interior/ac130/armament/gau12`（两门 GAU-12 25 mm 加特林）与 `armament/40`（40 mm 博福斯），按它的 `all-gau12.xml` /
  `all-bofors.xml` 摆在机身左侧。
- `tools/prep_c130.py`（开发者用，读 AC3D：`pylib/ac3d.py`，只当数据读）→ `D:\APP\edf6-models\c130\`：两个 OBJ（游戏坐标、米，+Y 上、+Z 机头、
  +X 机体左侧）、每个材质的颜色 / 平法线 / 粗糙度贴图、`c130.json`（骨骼：机体 + 4 个螺旋桨 `c130_prop_<i>`）。起落架去掉（飞行姿态），
  舱门保持关闭；窗玻璃改为不透明深色。整机 40.29 × 11.63 × 29.64 m（翼展 × 高 × 长；原机 40.41 × 11.9 × 29.79）。
- 公开模型站上 AC-130 / C-130 的其它候选（Sketchfab、cgtrader 免费区）都要登录才能下载，FGAddon 的是唯一的直链，且自带 AC-130 火炮。

### 6.2 生成与接入

- `pylib/c130_model.py`：OBJ → `EDF6VC_C130_<GUNSHIP|TRANSPORT>.MRAB`（骨架照无畏舰：`mdl` → 模型骨骼，`globalSRT` → `body`（V506 锚点，
  BODY_AT）→ `c130_hull` → `c130_prop_1..4`；材质借 V505 车体材质）。`build_model(textures=False)` 只建网格不压贴图，给
  `jet_models._model_of` 量包围盒 / 碰撞用。
- `tools/make_c130.py`（安装器分组 `c130`，ledger 所有者 `c130`，模型输入 `c130/`）：两个模型档案、各自的碰撞
  `EDF6VC_C130_<M>_AIRFRAME.SHKT`（`aircraft_collision.C130_FILES`，24 × 32 格，SGO 带 `edf6vc_airframe` 成员，同 DN 支援机）、两个 SGO：
  - 炮舰机：`vcobjects.C130_JETS` 的 `edf6tr_c130_gunship`，炮舰机原有的耐久与挂载，`make_jets.with_gunner_seat` 加侧炮手座；
  - 运输机：`edf6tr_c130_transport`，打击机的耐久与挂载，`with_passenger_seats` 加 12 个乘客座（共 13 座）。
  - 座舱（`pylib/cockpit_fits_plugin.py`）：驾驶座 `plane_deck_gun` / `plane_deck` 眼点 (0.6, 3.0, 10.0)（更靠前时座舱面板从机头露出），
    炮手座 `remote_display` (1.5, 2.4, 3.0) 朝左（yaw 90），乘客 `plane_hold` 首座 (-0.9, 2.2, 3.0)。眼点周围净空用射线实测（见该文件注释）。
  - `check`：SGO 的模型 / CAS / 标记 / 耐久 / 挂载 / 碰撞文件 / 武器骨骼、炮手座与乘客座、模型档案 `c130_model.check_archive`（跳过座舱嫁接的骨骼与材质）。
  - 没有 `c130/` 文件夹时什么也不写（安装器一行提示）；插件在规划阶段就拒绝炮舰机支援 / 伞兵运输机（`SupportAircraftReady`：机体 SGO 未预载），
    不退回 bomber401 外形。CI 的 nightly 安装包不带模型包，所以 nightly 单装时这两种支援不可用（同无畏舰支援机）。
- `make_jets` 不再写 bomber401 外形的伞兵运输机（`EDF6VC_JET_TRANSPORT.SGO`、`EDF6VC_TRANSPORT_PLANE.MRAB` 及其座舱）。
  `EDF6VC_JET_GUNSHIP.SGO`（`Body::gunship`，标记 7011）与 `EDF6VC_FLY_GUNSHIP.SGO`（空袭兵请求来自驾的炮舰机）保持 bomber401 外形：
  标记 7011 仍是请求孪生机的，机库 / 抓取规则不变。

### 6.3 为什么另起标记

- 插件按 mission_setup 标记认机体（`jet.cpp` `IsJetVehicle` / `CrewlessJet`、`playerjet_kinds.inc` `BoardRowOf`）。
  - 炮舰机：侧炮的出膛点按整机包围盒算（`src/gunmuzzle.h`），bomber401 是 51.9 × 4.0 × 16.2 m，C-130 是 40.3 × 11.6 × 29.6 m。
    同一个标记分不出两种外形，所以 C-130 炮舰机用 7065，`jet_bay.cpp AirframeOf` 按标记取 `kC130Gunship` 或 `kGunship`；
    `kC130Gunship` = `make_jets.muzzle_airframe(make_c130.C130_AIRFRAME)`：框以载具原点为中心（`veh+0x90` 是碰撞箱中心，炮舰机的碰撞箱就是整机包围盒，`make_jets.check_rigid_centre` 在生成时核对），`make_c130.check_muzzle` 对模型、`selftest support_c130_models` 对头文件各校验一次。（2026-11-10 审查更正：最初把框放在机腹原点上方 5.8 m，向下开火的出膛点会落进机身；bomber401 炮舰机的 `kGunship` 同因偏高 2.1 m，一并改正。）
  - 运输机：原来与打击机共用 7001，`BoardRowOf` 再按模型骨骼认成 bomber401；C-130 不是 bomber401，会被认成打击机（elevon 轰炸机），
    所以改用 7066，`kBoardable` 给它自己一行（按打击机的飞法）。
- 质量：两者都按 C-130J 机体的 54.6 t（`JET_MASSES`，同 7011；2026-11-26 起，见 §8）；挂载同各自原来的（`stores.inc` 已重新生成）。
- 联机：每台机器按计划各自造支援机，旧版会造 bomber401 外形、标记 7011 / 7001 的，新版造 7065 / 7066：房间协议 8 → **9**。

### 6.4 空中航母：Sketchfab 的 Helicarrier

- 来源：Sketchfab「Helicarrier」`https://sketchfab.com/3d-models/helicarrier-97cf6cccb2fa48c18fbef5c5600c434d`（uid
  `97cf6cccb2fa48c18fbef5c5600c434d`，上传者 ramonaflowers，glb 元数据署名作者 CoolCat；许可 **CC Attribution（CC BY 4.0）**；
  12841 三角形、一张 1024² 贴图）。用账号 token 走下载 API（token 只在运行时从 `%USERPROFILE%\.edf6-sketchfab	oken` 读，不进仓库 / 日志），
  原件在 `D:\APP\edf6-models\downloads\sketchfab_helicarrier\`，只当数据读（`python -I`）。选它是因为在可下载的候选里它有「四个升力风扇 + 甲板 +
  舰岛」，风扇正好对上插件的四个倾转推进器，面数也适合游戏。
- `tools/prep_helicarrier.py`（开发者用）→ `D:\APP\edf6-models\helicarrier\`：缩放到全长 80 m（系数 0.202），x 以四个风扇中心的平均为 0、
  y 以最低点为 0、z 居中；整机 **45.96 × 16.39 × 80.0 m**（宽 × 高 × 长；原版 V508 × 1.6 是 59.4 × 17 × 76.8 m）。舰首 +z（双叉甲板），舰岛在右舷（-x）。
  四个升力风扇（轮毂 + 辐条 + 转子圈）从船体里按连通面切出来作独立部件，绕轮毂**立起来**（轴朝 +z）存进绑定姿态，SOURCE.txt 记来源与改动。
- 推进器映射：插件 `jet_flight.cpp Thrusters` 按骨骼名 `boosterF_l / F_r / B_l / B_r` 把推进器绕本地 X 从 0° 转到 -110°（悬停 -90°）。
  四个风扇就用这四个名字（`helicarrier_model.THRUSTERS`，轴心为轮毂：前 (±15.5, 8.9, 0.7)、后 (±13.8, 9.0, -23.0)，直径 8.7–9.7 m），
  所以巡航时风扇竖着、悬停时转平落回风扇圈里，插件逻辑不改。每个风扇下挂一根 `nozzle_<i>`（`jet_models.with_nozzles`，宽 = 风扇直径），尾焰沿用。
- 着地倾转限幅：`src/nacelle_reach.h` 另给 `kHcFront` / `kHcBack`（`aircraft_collision.nacelle_lowest` 对新模型实测，`aircraft_collision_check`
  在有模型包时逐项核对），`jet.cpp NewEntry` 按标记记下 `Jet::liftFans`，`Thrusters` 据此选表。风扇最低点离船底至少 5 m，实际不会限制倾转。
- 无人机：放出点 / 停靠点不改（`jet_carrier.cpp kLaunchBelow` 25 m、`jet_internal.h kDockBelow` 15 m，都在载具原点 = 碰撞箱中心之下）。
  新模型高 16.39 m，停靠点在船底下 6.8 m、放出点 16.8 m，都在船体投影内；`make_helicarrier.check_drone_bay` 生成时从源码读这两个常量核对
  （离船底不小于 5 m、在投影内）。
- 生成：`pylib/helicarrier_model.py`（骨架同 C-130：`mdl` → `helicarrier` → `globalSRT` → `body` → `hc_hull` → 四个风扇，再加喷口骨骼）、
  `tools/make_helicarrier.py`（安装器分组 / ledger 所有者 `helicarrier`，模型输入 `helicarrier/`）：`EDF6VC_HELICARRIER.MRAB`、碰撞
  `EDF6VC_HELICARRIER_AIRFRAME.SHKT`（`aircraft_collision.HELICARRIER_FILES`，SGO 带 `edf6vc_airframe`）、三个 SGO（`vcobjects.HELICARRIER_JETS`：
  各自原机种的耐久、挂载与质量，标记 `HELICARRIER_MARKS` 7005→7067、7009→7068、7010→7069）。
- 座舱：舰岛里的眼点 (-4.0, 12.5, -19.0) 净空只有约 1–3 m，`plane_deck` 收缩 8 轮仍穿出舰岛斜壁，所以用 `remote_display`（`cockpit_fits_plugin`）。
- 另起标记的原因同 6.3：新外形的包围盒、喷口、倾转表都不同，按标记才分得开。V508 外形的空中航母（7005 / 7009 / 7010）仍是空袭兵请求来自驾 /
  测试场停放的孪生机，不变。可驾驶：三行 `kBoardable`（旋翼、无人机挂载，同原航母）。
- 没有 `helicarrier/` 文件夹时什么也不写，三种航母支援在规划阶段拒绝（`SupportAircraftReady`：机体 SGO 未预载），不退回 V508 外形。
- 联机：新版造 7067–7069 的航母，房间协议 9 → **10**。

### 6.5 需实机确认

- Helicarrier：舰首方向（+z 双叉甲板朝前）与大小观感；四个风扇巡航竖立、悬停转平落回风扇圈（倾转方向）；尾焰从风扇下方喷出；
  碰撞与降落（整机最低点着地）；无人机从机腹下放出 / 回收的位置；舰岛 `remote_display` 座舱的位置与朝向；
- 两架 C-130 的大小与飞行观感（比 bomber401 窄 12 m、长 13 m、高 7 m），炮舰机绕圈时侧炮从机体包围盒外出膛的观感；
- 驾驶座 / 炮手座 / 乘客座的第一人称座舱位置与朝向（只做了离线净空检查）；
- 螺旋桨不转（骨骼已留，插件未驱动）；没有尾焰（涡桨，模型没有喷口骨骼）；
- 运输机投伞兵的位置（仍是插件按机体原点投放）。

### 6.6 武库鸟：ACE COMBAT 7 的 Arsenal Bird 与 M101（2026-11-28，取代 2026-11-26 的 TU-1600 天顶截击机）

发布端可用 `python tools/build_release.py --arsenal-blend "工程路径.blend"` 导入 `Arsenal Bird and MQ-101.blend`。
构建环境也可以通过 `EDF6VC_ARSENAL_BLEND` 指定源工程，通过 `EDF6VC_BLENDER` 指定便携版 Blender 5.x 的 `blender.exe`。
打包时后台读取 `Arsenal Bird` 和 `MQ-101 - gameplay` 场景，将机体、机腹挂架、桨叶转轴、UV 和内嵌贴图转换到 `models/arsenal_bird/`。
玩家照常点安装，安装器读取随包的模型数据生成 EDF 模型和碰撞。
母机翼展为 200 m，无人机长 5.7 m。EDF 驱动桨叶、机腹夹具和无人机外翼。

用户原话与设计决定见 `docs/feedback/feedback-2026-11-28-arsenal-bird.md`，与 AC7 的对照见 `docs/plans/plan-2026-11-28-arsenal-bird-ac7.md`。
2026-11-28 起只有**一架机**（「合并，删出击…照原版实现」），支援栏一行「武库鸟 · 守点 / 跟随」：

- **呼叫**：`ARSENAL_BIRD` / `ARSENAL_BIRD_F`（7122 / 7123，`JetRole::arsenalCarrier`）→ Body::arsenalCarrier（标记 7071，
  `vcobjects.ARSENAL_CARRIER_JET`）。原来的「武库鸟·出击」（7808 `SORTIE_MISSILE_RAIN`，Body::salvoInterceptor 7070）已删，
  武器表行号按退役行保留（`tools/calls.py retired`）。
- **机种**：自己的 `Role::arsenal`（`jet_internal.h kKinds`）：旋翼飞法但不悬停，巡航 45 m/s，目标 / 锚点上方 300 m，
  燃料 15 × `JetFuelSec`（AC7 微波供能），2200 m 内找目标，3000 m 内用垂发。
- **母机参数**（`CarrierSpec`，`kArsenalCarrier`；悬停母舰是 `kHoverCarrier`）：同时在空 12 架（`kCarrierDrones` 由 6 提到 12，
  悬停母舰仍用前 6 个）、弹仓 80 架、每 1.5 秒成对放出；翼下舱位一对一对沿翼展排开（离中线 15 m 起，每对再外 15 m，最外 90 m，
  机体原点下 10 m），沿机头方向放出（2026-11-29 前横向放出，M101 爬进机翼把母机撞到 173° 倾斜）；奇数舱位是护卫，
  绕母机巡逻（`EscortsMother`），偶数的出击；回收点在机体下方 40 m（`CarrierSpec::dockBelow`），25 m 内算收回。不悬停：不为回收停住、
  挨打不侧移、放无人机不减速，沿 600 m 半径的圆以 25 m/s 飞，站点就是锚点（不向目标靠）。
- **飞法**（2026-11-29，用户「武库鸟的移动是什么垃圾东西」；`jet_flight.cpp Cruise`）：不再用旋翼母舰的 `Hover`（速度直接滑向目标点、
  机头甩向目标），改成固定翼式：速度始终沿航迹；转弯靠协调倾斜（倾角最大 `kCruiseBank` 0.35 rad，6 秒把航向误差转平，
  倾角 1.5 秒内跟上、不超过机种滚转速率）；速度按机种推力 / 刹车与 `Lean` 的加加速度平滑，不低于最低速度；爬升最多速度的 20%。
  离站点在 1 到 1.5 倍轨道半径之间时，速度在巡航和绕场速度之间连续过渡（原来 45 → 25 m/s 一步跳）。
- **螺旋桨**（2026-11-29）：安装时 `salvo_model.split_props` 把 8 台推进器的 16 组四叶桨（每台一前一后对转）从机体网格拆到各自
  桨毂处的蒙皮骨骼 `ab_prop00..15`（按推进器 x 排序，前组在前）；`Pose::props`，`HeliFrame` 对每架武库鸟（本机、他机副本、
  玩家驾驶）调 `JetPropellers` → `SpinProps`，按游戏时间绕桨轴转（2.5 转 / 秒，同台两组反向、左右镜像）。无状态，联机不需要同步。
- **垂发**（`jet_combat.cpp VlsFire`）：沿用原来的齐射导弹 `STORES['SALVO']`（每次触发 256 枚，分 32 轮、1.55 秒打完，分裂子弹），
  挂在机背新骨骼 `ab_vls`（`salvo_model.VLS_BONE`，机身中央顶面，实测 y 12.92 m）；冷发射由「下坠」改为「向上弹出」
  （`SALVO_DROP_GRAVITY` −4）。载弹 1024 枚（4 次齐射），有锁定就打，两次至少隔 12 秒，不需要机头对准；对空对地都打
  （直接找齐射挂载，不走按目标类型选弹的 `PickStore`）。另挂两枚 AIM-9X（凑满 506 的四个挂架，玩家驾驶时可用）。
- **M101**（Body::m101Drone，标记 7072）：机炮 + AIM-9X × 2（AC7 的配置）+ AGM-114 × 2（打 EDF 的地面目标）。
  联机仍是 `SupportDroneKind::gun`，每台机器从母舰标记解析出 M101。
- 房间协议 28（`mod_room.h`）。

来源与整理：

- 来源：ACE COMBAT 7 的社区 mod「Arsenal Bird (AIAS)」（压缩包 `Arsenal Bird-3317-1-1-1757441192.7z`，其中 `~AIAS_Base_P.pak` 的 UE 4.18
  网格与贴图：武库鸟机体和 M101 无人机 `w_wuav_m101_arsb`，解成 OBJ + PNG），设计属 Bandai Namco。涂装 14。原件只当数据读
  （`python -I`，脚本放在原件目录外、路径当参数传），不进仓库。
- `tools/prep_arsenal_bird.py`（开发者用）→ 模型包 `arsenal_bird/`：源坐标是 UE 的（厘米，+X 机头、+Y 右、+Z 上，左手系），
  游戏坐标 (x, y, z) = (-Y, Z, X) / 100，镜像后绕向正好是游戏的（实测体积为正，不翻面）；最低点为 y 0，x、z 居中。补顶点法线
  （45° 自动平滑，源文件没有）；机体 5521 个 V 落在下一格（-1..0，UE 按 wrap 采样）的三角形上移一格。SOURCE.txt 记署名与改动，
  `arsenal_bird.json` 记骨骼、材质、尺寸。
- 尺寸：模型目录里是 mod 网格自己的尺度 106.6 × 14.9 × 22.8 m（AC7 设定翼展 1100 m）；按用户 2026-11-28「缩小点吧，200m 或者一百米」
  生成时放大 1.877 倍（`salvo_model.MODELS['arsenal_bird'].scale`），**200 × 27.9 × 42.8 m**（翼展 × 高 × 长），111267 三角形全保留（一个材质，不跑 `mesh_simplify`：
  四叶螺旋桨和薄舵面最先被塌缩吃掉）。M101 **6.37 × 1.01 × 5.70 m**，4379 三角形（2026-11-29 起机翼展开，之前折叠状态 3.24 × 1.53 × 5.70 m）。
- M101 机翼展开（用户 2026-11-29「无人机甚至没展开」）：源网格是 AC7 收在舱里的状态，外翼板向下、向内折在机腹下，整机还横滚约 5°。
  安装时 `salvo_model.unfold_m101`（`Spec.folded`）按几何找出两块折叠外翼板（平板、沿 z 至少 2 m、倾斜超过 30°，两侧各一块）
  和贴在板上的部件（全部顶点离板面 0.1 m 内、离铰链 0.25 m 以上；铰链处的机身配件不动），先按两侧铰链扶正横滚，
  再把每块板绕沿 z 的铰链线转到水平向外，外翼零件各自绑定在铰链骨骼上。Blender 工程直接读游戏版无人机的翼骨和顶点组。
  放飞时先保持折翼 0.32 秒，再用 0.64 秒展开。返航时对准原舱位，进入回收走廊后随距离折翼。碰撞采用展开姿态的外形。
  机腹夹具在放行和回收窗口伸出，完成后收回。武库鸟低频桨声、MQ-101 风扇声及夹具的释放和捕获声由 EDF 插件合成，随距离衰减。
- M101 缩放依据：源模型只有 1.33 m 长，放在 5.7 m 的原有机炮无人机（`EDF6VC_DRONE.MRAB`，pd607 ×3，`jet_models.RECIPES`）旁边像一枚导弹；
  插件的无人机 AI、碰撞和武器都按那架的尺寸定，所以按长度对齐放大 4.2897 倍（`DRONE_LENGTH` 5.7 m）。
- 贴图：机体颜色图 4096 × 2048 减半到 2048 × 1024（一架支援机，4096 宽光颜色就要 22 MB 显存），M101 的减到 1024²（同时在空中多架、共用）。
  法线是 BC5（只有 R / G），按 DirectX 绿通道（实测 G 朝下 0.54 / 0.80）重建 Z；MREC（R 金属 / G 粗糙 / B 自发光）重排成插件的
  R 粗糙度 / G 金属度，B（M101 灯的自发光）没有槽位，丢掉。材质沿用 V505 船体材质换贴图（同 C-130）。
- 无喷口：武库鸟是螺旋桨推进，M101 的尾焰也没建模，两个模型都没有喷口骨骼，插件对没有喷口骨骼的模型不画尾焰（`src/booster.cpp ExhaustOf`）。
- 生成：`pylib/salvo_model.py`，骨架同 C-130：`mdl` → 模型骨骼 → `globalSRT` → `body` → 机体，武库鸟再挂垂发骨骼 `ab_vls`，
  最后挂 `hp_gun` / `hp_store`。
  `tools/make_jets.py` `salvo_files` 写出 `EDF6VC_SALVO_INTERCEPTOR.MRAB`（机体，两种模式共用）、`EDF6VC_M101.MRAB` 与各自的碰撞
  （`aircraft_collision.SALVO_FILES`，属于 `PACK_FILES`），以及 `EDF6VC_JET_ARSENAL_CARRIER.SGO` / `EDF6VC_JET_M101.SGO`。安装器缓存的模型输入是 `jets` → `arsenal_bird/`，发布包（`build_release.RELEASE_MODELS`）带这个目录。
- 发射点：垂发从 `ab_vls` 出膛（见上）；其余挂载从 `hp_store`，偏移沿用原版导弹舱的四个炮口偏移（`vcobjects.hardpoint_muzzles`，所有战机共用）。
  `jet_hardpoints.with_hardpoints` 把 `hp_store` 放在**机腹**中线（没有起落架骨骼时取机身纵向中部，在炮口都在蒙皮内、离地不少于
  `GROUND_CLEAR` 的前提下取最高处）：实测（200 m 版）武库鸟 `hp_store` (0, 5.89, 0.02)、`hp_gun` (0, 5.47, 0.02)；M101 `hp_store` (0, 1.29, 0)、
  `hp_gun` (0, 0.86, 0)。没有发射器网格，发光只来自导弹本身。
- 可登乘：武库鸟（按 Helicarrier 的旋翼母舰行、`Role::arsenal` 的数值，`playerjet_kinds.h kArsenalCatch`）和 M101（按机炮无人机的固定翼行）都在
  `kBoardable`，SGO 驾驶座收四个兵种（`BOARDABLE_MARKS`）；没有请求来自驾的孪生（模型在模型包里），接机用玩家战斗机。
- 缺 `arsenal_bird/` 目录时，`make_jets` 打一行提示，不写这两个模型、碰撞和两个 SGO；插件规划时找不到预载的 SGO，两个呼叫都不出动（同 6.4），
  不退回旧外观。
- 需实机确认：200 m 翼展在 300 m 高、600 m 半径盘旋下的观感与是否擦到高楼 / 山；垂发向上弹出（负重力）再点火的样子、锁定后是否真的打（机头不对准时）；
  12 架 M101 从翼下舱位成对放出、护卫绕母机、回收的位置；玩家驾驶 200 m 飞翼的手感；碰撞与着地；质量仍按 339.7 t（§8，没跟着放大）下的撞击。

## 7. 验证

- 离线：`python tools/make_dreadnought.py --out tmp/dnout`（生成 + `check`：SGO 模型 / 标记 / 耐久 / 挂载 / 碰撞 / 武器骨骼 / 喷口骨骼）、
  `tools/selftest.py` `support_jets_wear_their_models`（C++ `kLaunchRows` / `kBodies` / `kBoardable` / `kVehicleBodies` 与 vcobjects、
  support_loadout 一致，标记不撞，协议 ≥ 8）、`support_dispatch_test`（机体未安装：规划阶段拒绝并说明，什么也不造）。
- C-130（2026-11-10）：`python tools/make_c130.py --out <scratch>`（生成 + `check`：两个 SGO 的模型 / CAS / 标记 / 耐久 / 挂载 / 碰撞 /
  `edf6vc_airframe`、炮手座与 13 座、模型档案骨骼 / 蒙皮 / 着地、`check_muzzle` 整机包围盒 = `C130_AIRFRAME`；本机约 1 分 46 秒）、
  `selftest` `support_c130_models`（kLaunchRows / kBodies / kBoardable / gunmuzzle.h / jet_bay.cpp / 协议 ≥ 9）、
  `gunship_muzzle_check`（AC-130 箱：正下方出膛在机腹下、平射在翼尖外、横穿长度 = 翼展）、`cockpit_build_*`（C-130 两个生成模型的座舱骨骼预算按
  `c130_model.SKELETON_BONES`）。
- 需实机确认：四种模型的大小与飞行观感（DN 模型比原 bomber 外形宽）、尾焰位置（尤其 Defender 翼尖吊舱）、导弹 / 机炮从 `body` 发出的观感、
  编队间距（模型更宽，翼尖可能相碰；NPC 刚体是整机框）、低空俯冲时整机框与地面的余量、玩家登机后的视角（无座舱内饰）。

## 8. 机体质量按真实原型（2026-11-26）

用户：「重量全得重新做，全都还原一下」，选「按真实机型重做」。`pylib/vcobjects.py` `JET_MASSES`（`src/stores.inc` `kJetMasses`）是
净重：挂载的重量比 `store_burden.h Ratio`、玩家撞击 `playerjet.cpp RamMass` 和支援战前配置的载重上限（40%，`support_loadout.h`
`kVehicleBodies`）都以它为准；飞行的推力 / 过载常数按机种、与绝对质量无关，所以**空载飞法不变**，变的只是挂满后被拖慢多少、撞击多重、载重上限。

- 口径统一：**空重 + 满内油**，不含外挂（外挂由 `Ratio` 另加，算进来就重复了），不含乘员；只公布油量体积的按 0.8 kg/L 折算；取整到 100 kg。
- 有作战角色的机体按该角色的真机取（不管它穿哪个原版模型）；科幻 / X-Morph / 无人机没有原型，取**尺寸最接近的真机**，质量直接用、不按体积缩放
  （按包围盒体积缩放会让小机体满挂的质量比到 1.8 左右）。
- 来源：未注明的都是 Wikipedia 对应条目的 Specifications 段；B-1B 另对照 USAF 资料页。

| 机型（标记） | 原型 | 质量（旧 → 新） | 口径 | 来源 |
|---|---|---|---|---|
| 攻击机 7001、玩家攻击机 7202、支援 7073（A-10，原 7061）、无畏舰轰炸机 7043 | F-15E | 22 / 22 / 22 / 22 t → 21.6 t | 15,694 空重 + 5,858 内油 | Wikipedia F-15E |
| 战斗机 7002、玩家战斗机 7201、支援 7074（歼-20，原 7062）、无畏舰战斗机 7041 | F-15C | 16 / 16 / 16 / 14 t → 19.3 t | 13,154 + 6,103 | Wikipedia F-15 |
| 截击机 7003、支援 7075（米格-31，原 7063）、无畏舰截击机 7044 | F-14D（AIM-54 挂载） | 20 / 20 / 13 t → 27.2 t | 19,838 + 7,348 | Wikipedia F-14 |
| 多用途机 7004、支援 7076（歼-16，原 7064）、无畏舰防卫机 7042 | F/A-18E | 18 / 18 / 15 t → 21.2 t | 14,552 + 6,668 | Wikipedia F/A-18E/F |
| 空中航母 7005 / 7009 / 7010、Helicarrier 7067–7069 | C-5M（尺寸 67.9 × 19.8 × 75.3 m；V508×1.6 为 59.4 × 17.0 × 76.8 m，Helicarrier 46.0 × 16.4 × 80.0 m） | 120 t → 327.2 t | 172,365 + 154,880 | Wikipedia C-5 Galaxy |
| 无人机 7006–7008（含爆破 / 人偶无人机） | BQM-167A（6.1 m 长、3.4 m 翼展；模型 5.7 m） | 2.2 t → 0.7 t | 313 空重 + 约 435 L 燃油 ×0.8 | Kratos 公开资料（Wikipedia 条目未取到）；油量**未核实** |
| 炮舰机 7011、C-130 炮舰机 7065、C-130 运输机 7066 | C-130J 机体 | 70 t → 54.6 t | 34,274 + 6,700 US gal（25,360 L）×0.8；AC-130J 的炮与任务设备没有公开重量，不计（武器挂载另算） | Wikipedia C-130J；内油量**待复核** |
| 敌方战斗机 7020 | Su-27SK | 16 t → 25.8 t | 16,380 + 9,400 | Wikipedia Su-27 |
| 原初者战斗机 7030（翼展 19.5 m，机身框约同 F-16） | F-16C Block 50 | 12 t → 11.8 t | 8,573 + 3,200 | Wikipedia F-16 |
| X-Morph 喷气战斗机 7051（5.7 × 1.6 × 7.7 m） | Folland Gnat F.1 | 5 t → 2.8 t | 2,177 + 800 L ×0.8 | Wikipedia Folland Gnat |
| X-Morph 空中炮艇 7052（4.8 × 2.8 × 9.2 m） | Folland Gnat F.1 | 6 t → 2.8 t | 同上 | 同上 |
| X-Morph 重型突击炮艇 7053（12.3 × 4.0 × 14.5 m） | Su-25 | 15 t → 12.4 t | 9,800 + 3,200 L ×0.8 | Wikipedia Su-25 |
| X-Morph 重型轰炸机 7054（20.1 × 2.8 × 15.0 m） | A-6E | 30 t → 19.3 t | 12,093 + 9,030 L ×0.8 | Wikipedia A-6 Intruder |
| 武库鸟 7071（称重时 106.6 × 14.9 × 22.8 m，2026-11-28 放大到 200 m 后未改；7070 已删；2026-11-26 的 TU-1600 是 240 t） | Stratolaunch（117 m 翼展、73 m 长、15 m 高） | 20 t（借 7003）→ 339.7 t | 226,796 空重 + 112,874 燃油（最大起飞 589,670 − 外挂 250,000；Wikipedia 无油量数字，按差值） | Wikipedia Scaled Composites Stratolaunch |
| M101 无人机 7072（6.37 × 1.01 × 5.70 m，机翼展开后） | 同无人机 7006（BQM-167A） | 0.7 t（`JET_MASSES[7006]`） | 同无人机 | 同无人机 |
| 沙扎比 7401、无畏舰 7601 | 不是飞机 | 71.2 t / 1e8 不变 | 设定值 / 超级航母排水量 | — |

影响（离线算，原版挂载满挂时的质量比，推力与过载按它除）：

- 战机：攻击 1.244 → 1.249、战斗 1.064 → 1.053、截击 1.140 → 1.103、多用途 1.173 → 1.147，无畏舰截击机 1.215 → 1.103：手感几乎不变。
- 变重的：X-Morph 战斗机 1.19 → 1.34、炮艇 1.22 → 1.46、重型炮艇 1.28 → 1.33、轰炸机 1.19 → 1.29，无人机 1.12 → 1.38：满挂时推力 / 过载
  少约 11–19%，打空后恢复；不算剧烈，没改飞行代码。武库鸟（导弹模式，339.7 t）1.23 → 1.01，C-130 1.08 → 1.10，空母约 1.003。
- 撞击伤害与质量成正比：空母 / Helicarrier ×2.7、武库鸟 ×17、X-Morph 战斗机 ×0.56 等。
- 载重上限（40%）：攻击 8800 → 8640、战斗 6400 → 7720、截击 8000 → 10880、多用途 7200 → 8480 kg。**攻击机（含玩家攻击机）下降 160 kg**：
  已保存的 8640–8800 kg 攻击机挂载（如 38 枚 Mk 82 = 8740 kg）会按超重整条作废、按原版挂载出动并在日志点名；其余机体只放宽。
- 玩家旋翼升力（`hover_lift.h PlayerLift`，按净重的 −1/3 次方）：空母直接按 327.2 t 算会从 10.57 掉到 7.57 m/s²，刹车 1 s 时仍以 0.7 m/s
  下沉（`hover_lift_check` 失败），重现 2026-10-06「空母…完全没办法正常开」。所以把升力满额的基准质量 `kFullLiftMass` 随这次重估同比放大
  （10 t × 327.2 / 120 = 27.3 t），空母 / Helicarrier 保持 10.57、无人机仍是满额；`hover_lift_check` 改用真实的 327.2 t。
- 原版直升机的净重（`store_burden.h` `kHeliMass506` 5.5 t / `409` 6.8 t / `410` 15 t）这次没动。
- 需实机确认：空母 / Helicarrier 玩家悬停爬升是否与之前一致；X-Morph 机与无人机满挂的手感；武库鸟撞击与满挂手感；各机撞击伤害量级。

## 9. 支援战机换成现实机型：A-10 / 歼-20 / 米格-31 / 歼-16（2026-12-11）

原话见 `docs/feedback/feedback-2026-12-11-real-support-jets.md`：「召唤的飞机换成现实的那种飞机，不要用无畏舰的那几个」，追加「来个歼-20、歼-16之类的？
苏联的或者说俄罗斯的也来一个」。§2–§5 的 DN 外形由本节取代；无畏舰机库自己的舰载机（`Body::dn*`，7041–7044）不变。

### 9.1 机型与来源

| 支援 | 机型 | Sketchfab 来源（uid） | 作者 / 许可 | 整理后（翼展 × 高 × 长，三角形） |
|---|---|---|---|---|
| 对地攻击机 strike（含其出击） | A-10 雷电 II | "A-10 Thunderbolt II - Free"（f297968397534b59bd41fe989497ffcb） | bohmerang / CC BY-NC-SA 4.0 | 17.62 × 3.55 × 16.22 m，31,884 |
| 制空战斗机 fighter（含其出击） | 歼-20 | "Chengdu J-20 — 62103"（28275101534249d98fecfdfdce221921） | mgg8 / CC0 | 13.01 × 3.67 × 21.20 m，76,872 |
| 截击机 interceptor | 米格-31BM | "Mikoyan-Gurevich MiG-31BM — RF-92379"（8a12484bc1e745ffb59f7326b7e70c1d） | mgg8 / CC0 | 13.45 × 5.08 × 22.68 m，87,800 |
| 多用途机 multirole（含其出击） | 歼-16 | 'Shenyang J16 "Hidden Dragon"'（2b950f910677457fbb52b6096f81e70b） | andertan / CC BY 4.0 | 14.68 × 4.75 × 21.90 m，14,494 |

- 下载用 Sketchfab 的 gltf 格式（`model_gltf.zip`，`prep_real_jets.glb_from_zip` 只按 scene.gltf 的 URI 读成员、在内存里拼成 glb）：
  glb 格式会把贴图压到 1024²，A-10 的 4096² 整机贴图因此糊掉（用户 2026-12-12：「A-10的模型太低清了吧」）。贴图长边上限 2048
  （`MAX_SIDE`）：A-10 2048²（原 1024²）、歼-16 2048 × 1024（原 1024 × 512）、歼-20 / 米格-31 的涂装 1024 × 2048（原 512 × 1024）。
- 每架都按真机翼展 / 机长核对（`tools/prep_real_jets.py` `SOURCES`，误差 < 0.3 m；歼-16 原件约大 1.36 倍，按机长 21.9 m 统一缩放）。
- 落选：Sketchfab 上其余 J-20（一份比例矮胖、外形粗糙；一份用第三套 UV，`pylib/gltf.py` 读不了）、另一份 J-16（无 UV）、
  其余 MiG-31（一份贴图粗、机体偏转约 30° 且带导弹；一份自称取自 DCS，来源可疑、带杂物）。最早下载的 F-22 / F-14 / F/A-18F / F-16 未接入。
- 起落架：A-10 原件有收起 / 放下两套，保留收起的（按节点名）；歼-20、米格-31 原件只有放下的，按「完全落在起落架框内的连通件」去掉
  机轮、支柱和舱门（`Source.gear`，各剔 9,904 / 19,210 个三角形），轮舱开口保留；歼-16 原件没有起落架。
- HUD 玻璃、航行灯去掉，A-10 的座舱内饰（独立节点）去掉；其余三架的座舱内饰和机身同一网格，保留（第一人称时由插件座舱替换，见 §9.7）。
  座舱盖画成不透明的深色玻璃（游戏的车体材质不透明），单面、法线朝外。
- 座舱盖封底：歼-20 的座舱盖是封闭的透镜体、米格-31 的涂装盖框封到舱沿、歼-16 的座舱玻璃是一根封闭的管，它们的底面横在座舱里，
  会把第一人称座舱的空间截在舱沿。`prep_real_jets.canopy_floor` 去掉每架座舱盒（`Source.canopy`）里朝下、正上方有座舱玻璃的面
  （歼-20 2,074、米格-31 7,607、歼-16 658 个三角形）；外面看不到它们（在不透明座舱盖下、座舱之上）。
- 座舱盖与机身之间原件留有缝（歼-20 舱沿约 4 cm、A-10 约 3 cm），座舱里低于舱沿的东西会从缝里「露出机外」。`prep_real_jets.skirt`
  从座舱盖两侧下沿（封底去掉后留下的边；A-10 这种下面本来就敞开的，用玻璃自己的边）向机身内垂下 0.3 m 的裙边，朝外、同材质，把缝封住。mgg8 两份的法线 / 金属粗糙度贴图在第二套 UV 上，
  不读（材质按其系数），颜色走第一套 UV 的投影贴图；调色板式小贴图（128 × 4 / 256 × 4）放大 4 倍，免得 BC7 / DXT1 的 4 × 4 块串色。
- 模型包新目录 `real_jets/`（`D:\APP\edf6-models\real_jets`，不入库）：每架一个 OBJ / MTL、每个材质的 `_df / _nm / _rml.png`、
  `real_jets.json`、`SOURCE.txt`（URL、作者、uid、许可、改动）。原件在 `D:\APP\edf6-models\downloads\sketchfab_*`。

### 9.2 生成与接入

- `pylib/real_jet_model.py`：每架一个 `EDF6VC_REALJET_<MODEL>.MRAB`，V506 骨架（`mdl → <model>`、`globalSRT → body → rj_hull`），
  材质借 V505 车体材质；`nozzle_<i>`（`jet_models.NOZZLE_EXITS` 实测）挂在 hull 下；驾驶员第一人称座舱由 `make_real_jets` 嫁接（§9.7）。
- 喷口（按网格实测尾喷口口缘，凸包质心 + 等面积圆直径；火焰长 = 5 × 直径）：
  A-10 (±1.45, 2.00, −4.56) 直径 1.16 m；歼-20 (±0.70, 1.06, −9.60) 0.82 m；米格-31 (±0.72, 1.50, −11.34) 1.32 m；
  歼-16 (±1.12, 0.67, −8.96) 1.11 m（模型左右略不对称，左侧实测 x −1.21，镜像取右侧）。
- `tools/make_real_jets.py`（账本 owner / 构建组 `real_jets`）：四个档案、各自的 `_AIRFRAME.SHKT` 碰撞（`aircraft_collision.REALJET_FILES`）、
  四个支援 SGO `EDF6VC_REALJET_SUPPORT_<ROLE>.SGO`；`check` 校验模型 / CAS / 标记 / 同类耐久与挂载 / 碰撞 / 武器骨骼 / 喷口。武器全挂 `body`（模型无挂架）。
- 耐久、挂载、净重与同类机一致（`vcobjects.SUPPORT_JETS`、`JET_MASSES` 取同类值），支援战前配置 `kVehicleBodies` 的载重上限不变。
- 撞击半径（`playerjet_kinds.h` Wing 的 ram，约半翼展）：A-10 9、歼-20 7、米格-31 7、歼-16 7.5 m。
- `tools/make_dreadnought.py` 不再生成支援机 SGO（`EDF6VC_DN_SUPPORT_*` 删除，不留兼容层）。

### 9.3 标记与联机

- 新标记 7073–7076（strike / fighter / interceptor / multirole），理由同 §6.3：一个标记对应一种模型。7061–7064 不再使用。
- 房间协议 47 → 49（两个开发分支各自使用过 48）（`src/mod_room.h`）：每台机器按计划自己造支援机，旧版会造 DN 外形、标记 7061–7064，新版造现实机型；旧版不能进新版房间。

### 9.4 安装、发版与缺模型

- 安装器新增资产组 `real_jets`（`tools/installer.py`，`pylib/buildcache.py` 的 `GROUPS` / `MODEL_INPUTS` / `JETS_READ`，`pylib/ledger.py` `OWNERS`）。
- 没有 `real_jets/` 时 `make_real_jets` 什么也不写、提示一行；插件在规划阶段拒绝这四种支援（`SupportAircraftReady`，同 §4），不退回旧外形。
- 发版：`tools/build_release.py` `RELEASE_MODELS` 与冻结安装器 hiddenimports 加入 `real_jets` / `make_real_jets` / `real_jet_model`；
  分享包 `run_export.py` `EXTERNAL_MODELS` 加 `real_jets`。`data/release-model-inputs.json` 的私有 overlay 换成新包
  （原 44 个文件 + `real_jets` 76 个，sha256 `728dc7eb…56b9`（2026-12-12 补背面、原分辨率贴图后重打，取代 `8d4d9978…` 与 `217ba164…`），本机 `D:\APP\edf6-share\.work\release-models\`）：**合并前须上传到测试站 R2**
  `ci/release-models/<sha256>.zip`，否则 main 的 CI 拉模型失败。
  2026-12-22 起私有包是一个列表（`data/release-model-inputs.json` 的 `overlays`）：`real_jets` 在 `units` 包里，真实地点的数据另有自己的包（docs/notes/streamworld-buildings.md §4.2）。

### 9.5 验证与待实测

- 离线：`python tools/make_real_jets.py --out <scratch>`（生成 + `check`）、`python pylib/real_jet_model.py <scratch>`（四个档案 `check_archive`）、
  `selftest` 的 `support_jets_wear_their_models`（协议 ≥ 48、模型与 `real_jet_model.MODELS` 一一对应）、`hand_copies_agree`、
  `tests/test_hydrate_release_models.py`。
- 需实机确认：四种机型的大小与飞行观感、尾焰是否正好在尾喷口、碰撞（整机框与 SHKT）与编队间距、导弹 / 机炮从 `body` 发出的观感、
  歼-20 / 米格-31 机腹开着的轮舱是否显眼、座舱盖深色玻璃观感、第一人称座舱（§9.7）。

### 9.6 单面薄片补背面（2026-12-12）

- 预览里歼-16 一侧垂尾只剩一根细杆。根因：四个原件的材质全是 glTF `doubleSided`（两面都画），有的薄片部件只建了一层面
  （歼-16 的垂尾、边条侧面，米格-31 喷口内壁等），游戏剔除背面，从背面那一侧看就成了洞，只剩厚度方向的边。不是镜像翻绕向、也不是法线反。
- 修法（`prep_real_jets.back_faces`）：`pylib/outside_views.py` 从机外 26 个方向做正交深度缓冲（3 cm 像素），统计每个三角形被看到的是正面
  还是背面；从机外被看到背面（≥ 2 像素）的三角形补一份反向面（顶点复制、法线取反、绕向反转），等价于 doubleSided。补的数量：
  A-10 29、歼-20 93、米格-31 1,290、歼-16 736。机内（座舱里）看不到的面不动，座舱净空不变。
- 歼-20 预览里那根「细杆」不是缺面：它的垂尾外倾约 31°、两侧闭合且左右对称（实测两侧朝外面积各 1.47 m²），那个视角接近侧对，看起来细。
- 检查：`prep_real_jets` 生成后要求每个视图里背面像素 ≤ 0.1%；`real_jet_model.check_sides`（`check_archive` 调用，安装时也跑）从 14 个方向
  （5 cm 像素）看成品 MRAB，背面像素 > 0.2% 即失败。修之前的歼-16 侧视 14.1%、米格-31 正后方 9.3%，都会被拦下。

### 9.7 第一人称座舱（2026-12-12）

用户追问「第一人称呢。做的不好就算了吧，做的好可以留……稍微科幻点也无所谓，只要别太未来」。四架都接入插件战机用的 War Thunder F-16A 座舱
（`jet_f16`，与玩家自驾的截击机、战斗机相同），驾驶员一个席位，双座机坐前座。

- 眼点（`pylib/cockpit_fits_plugin.py`，挂 `rj_hull`；按模型实测座舱盖、座椅、仪表板定位，括号内为左 / 右 / 上 / 下 / 前 / 后净空，m）：
  A-10 (0.002, 2.45, 4.75)（0.39 / 0.39 / 0.34 / 1.82 / 1.08 / 1.53）；歼-20 (0.002, 2.38, 6.05)（0.45 / 0.45 / 0.27 / 0.74 / 1.0 / 0.4）；
  米格-31 前座 (0.002, 2.7, 4.85)（0.44 / 0.44 / 0.28 / 0.81 / 0.93 / 0.41）；歼-16 前座 (0.022, 2.25, 6.2)（0.35 / 0.35 / 0.32 / 0.46 / 0.75 / 0.21）。
  座舱比 F-16 小，套件按净空缩放（`cockpit_kits_plugin._model_kit`），从座位看去形状不变、四壁更近。
- 不透明座舱盖不挡视线：座舱盖单面朝外，从座位看是背面，游戏不画；眼点四周的原生座舱盖与座舱内饰由 `cockpit_shell` 拆成可见性子骨骼，
  只在该席位第一人称时收起，外部视角照常。
- `make_real_jets.build` 在 `model_lod.finish` 前调 `cockpits.graft_files`；`buildcache.COCKPIT_GROUPS` 加 `real_jets`（改 fit / 套件会重建）。
- `make_real_jets.check_cockpit`：眼点骨骼挂在 hull、位置等于 fit；眼点四周有 shell 区（六向净空有限）；眼点 2.5 m 内、低于眼点不超过 0.6 m、
  正对眼点（夹角余弦 > 0.1）的座舱玻璃三角形必须在席位 0 收起的 shell 子骨骼上。`real_jet_model.check_archive` 跳过嫁接的骨骼与材质。
- `tests/cockpit_build_test.py` 的 `GENERATED_MODELS` 登记四架：套件在模型里布置、不从机外露出、舱沿以下封闭、骨骼预算。
- 离线预览（`tools/cockpit_preview.py EDF6VC_REALJET_<MODEL> --generator make_real_jets`）：座位视角与机外两个视角，存 `tmp/real_jets_preview/`（不入库）。
- 未实测：游戏里座舱的大小与位置是否舒服、座舱盖背面剔除与 shell 收起的实际效果、飞行中 HUD 与仪表读数。
