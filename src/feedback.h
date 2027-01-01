#pragma once
// 游戏里直接反馈（docs/manual/feedback.md）：按键或整备的系统菜单打开一个框，写几句话，连同那一刻的画面和日志发到测试站。
//   feedback_core.h  纯逻辑        feedback_box.h   框的布局和操作
//   feedback_send.*  后台线程：编码、打包、上传
//   feedback.cpp     画在 Present 之前（任何场景都有，读条也有）、键鼠手柄、截图
// 框开着时游戏收不到输入（common/edf/input_source.h Hold），游戏照跑，不暂停。
namespace crew::feedback {
bool Install() noexcept;
void Ask() noexcept;             // 打开（整备的系统菜单，界面线程）
bool Available() noexcept;       // 装上了、ini 里没关
}
