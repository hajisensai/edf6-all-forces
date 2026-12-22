#include "disc_source.h"
#include "disc_source_logic.h"
#include "plugin_log.h"
#include <windows.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <atomic>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace disc_source {
namespace {
using Microsoft::WRL::ComPtr;
constexpr ULONGLONG kWatchMs=1500;   // unwatched this long: the next look is a new list
constexpr DWORD kEveryMs=700;

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h) noexcept:value(h) {}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    ~Handle(){if(value && value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
};

std::wstring PathOf(HANDLE process) {
    std::wstring path(1024,L'\0');
    DWORD n=static_cast<DWORD>(path.size());
    if(!process || !QueryFullProcessImageNameW(process,0,path.data(),&n))return {};
    path.resize(n);
    return path;
}

// Every process now. The rows point into `paths`.
struct Processes {
    std::vector<Process> rows;
    std::vector<std::wstring> paths;
    Tree tree() const noexcept { return Tree(rows.data(),rows.size(),GetCurrentProcessId()); }
    Processes() {
        const Handle all{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0)};
        if(all.value==INVALID_HANDLE_VALUE)return;
        PROCESSENTRY32W entry{};
        entry.dwSize=sizeof(entry);
        for(BOOL more=Process32FirstW(all.value,&entry);more;more=Process32NextW(all.value,&entry)) {
            Process p;
            p.pid=entry.th32ProcessID;p.parent=entry.th32ParentProcessID;
            const Handle process{p.pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,p.pid) : nullptr};
            FILETIME made{},x{},y{},z{};
            if(process.value && GetProcessTimes(process.value,&made,&x,&y,&z))
                p.started=static_cast<std::uint64_t>(made.dwHighDateTime)<<32 | made.dwLowDateTime;
            rows.push_back(p);
            paths.push_back(PathOf(process.value));
        }
        for(std::size_t i=0;i<rows.size();++i)if(!paths[i].empty())rows[i].path=paths[i].c_str();
    }
};

// The audio sessions of every output in use (the app's own output may not be the default one).
struct Session { DWORD pid; bool active; };
std::vector<Session> Sessions() {
    std::vector<Session> found;
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDeviceCollection> outputs;
    UINT count=0;
    if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices))) ||
       FAILED(devices->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,&outputs)) || FAILED(outputs->GetCount(&count)))return found;
    for(UINT i=0;i<count;++i) {
        ComPtr<IMMDevice> device;
        ComPtr<IAudioSessionManager2> manager;
        ComPtr<IAudioSessionEnumerator> sessions;
        int n=0;
        if(FAILED(outputs->Item(i,&device)) ||
           FAILED(device->Activate(__uuidof(IAudioSessionManager2),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(manager.GetAddressOf()))) ||
           FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&n)))continue;
        for(int j=0;j<n;++j) {
            ComPtr<IAudioSessionControl> control;
            ComPtr<IAudioSessionControl2> session;
            AudioSessionState state{};
            DWORD pid=0;
            if(FAILED(sessions->GetSession(j,&control)) || FAILED(control.As(&session)) || session->IsSystemSoundsSession()==S_OK ||
               FAILED(session->GetProcessId(&pid)) || !pid || FAILED(session->GetState(&state)) || state==AudioSessionStateExpired)continue;
            found.push_back({pid,state==AudioSessionStateActive});
        }
    }
    return found;
}

// What the app calls itself: its file's description, else the file's name.
std::wstring NameOf(const std::wstring& path) {
    std::wstring name;
    DWORD unused=0;
    if(const DWORD size=GetFileVersionInfoSizeW(path.c_str(),&unused)) {
        std::vector<BYTE> info(size);
        struct Language { WORD language,page; }* language=nullptr;
        UINT n=0;
        if(GetFileVersionInfoW(path.c_str(),0,size,info.data()) &&
           VerQueryValueW(info.data(),L"\\VarFileInfo\\Translation",reinterpret_cast<void**>(&language),&n) && n>=sizeof(*language)) {
            wchar_t key[64];
            swprintf_s(key,L"\\StringFileInfo\\%04x%04x\\FileDescription",language->language,language->page);
            wchar_t* text=nullptr;
            if(VerQueryValueW(info.data(),key,reinterpret_cast<void**>(&text),&n) && text)name.assign(text,wcsnlen(text,n));
        }
    }
    for(wchar_t& c:name)if(c<L' ')c=L' ';
    while(!name.empty() && name.back()==L' ')name.pop_back();
    if(name.empty()) {
        name=FileOf(path.c_str());
        if(name.size()>4 && !_wcsicmp(name.c_str()+name.size()-4,L".exe"))name.resize(name.size()-4);
    }
    return name;
}

struct Slot { std::wstring path,name; DWORD pid=0; bool live=false; };

SRWLOCK lock=SRWLOCK_INIT;
struct Shown { Slot slots[kMostApps]; int count=0; unsigned serial=0; };
Shown shown;                  // under lock, as the next three
std::wstring source,sourceName;
DWORD sourcePid=0;
std::atomic<bool> chosen{false};
std::atomic<ULONGLONG> watchUntil{0};
INIT_ONCE once=INIT_ONCE_STATIC_INIT;
HANDLE wake=nullptr;

void Look(bool fresh,unsigned serial) {
    Shown next;
    AcquireSRWLockShared(&lock);
    const DWORD sharing=sourcePid;
    try {
        if(!fresh)next=shown;
        else if(!source.empty()) {   // the app shared now stays in sight while it is paused
            next.slots[0]={source,sourceName,sourcePid,false};
            next.count=1;
        }
    } catch(...) { ReleaseSRWLockShared(&lock);throw; }
    ReleaseSRWLockShared(&lock);
    next.serial=serial;
    const std::vector<Session> sessions=Sessions();
    const Processes processes;
    const Tree tree=processes.tree();
    for(int i=0;i<next.count;++i)next.slots[i].live=false;
    for(const Session& s:sessions) {
        const Process* const root=s.active ? tree.Root(s.pid) : nullptr;
        if(!root)continue;
        int at=0;
        while(at<next.count && _wcsicmp(next.slots[at].path.c_str(),root->path))++at;
        if(at==kMostApps)continue;
        Slot& slot=next.slots[at];
        if(at==next.count) {
            slot.path=root->path;
            slot.name=NameOf(slot.path);
            for(int i=0;i<at;++i)if(next.slots[i].name==slot.name){slot.name+=L" ("+std::wstring(FileOf(root->path))+L")";break;}
            slot.pid=root->pid;
            ++next.count;
        }
        if(!slot.live || root->pid==sharing)slot.pid=root->pid;
        slot.live=true;
    }
    AcquireSRWLockExclusive(&lock);
    std::swap(shown,next);
    ReleaseSRWLockExclusive(&lock);
}

DWORD WINAPI Worker(void*) {
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if(FAILED(com)){crew::Log("DISC source list: COM failed (0x%08lX)",static_cast<unsigned long>(com));return 0;}
    unsigned serial=0;
    bool watched=false;
    for(;;) {
        if(GetTickCount64()>=watchUntil.load()) {
            watched=false;
            WaitForSingleObject(wake,INFINITE);
            continue;
        }
        const bool fresh=!watched;
        if(fresh)++serial;
        watched=true;
        try { Look(fresh,serial); }
        catch(...) { crew::Log("DISC source list: out of memory");watched=false; }
        WaitForSingleObject(wake,kEveryMs);
    }
}
BOOL CALLBACK Start(PINIT_ONCE,void*,void**) {
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&Worker),&self))return FALSE;
    wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!wake)return FALSE;
    const HANDLE thread=CreateThread(nullptr,0,&Worker,nullptr,0,nullptr);
    if(!thread){CloseHandle(wake);wake=nullptr;return FALSE;}
    CloseHandle(thread);
    return TRUE;
}

// The app's process that runs now: `was` while it lives.
DWORD Running(const std::wstring& path,DWORD was) {
    const Processes processes;
    const Tree tree=processes.tree();
    std::vector<const Process*> tops;
    for(const Process& p:processes.rows) {
        if(!p.path || _wcsicmp(p.path,path.c_str()) || tree.Root(p.pid)!=&p)continue;
        if(p.pid==was)return was;
        tops.push_back(&p);
    }
    if(tops.empty())return 0;
    const Process* best=tops[0];
    if(tops.size()>1) {
        const std::vector<Session> sessions=Sessions();
        const auto score=[&](const Process& top) noexcept {
            int most=0;
            for(const Session& s:sessions)if(tree.Under(s.pid,top.pid))most=s.active ? 2 : most>1 ? most : 1;
            return most;
        };
        int most=-1;
        for(const Process* p:tops) {
            const int n=score(*p);
            if(n>most || (n==most && p->started>best->started)){most=n;best=p;}
        }
    }
    return best->pid;
}
}  // namespace

void Watch(List* out) noexcept {
    *out=List{};
    if(!InitOnceExecuteOnce(&once,&Start,nullptr,nullptr))return;
    const ULONGLONG now=GetTickCount64();
    if(watchUntil.exchange(now+kWatchMs)<=now) {
        // A new look: nothing of the last one may be picked from.
        AcquireSRWLockExclusive(&lock);
        shown.serial=0;shown.count=0;
        ReleaseSRWLockExclusive(&lock);
        SetEvent(wake);
        return;
    }
    AcquireSRWLockShared(&lock);
    out->serial=shown.serial;
    out->count=shown.serial ? shown.count : 0;
    for(int i=0;i<out->count;++i) {
        const Slot& s=shown.slots[i];
        wcsncpy_s(out->apps[i].name,s.name.c_str(),_TRUNCATE);
        out->apps[i].live=s.live;
        if(!source.empty() && !_wcsicmp(s.path.c_str(),source.c_str()))out->chosen=i;
    }
    ReleaseSRWLockShared(&lock);
}
bool Choose(unsigned serial,int index) noexcept {
    bool ok=false;
    AcquireSRWLockExclusive(&lock);
    if(serial && serial==shown.serial && index>=0 && index<shown.count) {
        const Slot& s=shown.slots[index];
        ok=s.live || (!source.empty() && !_wcsicmp(s.path.c_str(),source.c_str()));
        if(ok)try {
            std::wstring path=s.path,name=s.name;
            source.swap(path);sourceName.swap(name);
            sourcePid=s.pid;
            chosen.store(true);
        } catch(...) { ok=false; }
    }
    ReleaseSRWLockExclusive(&lock);
    return ok;
}
void Clear() noexcept {
    AcquireSRWLockExclusive(&lock);
    source.clear();sourceName.clear();sourcePid=0;
    chosen.store(false);
    ReleaseSRWLockExclusive(&lock);
}
bool Chosen() noexcept { return chosen.load(); }
void Name(wchar_t (&out)[kNameChars]) noexcept {
    AcquireSRWLockShared(&lock);
    wcsncpy_s(out,sourceName.c_str(),_TRUNCATE);
    ReleaseSRWLockShared(&lock);
}

HANDLE Open() noexcept {
    try {
        AcquireSRWLockShared(&lock);
        std::wstring path;
        DWORD was=0;
        try { path=source;was=sourcePid; } catch(...) { ReleaseSRWLockShared(&lock);throw; }
        ReleaseSRWLockShared(&lock);
        if(path.empty())return nullptr;
        const DWORD pid=Running(path,was);
        if(!pid)return nullptr;
        const HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid);
        if(!process)return nullptr;
        if(_wcsicmp(PathOf(process).c_str(),path.c_str())){CloseHandle(process);return nullptr;}   // its id was taken again
        AcquireSRWLockExclusive(&lock);
        if(source==path && sourcePid==was)sourcePid=pid;
        ReleaseSRWLockExclusive(&lock);
        return process;
    } catch(...) { return nullptr; }
}
}  // namespace disc_source
