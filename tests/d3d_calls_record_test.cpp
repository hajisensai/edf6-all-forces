#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include "d3d_calls/record.h"

namespace {
using namespace crew::d3dcalls;
namespace fs=std::filesystem;
unsigned checks=0;
#define CHECK(expr) do { ++checks; if(!(expr))throw std::runtime_error("failed: " #expr); } while(false)

std::string Utf8(const wchar_t* text) {
    const int length=static_cast<int>(std::wcslen(text));
    const int bytes=WideCharToMultiByte(CP_UTF8,0,text,length,nullptr,0,nullptr,nullptr);
    CHECK(bytes>0);
    std::string result(bytes,' ');
    CHECK(WideCharToMultiByte(CP_UTF8,0,text,length,result.data(),bytes,nullptr,nullptr)==bytes);
    return result;
}

void Private(const std::string& text) {
    CHECK(text.find(":\\")==std::string::npos);
    wchar_t name[512];
    DWORD size=512;
    CHECK(GetComputerNameW(name,&size));
    if(std::wcslen(name)>=4)CHECK(text.find(Utf8(name))==std::string::npos);
    size=512;
    CHECK(GetUserNameW(name,&size));
    if(std::wcslen(name)>=4)CHECK(text.find(Utf8(name))==std::string::npos);
}

Header Example() {
    Header h;
    h.plugin="6.7.0";
    h.build="abc";
    h.session="01dc7a3b5e9f1200";
    h.phase="mission";
    h.edf=0x678CCB46;
    h.segment=2;
    h.content=0;
    h.mission=12;
    h.final=true;
    h.seconds=121.4;
    h.frames=7012;
    h.mode=2;
    h.tscHz=3417600000;
    h.emptyTicks=38;
    h.presentHook=true;
    h.missedSegments=6;
    h.health={5,4,0,8020,2,3,4,5};
    return h;
}

void Differences() {
    Segments segments;
    const int site=0,caller=0;
    Sample a{0,kContext,13,&site,nullptr,17,2,120,75};
    auto b=a;
    b.thread=1;
    auto diff=segments.Since({a,b});
    CHECK(diff.size()==2 && diff[0].count==17);
    segments.Close({a,b},{});
    a.count+=10;
    ++a.samples;
    a.ticks+=45;
    auto c=a;
    c.caller=&caller;
    diff=segments.Since({b,a,c});
    CHECK(diff.size()==2 && diff[0].thread==0 && !diff[0].caller);
    CHECK(diff[0].count==10 && diff[0].samples==1 && diff[0].ticks==45 && diff[0].maxTicks==75);
    CHECK(diff[1].caller==&caller && diff[1].count==27 && diff[1].samples==3 && diff[1].ticks==165);
    segments.Close({b,a,c},{});
    c.count+=3;
    ++c.samples;
    c.ticks+=88;
    c.maxTicks=88;
    auto d=a,e=a,f=a;
    d.iface=kDevice;
    e.slot=12;
    f.site=&caller;
    diff=segments.Since({c,a,b,d,e,f});
    CHECK(diff.size()==4);
    CHECK(diff[0].count==3 && diff[0].samples==1 && diff[0].ticks==88 && diff[0].maxTicks==88);
    CHECK(diff[1].count==27 && diff[2].count==27 && diff[3].count==27);
}

void LossesPerSegment() {
    Segments segments;
    Losses now{1,86,3,4};
    now.calls[kDevice][3]=4668;
    now.calls[kContext][13]=2;
    auto own=segments.Since(now);
    CHECK(own.vptrLost==1 && own.lostThreads==86 && own.calls[kDevice][3]==4668);
    segments.Close({},now);
    own=segments.Since(now);
    CHECK(!own.vptrLost && !own.lostThreads && !own.lostRows && !own.unresolvedFrames);
    for(const auto& iface:own.calls) {
        for(const auto count:iface)CHECK(!count);
    }
    now.lostThreads=90;
    now.calls[kDevice][3]=4700;
    own=segments.Since(now);
    CHECK(own.lostThreads==4 && own.calls[kDevice][3]==32 && !own.calls[kContext][13]);
}

void Format() {
    const Sample s{0,kContext,13,nullptr,nullptr,140233,2190,1533210,40122};
    const std::vector<Located> rows{{s,{{0,18075123},{-2,0}}}};
    auto h=Example();
    const auto text=Json(h,{{"EDF.dll",h.edf},{"a\"b\\c\n\t\x01",0xab}},rows,{{kContext,13,0},{kDevice,3,7}});
    const std::string expected=
        R"({"format":1,"plugin":"6.7.0","build":"abc","edf":"678CCB46","session":"01dc7a3b5e9f1200","segment":2,)"
        R"("phase":"mission","content":0,"mission":12,"final":true,"seconds":121.4,"frames":7012,)"
        R"("mode":2,"sampleInterval":64,"tscHz":3417600000,"emptyTicks":38,)"
        R"("health":{"deviceVersion":5,"contextVersion":4,"presentHook":true,"vptrLost":2,"lostThreads":3,)"
        R"("lostRows":4,"unresolvedFrames":5,"missedSegments":6,"droppedRows":0,"droppedCalls":0,)"
        R"("lost":[["device","CreateBuffer",7]]},"presentThread":0,)"
        R"("modules":[["EDF.dll","678CCB46"],["a\"b\\c\u000a\u0009\u0001","000000AB"]],)"
        R"("rows":[[0,"context","Draw",0,18075123,-2,0,140233,2190,1533210,40122]]})" "\n";
    CHECK(text==expected);
    Private(text);
    h.mode=1;
    h.presentHook=false;
    const auto counts=Json(h,{{"EDF.dll",h.edf}},rows,{});
    CHECK(counts.find("\"frames\":0,")!=std::string::npos);
    CHECK(counts.find("\"tscHz\":0,\"emptyTicks\":0")!=std::string::npos);
    CHECK(counts.find("\"presentThread\":-1,")!=std::string::npos);
    CHECK(counts.find(",140233,0,0,0]")!=std::string::npos);
    CHECK(counts.find("\"lost\":[]")!=std::string::npos);

    Modules modules;
    auto anonymous=s;
    auto* memory=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    CHECK(memory);
    anonymous.site=memory+7;
    anonymous.caller=reinterpret_cast<const void*>(std::uintptr_t{1});
    const auto places=modules.Resolve(anonymous).second;
    CHECK(VirtualFree(memory,0,MEM_RELEASE));
    CHECK(places.first.module==-1 && places.first.rva==7);
    CHECK(places.second.module==-3 && places.second.rva==0);
}

void Truncation() {
    std::vector<Located> rows;
    for(unsigned i=1;i<=20000;++i) {
        const Sample s{0,kContext,13,nullptr,nullptr,i,0,0,0};
        rows.push_back({s,{{-1,i},{-2,0}}});
    }
    const auto text=Json(Example(),{},rows,{});
    CHECK(text.find("\"droppedRows\":3616,\"droppedCalls\":"+std::to_string(3616*3617/2)+",")!=std::string::npos);
    auto pos=text.find("\"rows\":[");
    CHECK(pos!=std::string::npos);
    pos+=8;
    for(unsigned i=20000;i>3616;--i) {
        const auto row=std::string(i==20000 ? "" : ",")+"[0,\"context\",\"Draw\",-1,"+std::to_string(i)+",-2,0,"+
                       std::to_string(i)+",0,0,0]";
        CHECK(text.compare(pos,row.size(),row)==0);
        pos+=row.size();
    }
    CHECK(text.substr(pos)=="]}\n");
}

std::string Read(const fs::path& path) {
    std::ifstream in(path,std::ios::binary);
    CHECK(in.good());
    return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
}

void Files(const fs::path& path) {
    CHECK(WriteWhole(path.native(),"old content"));
    CHECK(WriteWhole(path.native(),"new"));
    CHECK(Read(path)=="new");
    CHECK(!fs::exists(path.native()+L".tmp"));
    const auto missing=path.parent_path()/"missing"/"file.json";
    CHECK(!WriteWhole(missing.native(),"text"));
    CHECK(!fs::exists(missing.native()+L".tmp"));
    const auto held=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    CHECK(held!=INVALID_HANDLE_VALUE);
    const bool replaced=WriteWhole(path.native(),"blocked");
    CHECK(CloseHandle(held));
    CHECK(!replaced && Read(path)=="new");
    CHECK(!fs::exists(path.native()+L".tmp"));
}

std::vector<Sample> Capture() {
    std::vector<Sample> rows(Snapshot(nullptr,0));
    CHECK(Snapshot(rows.data(),rows.size())==rows.size());
    return rows;
}

void Warp(const fs::path& path) {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                                      &device,nullptr,&context)));
    CHECK(Attach(device.Get(),context.Get(),{Mode::count})==AttachResult::ok);
    Segments segments;
    context->Draw(3,0);
    segments.Close(Capture(),ReadLosses());
    for(unsigned i=0;i<37;++i)context->Draw(3,0);
    auto h=Example();
    h.health=ReadHealth();
    h.mode=1;
    h.presentHook=false;
    const auto now=Capture();
    DetachForTest();

    Modules modules;
    std::vector<Located> rows;
    for(const auto& s:segments.Since(now))rows.push_back(modules.Resolve(s));
    CHECK(WriteWhole(path.native(),Json(h,modules.Names(),rows,{})));
    const auto text=Read(path);
    Private(text);
    wchar_t exe[MAX_PATH];
    const auto length=GetModuleFileNameW(nullptr,exe,MAX_PATH);
    CHECK(length && length<MAX_PATH);
    const auto name=Utf8(fs::path(exe).filename().c_str());
    CHECK(text.find("\"modules\":[[\""+name+"\",\"")!=std::string::npos);
    const auto start=text.find("\"rows\":[");
    CHECK(start!=std::string::npos);
    unsigned total=0;
    auto pos=start;
    while((pos=text.find("\"context\",\"Draw\",0,",pos))!=std::string::npos) {
        pos=text.find(",-2,0,",pos);
        CHECK(pos!=std::string::npos);
        pos+=6;
        total+=static_cast<unsigned>(std::stoul(text.substr(pos)));
    }
    CHECK(total==37);
}
}  // namespace

int main() {
    const auto dir=fs::current_path()/("d3d_calls_record_"+std::to_string(GetCurrentProcessId()));
    if(!fs::create_directory(dir))return 1;
    const auto path=dir/"calls-01dc7a3b5e9f1200-02.json";
    int result=0;
    try {
        Differences();
        LossesPerSegment();
        Format();
        Truncation();
        Files(path);
        Warp(path);
    } catch(const std::exception& error) {
        std::fprintf(stderr,"%s\n",error.what());
        result=1;
    }
    fs::remove_all(dir);
    std::printf("d3d_calls_record: %u checks\n",checks);
    return result;
}
