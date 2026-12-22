#pragma once
// 整备：键盘和手柄的哪个键是哪个动作（armory_logic.h Key）。纯逻辑：键盘给一个「这个虚拟键按着吗」的函数，手柄给按钮位；
// 运行时 src/armory.cpp 接 GetAsyncKeyState / XInput，tests/armory_nav_test.cpp 接假的。
//   - 按着 Ctrl 或 Alt 时，字母、数字、空格不当快捷键；组合键只有 Ctrl+Z、Ctrl+Shift+C、Ctrl+Shift+V。
//   - W A S D 就是方向键。
//   - 输入框开着（armory_nav.h Typing）时字母、数字、空格、/ 都只是字符，方向只认方向键。
#include "armory_logic.h"

namespace crew::armory::keys {

namespace vk {
inline constexpr int kLeftButton=1,kRightButton=2,kBack=8,kTab=9,kReturn=13,kShift=16,kControl=17,kMenu=18,kEscape=27,kSpace=32,
    kPrior=33,kNext=34,kLeft=37,kUp=38,kRight=39,kDown=40,kDelete=46,kF1=112,kSlash=191;
}
template<class Down> void Keyboard(Down&& down,bool typing,Input* in) noexcept {
    bool* const h=in->held;
    const bool ctrl=down(vk::kControl),shift=down(vk::kShift),chord=ctrl || down(vk::kMenu);
    const auto plain=[&](int k) noexcept { return !chord && !typing && down(k); };
    h[kUp]=down(vk::kUp) || plain('W');h[kDown]=down(vk::kDown) || plain('S');
    h[kLeft]=down(vk::kLeft) || plain('A');h[kRight]=down(vk::kRight) || plain('D');
    h[kConfirm]=!chord && down(vk::kReturn);h[kCancel]=!chord && down(vk::kEscape);h[kBackspace]=down(vk::kBack);
    h[kTabPrev]=plain('Q');h[kTabNext]=plain('E');h[kSubPrev]=plain('Z');h[kSubNext]=plain('C');
    h[kStore]=plain('R');h[kPresetMenu]=plain('F');
    h[kJumpPrev]=down(vk::kPrior);h[kJumpNext]=down(vk::kNext);
    h[kSearch]=!chord && !typing && (down(vk::kTab) || down(vk::kSlash));
    h[kNextPlayer]=plain(vk::kF1);h[kDelete]=down(vk::kDelete);h[kSortie]=plain(vk::kSpace);
    for(int d=0;d<8;++d)h[kDigit1+d]=plain('1'+d);
    h[kUndo]=ctrl && !shift && !typing && down('Z');
    h[kRoomCopy]=ctrl && shift && down('C');h[kRoomPaste]=ctrl && shift && down('V');
    h[kMouseLeft]=down(vk::kLeftButton);h[kMouseRight]=down(vk::kRightButton);
}
// 键盘归输入法（ime_gate.h Hold）的一帧：键盘的动作都不算；鼠标、开关键照旧，手柄在它之后才写。
inline bool KeyboardDown(const Input& in) noexcept {
    for(int k=0;k<kKeyCount;++k)if(k!=kToggle && k!=kMouseLeft && k!=kMouseRight && in.held[k])return true;
    return false;
}
inline void Masked(Input* in) noexcept {
    for(int k=0;k<kKeyCount;++k)if(k!=kToggle && k!=kMouseLeft && k!=kMouseRight)in->held[k]=false;
}
// XInput 的按钮位；方向（十字键或左摇杆，一次一个）由调用方定好。
namespace pad {
inline constexpr unsigned kStart=0x10,kBack=0x20,kLb=0x100,kRb=0x200,kA=0x1000,kB=0x2000,kX=0x4000,kY=0x8000;
}
enum class PadDir : unsigned char { none,up,down,left,right };
inline void Pad(unsigned buttons,PadDir dir,bool lt,bool rt,Input* in) noexcept {
    bool* const h=in->held;
    h[kUp]|=dir==PadDir::up;h[kDown]|=dir==PadDir::down;h[kLeft]|=dir==PadDir::left;h[kRight]|=dir==PadDir::right;
    h[kConfirm]|=(buttons&pad::kA)!=0;h[kCancel]|=(buttons&pad::kB)!=0;
    h[kStore]|=(buttons&pad::kX)!=0;h[kPresetMenu]|=(buttons&pad::kY)!=0;
    h[kTabPrev]|=(buttons&pad::kLb)!=0;h[kTabNext]|=(buttons&pad::kRb)!=0;
    h[kSubPrev]|=lt;h[kSubNext]|=rt;
    h[kSortie]|=(buttons&pad::kStart)!=0;h[kNextPlayer]|=(buttons&pad::kBack)!=0;
}

}  // namespace crew::armory::keys
