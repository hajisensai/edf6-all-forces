#pragma once
// 游戏内反馈的后台线程：截图编码、收日志打包、上传（WinHTTP）。游戏线程和渲染线程只交活、取结果，从不等它。
// 不依赖插件别的部分（tests/feedback_send_test.cpp 直接连本机的假服务器）。
#include "feedback_core.h"
#include <Windows.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>

namespace crew::feedback {

// 一帧画面，BGRA，行紧挨着。
struct Shot { unsigned w=0,h=0; std::vector<unsigned char> bgra; };
// 缩到 `w` x `h` 以内（平均），比例不变，不放大，不透明：框里的缩略图。与发出去的那张来自同一份像素。
Shot Shrink(const Shot& shot,unsigned w,unsigned h);
// 截图编成 PNG，超过 kPngMost 换 JPEG（质量逐级降），总在 `most` 以内；空：编不出来。*jpeg：用了哪种。
inline constexpr std::size_t kPngMost=6u<<20;
std::string Encode(Shot& shot,std::size_t most,bool* jpeg) noexcept;

// 从哪里收；发什么、怎么打码见 feedback_redact.h。versions：写进 versions.txt 开头的几行。
struct Folders { std::wstring game,plugins; std::string versions; };
struct Item { std::string name; std::size_t size=0; };   // 包里的一份，未压缩的大小
struct Logs { std::string zip; std::vector<Item> items; bool ok=false; };
Logs Collect(const Folders& from,bool (*stop)(void*),void* ctx);

// 机器号（64 个十六进制）；读不到 MachineGuid：空。
std::string MachineId() noexcept;
std::string WindowsName();

struct Letter { std::string version,client,note; bool withShot=true; };
// 现在备好的（渲染线程拿去列出来）。
struct Ready {
    bool packing=false,ok=false,shot=false,jpeg=false;
    std::size_t shotSize=0,zipSize=0;
    std::vector<Item> items;
    std::string machine;
    std::shared_ptr<const Shot> thumb;
};

class Courier {
public:
    using LogFn=void(*)(const char*) noexcept;
    using StartFn=HANDLE(*)(LPTHREAD_START_ROUTINE,void*) noexcept;     // 起后台线程；测试换成起不来的
    static HANDLE Start(LPTHREAD_START_ROUTINE run,void* self) noexcept { return CreateThread(nullptr,0,run,self,0,nullptr); }
    explicit Courier(LogFn log,StartFn start=&Start) noexcept : log_(log),start_(start) {}
    ~Courier() { Stop(2000); }
    Courier(const Courier&)=delete;
    Courier& operator=(const Courier&)=delete;
    // 有 `shot` 就换截图；`logs`：重新收日志。
    void Pack(std::unique_ptr<Shot> shot,bool logs,Folders from);
    void Send(Letter letter);
    void CancelSend() noexcept;             // 正在发的停下（结果是 cancelled）
    void Forget();                          // 截图和日志包都不要了，还没打完的也作废
    Ready Look();
    bool TakeDone(Outcome* o) noexcept;     // 一次发送有结果了
    int Percent() const noexcept { return percent_.load(); }
    // 游戏退出：停下手上的活，至多等 `ms`。之后再交的活不收。
    void Stop(unsigned ms) noexcept;
private:
    struct Job { std::unique_ptr<Shot> shot; bool logs=false; Folders from; std::unique_ptr<Letter> letter; unsigned draft=0; };
    static DWORD WINAPI Thread(void* self) noexcept;
    void Run() noexcept;
    void Push(Job job);
    void DoPack(Job& job);
    Outcome DoSend(const Letter& letter);
    Outcome Post(const std::string& machine,const std::string& boundary,const std::string& body) noexcept;
    bool Aborted() const noexcept { return stop_.load() || cancel_.load(); }
    LogFn log_;
    StartFn start_;
    std::mutex lock_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    int packing_=0;
    std::atomic<unsigned> draft_{0};        // 第几份草稿（Forget 加一）：打包任务记着自己的，过时的结果不收
    std::shared_ptr<const std::string> shot_,zip_;
    Ready ready_;
    bool done_=false;
    Outcome outcome_;
    HANDLE thread_=nullptr;
    std::atomic<bool> stop_{false},cancel_{false};
    std::atomic<int> percent_{0};
    std::mutex requestLock_;
    void* request_=nullptr;                 // 正在用的 WinHTTP 请求：关掉它，卡在里面的调用就返回
};

// 测试：发到本机 `port` 的假服务器；0：不改。只有测试插件那条路会调（feedback.cpp EDF6VehicleCrew_FeedbackV1）。
void UseTestServer(unsigned short port) noexcept;
// 带着测试插件 EDF6Autopilot 运行却没有指定假服务器：不发（noTestServer）。
void RefuseLiveServer() noexcept;
unsigned short TestServer() noexcept;

}  // namespace crew::feedback
