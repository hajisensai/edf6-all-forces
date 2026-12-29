// 等级上限的纯逻辑（武器等级 / 护甲拾取点数），weapon_equip.cpp 与 mission_armor_floor.cpp 共用；逆向见
// docs/re/weapon-level-cap-re.md §2、§4b。无游戏依赖，tests/level_cap_logic_test.cpp 直接测。
#pragma once
#include <cstddef>
#include <cstdint>

namespace crew::levelcap {
// 上限是否生效。联机：原版标志 GS+0x14FC8（只由原版写：房间界面 0x8F2290 清 0、0x901100 按房间属性写，会话 0x7865A0
// 按房间开关且上限 > 0 写），插件只读不写。线下：插件自己的结论（开关开、钩子装齐、不是测试场），原版标志不看：它在
// 线下没有写入者，留着的是上一个联机房间的值。
constexpr bool InForce(bool offline,bool offlineCapOn,bool nativeFlag) noexcept {
    return offline ? offlineCapOn : nativeFlag;
}

// 原版谓词 0x8BC850 / 0x95B1E0 的比较：`cmp level,cap; jbe` 无符号，所以上限 -1 永远不超限。
constexpr bool OverCap(bool inForce,int level,int cap) noexcept {
    return inForce && static_cast<std::uint32_t>(level)>static_cast<std::uint32_t>(cap);
}

// 本模式的护甲上限（拾取点数），-1 不封顶。联机：房间护甲开关 GS+0x14C50 > 0 时取原版 0xD8130（本模式成员 7 元素 7）。
// 线下：线下模式的元素 7 是整数 0（原版恒 -1），上限生效时取同内容号联机模式的同一项（onlineTwinCap），即同一关、同一
// 难度开了护甲限制的联机房间的上限。
constexpr int ArmorCap(bool offline,bool offlineCapOn,int roomSwitch,int nativeCap,int onlineTwinCap) noexcept {
    if(offline)return offlineCapOn ? onlineTwinCap : -1;
    return roomSwitch>0 ? nativeCap : -1;
}

// ModeList 一项里用到的三个成员：8 是否在线、9 内容号、10 模式类型（0 离线剧情、1 在线）。
struct ModeFacts { int online,content,type; };
// 与线下模式同内容号的联机模式（成员 8 与 10 都是 1）的下标，-1 没有。原版和安装器生成的任务包都是一离线一在线同内容号
// （docs/re/mission-list-re.md §7，tools/make_edf5_campaign.py mode_entry）；GetModeNo 也取第一个（类型, 内容号）匹配的。
inline int OnlineTwin(const ModeFacts* modes,std::size_t count,int content) noexcept {
    for(std::size_t i=0;modes && i<count;++i)
        if(modes[i].online==1 && modes[i].type==1 && modes[i].content==content)return static_cast<int>(i);
    return -1;
}
}  // namespace crew::levelcap
