# 设置与按键

所有参数都在 `EDF6VehicleCrew.ini`（中文注释）。游戏运行中改完保存，约 1 秒内生效。（开发者：出厂 ini 由 `tools/config_keys.py` 经 `tools/gen_config.py` 生成。）

**插件按键在游戏自己的按键设置里改**（2026-10-26，`src/keyconfig.cpp`、`docs/re/keyconfig-re.md` §5～§7、`docs/plans/plan-2026-10-25-keybinds.md` §4）：
HQ → 设置 → 按键设置，列表末尾多了六页「插件：通用与小队 / 视角与摄像机 / 飞行载具 / 地面载具 / 无畏舰 / 沙扎比」，用原版的改键框、
同页撞键互换和「恢复默认」。键存进原版的键位表（随 COMMON.CFG 保存）；ini 里的 `*Key` 只在第一次装好时作初值，之后改 ini 不再生效
（以后版本新增的键同样只在第一次出现时取 ini 值，已改过的键不动）。插件页没挂上时（日志 `KEYCONFIG ... NOT offered`），以及只装
EDF6AutoTurret 时，键仍按 ini。
步行机甲的跳跃键跟随原版「载具 → 机甲 → 跳跃」（默认鼠标中键）。旧插件页的独立跳跃键不再生效。
只管键盘鼠标；手柄按钮（`*Button`）仍在 ini 里改。自制 Q 标记和 EDF6AutoTurret 的锁定键跟随原版通用页的「标记」键（`NpcMarkKey` /
`LockKey` 写 0 仍是关闭）。为减少撞键，插件把原版通用页的默认「聊天」改为 Enter、「语音」改为 K（只影响新建键位表和通用页「恢复默认」，
不改你已有的 COMMON.CFG；老玩家想用新默认需在通用页按「恢复默认」）；编队键改 U、沙扎比米加炮改 X。仍有意保留的同键（如原版 Shotcut T 与
副武器 T、原版上下车 E 与无畏舰右横移）清单见 `tests/keybind_test.cpp`。

开发验证方法见[测试场与实机测试](testing.md#原生渲染记录)。
