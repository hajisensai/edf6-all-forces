#include "anim_ahead.h"
#include "anim_ahead_logic.h"
#include "idle_slot.h"
#include "object_update_mt.h"
#include "step_ab.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace crew::animahead {
namespace {
constexpr unsigned kStock=0x1165A90,kEvaluate=0x1165B40,kDispatch=0x116C770,kEvents=0x110;
using EvalFn=void(__fastcall*)(unsigned char*,int);
using DispatchFn=void(__fastcall*)(unsigned char*);
Table table;
struct Stats {unsigned rows,early,used,stock,stale;} stats{};

int Note(char* buffer,std::size_t size) noexcept {
    const auto n=stats;
    stats={};
    return std::snprintf(buffer,size,"idle rows=%u early=%u used=%u stock=%u stale=%u",
                         n.rows,n.early,n.used,n.stock,n.stale);
}

bool Allow(const Row& row) noexcept {
    const auto* obj=static_cast<const unsigned char*>(row.object.obj);
    if(objref::Identity(row.object)!=objref::Life::present || !row.object.Is(obj) || obj[kDead])return false;
    if(row.vehicle) {
        const unsigned n=SeatCount(obj);
        for(unsigned i=0;i<n && i<16;++i)if(AnyPlayerIn(SeatAt(const_cast<unsigned char*>(obj),i)))return false;
    }
    return true;
}
unsigned Begin() noexcept {
    table.Begin();
    if(!(Cfg().enabled && Cfg().idleAnim && stepab::On(stepab::Item::idleAnim)))return 0;
    const unsigned n=table.Pick(Allow);
    stats.rows+=n;
    return n;
}
void Item(unsigned i) noexcept {
    auto& row=table.Picked(i);
    if(!row.object.Is(row.object.obj))return;
    reinterpret_cast<EvalFn>(image+kEvaluate)(row.ctrl,row.layer);
    table.Done(row,At<int>(row.ctrl,kEvents));
    ++stats.early;
}

template<unsigned kCtrl,bool kVehicle>
void __fastcall Evaluate(unsigned char* ctrl,int layer) {
    const auto stock=reinterpret_cast<EvalFn>(image+kStock);
    if(layer<0) {
        ++stats.stock;
        stock(ctrl,layer);
        return;
    }
    const ObjRef object=ObjRef::Of(ctrl-kCtrl);
    const Row* row=table.Find(object,ctrl);
    if(row && table.Consume(*row,ctrl,layer)) {
        // The stock evaluation would have discarded anything appended by the site's time update.
        Put(ctrl,kEvents,(std::min)(At<int>(ctrl,kEvents),row->events));
        ++stats.used;
        reinterpret_cast<DispatchFn>(image+kDispatch)(ctrl);
    } else {
        if(row && table.Evaluated(*row) && row->layer!=layer)++stats.stale;
        ++stats.stock;
        stock(ctrl,layer);
    }
    table.Note(object,ctrl,layer,kVehicle);
}

struct Range {unsigned begin,end;std::uint64_t hash;};
constexpr Range ranges[]{
    {kStock,0x1165B3F,0x421BA3AD41B4E570ull},{kEvaluate,0x1165D05,0x31E7183FE3D56CFCull},
    {kDispatch,0x116C80C,0x97129098788C9864ull},{0x116DFB0,0x116E050,0x46F20E0739D347A5ull},
    {0x653EA0,0x65422B,0x5A90DB8B52AA59ABull},{0x4D1ABE,0x4D1AF0,0xF302FEBC73D4F1C3ull}
};
struct Site {unsigned rva;EvalFn hook;};
constexpr auto vehicle=&Evaluate<0x1170,true>;
constexpr Site sites[]{
    {0x61ADF6,vehicle},{0x61C7D9,vehicle},{0x6208B6,vehicle},{0x6215CA,vehicle},
    {0x623FBD,vehicle},{0x62718D,vehicle},{0x653F1D,vehicle},{0x4D1AEB,&Evaluate<0x940,false>}
};

unsigned Mismatch() noexcept {
    for(const auto& site:sites) {
        auto* call=image+site.rva;
        if(!edf::Readable(call,5) || *call!=0xE8 || call+5+At<std::int32_t>(call,1)!=image+kStock)return site.rva;
    }
    for(const auto& r:ranges) {
        if(!edf::Readable(image+r.begin,r.end-r.begin))return r.begin;
        std::uint64_t hash=0xCBF29CE484222325ull;
        for(unsigned i=r.begin;i<r.end;++i)hash=(hash^image[i])*0x100000001B3ull;
        if(hash!=r.hash)return r.begin;
    }
    return 0;
}
}

void Reset() noexcept {
    table.Clear();
    stats={};
}
bool Install() noexcept {
    // The queue signatures were checked before its redirect. Without WindowOpen a second step could run leftovers.
    if(!idleslot::Installed() || !ObjectUpdateWorkersReady()) {
        Log("ANIMAHEAD REFUSED: missing physics sleep or slot 5 window");
        return false;
    }
    if(const unsigned bad=Mismatch()) {
        Log("ANIMAHEAD REFUSED: stock code mismatch at 0x%X",bad);
        return false;
    }
    struct Patch {unsigned char original[5],written[5];} patches[std::size(sites)]{};
    unsigned done=0;
    bool redirected=true;
    for(const auto& site:sites) {
        auto* call=image+site.rva;
        auto& patch=patches[done];
        std::memcpy(patch.original,call,5);
        bool changed=false;
        const bool ok=edf::RedirectCall(call,image+kStock,reinterpret_cast<void*>(site.hook),changed);
        if(changed) {
            std::memcpy(patch.written,call,5);
            ++done;
        }
        if(!ok){redirected=false;break;}
    }
    if(!redirected || !idleslot::Set({&Begin,&Item})) {
        bool restored=true;
        while(done) {
            const auto& patch=patches[--done];
            if(!edf::PatchCode(image+sites[done].rva,patch.written,patch.original,5))restored=false;
        }
        Log("ANIMAHEAD REFUSED: redirect or idle slot unavailable, restored=%d",restored);
        return false;
    }
    stepab::AddNote(&Note);
    stepab::Ready(stepab::Item::idleAnim,&Config::idleAnim);
    Log("ANIMAHEAD installed: 8 sites");
    return true;
}
}
