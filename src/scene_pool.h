#pragma once

namespace crew {
// 原版 xgs 作业池的派发 0x65E90 / 汇合 0x65F10 入口各改成跳到插件（docs/re/scene-pool-re.md）：作业函数是能接受区间的
// 0x118FC00（System 场景记录）/ 0x116F610（动画）时由插件自己的作业池跑（scene_pool_logic.h），其余照原版。
// ini ScenePool / ScenePoolHelp 每批读，运行中可切换。指纹不符就一处不改，记一行 SCENEPOOL refused。
bool InstallScenePool() noexcept;
// PERF SCENEPOOL 行（PerfProbe=1，perf_probe.cpp 每个报告周期调一次）。
void ReportScenePool(unsigned frames) noexcept;
}  // namespace crew
