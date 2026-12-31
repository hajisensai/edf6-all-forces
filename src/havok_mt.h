#pragma once

namespace crew {
// 插件启动时调用（ini HavokMultithread，默认 1，实测见 docs/re/havok-mt-re.md §13）：让游戏已建好的 hkCpuThreadPool 处理 hkDefaultTaskQueue，
// hknp 物理步进的任务图在多核上并行（havok_mt_logic.h、docs/re/havok-mt-re.md）。改写三个调用点：步进前的空函数
// 0x119932F 换成每帧接队列，复位 0x118F0A0 的两个调用点先 close 队列并等 worker 退出。全有或全无：任何字节、
// vtable 槽或函数指纹不符就一处不改，记一行 HAVOKMT refused。启动时为 0 且未开 LivePerf 则不安装。安装后只在原版复位时切换。
bool InstallHavokMultithread() noexcept;
// The game thread joins up to 16 rows before returning. Rows must not throw
// or write objects read by another row. False means some rows did not run.
bool RunHavokRows(void(*fn)(void* context,unsigned row) noexcept,void* context,unsigned rows,unsigned* workerRows=nullptr) noexcept;
unsigned HavokRowWorkers() noexcept;
void ReportWorldTasks(double tickMs) noexcept;
bool PostSolveTicks(long long& ticks) noexcept;
}  // namespace crew
