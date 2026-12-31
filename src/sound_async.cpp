#include "sound_async.h"
#include "sound_async_core.h"
#include "config.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "plugin_log.h"
#include "edf/game_frame.h"
#include "step_ab.h"
#include <cstring>
#include <iterator>

namespace crew {
namespace {
using namespace soundasync;
using Id=std::uint32_t;
constexpr unsigned kSystem=0x20B2948;

Engine* engine=nullptr;
std::atomic<bool> armed{false},opened{false};
CriTable stockCri{};

template<class F> F Native(unsigned rva) noexcept {
    return reinterpret_cast<F>(image+rva);
}

template<int Parameter> void __fastcall ParameterSet(void* player,float value) noexcept {
    const auto set=Native<void(__fastcall*)(void*,int,float)>(0x102151C);
    auto* const object=At<void*>(player,0x140);
    if constexpr (Parameter==5 || Parameter==6) {
        // Preserve the sign of zero and every finite input, including a VR
        // override. CRI's additive pan wrap does not terminate on NaN/Inf.
        const auto bits=At<std::uint32_t>(&value,0);
        if ((bits&0x7F800000u)==0x7F800000u) {
            // The engine writes interior before azimuth. Reset that one
            // player's directional weight too: angle zero alone points in
            // front. Keep this pair in one already-ordered sound command.
            if constexpr (Parameter==5) set(object,6,0.f);
            value=0.f;
        }
    }
    set(object,Parameter,value);
}

CriTable Table() noexcept {
    using Player=decltype(stockCri.reset);
    using Integer=void(__fastcall*)(void*,int);
    using Bus=void(__fastcall*)(void*,int,float);
    return {
        Native<Player>(0xFE5A84),Native<Player>(0xFE8BB8),
        {Native<Integer>(0xFE7F9C),Native<Integer>(0xFE7784),Native<Integer>(0xFE6388),Native<Integer>(0xFE7FC8),
         Native<Integer>(0xFE7F74),Native<Integer>(0xFE7354),Native<Integer>(0xFE75F4),Native<Integer>(0xFE7B50)},
        {Native<void(__fastcall*)(void*,float)>(0xFE7884),ParameterSet<0>,ParameterSet<5>,ParameterSet<6>},
        {Native<Bus>(0xFE60E0),Native<Bus>(0xFE6234)},
        Native<decltype(stockCri.sendLevel)>(0xFE7C6C),Native<decltype(stockCri.startTime)>(0xFE7DFC),
        Native<decltype(stockCri.setCue)>(0xFE693C),Native<decltype(stockCri.setWave)>(0xFE8030),
        Native<decltype(stockCri.start)>(0xFE81AC),Native<decltype(stockCri.update)>(0xFE8C44),
        Native<decltype(stockCri.stop)>(0xFE35AC),Native<decltype(stockCri.stopNow)>(0xFE36AC),
        Native<decltype(stockCri.pause)>(0xFE2964),Native<decltype(stockCri.category)>(0x1005A3C),
        Native<decltype(stockCri.lock)>(0xFF5908),Native<decltype(stockCri.unlock)>(0xFF5D1C),
        Native<decltype(stockCri.statusLocked)>(0xFE24DC),Native<decltype(stockCri.timeMs)>(0xFE257C)
    };
}

void SoundWorker(bool running) noexcept {
    if (running) stepab::Ready(stepab::Item::sound,&Config::soundAsync);
    else stepab::Unready(stepab::Item::sound);
}

// The first producer is the game thread. Never reopen after Close: outstanding handles still contain tokens.
bool Active() noexcept {
    if (!armed.load()) return false;
    if (opened.load()) return true;
    if (engine->Open()) {
        opened.store(true);
        return true;
    }
    armed.store(false);
    Log("SOUNDASYNC disabled: cannot open sound thread");
    return false;
}

bool Shared(void* player) noexcept {
    const auto system=At<void*>(image,kSystem);
    return system && player && (player==At<void*>(system,0x28) || player==At<void*>(system,0x30) ||
                                 player==At<void*>(system,0x38));
}

void __fastcall ResetHook(void* p) noexcept {
    if (Active() && Shared(p)) engine->Reset(p);
    else stockCri.reset(p);
}
void __fastcall ClearHook(void* p) noexcept {
    if (Active() && Shared(p)) engine->Clear(p);
    else stockCri.clear(p);
}
template<IntSet Which> void __fastcall IntHook(void* p,int value) noexcept {
    if (Active() && Shared(p)) engine->Set(p,Which,value);
    else stockCri.setInt[static_cast<unsigned>(Which)](p,value);
}
template<FloatSet Which,unsigned Entry=0> void __fastcall FloatHook(void* p,float value) noexcept {
    if (Active() && Shared(p)) engine->Set(p,Which,value);
    else {
        if constexpr (Entry!=0) {
            if (!p) return Native<void(__fastcall*)(void*,float)>(Entry+5)(nullptr,value);
        }
        stockCri.setFloat[static_cast<unsigned>(Which)](p,value);
    }
}
template<BusSet Which> void __fastcall BusHook(void* p,int bus,float value) noexcept {
    if (Active() && Shared(p)) engine->Set(p,Which,bus,value);
    else stockCri.setBus[static_cast<unsigned>(Which)](p,bus,value);
}
void __fastcall SendHook(void* p,int channel,int speaker,float value) noexcept {
    if (Active() && Shared(p)) engine->SendLevel(p,channel,speaker,value);
    else stockCri.sendLevel(p,channel,speaker,value);
}
void __fastcall StartTimeHook(void* p,std::int64_t ms) noexcept {
    if (Active() && Shared(p)) engine->StartTime(p,ms);
    else stockCri.startTime(p,ms);
}
void __fastcall CueHook(void* p,void* acb,int cue) noexcept {
    if (Active() && Shared(p)) engine->SetCue(p,acb,cue);
    else stockCri.setCue(p,acb,cue);
}

struct CueCategory { void* acb; int cue; std::uint16_t category; };
CueCategory cueCategories[4096]{};
SRWLOCK cueLock=SRWLOCK_INIT;

int __fastcall CueInfoHook(void* acb,int cue,void* out) noexcept {
    const auto query=Native<int(__fastcall*)(void*,int,void*)>(0xFEE4A4);
    if (!Active() || !acb || !out || engine->Inline()) return query(acb,cue,out);

    const auto key=(reinterpret_cast<std::uintptr_t>(acb)>>4) ^ (static_cast<unsigned>(cue)*0x9E3779B1u);
    auto& slot=cueCategories[key & (std::size(cueCategories)-1)];
    AcquireSRWLockShared(&cueLock);
    const auto cached=slot;
    ReleaseSRWLockShared(&cueLock);
    if (cached.acb==acb && cached.cue==cue) {
        // Only the caller at 0x7AAE49 consumes just this field.
        Put(out,0x20,cached.category);
        return 1;
    }

    // The game serializes starts with bank unloads, so CRI needs no cache lock.
    const int result=query(acb,cue,out);
    if (result) {
        const auto category=At<std::uint16_t>(out,0x20);
        AcquireSRWLockExclusive(&cueLock);
        slot={acb,cue,category};
        ReleaseSRWLockExclusive(&cueLock);
    }
    return result;
}

void ClearCueCategories(void* acb) noexcept {
    AcquireSRWLockExclusive(&cueLock);
    for (auto& slot:cueCategories)
        if (!acb || slot.acb==acb) slot={};
    ReleaseSRWLockExclusive(&cueLock);
}

void __fastcall WaveHook(void* p,void* awb,int wave) noexcept {
    if (Active() && Shared(p)) engine->SetWave(p,awb,wave);
    else stockCri.setWave(p,awb,wave);
}

Id __fastcall StartHook(void* p) noexcept {
    if (!Active()) return stockCri.start(p);
    if (!Shared(p)) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) Log("SOUNDASYNC refused start on non-shared player");
        return kNoPlayback;
    }
    const auto token=engine->Start(p);
    if (token==kNoPlayback && engine->Read().exhausted) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) Log("SOUNDASYNC playback slots exhausted");
    }
    return token;
}

int __fastcall StatusHook(Id id) noexcept {
    if (!armed.load()) return Native<decltype(stockCri.statusLocked)>(0xFE24B8)(id);
    if (!opened.load() || !engine->Playing(id)) return 3;
    if (!engine->Inline()) return 2;
    const auto real=engine->Real(id);
    if (real==kNoPlayback) return engine->Playing(id) ? 2 : 3;
    stockCri.lock();
    const auto status=stockCri.statusLocked(real);
    stockCri.unlock();
    if (status==3) {
        engine->MarkEnded(id);
        return 3;
    }
    return 2;
}
void __fastcall UpdateHook(void* p,Id id) noexcept {
    if (!armed.load()) stockCri.update(p,id);
    else if (opened.load()) engine->Update(p,id);
}
template<bool Now> void __fastcall StopHook(Id id) noexcept {
    if (!armed.load()) (Now ? stockCri.stopNow : stockCri.stop)(id);
    else if (opened.load()) engine->Stop(id,Now);
}
void __fastcall PauseHook(Id id,int paused) noexcept {
    if (!armed.load()) stockCri.pause(id,paused);
    else if (opened.load() && id!=kNoPlayback) engine->Pause(id,paused);
}
void __fastcall CategoryHook(Id category,float volume) noexcept {
    if (Active()) engine->Category(category,volume);
    else stockCri.category(category,volume);
}
std::int64_t __fastcall TimeHook(Id id) noexcept {
    if (!armed.load()) return stockCri.timeMs(id);
    return opened.load() ? engine->TimeMs(id) : -1;
}
int __fastcall DumpHook(Id id,void* out) noexcept {
    if (armed.load()) {
        if (!opened.load()) return 0;
        id=engine->Real(id);
        if (id==kNoPlayback) return 0;
    }
    return Native<int(__fastcall*)(Id,void*)>(0xFE243C)(id,out);
}
void __fastcall MixerHook(int index,const char* name,float level) noexcept {
    if (opened.load()) engine->Drain();
    Native<void(__fastcall*)(int,const char*,float)>(0xFFA8F0)(index,name,level);
}
template<unsigned Address> void __fastcall UnloadHook(void* resource) noexcept {
    if (opened.load()) engine->Drain();
    if constexpr (Address==0xFF024C) ClearCueCategories(resource);
    Native<void(__fastcall*)(void*)>(Address)(resource);
}
void __fastcall CloseHook(void* listeners) noexcept {
    if (opened.load()) {
        LogSoundAsync();
        engine->Close();
    }
    ClearCueCategories(nullptr);
    Native<void(__fastcall*)(void*)>(0x7AEA00)(listeners);
}
// Game thread. A render-only frame still runs the sound update, but has no new turn to apply.
// After catch-up use the last step's turn. Outside a scene there is only the live config.
void SelectMode() noexcept {
    static gameframe::Step last{};
    gameframe::Step now{};
    if (gameframe::ReadStep(image,now) && now.scene && now.system==last.system &&
        now.scene==last.scene && now.count==last.count) return;
    last=now;
    const bool threaded=Cfg().soundAsync && stepab::On(stepab::Item::sound);
    const bool inlined=!threaded;
    if (engine->Inline()==inlined) return;
    engine->SetInline(inlined);
    if (engine->Inline()==inlined) Log("SOUNDASYNC mode=%s",threaded ? "thread" : "inline");
}
void __fastcall FrameHook(void* system,float dt) noexcept {
    const stepab::FrameWork w(true);
    const bool active=Active();
    if (active) SelectMode();
    Native<void(__fastcall*)(void*,float)>(0x7AF3E0)(system,dt);
    if (active) engine->Tick();
}

// C++17 cannot convert function pointers to void* in a constant expression.
template<auto Hook> void* AddressOf() noexcept { return reinterpret_cast<void*>(Hook); }
struct Site { std::uint32_t at,target; void* (*hook)() noexcept; };
constexpr Site kSites[]={
    {0x7AEDAB,0xFE5A84,AddressOf<ResetHook>},
    {0x7AEDD1,0xFE7F9C,AddressOf<IntHook<IntSet::kVoicePool>>},
    {0x7AEDDE,0xFE7784,AddressOf<IntHook<IntSet::kPitchMode>>},
    {0x7AEDF4,0xFE6388,AddressOf<IntHook<IntSet::kGroup>>},
    {0x7AAF7B,0xFE6388,AddressOf<IntHook<IntSet::kGroup>>},
    {0x7AEDFF,0xFE7FC8,AddressOf<IntHook<IntSet::kPriority>>},
    {0x7AAF86,0xFE7FC8,AddressOf<IntHook<IntSet::kPriority>>},
    {0x7AAFD0,0xFE7FC8,AddressOf<IntHook<IntSet::kPriority>>},
    {0x7AEE44,0xFE7884,AddressOf<FloatHook<FloatSet::kPitch>>},
    {0x7AEEDE,0xFE7C6C,AddressOf<SendHook>},
    {0x7AEEEE,0xFE7C6C,AddressOf<SendHook>},
    {0x7AEF06,0xFE7C6C,AddressOf<SendHook>},
    {0x7AEF17,0xFE7C6C,AddressOf<SendHook>},
    {0x7AAD4F,0xFE7DFC,AddressOf<StartTimeHook>},
    {0x7AAD8A,0xFE7DFC,AddressOf<StartTimeHook>},
    {0x7AAF9A,0xFE7F74,AddressOf<IntHook<IntSet::kStartMode>>},
    {0x7AAFB3,0xFE7F74,AddressOf<IntHook<IntSet::kStartMode>>},
    {0x7AAFC5,0xFE8BB8,AddressOf<ClearHook>},
    {0x7AAF24,0xFE8030,AddressOf<WaveHook>},
    {0x7AAF55,0xFE7354,AddressOf<IntHook<IntSet::kFormat>>},
    {0x7AAF61,0xFE75F4,AddressOf<IntHook<IntSet::kChannels>>},
    {0x7AAF6F,0xFE7B50,AddressOf<IntHook<IntSet::kSampleRate>>},
    {0x7AAE15,0xFE693C,AddressOf<CueHook>},
    {0x7AAE1E,0xFE81AC,AddressOf<StartHook>},
    {0x7AAE49,0xFEE4A4,AddressOf<CueInfoHook>},
    {0x7AAFA3,0xFE81AC,AddressOf<StartHook>},
    {0x7AAFBA,0xFE81AC,AddressOf<StartHook>},
    {0x7AF664,0xFE60E0,AddressOf<BusHook<BusSet::kLevel>>},
    {0x7AF67A,0xFE6234,AddressOf<BusHook<BusSet::kOffset>>},
    {0x7AF68A,0xFE8C44,AddressOf<UpdateHook>},
    {0x7A8A30,0xFE24B8,AddressOf<StatusHook>},
    {0x7A8A57,0xFE24B8,AddressOf<StatusHook>},
    {0x7A8A8A,0xFE24B8,AddressOf<StatusHook>},
    {0x7A8761,0xFE36AC,AddressOf<StopHook<true>>},
    {0x7A8811,0xFE36AC,AddressOf<StopHook<true>>},
    {0x7A8B61,0xFE36AC,AddressOf<StopHook<true>>},
    {0x7A8E3C,0xFE35AC,AddressOf<StopHook<false>>},
    {0x7A8ADF,0xFE2964,AddressOf<PauseHook>},
    {0x7A8AF6,0xFE2964,AddressOf<PauseHook>},
    {0x7A895C,0xFE257C,AddressOf<TimeHook>},
    {0x7A8973,0xFE257C,AddressOf<TimeHook>},
    {0x7AD65C,0xFE243C,AddressOf<DumpHook>},
    {0x7AED15,0x1005A3C,AddressOf<CategoryHook>},
    {0x7AF6C9,0xFFA8F0,AddressOf<MixerHook>},
    {0x7AAC00,0xFF024C,AddressOf<UnloadHook<0xFF024C>>},
    {0x7AAC12,0xFED32C,AddressOf<UnloadHook<0xFED32C>>},
    {0x7ADE71,0x7AEA00,AddressOf<CloseHook>},
    {0x705957,0x7AF3E0,AddressOf<FrameHook>}
};
static_assert(std::size(kSites)==48);

struct EntrySite { unsigned at; void* (*hook)() noexcept; };
constexpr EntrySite kEntries[]={
    {0xFE8008,AddressOf<FloatHook<FloatSet::kVolume,0xFE8008>>},
    {0xFE765C,AddressOf<FloatHook<FloatSet::kPanAngle,0xFE765C>>},
    {0xFE7688,AddressOf<FloatHook<FloatSet::kPanInterior,0xFE7688>>}
};
constexpr unsigned char kHead[]={0x48,0x85,0xC9,0x75,0x10};

unsigned Mismatch() noexcept {
    for (const auto& site:kSites) {
        const auto p=image+site.at;
        if ((*p!=0xE8 && *p!=0xE9) || static_cast<std::int64_t>(site.at)+5+At<std::int32_t>(p,1)!=site.target)
            return site.at;
    }
    for (const auto& entry:kEntries)
        if (std::memcmp(image+entry.at,kHead,sizeof kHead)) return entry.at;
    constexpr unsigned char status[]={0x48,0x89,0x5C,0x24,0x08};
    constexpr unsigned char parameter[]={0xF3,0x0F,0x11,0x54,0x24,0x18};
    if (std::memcmp(image+0xFE24DC,status,sizeof status)) return 0xFE24DC;
    if (std::memcmp(image+0x102151C,parameter,sizeof parameter)) return 0x102151C;
    return 0;
}

unsigned Redirect() noexcept {
    for (const auto& site:kSites) {
        bool changed=false;
        if (!edf::RedirectCall(image+site.at,image+site.target,site.hook(),changed) || !changed) return site.at;
    }
    for (const auto& entry:kEntries) {
        auto p=image+entry.at;
        auto thunk=edf::AllocateNearThunk(p,entry.hook());
        if (!thunk || !edf::RedirectToThunk(p,kHead,sizeof kHead,thunk,edf::Branch::kJump)) return entry.at;
    }
    return 0;
}
}  // namespace

bool InstallSoundAsync() noexcept {
    if (At<void*>(image,kSystem)) {
        Log("SOUNDASYNC not installed: the sound system already exists");
        return false;
    }
    if (const auto bad=Mismatch()) {
        Log("SOUNDASYNC not installed: mismatch at 0x%X",bad);
        return false;
    }
    // Publish pass-through destinations before even the first redirect can be reached.
    stockCri=Table();
    if (const auto bad=Redirect()) {
        Log("SOUNDASYNC not installed: write failed at 0x%X",bad);
        return false;
    }
    engine=new soundasync::Engine(stockCri,SoundWorker);
    armed.store(true);
    Log("SOUNDASYNC installed: 48 sites, 3 entries");
    return true;
}

void LogSoundAsync() noexcept {
    if (!armed.load()) return;
    const auto s=engine->Read();
    Log("SOUNDASYNC commands=%llu batches=%llu starts=%llu failed=%llu exhausted=%llu drains=%llu most pending=%u live=%u thread=%llu inline=%llu",
        s.commands,s.batches,s.starts,s.startFailed,s.exhausted,s.drains,s.mostPending,s.mostLive,
        s.threadCommands,s.inlineCommands);
}
}  // namespace crew
