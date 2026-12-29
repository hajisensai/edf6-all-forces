# 空降兵支援兵（Air Raider NPC）逆向与实现

拍板台 pr438-9d3cc0fd：指挥官模式召唤的空降兵 NPC 用 Engineer 兵种外观和武器，并且自己交战。

## 逆向结论（EDF.dll Steam 0x678CCB46，原版代码索引 vanilla-code）

- 原版空降兵是 `xgs_scene_object_class = Engineer`。Engineer 的工厂 vtable 是 `0x17CF0B0`，类 vtable 是 `0x17CF100`。
- Engineer 的 Think 用的是基类 `0x596B50`，和 AssultSoldier（突击兵）是同一个，没有空降兵专属的 AI 路径。所以挂 AI 走的是 SoldierBase 通用逻辑：
  - `0x5942BB` 读 `soldier_load_weapon`，NPC 按模板 SGO 装武器。
  - 插件 `src/npcai` 的 kSoldiers 表已经有 `{0x17CF100, 0x596B50, ..., "AirRaider"}` 这一行，AI 列表能认出它。
- Engineer 继承的 `+0x340` 保存本机玩家的输入对象指针。玩家绑定函数 `0x54ED40` 把玩家编号写入 `+0x338`，用该编号调用 `0x77030` 选出对应输入对象（步长 `0x2D70`），在 `0x54ED6D` 将返回值写入 `+0x340`。解绑函数 `0x54EDB0` 将编号置为 -1，并在 `0x54EDBA` 清空指针。AI 乘员创建路径也会经 `0x54E740` 在 `0x54E83A` 清空该指针。
- Engineer 第 5 槽 `0x563DC0` 先执行士兵基类更新 `0x59ABB0`，随后在 `0x563DD1` 检查输入对象。指针为空便返回；有本机输入对象时，才检查第一个武器能否转为 `Weapon_RadioContact`、更新无线电状态与镜头过渡。两种情况共用第 7 槽 Think `0x596B50`。
- Root.cpk 里没有空降兵 AI 模板：`OBJECT/N60x_*` 只有突击兵、翼装、重装三类。

## 模板生成（tools/make_air_raider_npc.py）

原版 N601（突击兵 AI 模板）是由玩家突击兵 P505 改出来的。拿它和 P505 逐个比顶层键，差异分两类：

- 模型类（BODY_KEYS）：`animation_model`、`ragdoll`。
- AI 类（AI_KEYS）：
  - `game_object_talk_setting`
  - `human_climb_settings`（N601 少了 `animation_speed` / `step_over_animation_speed`）
  - `human_frame_skip_enable`
  - `human_ragdoll_quality`
  - `soldier_color`
  - `soldier_load_weapon`
  - `soldier_sub_weapon_slot`

`soldier_weapon_slot` 在两者之间相同，都是一组 `[0,1]`。玩家空降兵 P508 的是三项装备，所以生成时也把它按模板覆盖。

生成器以玩家空降兵（CONFIG.SGO `SoldierInit[2][2][0]`）为底，套上 N601 的 AI_KEYS 和 `soldier_weapon_slot`。可切换的同一只手装感应式粘弹枪（eWeapon134）和机炮 B 信标枪（eWeapon023）。`soldier_color` 两份都取成员版，因为队长版着色的是空降兵模型上没有的突击兵头部材质。

`build()` 有三道校验，任一不过就拒绝生成，不靠猜补齐：

- 每次都核对「N601 相对 P505 的差异集」仍等于 AI_KEYS ∪ BODY_KEYS。
- 粘弹枪必须 `SecondaryFire_Type == 0`，以便敌人靠近时自动起爆。机炮 B 必须仍是发射 `SmokeCandleBullet02` 的 `Weapon_BasicShoot`。原版信标命中后呼叫 Whale 的炮击。
- 文件同时是统一模型文件：挂上原版菜单空降兵（`SoldierInit[2][5][1][0]`）的菜单键，用 `menu_preview.check` 校验。房间 / 总部预览显示的就是战斗加载的同一份文件。

输出 `Mods/OBJECT/EDF6VC_AIRRAIDER.SGO` 和 `EDF6VC_AIRRAIDER_LEADER.SGO`，归属者 `airraider`（pylib/ledger.py）。安装器在新兵种之后写入，卸载时释放。

## 插件侧

- `SupportWeapon::airRaider = 17`：
  - 排在 `kSupportArmedKindCount` 之后，不带玩家武器，用本体自带武器。
  - 兵种分类 `SupportSoldierClass = 4`，组成面板单独占一行（`kComposeClasses = 5`）。
  - 没有涂装 / 背包（`SupportKindHasLooks` 为 false）。
- 本体文件缺失时（`SupportKindInstalled` 为 false）：
  - 记一行日志，不预载、不出动。
  - 指挥官模式点空降兵会直接结束模式并提示重装。
  - 不用其他兵种代替。
- 预览：菜单兵种 2，模板 `EDF6VC_AIRRAIDER`，武器行 `eWeapon134`。
- 交战时，这套配装在允许空中支援、目标距自己至少 20 米且在信标射程内、附近没有友军时优先切到已装填的信标枪。其余情况用粘弹枪。开火沿用士兵原有的射线、瞄准与停火命令；弹量、装填和命中后的炮艇火力由游戏武器处理。

## 联机

- 本体由资源 id `(weapon<<8)|role` 决定，各端解析出同一个文件。武器和动作走原版士兵 / 武器复制。
- 房间协议升到 41：40 版不认种类 17，旧版成员由房主拒绝进房（`src/mod_room.h` 历史条目）。

## 待实机验证

- Engineer NPC 能否正常 Think、举枪、射击，粘弹起爆是否正常。
- 地上交战时能否切换机炮 B、命中并触发炮艇火力；地底、停火命令和友军靠近时是否停用信标。
- 粘弹爆炸对友军的影响。
- 菜单兵种 2 的预览。
- 联机客机看到的兵种、武器、动作是否与房主一致。
