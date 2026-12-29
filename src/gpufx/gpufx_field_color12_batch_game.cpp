#include "gpufx_field_color12_batch.h"
#include "gpufx_mesh12_session.h"
#include "../edf_layout.h"
#include "../plugin_log.h"
#include "../memory.h"
#include <atomic>
#include <cstdint>
#include <d3d11.h>
#include <wrl/client.h>

namespace crew::fieldcolor {
namespace {
using Byte=unsigned char;
constexpr unsigned kField=0x10EE90,kRestore=0x10F916,kSystem=0x112D0F0;
using RestoreFn=void(*)(void*,Byte*,unsigned);
std::atomic<bool> ready{false},pendingReset{false};

// Count only real pass-1 visits to this hook. A depth submission, the
// presence of a field on disk or an allocated MRT says nothing about
// whether this camera actually submitted a compatible colour leaf.
enum class Input { warmup, deferred, blocked, singleton, oversized, invalid, matched, count };
struct Activity {
    UINT64 reasons[unsigned(Input::count)]{};
    UINT64 draws=0,eligible=0;
    unsigned epoch=0,views=0,lastDraw=0,lastMatch=0,opened=0,proved=0,submitted=0;
    void Note(Input reason) noexcept {
        ++draws;lastDraw=views;++reasons[unsigned(reason)];
        if(reason==Input::matched){++eligible;lastMatch=views;}
    }
    void Report() const noexcept {
        Log("FIELDCOLOR12 availability epoch=%u views=%u draws=%llu lastDraw=%u lastMatch=%u "
            "warmup=%llu deferred=%llu blocked=%llu singleton=%llu oversized=%llu invalid=%llu "
            "matched=%llu opened=%u proved=%u submitted=%u",epoch,views,draws,lastDraw,lastMatch,
            reasons[0],reasons[1],reasons[2],reasons[3],reasons[4],reasons[5],eligible,opened,proved,submitted);
    }
    void Next(bool reset) noexcept {
        if(views && (reset || views==120 || views%300==0))Report();
        if(reset){const auto next=epoch+1;*this={};epoch=next;}
        if(geometry12::Current())++views;
    }
};
Activity activity;

// One complete contiguous leaf, never crossing a thermal override,
// a commander's pass end, a material restore or a viewport boundary.
struct Runner {
    Batch batch;
    const Byte* object=nullptr;
    const Byte* candidate=nullptr;
    ID3D11DeviceContext* context=nullptr;
    ULONGLONG first=0,nextTrial=0,lastUse=0;
    unsigned attempts=0,groups=0,original=0;
    const Byte* tried[6]{};
    UINT64 submitted=0,indices=0,packed=0,reused=0;
    bool spent=false,halted=false,firstCommit=true;
    void Cancel() noexcept {
        if(!object)return;
        batch.CancelSession();
        original+=batch.Report().replayed;
        object=nullptr;context=nullptr;spent=true;
        pendingReset.store(true,std::memory_order_release);
    }
    void End(bool abort) noexcept {
        if(!object)return;
        if(!geometry12::Current() || pendingReset.load(std::memory_order_acquire)){Cancel();return;}
        batch.Finish(abort);
        if(batch.Report().cancelled){Cancel();return;}
        lastUse=GetTickCount64();
        const auto& r=batch.Report();
        const auto& s=r.gpu;
        if(r.proof) {
            tried[attempts%6]=object;
            ++attempts;
            if(r.approved){candidate=object;++activity.proved;}
            nextTrial=GetTickCount64()+250;
            if(attempts>=12 && !candidate)halted=true;
            Log("FIELDCOLOR12 batchProof attempt=%u adapter=%04X/%04X extent=%ux%u draws=%u/%u indices=%u shaderMask=%u "
                "coverage=%llu bytes=%llu samples=%llu/%llu/%llu masks=%02X/%02X/%02X inputDiff=%X "
                "different=%llu/%llu/%llu ready=%02X input=%02X output=%02X approved=%d result=%s hr=%08lX",
                attempts,r.adapter,r.device,r.width,r.height,r.recorded,r.expected,s.indices,r.programs,s.coverage,s.compared,
                s.liveSamples,s.privateSamples,s.samples,s.differentMask,s.privateMask,s.replayMask,s.inputs,
                s.differentBytes,s.privateBytes,s.replayBytes,s.availableTargets,s.sharedTextures,s.sharedTargets,
                r.approved ? 1 : 0,r.reason ? r.reason : "complete",s.status);
        } else {
            if(r.complete && r.submitted) {
                ++activity.submitted;
                ++groups;submitted+=r.held;indices+=s.indices;packed+=s.transferBytes;reused+=s.reusedCommands;
            }
            original+=r.replayed;
            if(firstCommit || !(groups%300) || !r.complete) {
                firstCommit=false;
                Log("FIELDCOLOR12 batchSubmit groups=%u draws=%llu indices=%llu packed=%llu group=%u/%u "
                    "shaderMask=%u replayed=%u input=%02X output=%02X depthCopies=%u committed=%d "
                    "status=%s hr=%08lX reusedLists=%llu readback=%llu",groups,submitted,indices,packed,r.held,r.expected,r.programs,original,
                    s.sharedTextures,s.sharedTargets,s.depthCopies,r.submitted ? 1 : 0,
                    r.reason ? r.reason : "active",s.status,reused,s.compared);
            }
        }
        object=nullptr;context=nullptr;
        if(batch.Stopped()) {
            halted=true;
            pendingReset.store(true,std::memory_order_release);
        }
    }
};
Runner run;
bool Fingerprint(unsigned begin,unsigned size,unsigned hash) noexcept {
    if(!Readable(image+begin,size))return false;
    unsigned actual=2166136261u;
    for(unsigned i=0;i<size;++i)actual=(actual^image[begin+i])*16777619u;
    return actual==hash;
}
// Verify the exact live donor, including a TerrainShare redirect. Match
// every mesh with the native IB and count before suppressing a draw.
bool Mesh(ID3D11DeviceContext* c,const Byte* object,UINT n,UINT index,UINT& length,Input& reason,
          bool single=false) noexcept {
    const auto* vtable=At<Byte*>(object,0);
    if(!vtable || At<Byte*>(vtable,8)!=image+kField || At<void*>(object,0x18))return false;
    const auto* donor=At<Byte*>(object,0xC8);
    if(!donor)return false;
    const auto size=At<std::uint64_t>(donor,0x180);
    if(size==1 && !single){reason=Input::singleton;return false;}
    if(size>kMaxMeshes){reason=Input::oversized;return false;}
    if(size<=index)return false;
    const auto* vertex=At<Byte*>(donor,0x160);
    const auto* meshes=At<Byte*>(donor,0x170);
    if(!vertex || !meshes)return false;
    const auto* element=At<Byte*>(meshes,index*0xA0+0x28);
    if(!element || At<UINT>(element,0x28)!=n)return false;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vb,ib;
    c->IAGetVertexBuffers(0,1,&vb,nullptr,nullptr);c->IAGetIndexBuffer(&ib,nullptr,nullptr);
    length=UINT(size);
    return At<ID3D11Buffer*>(element,0)==ib.Get() && At<ID3D11Buffer*>(vertex,0)==vb.Get();
}
#include "gpufx_field_color12_stream_game.inc"
void Restore(void* system,Byte* state,unsigned value) noexcept {
    if(streaming)stream.Close(!state || At<ID3D11DeviceContext*>(state,8)!=stream.context);
    else if(run.object)run.End(!state || At<ID3D11DeviceContext*>(state,8)!=run.context);
    reinterpret_cast<RestoreFn>(image+kSystem)(system,state,value);
}
}
bool InstallBatch(bool release) noexcept {
    wchar_t mode[16]{};
    // Individual diagnostic probes remain a fully independent mode.
    if((!release && GetEnvironmentVariableW(L"EDF6_FIELD_COLOR12_COMPARE",mode,16)) ||
       !Fingerprint(kField,0x239,0x6DBA0673) || !Fingerprint(0x10F0C9,0x803,0xD6635DF7) ||
       !Fingerprint(0x10F8D1,0x65,0x19F9A38F) || !Fingerprint(kSystem,0x30,0xB30F515B))return false;
    bool changed=false;
    if(!RedirectCall(image+kRestore,image+kSystem,reinterpret_cast<void*>(&Restore),changed) || !changed)return false;
    streaming=release;
    if(streaming)Log("FIELDCOLOR12 leafStream=1 privateDepth=1 perLeafProof=1");
    ready.store(true,std::memory_order_release);
    return true;
}
void AdvanceOpaque(const void* system,const Byte* object,bool ordered) noexcept {
    if(ready.load(std::memory_order_acquire) && streaming)stream.Before(system,object,ordered);
}
void RequestReset() noexcept {pendingReset.store(true,std::memory_order_release);}
void CancelSession() noexcept {
    if(!ready.load(std::memory_order_acquire))return;
    if(streaming)stream.Cancel();else run.Cancel();
}
void BeginView() noexcept {
    if(!ready.load(std::memory_order_acquire))return;
    if(streaming){stream.BeginView();return;}
    if(run.object)run.End(true);
    const bool reset=pendingReset.exchange(false,std::memory_order_acq_rel);
    if(reset ||
       (run.lastUse && GetTickCount64()-run.lastUse>5000)) {
        if(!run.batch.Retire()) {
            pendingReset.store(true,std::memory_order_release);
            run.spent=true;
            return;
        }
        run.first=run.nextTrial=run.lastUse=0;
        run.attempts=0;run.firstCommit=true;
        run.candidate=nullptr;
        for(auto& item:run.tried)item=nullptr;
        // A hard rejection remains latched for this process.
    }
    activity.Next(reset);
    run.spent=false;
}
bool TakeDraw(ID3D11DeviceContext* c,UINT n,const Byte* owner) noexcept {
    if(!ready.load(std::memory_order_acquire))return false;
    if(streaming)return stream.Take(c,n,owner);
    if(!geometry12::Current() || pendingReset.load(std::memory_order_acquire)){run.Cancel();return false;}
    if(run.halted || !owner || !c){activity.Note(Input::blocked);return false;}
    if(run.object && (owner!=run.object || c!=run.context)){run.End(true);activity.Note(Input::invalid);return false;}
    if(!run.object) {
        if(run.spent || (run.candidate && run.candidate!=owner)){activity.Note(Input::deferred);return false;}
        if(!run.candidate) {
            const auto now=GetTickCount64();
            if(!run.first)run.first=now;
            if(now-run.first<500){activity.Note(Input::warmup);return false;}
            if(now<run.nextTrial){activity.Note(Input::deferred);return false;}
            // Give other owners a chance after a fully occluded leaf.
            // These addresses only suppress trials, never authorize one.
            if(now-run.nextTrial<1000)for(const auto* earlier:run.tried)if(earlier==owner) {
                activity.Note(Input::deferred);return false;
            }
        }
    }
    UINT length=0;
    const auto index=run.object ? run.batch.Report().recorded : 0u;
    Input reason=Input::invalid;
    if(!Mesh(c,owner,n,index,length,reason)) {
        activity.Note(reason);
        if(run.object)run.End(true);
        return false;
    }
    activity.Note(Input::matched);
    if(!run.object) {
        run.spent=true;
        if(!run.batch.Open(c,owner,length)) {
            if(run.batch.Stopped()) {
                run.halted=true;
                RequestReset();
                Log("FIELDCOLOR12 batch refused: unsupported device");
            }
            return false;
        }
        ++activity.opened;
        run.object=owner;run.context=c;
    } else if(length!=run.batch.Report().expected) {
        run.End(true);return false;
    }
    const bool held=run.batch.Take(c,n);
    if(!run.batch.Active())run.End(false);
    return held;
}
} // namespace crew::fieldcolor
