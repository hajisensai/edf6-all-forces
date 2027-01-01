// 游戏内反馈的后台线程（feedback_send.h）。
// 日志的选取和目录名照 tools/testhub.py collect()：Plugins/ 下自家插件的 *.log（本次运行，太长只留尾部）和 *.ini、game/*.log、
// game/ModLoader.ini、Mods/.edf6*.json、versions.txt；ini 和日志都先打码（feedback_redact.h）。不带崩溃转储：游戏还活着，转储由安装器收。
#include "feedback_send.h"
#include "feedback_redact.h"
#include "feedback_zip.h"
#include "content_hash.h"
#include <iterator>
#include <wincodec.h>
#include <winhttp.h>
#include <wrl/client.h>
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"advapi32.lib")

namespace crew::feedback {
namespace {
using Microsoft::WRL::ComPtr;
std::atomic<unsigned short> testPort{0};
std::atomic<bool> refuseLive{false};

struct Handle {
    HANDLE h=INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE v) noexcept : h(v) {}
    ~Handle() { if(h!=INVALID_HANDLE_VALUE && h)CloseHandle(h); }
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
};
std::time_t TimeOf(const FILETIME& t) noexcept {
    const std::uint64_t v=(static_cast<std::uint64_t>(t.dwHighDateTime)<<32)|t.dwLowDateTime;
    return v<116444736000000000ull ? 0 : static_cast<std::time_t>((v-116444736000000000ull)/10000000ull);
}
// 正在写的日志也读得到：三种共享都给。`from` 起的最后 `most` 个字节；*began：从文件的哪里读起。
bool ReadTail(const std::wstring& path,std::uint64_t most,std::string* out,std::time_t* modified,std::uint64_t from=0,std::uint64_t* began=nullptr) {
    const Handle f(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    LARGE_INTEGER size{};
    if(f.h==INVALID_HANDLE_VALUE || !GetFileSizeEx(f.h,&size))return false;
    FILETIME t{};
    if(GetFileTime(f.h,nullptr,nullptr,&t))*modified=TimeOf(t);
    const std::uint64_t total=static_cast<std::uint64_t>(size.QuadPart),take=(std::min)(total>from ? total-from : 0,most);
    LARGE_INTEGER at{};
    at.QuadPart=static_cast<LONGLONG>(total-take);
    if(began)*began=total-take;
    if(!SetFilePointerEx(f.h,at,nullptr,FILE_BEGIN))return false;
    out->resize(static_cast<std::size_t>(take));
    std::size_t have=0;
    while(have<out->size()) {
        DWORD got=0;
        const DWORD want=static_cast<DWORD>((std::min)(out->size()-have,static_cast<std::size_t>(1u<<20)));
        if(!ReadFile(f.h,out->data()+have,want,&got,nullptr))return false;
        if(!got)break;
        have+=got;
    }
    out->resize(have);
    return true;
}
// 一个日志里本次运行的那一段：整个文件里最后一条 `mark` 起（长任务的开头可能比 kLogTail 还早），太长只留结尾并写明。
// 没有 `mark`（已轮换）：*started=false，整个文件的结尾。
bool ReadRun(const std::wstring& path,std::string_view mark,std::string* out,std::time_t* modified,bool* started) {
    constexpr std::size_t kPart=1u<<20,kMost=kLogTail-256;
    *started=false;
    const Handle f(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    LARGE_INTEGER size{};
    if(f.h==INVALID_HANDLE_VALUE || !GetFileSizeEx(f.h,&size))return false;
    const std::uint64_t total=static_cast<std::uint64_t>(size.QuadPart);
    std::uint64_t start=0,at=0;      // part 的第一个字节在文件里的位置
    std::string part;
    while(!mark.empty() && at+part.size()<total) {
        const std::size_t keep=part.size();
        part.resize(keep+kPart);
        DWORD got=0;
        if(!ReadFile(f.h,part.data()+keep,static_cast<DWORD>(kPart),&got,nullptr) || !got)break;
        part.resize(keep+got);
        const std::size_t run=RunStart(part,mark);
        if(run!=std::string::npos && (run || !at)){start=at+run;*started=true;}   // 0：上一段里已经认过的那一行，行首不在这里
        const std::size_t left=(std::min)(part.size(),static_cast<std::size_t>(512));   // 跨两段的那一行
        at+=part.size()-left;
        part.erase(0,part.size()-left);
    }
    std::uint64_t began=0;
    if(!ReadTail(path,kMost,out,modified,start,&began))return false;
    if(began>start)*out=Tail(*out,kMost,began-start);
    return true;
}
struct Found { std::wstring name; std::uint64_t size=0; std::time_t modified=0; };
std::vector<Found> List(const std::wstring& folder,const wchar_t* pattern) {
    std::vector<Found> out;
    WIN32_FIND_DATAW d{};
    const HANDLE h=FindFirstFileW((folder+L"\\"+pattern).c_str(),&d);
    if(h==INVALID_HANDLE_VALUE)return out;
    do {
        if(d.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;
        // 8.3 短名也会匹配 *.log：按真名再看一次后缀
        const std::wstring_view name(d.cFileName),p(pattern);
        const std::wstring_view ext=p.substr(p.rfind(L'*')+1);
        if(name.size()<ext.size() || _wcsnicmp(name.data()+name.size()-ext.size(),ext.data(),ext.size())!=0)continue;
        out.push_back({d.cFileName,(static_cast<std::uint64_t>(d.nFileSizeHigh)<<32)|d.nFileSizeLow,TimeOf(d.ftLastWriteTime)});
    }while(FindNextFileW(h,&d));
    FindClose(h);
    std::sort(out.begin(),out.end(),[](const Found& a,const Found& b){return a.name<b.name;});
    return out;
}
std::string Stamp(std::time_t t) {
    std::tm v{};
    char s[32]="?";
    if(!localtime_s(&v,&t))std::strftime(s,sizeof(s),"%Y-%m-%d %H:%M:%S",&v);
    return s;
}
// 一个程序文件的一行：大小、时间、PE 时间戳、SHA-256（映射着算，不进内存）。
std::string FileLine(const std::wstring& path,const std::wstring& shown) {
    const Handle f(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr));
    LARGE_INTEGER size{};
    FILETIME t{};
    if(f.h==INVALID_HANDLE_VALUE || !GetFileSizeEx(f.h,&size) || size.QuadPart<=0 || size.QuadPart>=(1ll<<31))return {};
    GetFileTime(f.h,nullptr,nullptr,&t);
    std::string data;
    std::time_t unused=0;
    if(!ReadTail(path,static_cast<std::uint64_t>(size.QuadPart),&data,&unused))return {};
    std::uint32_t pe=0,stamp=0;
    if(data.size()>0x40)std::memcpy(&pe,data.data()+0x3C,4);
    if(static_cast<std::size_t>(pe)+12<=data.size())std::memcpy(&stamp,data.data()+pe+8,4);
    unsigned char sum[32]{};
    const auto hash=content::LoadHash();
    const bool hashed=hash && hash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(data.data()),static_cast<ULONG>(data.size()),sum,32)>=0;
    char mid[96];
    std::snprintf(mid,sizeof(mid),"  %lld  %s  pe 0x%08X  sha256 ",size.QuadPart,Stamp(TimeOf(t)).c_str(),stamp);
    return Utf8(shown)+mid+(hashed ? Hex(sum,32) : std::string("?"))+"\r\n";
}
}  // namespace

void UseTestServer(unsigned short port) noexcept { testPort.store(port); }
unsigned short TestServer() noexcept { return testPort.load(); }
void RefuseLiveServer() noexcept { refuseLive.store(true); }

std::string MachineId() noexcept {
    try {
        wchar_t guid[128]{};
        DWORD size=sizeof(guid);
        if(RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Cryptography",L"MachineGuid",RRF_RT_REG_SZ|RRF_SUBKEY_WOW6464KEY,nullptr,guid,&size)!=ERROR_SUCCESS)return {};
        std::string text=MachineText(guid);
        unsigned char out[32]{};
        const auto hash=content::LoadHash();
        if(text.size()<=sizeof(kMachineSalt)-1 || !hash ||
           hash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(text.data()),static_cast<ULONG>(text.size()),out,32)<0)return {};
        return Hex(out,32);
    }catch(...){return {};}
}
std::string WindowsName() {
    using VersionFn=LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW v{sizeof(v)};
    if(const HMODULE m=GetModuleHandleW(L"ntdll.dll"))
        if(const auto fn=reinterpret_cast<VersionFn>(reinterpret_cast<void*>(GetProcAddress(m,"RtlGetVersion"))))fn(&v);
    char s[64];
    std::snprintf(s,sizeof(s),"Windows %lu.%lu.%lu",v.dwMajorVersion,v.dwMinorVersion,v.dwBuildNumber);
    return s;
}

std::string Encode(Shot& shot,std::size_t most,bool* jpeg) noexcept {
    try {
        if(!shot.w || !shot.h || shot.bgra.size()!=static_cast<std::size_t>(shot.w)*shot.h*4)return {};
        ComPtr<IWICImagingFactory> factory;
        if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))return {};
        const auto run=[&](bool asJpeg,float quality) -> std::string {
            ComPtr<IWICBitmap> bitmap;
            ComPtr<IWICBitmapSource> source;
            ComPtr<IStream> stream;
            ComPtr<IWICBitmapEncoder> encoder;
            ComPtr<IWICBitmapFrameEncode> frame;
            ComPtr<IPropertyBag2> bag;
            const UINT stride=shot.w*4;
            WICPixelFormatGUID format=asJpeg ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA;
            HRESULT hr=factory->CreateBitmapFromMemory(shot.w,shot.h,GUID_WICPixelFormat32bppBGRA,stride,static_cast<UINT>(shot.bgra.size()),shot.bgra.data(),&bitmap);
            if(SUCCEEDED(hr))hr=WICConvertBitmapSource(format,bitmap.Get(),&source);
            if(SUCCEEDED(hr))hr=CreateStreamOnHGlobal(nullptr,TRUE,&stream);
            if(SUCCEEDED(hr))hr=factory->CreateEncoder(asJpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng,nullptr,&encoder);
            if(SUCCEEDED(hr))hr=encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache);
            if(SUCCEEDED(hr))hr=encoder->CreateNewFrame(&frame,&bag);
            if(SUCCEEDED(hr) && asJpeg) {
                wchar_t name[]=L"ImageQuality";
                PROPBAG2 option{};
                option.pstrName=name;
                VARIANT value;
                VariantInit(&value);
                value.vt=VT_R4;
                value.fltVal=quality;
                hr=bag->Write(1,&option,&value);
            }
            if(SUCCEEDED(hr))hr=frame->Initialize(bag.Get());
            if(SUCCEEDED(hr))hr=frame->SetSize(shot.w,shot.h);
            if(SUCCEEDED(hr))hr=frame->SetPixelFormat(&format);
            if(SUCCEEDED(hr))hr=frame->WriteSource(source.Get(),nullptr);
            if(SUCCEEDED(hr))hr=frame->Commit();
            if(SUCCEEDED(hr))hr=encoder->Commit();
            STATSTG st{};
            if(SUCCEEDED(hr))hr=stream->Stat(&st,STATFLAG_NONAME);
            HGLOBAL memory=nullptr;
            if(SUCCEEDED(hr))hr=GetHGlobalFromStream(stream.Get(),&memory);
            const void* p=SUCCEEDED(hr) ? GlobalLock(memory) : nullptr;
            if(!p)return {};
            std::string out(static_cast<const char*>(p),static_cast<std::size_t>(st.cbSize.QuadPart));
            GlobalUnlock(memory);
            return out;
        };
        *jpeg=false;
        std::string s=run(false,0.f);
        if(!s.empty() && s.size()<=(std::min)(most,kPngMost))return s;
        *jpeg=true;
        for(const float q:{0.9f,0.75f,0.5f,0.25f}) {
            s=run(true,q);
            if(s.empty() || s.size()<=most)return s;
        }
        return {};
    }catch(...){return {};}
}

Shot Shrink(const Shot& shot,unsigned w,unsigned h) {
    Shot out;
    if(!shot.w || !shot.h || !w || !h || shot.bgra.size()!=static_cast<std::size_t>(shot.w)*shot.h*4)return out;
    const double scale=(std::min)({1.0,static_cast<double>(w)/shot.w,static_cast<double>(h)/shot.h});
    out.w=(std::max)(1u,static_cast<unsigned>(shot.w*scale));out.h=(std::max)(1u,static_cast<unsigned>(shot.h*scale));
    out.bgra.resize(static_cast<std::size_t>(out.w)*out.h*4);
    const auto edge=[](unsigned i,unsigned from,unsigned to){return static_cast<unsigned>(static_cast<std::uint64_t>(i)*from/to);};
    for(unsigned y=0;y<out.h;++y)for(unsigned x=0;x<out.w;++x) {
        const unsigned x0=edge(x,shot.w,out.w),x1=(std::max)(x0+1,edge(x+1,shot.w,out.w)),y0=edge(y,shot.h,out.h),y1=(std::max)(y0+1,edge(y+1,shot.h,out.h));
        unsigned sum[3]{};
        for(unsigned j=y0;j<y1;++j)for(unsigned i=x0;i<x1;++i) {
            const unsigned char* const p=shot.bgra.data()+(static_cast<std::size_t>(j)*shot.w+i)*4;
            for(int c=0;c<3;++c)sum[c]+=p[c];
        }
        unsigned char* const to=out.bgra.data()+(static_cast<std::size_t>(y)*out.w+x)*4;
        const unsigned n=(x1-x0)*(y1-y0);
        for(int c=0;c<3;++c)to[c]=static_cast<unsigned char>((sum[c]+n/2)/n);
        to[3]=0xFF;
    }
    return out;
}

Logs Collect(const Folders& from,bool (*stop)(void*),void* ctx) {
    Logs out;
    std::vector<Source> in;
    Redactor redact;
    const auto stopped=[&]{return stop(ctx);};
    // 读到并收下了：true。mark：日志里一次运行的第一行，空的整个要；*started：找到了那一行。
    const auto add=[&](const std::wstring& folder,const std::wstring& name,const char* dir,bool log,const char* mark="",bool* started=nullptr) -> bool {
        Source s;
        bool found=false;
        s.name=std::string(dir)+Utf8(name);
        s.log=log;
        const std::wstring path=folder+L"\\"+name;
        if(!(log ? ReadRun(path,mark,&s.data,&s.modified,&found) : ReadTail(path,4u<<20,&s.data,&s.modified)))return false;
        if(started)*started=found;
        in.push_back(std::move(s));
        return true;
    };
    for(const Found& f:List(from.plugins,L"*.log")) {
        if(stopped())return out;
        const std::string name=Utf8(f.name);
        if(!OurFile(name))continue;
        const bool ours=!_stricmp(name.c_str(),"EDF6VehicleCrew.log") || !_stricmp(name.c_str(),"EDF6AutoTurret.log");
        bool started=false;
        if(!add(from.plugins,f.name,"Plugins/",true,kRunMarks[ours ? 0 : 1],&started) || started)continue;
        add(from.plugins,f.name+L".1","Plugins/",true,kRunMarks[ours ? 0 : 1]);   // 轮换过：本次运行的开头在上一段里
    }
    for(const Found& f:List(from.plugins,L"*.ini"))if(OurFile(Utf8(f.name)))add(from.plugins,f.name,"Plugins/",false);
    for(const Found& f:List(from.game,L"*.log"))add(from.game,f.name,"game/",true);
    for(const Found& f:List(from.game,L"ModLoader.ini"))add(from.game,f.name,"game/",false);
    // 都读进来了再打码：一份里学到的域名，每一份里都换
    const auto ini=[](const Source& s){return !s.log;};
    for(const Source& s:in){if(stopped())return out;redact.Learn(s.data,ini(s));}
    for(Source& s:in){if(stopped())return out;s.data=ini(s) ? redact.Ini(s.data) : redact.Log(s.data);}
    const std::wstring mods=from.plugins.substr(0,from.plugins.find_last_of(L'\\'));
    for(const Found& f:List(mods,L".edf6*.json"))if(f.size<(4u<<20))add(mods,f.name,"Mods/",false);
    std::string versions=from.versions+"os: "+WindowsName()+"\r\ntime: "+Stamp(std::time(nullptr))+"\r\n\r\n";
    for(const wchar_t* name:{L"EDF6.exe",L"EDF.dll"})versions+=FileLine(from.game+L"\\"+name,name);
    for(const Found& f:List(from.plugins,L"*.dll")){if(stopped())return out;versions+=FileLine(from.plugins+L"\\"+f.name,L"Mods\\Plugins\\"+f.name);}
    for(const Found& f:List(from.game,L"*.dll")) {
        if(stopped())return out;
        if(_wcsicmp(f.name.c_str(),L"EDF.dll"))versions+=FileLine(from.game+L"\\"+f.name,f.name);
    }
    in.push_back({"versions.txt",std::move(versions),false,std::time(nullptr)});
    const std::vector<Entry> entries=Fit(std::move(in),kLogsMost,Deflate,stopped);
    if(entries.empty())return out;
    for(const Entry& e:entries)out.items.push_back({e.name,e.size});
    out.zip=Zip(entries);
    out.ok=true;
    return out;
}

// --- 线程 ---
void Courier::Push(Job job) {
    std::lock_guard<std::mutex> hold(lock_);
    if(stop_.load())return;
    if(!thread_)thread_=start_(&Thread,this);
    if(!thread_) {              // 没有人做：当场算失败，不留在队里；下次再交时重新起线程
        if(log_)log_("FEEDBACK the worker thread could not be started");
        if(job.letter){outcome_=Outcome{};outcome_.result=Result::packFailed;done_=true;}
        else {ready_=Ready{};shot_.reset();zip_.reset();}
        return;
    }
    const bool pack=!job.letter;
    if(pack)job.draft=draft_.load();
    jobs_.push_back(std::move(job));
    if(pack)++packing_;
    wake_.notify_one();
}
void Courier::Pack(std::unique_ptr<Shot> shot,bool logs,Folders from) {
    Job job;
    job.shot=std::move(shot);job.logs=logs;job.from=std::move(from);
    Push(std::move(job));
}
void Courier::Send(Letter letter) {
    cancel_.store(false);
    percent_.store(0);
    Job job;
    job.letter=std::make_unique<Letter>(std::move(letter));
    Push(std::move(job));
}
void Courier::CancelSend() noexcept {
    cancel_.store(true);
    std::lock_guard<std::mutex> hold(requestLock_);
    if(request_){WinHttpCloseHandle(request_);request_=nullptr;}
}
void Courier::Forget() {
    std::lock_guard<std::mutex> hold(lock_);
    ++draft_;
    jobs_.erase(std::remove_if(jobs_.begin(),jobs_.end(),[](const Job& j){return !j.letter;}),jobs_.end());
    packing_=0;
    shot_.reset();zip_.reset();
    ready_=Ready{};
}
Ready Courier::Look() {
    std::lock_guard<std::mutex> hold(lock_);
    Ready r=ready_;
    r.packing=packing_>0;
    return r;
}
bool Courier::TakeDone(Outcome* o) noexcept {
    std::lock_guard<std::mutex> hold(lock_);
    if(!done_)return false;
    done_=false;
    *o=outcome_;
    return true;
}
void Courier::Stop(unsigned ms) noexcept {
    stop_.store(true);
    CancelSend();
    HANDLE thread=nullptr;
    {
        std::lock_guard<std::mutex> hold(lock_);
        thread=thread_;
        thread_=nullptr;
        wake_.notify_all();
    }
    if(!thread)return;
    if(WaitForSingleObject(thread,ms)!=WAIT_OBJECT_0 && log_)log_("FEEDBACK the worker thread did not stop in time; left to the process exit");
    CloseHandle(thread);
}
DWORD WINAPI Courier::Thread(void* self) noexcept {
    SetThreadDescription(GetCurrentThread(),L"EDF6 feedback");
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    static_cast<Courier*>(self)->Run();
    if(SUCCEEDED(com))CoUninitialize();
    return 0;
}
void Courier::Run() noexcept {
    for(;;) {
        Job job;
        {
            std::unique_lock<std::mutex> hold(lock_);
            wake_.wait(hold,[this]{return stop_.load() || !jobs_.empty();});
            if(stop_.load())return;
            job=std::move(jobs_.front());
            jobs_.pop_front();
        }
        if(job.letter) {
            Outcome o;
            o.result=Result::packFailed;
            try{o=DoSend(*job.letter);}catch(...){}
            std::lock_guard<std::mutex> hold(lock_);
            outcome_=o;
            done_=true;
            continue;
        }
        try{DoPack(job);}catch(...){if(log_)log_("FEEDBACK packing failed (out of memory)");}
        std::lock_guard<std::mutex> hold(lock_);
        if(job.draft==draft_.load())--packing_;
    }
}
void Courier::DoPack(Job& job) {
    {   // 换掉的从现在起不算数：这一轮没做成，就是没有，不是还用上一次的
        std::lock_guard<std::mutex> hold(lock_);
        if(job.draft!=draft_.load())return;
        if(job.shot){ready_.shot=false;ready_.shotSize=0;ready_.thumb.reset();shot_.reset();}
        if(job.logs){ready_.ok=false;ready_.zipSize=0;ready_.items.clear();zip_.reset();}
    }
    if(job.shot) {
        bool jpeg=false;
        auto thumb=std::make_shared<const Shot>(Shrink(*job.shot,1000,562));
        auto shot=std::make_shared<const std::string>(Encode(*job.shot,kShotMost,&jpeg));
        job.shot.reset();
        std::lock_guard<std::mutex> hold(lock_);
        if(job.draft!=draft_.load())return;
        ready_.shot=!shot->empty();
        if(ready_.shot)ready_.thumb=std::move(thumb);
        ready_.jpeg=jpeg;
        ready_.shotSize=shot->size();
        shot_=std::move(shot);
    }
    if(!job.logs)return;
    struct Now { Courier* self; unsigned draft; } now{this,job.draft};
    Logs logs=Collect(job.from,[](void* p){const Now& n=*static_cast<Now*>(p);return n.self->stop_.load() || n.self->draft_.load()!=n.draft;},&now);
    const std::string machine=MachineId();
    std::lock_guard<std::mutex> hold(lock_);
    if(job.draft!=draft_.load())return;
    ready_.ok=logs.ok;
    ready_.zipSize=logs.zip.size();
    ready_.items=std::move(logs.items);
    ready_.machine=machine;
    zip_=std::make_shared<const std::string>(std::move(logs.zip));
}
Outcome Courier::DoSend(const Letter& letter) {
    Outcome o;
    if(refuseLive.load() && !testPort.load()){o.result=Result::noTestServer;return o;}
    std::shared_ptr<const std::string> shot,zip;
    Ready ready;
    {
        std::lock_guard<std::mutex> hold(lock_);
        shot=shot_;zip=zip_;ready=ready_;
    }
    if(!ready.ok || !zip || zip->empty() || ready.machine.empty()){o.result=Result::packFailed;return o;}
    const std::vector<Field> fields{{"version",Clipped(letter.version,kVersionMost)},{"client",Clipped(letter.client,kClientMost)},{"note",letter.note}};
    std::tm now{};
    const std::time_t t=std::time(nullptr);
    char stamp[32]="0";
    if(!localtime_s(&now,&t))std::strftime(stamp,sizeof(stamp),"%Y%m%d-%H%M%S",&now);
    std::vector<File> files{{"logs",std::string("logs-")+stamp+".zip",zip.get()}};
    if(letter.withShot && shot && !shot->empty())files.push_back({"file",std::string("screenshot-")+stamp+(ready.jpeg ? ".jpg" : ".png"),shot.get()});
    LARGE_INTEGER seed{};
    QueryPerformanceCounter(&seed);
    const std::string boundary=Boundary(fields,files,static_cast<std::uint64_t>(seed.QuadPart)+1);
    const std::string body=Multipart(boundary,fields,files);
    if(body.size()>kUploadMost){o.result=Result::tooLarge;return o;}
    return Post(ready.machine,boundary,body);
}
Outcome Courier::Post(const std::string& machine,const std::string& boundary,const std::string& body) noexcept {
    static_assert(ERROR_WINHTTP_TIMEOUT==12002 && ERROR_WINHTTP_OPERATION_CANCELLED==12017 && ERROR_WINHTTP_SECURE_FAILURE==12175 &&
                  ERROR_WINHTTP_SECURE_CERT_DATE_INVALID==12037 && ERROR_WINHTTP_SECURE_CERT_CN_INVALID==12038 &&
                  ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED==12044 && ERROR_WINHTTP_SECURE_INVALID_CA==12045 &&
                  ERROR_WINHTTP_SECURE_CHANNEL_ERROR==12157 && ERROR_WINHTTP_SECURE_INVALID_CERT==12169 &&
                  ERROR_WINHTTP_SECURE_CERT_REVOKED==12170 && ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE==12179);
    const unsigned short port=testPort.load();
    struct Net { HINTERNET h=nullptr; ~Net() { if(h)WinHttpCloseHandle(h); } } session,connection;
    struct Request {   // 关它的可能是别的线程（CancelSend）：谁拿到谁关
        Courier* self;
        ~Request() { std::lock_guard<std::mutex> hold(self->requestLock_);if(self->request_){WinHttpCloseHandle(self->request_);self->request_=nullptr;} }
    } closer{this};
    const auto failed=[this]() noexcept {
        const DWORD e=GetLastError();
        return Failure(Aborted() ? static_cast<DWORD>(ERROR_WINHTTP_OPERATION_CANCELLED) : e);
    };
    session.h=WinHttpOpen(L"edf6-in-game",port ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!session.h)return failed();
    WinHttpSetTimeouts(session.h,10000,15000,60000,60000);   // 查域名、连接、发一段、等答复
    connection.h=WinHttpConnect(session.h,port ? L"127.0.0.1" : kHost,port ? port : static_cast<INTERNET_PORT>(INTERNET_DEFAULT_HTTPS_PORT),0);
    if(!connection.h)return failed();
    HINTERNET request=WinHttpOpenRequest(connection.h,L"POST",kPath,nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,port ? 0u : WINHTTP_FLAG_SECURE);
    if(!request)return failed();
    {
        std::lock_guard<std::mutex> hold(requestLock_);
        request_=request;
    }
    if(Aborted())return Failure(ERROR_WINHTTP_OPERATION_CANCELLED);
    DWORD off=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
    WinHttpSetOption(request,WINHTTP_OPTION_DISABLE_FEATURE,&off,sizeof(off));
    const std::string head="Content-Type: multipart/form-data; boundary="+boundary+"\r\nX-EDF6-Machine: "+machine+"\r\n";
    const std::wstring wide(head.begin(),head.end());
    const DWORD total=static_cast<DWORD>(body.size());
    if(!WinHttpSendRequest(request,wide.c_str(),static_cast<DWORD>(wide.size()),WINHTTP_NO_REQUEST_DATA,0,total,0))return failed();
    for(DWORD at=0;at<total;) {
        if(Aborted())return Failure(ERROR_WINHTTP_OPERATION_CANCELLED);
        DWORD wrote=0;
        // 服务端没收完就拒绝（413、429）时写会失败，答复可能已经到了：先去读它
        if(!WinHttpWriteData(request,body.data()+at,(std::min)(total-at,static_cast<DWORD>(64u<<10)),&wrote)) {
            const Outcome o=failed();
            if(o.result==Result::cancelled || !WinHttpReceiveResponse(request,nullptr))return o;
            break;
        }
        at+=wrote;
        percent_.store(static_cast<int>(static_cast<std::uint64_t>(at)*100/total));
        if(at==total && !WinHttpReceiveResponse(request,nullptr))return failed();
    }
    DWORD status=0,size=sizeof(status);
    if(!WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&status,&size,WINHTTP_NO_HEADER_INDEX))return failed();
    std::string reply;
    for(;;) {
        char part[2048];
        DWORD got=0;
        if(!WinHttpReadData(request,part,sizeof(part),&got))return failed();
        if(!got || reply.size()>(16u<<10))break;
        reply.append(part,got);
    }
    return Reply(static_cast<int>(status),reply);
}

}  // namespace crew::feedback
