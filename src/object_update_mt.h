#pragma once

namespace crew {
// 插件启动时调用（ini ObjectUpdateMT，默认 1；docs/re/object-update-mt-re.md）：System::update 的 slot5 循环里，
// InsectBase、HumanBase 及要塞炮台与附属模型对 0x6ED800（骨骼 -> 碰撞代理）的调用改成登记，纯计算交给工作线程，游戏线程在
// 需要结果时（帧内射线 / 盒体 / 刚体查询可能碰到代理层、布娃娃切换、刚体改位置、删对象、再次直接调用、
// 循环结束）按登记顺序串行提交。基础路径的指纹不符时拒绝安装。场景任务的七对分发、汇合调用点
// 另行校验，按批量分块，保留原生工作线程和同步点。单对不兼容时只跳过该对。
bool InstallObjectUpdateMultithread() noexcept;
// Prefetch only when the consumer window was installed successfully.
bool ObjectUpdateWorkersReady() noexcept;
// A live window alone cannot scale a class whose registration stayed native.
struct ObjectPoseSites {
    bool soldier,humanoid;
    static constexpr ObjectPoseSites From(bool human,bool model,bool piece) noexcept {
        return {human,model && piece};
    }
};
ObjectPoseSites ReadyObjectPoseSites() noexcept;
// Game thread only. Keyframed proxies must arrive at the next slot-5 write.
void SetObjectUpdateSpan(unsigned steps) noexcept;
// Only return displaced instructions after matching the entire owned pose gate.
bool VerifyObjectPoseGate(unsigned char (&original)[9]) noexcept;
// Offline observations only. No flushing from the observer and no
// substituted bytes without checking the full installed gate.
bool VerifyObjectQueryGate(unsigned function,unsigned& site,unsigned& count,unsigned char (&original)[10]) noexcept;
bool ObjectQueryWindowIdle() noexcept;
// 插件自己要直接读写代理之前调用（游戏线程；别的线程或未安装时什么都不做）：把已登记的全部提交。
void FlushObjectUpdates() noexcept;
// Game thread, inside slot 5 only. Drain proxy writes before letting
// the native query pool read the world concurrently.
bool PrepareTerrainQueries() noexcept;
// PerfProbe：本周期的 PERF OBJMT 行（登记数、按原因的 flush、并行计算 / 串行提交 / 等待耗时），然后清零。
void ReportObjectUpdateMT(unsigned frames) noexcept;
}  // namespace crew
