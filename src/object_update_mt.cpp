// 对象更新的骨骼 -> 碰撞代理同步多线程（object_update_mt_logic.h、docs/re/object-update-mt-re.md）。
// 这里只做安装与胶水：指纹核对、窗口与登记两组调用点、11 个闸门 cave、异常 minidump、PerfProbe / Debug 日志。
#include "object_update_mt.h"
#include "step_ab.h"
#include "crowd_pose.h"
#include "object_update_mt_logic.h"
#include "object_update_pose_gate.h"
#include "havok_primer_watch.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "crash_dump.h"
#include "edf/host.h"
#include "edf/memory.h"
#include "edf/step_prefetch.h"
#include "edf/patch.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace crew {
namespace {
using namespace objmt;

Engine engine;
bool installed=false;
ObjectPoseSites poseSites{};
const unsigned char* installedPoseGate=nullptr;
const unsigned char* installedQueryGates[objmt::kQueryCount]{};
// 过滤层表（[[image+0x20B2970]+8]+0x24，32 个 uint32）：每次开窗读一份；读不到时任何查询都 flush。
std::uint32_t layers[32]{};
bool layersKnown=false;
std::atomic<bool> dumped{false};
unsigned mismatchLogs=0;
double tickMs=0;

void ReadLayers() noexcept {
    layersKnown=false;
    void* const* const wrapper=reinterpret_cast<void* const*>(image+kFilterWrapper);
    if(!edf::Readable(wrapper,8) || !*wrapper)return;
    auto* const w=static_cast<unsigned char*>(*wrapper);
    if(!edf::Readable(w+8,8))return;
    auto* const filter=*reinterpret_cast<unsigned char* const*>(w+8);
    if(!filter || !edf::Readable(filter+0x24,sizeof(layers)))return;
    std::memcpy(layers,filter+0x24,sizeof(layers));
    layersKnown=true;
}

// <本 DLL 目录>\EDF6VehicleCrew.objmt.dmp
bool DumpPath(wchar_t* out,std::size_t capacity) noexcept {
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&DumpPath),&self))return false;
    const DWORD n=GetModuleFileNameW(self,out,static_cast<DWORD>(capacity));
    wchar_t* slash=n && n<capacity ? wcsrchr(out,L'\\') : nullptr;
    return slash && (*++slash=0,wcscat_s(out,capacity,L"EDF6VehicleCrew.objmt.dmp")==0);
}
MiniDumpWriteDumpFn writeDump=nullptr;
wchar_t dumpPath[MAX_PATH]{};

// 工作线程 __except 过滤器里：第一次异常写 minidump（带异常现场），任务交回游戏线程按原版现算，此后整体停用。
void OnFault(EXCEPTION_POINTERS* info,void* container) noexcept {
    Log("OBJMT fault: code 0x%08lX at %p, container %p; handed back to the game thread, ObjectUpdateMT off for this run",
        info->ExceptionRecord->ExceptionCode,info->ExceptionRecord->ExceptionAddress,container);
    if(dumped.exchange(true) || !writeDump || !dumpPath[0])return;
    const HANDLE file=CreateFileW(dumpPath,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return;
    MINIDUMP_EXCEPTION_INFORMATION ex{GetCurrentThreadId(),info,FALSE};
    const BOOL ok=writeDump(GetCurrentProcess(),GetCurrentProcessId(),file,kDumpType,&ex,nullptr,nullptr);
    CloseHandle(file);
    Log("OBJMT fault dump: %ls %s",dumpPath,ok ? "written" : "failed");
}
void OnMismatch(void* container,const char* what,const char* when) noexcept {
    if(mismatchLogs>=32)return;
    ++mismatchLogs;
    Log("OBJMT MISMATCH container %p: %s differs (%s)",container,what,when);
}

// ---- 调用点 ----
void WindowOpen(void* arg) noexcept {
    edf::FinishStepPrefetch();
    engine.stock.lock(arg);
    engine.measure=Cfg().perfProbe!=0;
    engine.audit.enabled=Cfg().poseCommitAudit;
    engine.foldCommit=Cfg().objectCommitFold && stepab::On(stepab::Item::commitFold);
    engine.watchOn.store(Cfg().slot5Work && stepab::On(stepab::Item::slot5),std::memory_order_relaxed);
    engine.Open();
    // One decision for this complete update window. A worker fault stays latched in Engine::Open.
    if(!Cfg().objectUpdateMT)engine.open=false;
    edf::ObjectPrefetchWindow(engine.open && Cfg().havokMultithread);
    if(engine.open)ReadLayers();
    static int last=-1;
    if(last!=static_cast<int>(engine.open)) {
        last=engine.open ? 1 : 0;
        Log("OBJMT active=%d (update window)",last);
    }
}
// Every flush inside the window waits for the workers: that wait is part of what the step costs.
void Flush(Reason why) noexcept {
    stepab::Blocked b;
    engine.Flush(why);
}
void WindowClose(void* arg) noexcept {
    edf::ObjectPrefetchWindow(false);
    crowdpose::EndWindow();
    {stepab::Blocked b;engine.Close();}
    engine.stock.unlock(arg);
    stepab::Mark(stepab::Window::slot5);
}
void RegisterContainer(unsigned char* c) noexcept {engine.Register(c);}

// The normal native container gate flushes pending aliases. Route them
// through that gate, as well as every out-of-window or reentrant call.
template<bool Vehicle>
void SyncContainer(unsigned char* c) noexcept {
    if(!engine.OnGameThread() || !engine.open || engine.inFlush || engine.IsPending(c) ||
       edf::At<std::uint64_t>(c,kCPartCount)>kMaxParts ||
       edf::At<unsigned char>(image,kNodeWrite)!=0xE8) {
        engine.stock.bonesToProxies(c);
        return;
    }
    // Retain the current node-setter target, including the original
    // native_body_math prefetch thunk if it has been installed.
    auto* const site=image+kNodeWrite;
    const auto setter=reinterpret_cast<NodeWrite>(site+5+edf::At<std::int32_t>(site,1));
    if constexpr(Vehicle)++engine.stats.vehicleCalls;
    else ++engine.stats.fortressCalls;
    Immediate(engine.stock,c,setter,engine.stats.syncBodies,engine.stock.stepDt);
}
// The normal sync path has no pose observation branch.
template<bool Vehicle>
void ProfiledContainer(unsigned char* c) noexcept {
    perfprobe::ObserveKeyframedRoot(c,Vehicle);
    SyncContainer<Vehicle>(c);
}
void RegisterPose(unsigned char* c) noexcept {engine.Register(c,true);}
bool Original(const CodeRange& r) noexcept {
    return edf::Readable(image+r.begin,r.end-r.begin) && Fnv1a64(image+r.begin,r.end-r.begin)==r.fnv;
}
// A live land-battleship installation can precede this plugin. Its
// UpdateHull replaces exactly one adjacent call to the stock skeleton
// update. A generic jump into that DLL is insufficient proof of identity.
bool ExecutableIn(HMODULE module,const void* address) noexcept {
    MEMORY_BASIC_INFORMATION page{};
    return address && VirtualQuery(address,&page,sizeof(page))==sizeof(page) &&
        page.State==MEM_COMMIT && page.Type==MEM_IMAGE && page.AllocationBase==module &&
        !(page.Protect&PAGE_GUARD) &&
        (page.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY));
}

bool KnownHullPose(const unsigned char* site,const unsigned char* thunk) noexcept {
    const auto fleet=GetModuleHandleW(L"EDF6LandBattleship.dll");
    if(!fleet)return false;
    using Owns=bool(__cdecl*)(const void*,const void*,const void*) noexcept;
    const auto proof=reinterpret_cast<void*>(GetProcAddress(fleet,"EDF6LandBattleship_OwnsUpdateHullV1"));
    if(!ExecutableIn(fleet,proof))return false;
    MEMORY_BASIC_INFORMATION page{};
    // common/memory.cpp AllocateNearThunk emits a private, sealed
    // 12-byte mov rax,imm64 / jmp rax at the start of its own page.
    if(!thunk || VirtualQuery(thunk,&page,sizeof(page))!=sizeof(page) || page.State!=MEM_COMMIT ||
       page.Type!=MEM_PRIVATE || page.AllocationBase!=thunk || page.BaseAddress!=thunk ||
       page.RegionSize<12 || page.Protect!=PAGE_EXECUTE_READ ||
       thunk[0]!=0x48 || thunk[1]!=0xB8 || thunk[10]!=0xFF || thunk[11]!=0xE0)return false;
    const auto target=edf::At<const void*>(thunk,2);
    return ExecutableIn(fleet,target) && reinterpret_cast<Owns>(proof)(site,thunk,target);
}

bool FortressPathMatches() noexcept {
    constexpr auto begin=kFortressPath.begin;
    constexpr auto length=kFortressPath.end-begin;
    if(!edf::Readable(image+begin,length))return false;
    __try {
        unsigned char code[length];
        std::memcpy(code,image+begin,length);
        const auto stock=[&](unsigned at,unsigned destination) noexcept {
            return code[at-begin]==0xE8 &&
                   edf::At<std::int32_t>(code,at-begin+1)==static_cast<std::int32_t>(destination-at-5);
        };
        if(!stock(kHullReadSite,kPhysicsToBones) || !stock(kImmediateFortress,kBonesToProxies) ||
           !stock(kHullAfterSite,kHullAfterStock) || code[kHullPoseSite-begin]!=0xE8)return false;
        if(!stock(kHullPoseSite,kHullPoseStock)) {
            auto* const site=image+kHullPoseSite;
            const auto relative=edf::At<std::int32_t>(code,kHullPoseSite-begin+1);
            const auto* const thunk=reinterpret_cast<const unsigned char*>(reinterpret_cast<std::intptr_t>(site)+5+relative);
            if(!KnownHullPose(site,thunk))return false;
            // Restore only this verified rel32 in a local comparison
            // buffer. Keep both live calls and hash the entire range.
            constexpr auto rel=static_cast<std::int32_t>(kHullPoseStock-kHullPoseSite-5);
            std::memcpy(code+(kHullPoseSite-begin+1),&rel,sizeof(rel));
        }
        return Fnv1a64(code,length)==kFortressPath.fnv;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
template<bool Attachment>
void RegisterFortress(unsigned char* c) noexcept {
    if(engine.OnGameThread() && engine.open && !engine.inFlush) {
        if(Attachment)++engine.stats.attachments;
        else ++engine.stats.batteries;
    }
    engine.Register(c);
}

// 闸门（cave 已判过 pending != 0）。别的线程上的查询不 flush（读到的是上一帧的代理，与原版里跨线程查询的时序相同）。
void GateHit(unsigned char* src,unsigned gate) noexcept {
    if(!engine.pending || engine.inFlush || !engine.OnGameThread())return;
    switch(static_cast<Gate>(gate)) {
    case Gate::kRay:
        if(!layersKnown || FilterMayHitProxies(*reinterpret_cast<const std::uint32_t*>(src+0x20),layers))Flush(Reason::kRayQuery);
        break;
    case Gate::kBox:
        if(!layersKnown || FilterMayHitProxies(*reinterpret_cast<const std::uint32_t*>(src+0x10),layers))Flush(Reason::kBoxQuery);
        break;
    case Gate::kBody: Flush(Reason::kBodyQuery);break;
    case Gate::kPose: Flush(Reason::kPoseMode);break;
    case Gate::kSetPosition: Flush(Reason::kSetPosition);break;
    // 0x118A1C2：bit2（已删）时原版直接跳到尾声 0x118A3C3，什么都不碰，不必等工作线程；
    // 当 vslot 8 为原版 ret 0（0x125690）且延迟删除路径指纹匹配时，0x118A1B0 仅入帧末销毁队列、不碰代理，子对象会递归再入本闸门。
    case Gate::kDelete:
        if(!(src[0x18]&4) &&
           (!engine.stock.deleteNoop || edf::At<const void*>(edf::At<const void*>(src,0),0x40)!=engine.stock.deleteNoop))
            Flush(Reason::kDelete);
        break;
    case Gate::kContainer: if(engine.IsPending(src))Flush(Reason::kRecall);break;
    }
}

bool Verify() noexcept {
    for(const auto& r:kCodeRanges) {
        const auto* const code=image+r.begin;
        if(!edf::Readable(code,r.end-r.begin) || Fnv1a64(code,r.end-r.begin)!=r.fnv) {
            Log("OBJMT refused: code at EDF+0x%X..0x%X is not the stock code",r.begin,r.end);return false;
        }
    }
    struct Site { unsigned rva; const unsigned char* bytes; std::size_t n; };
    const Site calls[]{{kWindowOpen,kCallLock,5},{kWindowClose,kCallUnlock,5},{kRegisterInsect,kCallInsect,5},{kRegisterHuman,kCallHuman,5}};
    for(const auto& s:calls)
        if(!edf::Readable(image+s.rva,s.n) || std::memcmp(image+s.rva,s.bytes,s.n)) {
            Log("OBJMT refused: call at EDF+0x%X is not the stock one (another module changed it?)",s.rva);return false;
        }
    for(const auto& g:kGateSites)
        if(!edf::Readable(image+g.site,g.size) || std::memcmp(image+g.site,g.bytes,g.size)) {
            Log("OBJMT refused: gate site EDF+0x%X is not the stock code",g.site);return false;
        }
    return true;
}
}  // namespace

bool InstallObjectUpdateMultithread() noexcept {
    if(!Cfg().objectUpdateMT && !Cfg().livePerf){Log("OBJMT off (ini ObjectUpdateMT=0)");return false;}
    if(!Verify())return false;
    const DWORD cores=GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    const unsigned workers=cores>1 ? (cores-1<Engine::kMaxThreads ? cores-1 : Engine::kMaxThreads) : 0;
    if(!workers){Log("OBJMT off: one processor");return false;}
    engine.onFault=&OnFault;
    engine.audit.imageBase=image;
    engine.audit.imageSize=edf::kImageSize;
    if(Original(kAuditBodyOwner))Bind(engine.audit.bodyOwner,image,kAuditBodyOwner.begin);
    else Log("OBJMT PoseCommitAudit: body owner lookup signature mismatch");
    if(Cfg().debug){engine.shadowEvery=64;engine.onMismatch=&OnMismatch;}
    writeDump=MiniDumpWriter();
    if(!DumpPath(dumpPath,std::size(dumpPath)))dumpPath[0]=0;
    if(!engine.Init(image,workers) || engine.threadCount==0){
        engine.Shutdown();
        Log("OBJMT refused: worker threads not created");return false;
    }
    LARGE_INTEGER f;QueryPerformanceFrequency(&f);tickMs=1000.0/static_cast<double>(f.QuadPart);
    // 闸门先装（pending 为 0 时只多两次压栈和一次比较），再装窗口，最后装登记：任何一步失败时已装的都无害。
    unsigned gates=0;
    for(const auto& g:kGateSites) {
        unsigned char cave[kCaveMax];
        const std::size_t n=BuildGateCave(cave,sizeof(cave),&engine.pending,g.src,static_cast<std::uint32_t>(g.gate),
                                          reinterpret_cast<const void*>(&GateHit),g.bytes,g.size,image+g.site+g.size);
        const auto* page=n ? edf::RedirectToCode(image+g.site,g.bytes,g.size,cave,n,edf::Branch::kJump) : nullptr;
        if(!page) {
            Log("OBJMT refused: gate EDF+0x%X not installed (%u of %u in, harmless while nothing registers)",g.site,gates,kGateCount);
            return false;
        }
        if(g.site==objmt::kPoseGate)installedPoseGate=page;
        for(unsigned i=0;i<objmt::kQueryCount;++i)
            if(g.function==objmt::kQueryFunctions[i])installedQueryGates[i]=page;
        ++gates;
    }
    bool changed=false;
    if(!edf::RedirectCall(image+kWindowOpen,image+kProxyLock,reinterpret_cast<void*>(&WindowOpen),changed) ||
       !edf::RedirectCall(image+kWindowClose,image+kProxyUnlock,reinterpret_cast<void*>(&WindowClose),changed)) {
        Log("OBJMT refused: update window calls not redirected");return false;
    }
    const bool insect=edf::RedirectCall(image+kRegisterInsect,image+kBonesToProxies,reinterpret_cast<void*>(&RegisterContainer),changed);
    // NPC pose comparisons differed between 0x57584E and the next
    // proxy flush. Native code consumes the registration pose.
    const bool human=edf::RedirectCall(image+kRegisterHuman,image+kBonesToProxies,reinterpret_cast<void*>(&RegisterPose),changed);
    if(!insect || !human)Log("OBJMT: register call %s not redirected (stays synchronous)",!insect ? "InsectBase" : "HumanBase");
    // Keep the existing registration sites independent of an unexpected
    // fortress build. Do not take constructor-only or destruction paths.
    const bool battery=Matches(kRegisterBattery,kCallBattery,5) &&
        edf::RedirectCall(image+kRegisterBattery,image+kBonesToProxies,reinterpret_cast<void*>(&RegisterFortress<false>),changed);
    const bool attachment=battery && Matches(kRegisterAttachment,kCallAttachment,5) &&
        edf::RedirectCall(image+kRegisterAttachment,image+kBonesToProxies,reinterpret_cast<void*>(&RegisterFortress<true>),changed);
    Log("OBJMT fortress battery=%d attachment=%d",battery,attachment);
    // Both callers of the shared model procedure are slot-5 updates.
    // Verify their post-call code and the entire model loop before
    // replacing either call. The monster path is independent.
    bool models=true;
    for(const auto& r:kHumanoidPath)models=models && Original(r);
    const auto capture=[&](unsigned site){
        return edf::RedirectCall(image+site,image+kBonesToProxies,reinterpret_cast<void*>(&RegisterPose),changed);
    };
    const bool humanoid=models && capture(kRegisterHumanoid);
    const bool piece=humanoid && capture(kRegisterPiece);
    poseSites=ObjectPoseSites::From(human,humanoid,piece);
    const bool monster=Original(kMonsterPath) && capture(kRegisterMonster);
    const bool basicAnim=Original(kBasicAnimPath) && capture(kRegisterBasicAnim);
    const bool ufo507=Original(kUfo507Path) && capture(kRegisterUfo507);
    const bool ufo515=Original(kUfo515Path) && capture(kRegisterUfo515);
    const bool nephila=Original(kNephilaPath) && capture(kRegisterNephila);
    const bool deiroiFoot=Original(kDeiroiFootPath) && capture(kRegisterDeiroiFoot);
    const bool missile=Original(kMissilePath) && capture(kRegisterMissile);
    const bool deiroi=Original(kDeiroiPath) && capture(kRegisterDeiroi);
    const bool ufoCarrier=Original(kUfoCarrierPath) && capture(kRegisterUfoCarrier);
    const bool ufoMother511=Original(kUfoMother511Path) && capture(kRegisterUfoMother511);
    Log("OBJMT captured poses humanoid=%d piece=%d monster=%d basicAnim=%d ufo507=%d ufo515=%d nephila=%d "
        "deiroiFoot=%d missile=%d deiroi=%d ufoCarrier=%d ufoMother511=%d",
        humanoid,piece,monster,basicAnim,ufo507,ufo515,nephila,deiroiFoot,missile,deiroi,ufoCarrier,ufoMother511);
    Log("OBJMT body rotation=%d stockReader=%d parallelCommit=%d deleteNoop=%d",engine.stock.bodyQuaternion!=nullptr,
        engine.stock.reader!=nullptr,engine.stock.parallelCommit,engine.stock.deleteNoop!=nullptr);
    installed=insect || human || battery || humanoid || monster || basicAnim || ufo507 || ufo515 || nephila ||
        deiroiFoot || missile || deiroi || ufoCarrier || ufoMother511;
    bool vehicleSync=false,fortressSync=false;
    if(installed && engine.stock.reader) {
        const bool sample=Cfg().debug && Cfg().perfCombat && Cfg().perfProbe<2;
        // RedirectCall changes just the rel32 field, preserving E9 on
        // the vehicle's tail call and E8 at the fortress.
        if(Original(kVehiclePath) && Matches(kImmediateVehicle,kVehicleTail,sizeof(kVehicleTail)))
            vehicleSync=edf::RedirectCall(image+kImmediateVehicle,image+kBonesToProxies,
                                         reinterpret_cast<void*>(sample ? &ProfiledContainer<true> : &SyncContainer<true>),changed);
        if(FortressPathMatches())
            fortressSync=edf::RedirectCall(image+kImmediateFortress,image+kBonesToProxies,
                                          reinterpret_cast<void*>(sample ? &ProfiledContainer<false> : &SyncContainer<false>),changed);
    }
    Log("OBJMT ordered synchronous vehicle=%d fortress=%d",vehicleSync,fortressSync);
    stepab::Ready(stepab::Item::commitFold,&Config::objectCommitFold);
    Log("OBJMT installed: %u worker threads, %u gates, InsectBase %s, HumanBase %s%s",engine.threadCount,gates,insect ? "async" : "sync",
        human ? "async" : "sync",engine.shadowEvery ? ", shadow compare every 64th" : "");
    return installed;
}

bool ObjectUpdateWorkersReady() noexcept { return installed && !engine.disabled; }
ObjectPoseSites ReadyObjectPoseSites() noexcept {
    return ObjectUpdateWorkersReady()?poseSites:ObjectPoseSites{};
}
bool VerifyObjectPoseGate(unsigned char (&original)[9]) noexcept {
    const auto* site=image+objmt::kPoseGate;
    if(!ObjectUpdateWorkersReady() || !installedPoseGate || !edf::Readable(site,sizeof original) ||
       !edf::Readable(installedPoseGate,objmt::kCaveMax))return false;
    for(std::size_t i=0;i<sizeof original;++i) {
        const auto* owner=edf::CodeOwner(site+i);
        if(!owner || std::strcmp(edf::SourceName(owner),"object_update_mt.cpp"))return false;
    }
    return objmt::VerifyPoseGateBytes(site,installedPoseGate,&engine.pending,
                                      reinterpret_cast<const void*>(&GateHit),original);
}

bool VerifyObjectQueryGate(unsigned function,unsigned& site,unsigned& count,unsigned char (&original)[10]) noexcept {
    const auto* gate=objmt::QueryGateSite(function);
    if(!gate || !ObjectUpdateWorkersReady() || !edf::Readable(image+gate->site,gate->size))return false;
    const unsigned char* owned=nullptr;
    for(unsigned i=0;i<objmt::kQueryCount;++i)if(objmt::kQueryFunctions[i]==function)owned=installedQueryGates[i];
    if(!owned || !edf::Readable(owned,objmt::kCaveMax))return false;
    for(unsigned i=0;i<gate->size;++i) {
        const auto* owner=edf::CodeOwner(image+gate->site+i);
        if(!owner || std::strcmp(edf::SourceName(owner),"object_update_mt.cpp"))return false;
    }
    if(!objmt::VerifyGateBytes(gate,image+gate->site,owned,&engine.pending,reinterpret_cast<const void*>(&GateHit)))return false;
    site=gate->site;count=gate->size;std::memcpy(original,gate->bytes,count);
    return true;
}
bool ObjectQueryWindowIdle() noexcept {
    return !installed || (!engine.pending && !engine.inFlush && !engine.open);
}

void SetObjectUpdateSpan(unsigned steps) noexcept {
    engine.span=steps>=1 && steps<=3?steps:1;
}

void FlushObjectUpdates() noexcept {
    if(installed && engine.pending && engine.OnGameThread())Flush(Reason::kPlugin);
}

bool PrepareTerrainQueries() noexcept {
    if(!installed || !engine.OnGameThread() || !engine.open || engine.inFlush || engine.disabled)return false;
    Flush(Reason::kPlugin);
    return !engine.pending && !engine.disabled;
}

void ReportObjectUpdateMT(unsigned frames) noexcept {
    if(!installed)return;
    Stats& s=engine.stats;
    const auto warm=edf::TakePrefetchStats();
    if(Cfg().perfProbe && warm.submitted)
        Log("PERF PREFETCH submitted=%u ready=%u discarded=%u installed=%u hits=%u",warm.submitted,warm.ready,
            warm.dropped,warm.installed,warm.hits);
    if(Cfg().perfProbe && warm.during)Log("PERF PREFETCH input+object launches=%u accepted=%u",warm.during,warm.accepted);
    if(Cfg().perfProbe && warm.historyInstalled)
        Log("PERF PREFETCH history installed=%u hits=%u",warm.historyInstalled,warm.historyHits);
    if(Cfg().perfProbe || Cfg().perfCombat || s.captureFallback || s.mismatches)
        Log("PERF POSE captured=%u parts=%u nodes=%u fallback=%u shadow=%u mismatches=%u frozenChecks=%u poseAdvanced=%u arenaKiB=%u shadowKiB=%u",
            s.captures,s.capturedParts,s.capturedNodes,s.captureFallback,s.shadowed,s.mismatches,s.captureChecked,s.poseAdvanced,
            static_cast<unsigned>(engine.arena.committed.load(std::memory_order_relaxed)/1024),
            static_cast<unsigned>(engine.shadowArena.committed.load(std::memory_order_relaxed)/1024));
    if((Cfg().perfCombat || Cfg().perfProbe) && s.registered)
        Log("PERF BODYPOSE prepared=%u native=%u unchanged=%u stockReads=%u registered=%u wakes=%u held=%u caller=%u watched=%u spanDirect=%u",
            s.bodies.prepared,s.bodies.native,s.bodies.unchanged,s.bodies.direct,
            s.registered,s.wakeCalls,s.heldSignals,s.ranByGame,s.watched,s.spanDirect);
    if((Cfg().perfCombat || Cfg().perfProbe) && (s.vehicleCalls || s.fortressCalls))
        Log("PERF SYNCPOSE vehicles=%u fortresses=%u stockReads=%u",s.vehicleCalls,s.fortressCalls,s.syncBodies.direct);
    if(Cfg().perfProbe && s.registered+s.inlineCalls) {
        char reasons[512];
        int at=0;
        for(unsigned i=0;i<static_cast<unsigned>(Reason::kCount);++i)
            if(s.flushes[i])at+=std::snprintf(reasons+at,sizeof(reasons)-static_cast<std::size_t>(at),"%s%s %u",at ? ", " : "",kReasonNames[i],s.flushes[i]);
        if(!at)std::snprintf(reasons,sizeof(reasons),"none");
        const double n=frames ? frames : 1.0;
        Log("PERF PROXIES battery=%u attachment=%u positions=%u parallelNodes=%u parallelFlushes=%u",s.batteries,s.attachments,
            s.preparedNodes,s.parallelNodes.load(std::memory_order_relaxed),s.parallelFlushes);
        Log("PERF OBJMT %u frames: %u registered (%.1f a frame), %u inline, %u committed, %u handed back (%u faults, %u overflows), "
            "%u run by the game thread; flushes %s; compute %.3f ms (parallel, %.3f a frame), commit %.3f ms (serial, %.3f a frame), "
            "wait %.3f ms; shadow %u checked %u mismatched changedOwn=%u changedLate=%u audited=%u auditLost=%u PoseCommitAudit=%d",
            frames,s.registered,s.registered/n,s.inlineCalls,s.committed,s.handedBack,
            s.faults,s.overflows,s.ranByGame,reasons,static_cast<double>(s.computeTicks.load())*tickMs,
            static_cast<double>(s.computeTicks.load())*tickMs/n,static_cast<double>(s.commitTicks)*tickMs,
            static_cast<double>(s.commitTicks)*tickMs/n,static_cast<double>(s.waitTicks)*tickMs,s.shadowed,s.mismatches,
            s.changedOwn,s.changedLate,s.audited,s.auditLost,engine.audit.enabled);
        for(unsigned i=0;i<s.changedLate && i<Stats::kLateSamples;++i)
            Log("PERF OBJMT LATE sample=%u ownerVtableRva=0x%X",i+1,s.lateOwners[i]);
    }
    s.Reset();
}
}  // namespace crew
