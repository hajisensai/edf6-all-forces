#include "heli_shield_gate.h"
#include "config.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include <atomic>
#include <cstring>
#include <iterator>

namespace crew {
namespace {
constexpr unsigned kProbe=0x64FB20,kSetLayer=0x6E9320;
std::atomic<bool> seenAnchor{false};

// The stock store at 3F9540 runs even with the ini off. The following call is in the same
// basic block, before either body publishes its key 2 pointer (3F95B4 / 3F95FE).
void AnchorLayer(void* bodies,int layer) {
    seenAnchor.store(true,std::memory_order_release);
    reinterpret_cast<void(*)(void*,int)>(image+kSetLayer)(bodies,layer);
}

// CheckBarrierCollision is void (HeliCtrl* in RCX). A miss has no caller-visible output.
void CheckBarrier(void* control) {
    if(!seenAnchor.load(std::memory_order_acquire) && Cfg().heliShieldGate)return;
    reinterpret_cast<void(*)(void*)>(image+kProbe)(control);
}

struct Site {
    unsigned at,target;
    void* hook;
    unsigned char stock[5]{},patched[5]{};
    void* thunk=nullptr;
};

// Install at load. Prepare all three rel32s first, then publish the writer before either reader.
bool Install(unsigned& site,unsigned& restoreFailure) noexcept {
    constexpr unsigned char store[]={0x41,0xC6,0x45,0x0C,0x01,0x8D,0x53,0x0E,0x48,0x8D,0x8E,0x80,0x0D,0x00,0x00};
    constexpr unsigned char filter[]={0x80,0x78,0x0C,0x00,0x74,0x07};
    site=0x3F9540;
    if(!image || !Readable(image+site,sizeof(store)) || !Matches(site,store,sizeof(store)))return false;
    site=0x656C11;
    if(!Readable(image+site,sizeof(filter)) || !Matches(site,filter,sizeof(filter)))return false;
    Site sites[]={
        {0x3F954F,kSetLayer,reinterpret_cast<void*>(&AnchorLayer)},
        {0x65437B,kProbe,reinterpret_cast<void*>(&CheckBarrier)},
        {0x654515,kProbe,reinterpret_cast<void*>(&CheckBarrier)},
    };
    for(auto& s:sites) {
        site=s.at;
        auto* at=image+s.at;
        if(!Readable(at,5) || !edf::BuildRedirect(at,5,image+s.target,edf::Branch::kCall,s.stock) ||
           std::memcmp(at,s.stock,5)!=0)return false;
    }
    std::size_t prepared=0,done=0;
    for(auto& s:sites) {
        site=s.at;
        auto* at=image+s.at;
        s.thunk=AllocateNearThunk(at,s.hook);
        if(!s.thunk || !edf::BuildRedirect(at,5,s.thunk,edf::Branch::kCall,s.patched))break;
        ++prepared;
    }
    if(prepared==std::size(sites)) {
        for(const auto& s:sites) {
            site=s.at;
            auto* at=image+s.at;
            if(edf::CodeOwner(at))break;
            if(!edf::ClaimCode(at,5) || !edf::PatchCode(at,s.stock,s.patched,5)) {
                edf::ReleaseRestored(at,5);
                break;
            }
            ++done;
        }
        if(done==std::size(sites))return true;
    }
    while(done) {
        auto& s=sites[--done];
        if(!edf::PatchCode(image+s.at,s.patched,s.stock,5)) {
            // If the site changed again or became unwritable, keep any reachable thunk
            // alive and force the stock path even if the writer is no longer installed.
            restoreFailure=s.at;
            s.thunk=nullptr;
            seenAnchor.store(true,std::memory_order_release);
        }
    }
    for(const auto& s:sites)if(s.thunk)VirtualFree(s.thunk,0,MEM_RELEASE);
    return false;
}
}  // namespace

bool InstallHeliShieldGate() noexcept {
    unsigned site=0,restoreFailure=0;
    const bool installed=Install(site,restoreFailure);
    if(installed)Log("HOOK HeliShieldGate installed=1 config=%d",Cfg().heliShieldGate);
    else Log("HOOK HeliShieldGate installed=0 failed=%#x restoreFailure=%#x",site,restoreFailure);
    return installed;
}
}  // namespace crew
