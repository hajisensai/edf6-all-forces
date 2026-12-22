// The shared disc against this machine's real sound (src/disc_source.cpp, disc_capture.cpp, disc_codec.cpp): no game.
//   disc_live_check --audible        the check, HEARD on the default device for about a minute: only when whoever sits at
//                                    the machine agreed to it. Without the flag nothing is played (77).
//                                    It plays the game's part (its process id is the one never shared).
//   disc_live_check tone HZ SECONDS  a quiet tone player in its own process: the source.
//   disc_live_check host HZ SECONDS  a silent process that starts a `tone` under it (an app that sounds from a helper).
//   disc_live_check radio HZ SECONDS  a listener: a tone encoded, sent at a game's uneven frames with one packet in 25
//                                    lost, played by disc_output.cpp. The check listens to it as it does to any app.
//   disc_live_check launch HZ SECONDS  starts a `host` and ends: its exit code is the host's process id.
// The players run from a copy of the exe, as an app is found by its file. 0 passed, 1 failed, 77 not run (no --audible, no output).
#include "../src/disc_capture.h"
#include "../src/disc_output.h"
#include "../src/disc_source.h"
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace crew {
void Log(const char* format,...) noexcept {
    va_list a;
    va_start(a,format);
    std::vprintf(format,a);std::printf("\n");
    va_end(a);
}
}  // namespace crew

namespace {
using Microsoft::WRL::ComPtr;
constexpr double kPi=3.14159265358979323846,kLevel=0.004;   // about -48 dB: a whisper
int failures=0;
void Check(bool ok,const char* why) { std::printf("%s %s\n",ok ? "ok  " : "FAIL",why);failures+=!ok; }

HRESULT Play(double hz,const std::atomic<bool>& stop,ULONGLONG until) {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> render;
    HRESULT hr=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices));
    if(SUCCEEDED(hr))hr=devices->GetDefaultAudioEndpoint(eRender,eConsole,&device);
    if(SUCCEEDED(hr))hr=device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(client.GetAddressOf()));
    WAVEFORMATEX f{WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
    if(SUCCEEDED(hr))hr=client->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM|AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                           2000000,0,&f,nullptr);
    if(SUCCEEDED(hr))hr=client->GetService(IID_PPV_ARGS(&render));
    UINT32 size=0,at=0;
    if(SUCCEEDED(hr))hr=client->GetBufferSize(&size);
    if(SUCCEEDED(hr))hr=client->Start();
    while(SUCCEEDED(hr) && !stop.load() && GetTickCount64()<until) {
        UINT32 queued=0;
        BYTE* to=nullptr;
        hr=client->GetCurrentPadding(&queued);
        if(SUCCEEDED(hr) && size>queued && SUCCEEDED(hr=render->GetBuffer(size-queued,&to))) {
            const auto pcm=reinterpret_cast<short*>(to);
            for(UINT32 i=0;i<size-queued;++i,++at)pcm[i*2]=pcm[i*2+1]=static_cast<short>(32767*kLevel*std::sin(2*kPi*hz*at/48000));
            hr=render->ReleaseBuffer(size-queued,0);
        }
        Sleep(20);
    }
    return hr;
}

int Radio(double hz,ULONGLONG until) {
    disc_codec::Encoder encoder;
    if(FAILED(encoder.Open()))return 1;
    unsigned random=1;
    unsigned short seq=0;
    long long at=0;
    const ULONGLONG began=GetTickCount64();
    while(GetTickCount64()<until) {
        // What the sender's clock has captured by now, all of it at once: 5..45 ms a game frame.
        while(at*1000/disc_codec::kRate<static_cast<long long>(GetTickCount64()-began)) {
            disc_codec::Pcm pcm;
            for(int i=0;i<disc_codec::kSamples;++i,++at)pcm[i*2]=pcm[i*2+1]=static_cast<short>(32767*kLevel*2*std::sin(2*kPi*hz*at/48000));
            encoder.Put(pcm);
            for(disc_codec::Packet p;encoder.Take(&p)==S_OK;++seq)if(seq%25!=24)disc_output::Submit(3,seq,p.data,p.size,0.5f);
        }
        random=random*1103515245u+12345u;
        Sleep(5+(random>>16)%41);
    }
    return 0;
}

PROCESS_INFORMATION Run(const std::wstring& exe,const wchar_t* mode,int hz,int seconds) {
    wchar_t line[1200];
    swprintf_s(line,L"\"%ls\" %ls %d %d",exe.c_str(),mode,hz,seconds);
    STARTUPINFOW start{};
    start.cb=sizeof(start);
    PROCESS_INFORMATION p{};
    if(!CreateProcessW(exe.c_str(),line,nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&start,&p))std::printf("cannot start %ls\n",mode);
    return p;
}
// The player, not under this process: what the game started is never a source. Another process starts it and is gone;
// its exit code is the player's id.
struct App { DWORD pid=0; HANDLE process=nullptr; };
App Launch(const std::wstring& exe,int hz,int seconds,const wchar_t* how=L"launch") {
    App app;
    PROCESS_INFORMATION p=Run(exe,how,hz,seconds);
    if(!p.hProcess)return app;
    WaitForSingleObject(p.hProcess,10000);
    GetExitCodeProcess(p.hProcess,&app.pid);
    CloseHandle(p.hProcess);CloseHandle(p.hThread);
    app.process=OpenProcess(PROCESS_TERMINATE|SYNCHRONIZE,FALSE,app.pid);
    return app;
}
void End(App& app) {
    if(!app.process)return;
    TerminateProcess(app.process,0);
    WaitForSingleObject(app.process,5000);
    CloseHandle(app.process);
    app={};
}

// As the look page does it, a frame at a time: `name` in the list as sounding, its index (-1 after `ms`), and the longest call.
int Find(const wchar_t* name,int ms,disc_source::List* list,double* slowest) {
    LARGE_INTEGER hz,a,b;
    QueryPerformanceFrequency(&hz);
    for(const ULONGLONG until=GetTickCount64()+ms;GetTickCount64()<until;Sleep(16)) {
        QueryPerformanceCounter(&a);
        disc_source::Watch(list);
        QueryPerformanceCounter(&b);
        const double took=1000.0*(b.QuadPart-a.QuadPart)/hz.QuadPart;
        if(took>*slowest)*slowest=took;
        for(int i=0;i<list->count;++i)if(list->apps[i].live && std::wcsstr(list->apps[i].name,name))return i;
    }
    return -1;
}

// What a listener would hear for `ms`, renewed and read as a game frame does.
struct Heard { std::vector<short> pcm; int packets=0; std::size_t bytes=0; };
Heard Listen(disc_codec::Decoder& decoder,int ms,int until=1<<30) {
    Heard h;
    for(const ULONGLONG end=GetTickCount64()+ms;GetTickCount64()<end && h.packets<until;Sleep(16)) {
        disc_capture::Enable(true);
        disc_codec::Packet p;
        for(int i=0;i<3 && disc_capture::Pop(&p);++i) {
            disc_codec::Pcm pcm;
            decoder.Decode(p.data,p.size,pcm);
            h.pcm.insert(h.pcm.end(),pcm,pcm+disc_codec::kSamples*2);
            ++h.packets;h.bytes+=p.size;
        }
    }
    return h;
}
double Level(const Heard& h,double hz) {
    const std::size_t n=h.pcm.size()/2;
    double re=0,im=0;
    // The codec's first frames aside.
    for(std::size_t i=n/4;i<n;++i) {
        const double s=h.pcm[i*2]/32768.0,a=2*kPi*hz*static_cast<double>(i)/48000;
        re+=s*std::cos(a);im+=s*std::sin(a);
    }
    return n ? 2*std::sqrt(re*re+im*im)/(n-n/4) : 0;
}
}  // namespace

int wmain(int argc,wchar_t** argv) {
    if(FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)))return 1;
    wchar_t self[1024];
    GetModuleFileNameW(nullptr,self,1024);
    if(argc==4) {
        const int hz=_wtoi(argv[2]),seconds=_wtoi(argv[3]);
        const std::atomic<bool> never{false};
        if(!std::wcscmp(argv[1],L"tone"))return FAILED(Play(hz,never,GetTickCount64()+seconds*1000ull));
        if(!std::wcscmp(argv[1],L"radio"))return Radio(hz,GetTickCount64()+seconds*1000ull);
        if(!std::wcscmp(argv[1],L"launchradio"))return static_cast<int>(Run(self,L"radio",hz,seconds).dwProcessId);
        if(!std::wcscmp(argv[1],L"launch"))return static_cast<int>(Run(self,L"host",hz,seconds).dwProcessId);
        // The helper ends with its host, as an app's does.
        const HANDLE job=CreateJobObjectW(nullptr,nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limit,sizeof(limit));
        AssignProcessToJobObject(job,GetCurrentProcess());
        PROCESS_INFORMATION child=Run(self,L"tone",hz,seconds);
        WaitForSingleObject(child.hProcess,seconds*1000u);
        return 0;
    }
    if(argc!=2 || std::wcscmp(argv[1],L"--audible")){std::printf("not run: it plays test tones aloud, pass --audible\n");return 77;}
    {
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IMMDevice> device;
        if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices))) ||
           FAILED(devices->GetDefaultAudioEndpoint(eRender,eConsole,&device))){std::printf("no audio output\n");return 77;}
    }
    const std::wstring dir=std::wstring(self).substr(0,std::wstring(self).find_last_of(L'\\')+1);
    const std::wstring player=dir+L"disc_live_player.exe";
    if(!CopyFileW(self,player.c_str(),FALSE)){std::printf("cannot copy the player\n");return 1;}

    // The game sounds too, all along: 700 Hz.
    std::atomic<bool> stop{false};
    std::thread game([&]{ if(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))){Play(700,stop,~0ull);CoUninitialize();} });
    PROCESS_INFORMATION started=Run(player,L"tone",300,600);   // the game's child
    App app=Launch(player,1000,600);
    disc_source::List list;
    disc_codec::Decoder decoder;
    double slowest=0;
    Check(SUCCEEDED(decoder.Open()),"decoder");

    const std::wstring wanted=L"disc_live";   // the copy keeps this file's description
    Check(Find(wanted.c_str(),0,&list,&slowest)<0,"nothing before the first look");
    const int at=Find(wanted.c_str(),8000,&list,&slowest);
    std::printf("%d apps sounding, the player is %d, the slowest call %.3f ms\n",list.count,at,slowest);
    Check(at>=0,"the player's helper is listed as the player");
    Check(slowest<5,"listing never holds the caller");
    int own=0;
    for(int i=0;i<list.count;++i)own+=std::wcsstr(list.apps[i].name,L"disc_live")!=nullptr;
    Check(own==1,"the game's own sound is not listed beside it");

    Heard h=Listen(decoder,1500);
    Check(!h.packets,"no source: nothing is captured");
    Check(!disc_source::Choose(list.serial+1,at) && !disc_source::Chosen(),"an index of another list picks nothing");
    Check(at>=0 && disc_source::Choose(list.serial,at) && disc_source::Chosen(),"picked");
    disc_capture::Enable(false);
    Listen(decoder,8000,1);
    h=Listen(decoder,3000);
    double tone=Level(h,1000),leak=Level(h,700)+Level(h,300);
    std::printf("captured %d packets, %zu bytes in 3 s: 1000 Hz %.5f (played %.5f), the game's and its child's %.6f\n",h.packets,h.bytes,tone,kLevel,leak);
    Check(h.packets>120 && tone>kLevel*0.5,"the app's sound arrives");
    Check(leak<kLevel*0.02,"without the game's");

    // Another run of the same file: found again by its path, on another tone.
    const DWORD before=app.pid;
    End(app);
    Sleep(500);
    app=Launch(player,1500,600);
    Listen(decoder,2500);   // what was left of the first run, the wait for the second
    Listen(decoder,10000,1);
    h=Listen(decoder,3000);
    tone=Level(h,1500);
    std::printf("restarted as another process (%d): %d packets, 1500 Hz %.5f, 1000 Hz %.6f\n",app.pid!=before,h.packets,tone,Level(h,1000));
    Check(h.packets>120 && tone>kLevel*0.5,"the restarted app is captured without picking it again");

    // The other end: what a listener's machine plays.
    End(app);
    app=Launch(player,2000,600,L"launchradio");
    Listen(decoder,2500);
    Listen(decoder,10000,1);
    Listen(decoder,1000);
    h=Listen(decoder,5000);
    double least=1;
    for(std::size_t i=8*2048;i+2048<=h.pcm.size();i+=2048) {   // 21 ms at a time
        Heard part;
        part.pcm.assign(h.pcm.begin()+static_cast<std::ptrdiff_t>(i),h.pcm.begin()+static_cast<std::ptrdiff_t>(i+2048));
        least=std::fmin(least,Level(part,2000));
    }
    std::printf("playback heard as an app: %d packets, 2000 Hz %.5f, the quietest 21 ms %.5f\n",h.packets,Level(h,2000),least);
    Check(h.packets>200 && Level(h,2000)>kLevel*0.5,"a listener hears it");
    Check(least>kLevel*0.25,"without holes, one packet in 25 lost and uneven frames");

    disc_source::Clear();
    disc_capture::Enable(false);
    h=Listen(decoder,2500);
    Check(!h.packets,"cleared: nothing more is captured");

    stop.store(true);
    game.join();
    End(app);
    TerminateProcess(started.hProcess,0);
    Sleep(300);   // its helper, gone with it
    decoder.Close();
    DeleteFileW(player.c_str());
    std::printf("disc_live_check: %d failures\n",failures);
    return failures ? 1 : 0;
}
