// 整备界面武器页的游戏侧：读武器表 / 持有位 / 等级上限 / 当前装备，写一个槽（docs/re/weapon-select-re.md）。
// 列表与判定的纯逻辑在 weapon_list_logic.h；这里只取运行时事实、按同一判定写 GS。
// 玩家装备（GS+0x6E98）与兵种（GS+0x6E90）只经这里写（整备武器页、整备方案切换）；3D 预览的消息 4 只经
// roompreview::ShowPlayerWeapon 发（调用方写成功后自己叫它），这里不发。
//
// 线程：除 InstallWeaponEquip 外都只在游戏的 UI 更新里调（菜单 OnUpdate 链，即原版选择界面运行的那个线程）。
// 有上限的房间使用上一关的掉落上限；原版和整备菜单均由 0xD8850 读取。
#pragma once
#include "weapon_list_logic.h"
#include <array>

namespace crew::wequip {

// 核对签名并安装房间武器上限规则。不符时记 "WEQUIP REFUSED ..."，之后所有调用返回失败 / -1。
bool InstallWeaponEquip() noexcept;
bool Ready() noexcept;

inline constexpr int kPlayers=2;   // GS 里的两份装备（1P / 分屏 2P，步长 0x3E60）
inline constexpr int kClassesMost=10;   // GS 每名玩家留的兵种格数（docs/re/newclass/count.md §0）

// 兵种表（模式对象 GS+0x130 的 SoldierInit，原生 0xE34D0 / 0xE3680 / 0x959170）。每次调用现读：插件兵种 4/5 由
// soldier_classes 在模式载入时注入，注入前 / 失败时这里就是原版的 4。-1 / nullptr：未就绪、表不在、兵种越界。
int ClassCount() noexcept;                    // 1..kClassesMost
int ClassSlots(int cls) noexcept;             // SoldierInit[cls][4] 的槽数
const wchar_t* ClassName(int cls) noexcept;   // 游戏文本里的兵种名（名字键 SoldierInit[cls][1]，如 SoldierType_ZwVehicler）

// 运行时武器表（GS+0x130）。表还没载入（[cfg+0x188] 为空）或未就绪：-1 / false。
int RowCount() noexcept;
int FindRow(const wchar_t* id) noexcept;                 // 区分大小写，-1 不在表里
struct RowFacts {
    int category=-1;
    int level=0;                   // 行 +0x20：游戏显示与封顶用的等级
    wchar_t id[64]{};              // 行 +0 的 WEAPONTABLE 名（截断到 63 字）
};
bool ReadRow(int row,RowFacts* out) noexcept;

bool Owned(int row) noexcept;                             // WeaponRecord flags bit0（weapon_records.h，含搬家后的行）
// WeaponRecord flags 的 NEW / UP（原版选择界面同一判定，wlist::BadgeOf）。只读：原版只在出击时清（docs/re/weapon-select-re.md §5）。
wlist::Badge Badge(int row) noexcept;
// 原版说明栏 0xD8A90 的属性：WEAPONTEXT text_table[row] 的属性表，每个参数由原生 0xD7CE0 按该行 WeaponRecord 的星级
// 求值（与原版界面显示的数一致；格式化见 wlist::FormatSpecLine）。文字表未载入时像原版一样先调 0xD9350 载入。
// 表里没有这一行 / 读不到：false。
bool ReadSpec(int row,wlist::WeaponSpec* out);
int LevelCap() noexcept;                                  // -1：不封顶（上限不生效，或 0xD8850 返回 -1）
// 当前模式是线下模式（ModeList 成员 8 为 0）。读不到当联机。
bool OfflineMode() noexcept;
// 线下等级上限生效：线下模式、开关 OfflineWeaponCap 开、线下钩子全部装上、不是测试场。护甲上限（mission_armor_floor）
// 也按它。联机时恒 false（联机看原版 GS+0x14FC8，插件不写它）。
bool OfflineCapInForce() noexcept;
bool SplitScreen() noexcept;                              // 两位本机玩家（GS+0x14FF4），不计远端成员
int CurrentClass(int player) noexcept;                    // GS+0x6E90+player*0x3E60；-1 读不到 / 不小于 ClassCount
// 某兵种 6 个槽当前的行（-1 空；该兵种没有的槽也是 GS 里的原值）。
bool ReadEquipped(int player,int cls,std::array<int,wlist::kSlotsMost>* out) noexcept;

// 当前表的目录：生成数据按名字找行（表里没有的不列）；表里有、生成数据里没有的行（别的 mod 追加）作为来源
// kSourceOther 的单行系列，名字用它的 WEAPONTABLE 名。表未就绪时返回 false。
bool BuildCatalog(wlist::Catalog* out);
// player 在 cls 兵种的装备、持有位与 NEW / UP 快照（按当前 RowCount）与等级上限；favourites 不动（由页面从 ini 读）。
bool ReadLoadout(int player,int cls,wlist::Loadout* out);

struct EquipResult {
    wlist::Verdict verdict=wlist::Verdict::absent;   // ok 才写；same 不写也算成功
    bool written=false;            // GS+0x6E98 那一格已写成 row
};
// 写一个槽：就是只要这一槽的 SetClassSlots（GS+0x6E98 只有一条写路径）。按表里读到的类别 / 等级、持有位、上限、
// 本兵种其它槽，用 wlist::CheckEquipRow 判定（规则同原版 HUiHQWeaponSelect），ok 才写
// GS+0x6E98+player*0x3E60+cls*0x18+slot*4。3D 预览由调用方经 ShowPlayerWeapon 通知。
// 不存档：原版确认路径上也没有存档 / 脏标记（docs/re/weapon-select-re.md §4），装备随游戏自己的下一次存档写盘。
EquipResult Equip(int player,int cls,int slot,int row) noexcept;

// 一次写一个兵种的几个槽（整备方案切换）：want[s] -1 不动；判定见 wlist::PlanClassSlots（同 Equip 的规则，重复按写完
// 以后判，两槽互换也能写；被拒的槽留原值）。未就绪 / 读不到：返回的 changed 为 0、verdict 全为 absent。
wlist::ClassPlan SetClassSlots(int player,int cls,const std::array<int,wlist::kSlotsMost>& want) noexcept;
// 选兵种：写 GS+0x6E90+player*0x3E60（0..ClassCount-1）。
bool SetClass(int player,int cls) noexcept;

}  // namespace crew::wequip
