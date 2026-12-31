#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <locale>
#include <new>
#include <sstream>
#include "record.h"
#include "record_format.h"

namespace crew::d3dcalls {
Segments::Key Segments::Identity(const Sample& s) noexcept {
    return {s.thread,s.iface,s.slot,reinterpret_cast<std::uintptr_t>(s.site),reinterpret_cast<std::uintptr_t>(s.caller)};
}

Losses ReadLosses() noexcept {
    const auto h=ReadHealth();
    Losses all{h.vptrLost,h.lostThreads,h.lostRows,h.unresolvedFrames};
    for(unsigned i=0;i<kIfaces;++i) {
        for(unsigned slot=0;slot<kMaxSlots;++slot)all.calls[i][slot]=LostCalls(i,slot);
    }
    return all;
}

void Segments::Close(const std::vector<Sample>& now,const Losses& losses) {
    base.clear();
    for(const auto& s:now)base.emplace(Identity(s),s);
    lossBase=losses;
}

Losses Segments::Since(const Losses& now) const noexcept {
    auto diff=now;
    diff.vptrLost-=lossBase.vptrLost;
    diff.lostThreads-=lossBase.lostThreads;
    diff.lostRows-=lossBase.lostRows;
    diff.unresolvedFrames-=lossBase.unresolvedFrames;
    for(unsigned i=0;i<kIfaces;++i) {
        for(unsigned slot=0;slot<kMaxSlots;++slot)diff.calls[i][slot]-=lossBase.calls[i][slot];
    }
    return diff;
}

std::vector<Sample> Segments::Since(const std::vector<Sample>& now) const {
    std::vector<Sample> diff;
    diff.reserve(now.size());
    for(auto s:now) {
        const auto it=base.find(Identity(s));
        if(it!=base.end()) {
            s.count-=it->second.count;
            s.samples-=it->second.samples;
            s.ticks-=it->second.ticks;
        }
        if(s.count)diff.push_back(s);
    }
    return diff;
}

namespace {
bool Describe(HMODULE handle,Module& module) {
    wchar_t path[32768];
    const DWORD n=GetModuleFileNameW(handle,path,32768);
    if(!n || n>=32768)return false;
    const auto* slash=std::wcsrchr(path,L'\\');
    const auto* name=slash ? slash+1 : path;
    if(std::wcspbrk(name,L"/:"))return false;
    const auto length=static_cast<int>(std::wcslen(name));
    const int bytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,name,length,nullptr,0,nullptr,nullptr);
    if(!bytes)return false;
    module.name.resize(bytes);
    if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,name,length,module.name.data(),bytes,nullptr,nullptr))return false;
    // A snapshot may outlive a DLL. The lookup holds no reference while we read its headers.
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if(!ReadProcessMemory(GetCurrentProcess(),handle,&dos,sizeof(dos),nullptr) || dos.e_magic!=IMAGE_DOS_SIGNATURE ||
       dos.e_lfanew<0 || !ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const BYTE*>(handle)+dos.e_lfanew,
                                           &nt,sizeof(nt),nullptr) || nt.Signature!=IMAGE_NT_SIGNATURE)return false;
    module.stamp=nt.FileHeader.TimeDateStamp;
    return true;
}

std::string Hex(unsigned stamp) {
    char text[9];
    sprintf_s(text,"%08X",stamp);
    return text;
}

std::string Quote(const std::string& value) {
    std::string out="\"";
    for(const char c:value) {
        if(c=='"' || c=='\\')out+='\\';
        if(static_cast<unsigned char>(c)<32) {
            char escape[7];
            sprintf_s(escape,"\\u%04x",static_cast<unsigned>(c));
            out+=escape;
        } else out+=c;
    }
    out+='"';
    return out;
}

const char* Interface(unsigned iface) noexcept { return iface==kDevice ? "device" : "context"; }

bool KnownModule(std::string_view name) noexcept {
    for(const auto known:kKnownModules) {
        if(std::equal(name.begin(),name.end(),known.begin(),known.end(),[](char c,char lower) {
            return (c>='A' && c<='Z' ? c-'A'+'a' : c)==lower;
        }))return true;
    }
    return false;
}
}  // namespace

Place Modules::Locate(const void* address) {
    const auto pc=reinterpret_cast<std::uintptr_t>(address);
    HMODULE handle=nullptr;
    if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          static_cast<LPCWSTR>(address),&handle)) {
        const auto start=reinterpret_cast<std::uintptr_t>(handle);
        auto it=indices.find(start);
        if(it==indices.end()) {
            Module module;
            if(Describe(handle,module)) {
                it=indices.emplace(start,static_cast<int>(names.size())).first;
                names.push_back(std::move(module));
            }
        }
        if(it!=indices.end())return {it->second,static_cast<std::uint32_t>(pc-start)};
    }
    MEMORY_BASIC_INFORMATION info{};
    if(!VirtualQuery(address,&info,sizeof(info)) || !info.AllocationBase)return {};
    return {-1,static_cast<std::uint32_t>(pc-reinterpret_cast<std::uintptr_t>(info.AllocationBase))};
}

Located Modules::Resolve(const Sample& sample) {
    const Place site=Locate(sample.site);
    const auto caller=reinterpret_cast<std::uintptr_t>(sample.caller);
    const Place parent=caller>1 ? Locate(sample.caller) : Place{caller ? -3 : -2,0};
    return {sample,{site,parent}};
}

std::string Json(const Header& h,const std::vector<Module>& modules,const std::vector<Located>& rows,
                 const std::vector<Loss>& lost) {
    constexpr std::size_t limit=16384;
    std::vector<const Located*> order;
    order.reserve(rows.size());
    for(const auto& row:rows)order.push_back(&row);
    std::stable_sort(order.begin(),order.end(),[](const Located* a,const Located* b){return a->first.count>b->first.count;});
    const auto kept=std::min(limit,order.size());
    std::uint64_t dropped=0;
    for(auto i=kept;i<order.size();++i)dropped+=order[i]->first.count;

    const auto& health=h.health;
    const bool timed=h.mode==2;
    std::ostringstream out;
    out.exceptions(std::ios::badbit|std::ios::failbit);
    out.imbue(std::locale::classic());
    out.precision(15);
    out<<std::boolalpha<<"{\"format\":1,\"plugin\":"<<Quote(h.plugin)<<",\"build\":"<<Quote(h.build)
       <<",\"edf\":\""<<Hex(h.edf)<<"\",\"session\":"<<Quote(h.session)<<",\"segment\":"<<h.segment
       <<",\"phase\":"<<Quote(h.phase)<<",\"content\":"<<h.content<<",\"mission\":"<<h.mission<<",\"final\":"<<h.final
       <<",\"seconds\":"<<h.seconds<<",\"frames\":"<<(h.presentHook ? h.frames : 0)
       <<",\"mode\":"<<h.mode<<",\"sampleInterval\":64,\"tscHz\":"<<(timed ? h.tscHz : 0)
       <<",\"emptyTicks\":"<<(timed ? h.emptyTicks : 0)
       <<",\"health\":{\"deviceVersion\":"<<health.deviceVersion<<",\"contextVersion\":"<<health.contextVersion
       <<",\"presentHook\":"<<h.presentHook<<",\"vptrLost\":"<<health.vptrLost<<",\"lostThreads\":"<<health.lostThreads
       <<",\"lostRows\":"<<health.lostRows<<",\"unresolvedFrames\":"<<health.unresolvedFrames
       <<",\"missedSegments\":"<<h.missedSegments<<",\"droppedRows\":"<<order.size()-kept
       <<",\"droppedCalls\":"<<dropped<<",\"lost\":[";
    bool comma=false;
    for(const auto& item:lost) {
        if(!item[2])continue;
        const auto iface=static_cast<unsigned>(item[0]),slot=static_cast<unsigned>(item[1]);
        if(comma)out<<',';
        comma=true;
        out<<"[\""<<Interface(iface)<<"\",\""<<MethodName(iface,slot)<<"\","<<item[2]<<']';
    }
    out<<"]},\"presentThread\":"<<(h.presentHook && health.frames ? health.presentThread : -1)<<",\"modules\":[";
    // The session's module table is append-only. Never renumber it or the RVAs in the rows.
    std::size_t anonymous=0;
    for(std::size_t i=0;i<modules.size();++i) {
        if(i)out<<',';
        const auto& name=modules[i].name;
        out<<'['<<Quote(KnownModule(name) ? name : "other-"+std::to_string(++anonymous)+".dll")
           <<",\""<<Hex(modules[i].stamp)<<"\"]";
    }
    out<<"],\"rows\":[";
    for(std::size_t i=0;i<kept;++i) {
        const auto& s=order[i]->first;
        const auto& p=order[i]->second;
        if(i)out<<',';
        out<<'['<<s.thread<<",\""<<Interface(s.iface)<<"\",\""<<MethodName(s.iface,s.slot)<<"\","
           <<p.first.module<<','<<p.first.rva<<','<<p.second.module<<','<<p.second.rva<<','<<s.count<<','
           <<(timed ? s.samples : 0)<<','<<(timed ? s.ticks : 0)<<','<<(timed ? s.maxTicks : 0)<<']';
    }
    out<<"]}\n";
    return out.str();
}

bool WriteWhole(const std::wstring& path,const std::string& text) noexcept {
    std::wstring tmp;
    try {
        tmp=path+L".tmp";
    } catch(const std::bad_alloc&) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return false;
    }
    if(text.size()>MAXDWORD) {
        SetLastError(ERROR_FILE_TOO_LARGE);
        return false;
    }
    const auto file=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    DWORD written=0,error=ERROR_SUCCESS;
    if(!WriteFile(file,text.data(),static_cast<DWORD>(text.size()),&written,nullptr))error=GetLastError();
    else if(written!=text.size())error=ERROR_WRITE_FAULT;
    if(!CloseHandle(file) && !error)error=GetLastError();
    if(!error) {
        if(MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING))return true;
        error=GetLastError();
    }
    DeleteFileW(tmp.c_str());
    SetLastError(error);
    return false;
}
}  // namespace crew::d3dcalls
