// A second, private texture archive for the streamed parts of mixed maps.
// The native shaders and all material lists keep their own slice numbers.
// No per-frame rebinding and no growth of any original texture array.
#include "streamworld_atlas.h"
#include "streamworld_atlas_logic.h"
#include "map_packs.h"
#include "core.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include <atomic>
#include <cstring>
#include <iterator>

namespace crew::streamatlas {
namespace {
using namespace detail;
using Open=bool(*)(void*,const wchar_t*);
using Close=void(*)(void*);
using Lookup=void*(*)(void*,const GameWStr*);
using Stem=GameWStr*(*)(GameWStr*,const GameWStr*);
using mappacks::Ref;
using Wrap=Ref*(*)(Ref*,void**);

struct Archive {
    alignas(8) unsigned char holder[texpool::kHolderSize]{};
    void* colour=nullptr;
    void* normal=nullptr;
    unsigned colours=0,normals=0;
    bool tried=false;
};
SRWLOCK guard=SRWLOCK_INIT;
Archive scene;
std::atomic<bool> active{false};

template<std::size_t N> GameWStr Key(const wchar_t (&text)[N]) noexcept {
    GameWStr s{};
    s.size=N-1;
    if constexpr(N<=8) {
        s.cap=7;
        std::memcpy(s.u.buf,text,sizeof(text));
    } else {
        s.cap=N-1;s.u.ptr=text;
    }
    return s;
}

bool OpenBoth() noexcept {
    // Like texture_pool.cpp, the game owns the holder, low-resolution
    // entries and HD streaming jobs until the scene's group is released.
    __try {
        if(!reinterpret_cast<Open>(image+texpool::kOpenRab)(scene.holder,kArchive))return false;
        auto* node=At<unsigned char*>(scene.holder,0);
        if(!node)return false;
        const auto directory=Key(L"TEXTURE");
        void* table=reinterpret_cast<Lookup>(image+texpool::kDirTable)(node+texpool::kNodeDir,&directory);
        if(!table || At<std::size_t>(table,texpool::kTableSize)!=2)return false;
        const auto lookup=reinterpret_cast<Lookup>(image+texpool::kSetGet);
        const auto a=Key(kColour),b=Key(kNormal);
        auto* colour=lookup(table,&a);
        auto* normal=lookup(table,&b);
        if(!colour || !normal || colour==normal)return false;
        scene.colour=colour;scene.normal=normal;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}

bool Prepare() noexcept {
    AcquireSRWLockExclusive(&guard);
    if(!scene.tried) {
        scene.tried=true;
        if(MissionSceneEndHooked() && OpenBoth())
            Log("SWATLAS loaded %ls (colour and normal arrays, native HD streaming)",kArchive);
        else
            Log("SWATLAS unavailable %ls, falling back to the map's own material names",kArchive);
    }
    const bool ready=scene.colour && scene.normal;
    ReleaseSRWLockExclusive(&guard);
    return ready;
}

bool ForSlot(const GameWStr* map) noexcept {
    // Both are live wstrings in the same Preload record. The call-site
    // fingerprint verifies their common base and offsets before installation.
    if(!map)return false;
    __try {
        const auto* model=reinterpret_cast<const GameWStr*>(reinterpret_cast<const unsigned char*>(map)-sizeof(GameWStr));
        if(!model->size || model->size>model->cap || model->size>512 || !Chars(*model) ||
           !map->size || map->size>map->cap || map->size>512 || !Chars(*map))return false;
        return UsesPrivate({Chars(*model),model->size},{Chars(*map),map->size});
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}

GameWStr* MapStem(GameWStr* out,const GameWStr* map) {
    const auto stock=reinterpret_cast<Stem>(image+kStem);
    if(!active.load(std::memory_order_acquire) || !mappacks::Installed() || !ForSlot(map) || !Prepare())return stock(out,map);
    // Build the native string with its own allocator. Never alter the
    // source, the .hkt path or the FMB name used by the other lookups.
    const auto token=Key(kToken);
    return stock(out,&token);
}

bool SupportedGame() noexcept {
    __try {return Supported([](std::uint32_t at,const unsigned char* b,std::size_t n){return Matches(at,b,n);});}
    __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
} // namespace

mappacks::Ref* ResolveArray(void* manager,mappacks::Ref* out,const wchar_t* name,const wchar_t* extension,bool kind) noexcept {
    const auto which=active.load(std::memory_order_acquire) && name ? Identify(name) : Array::original;
    if(which==Array::original)return mappacks::Find(manager,out,name,extension,kind);
    // Same operation as the map DDS branch of 18DD30 (18E84F..18E8B4).
    // The private entry does not alias a map manager's name cache. The
    // native owner is then copied by the normal FieldRender constructor.
    AcquireSRWLockExclusive(&guard);
    __try {
        const bool colour=which==Array::colour;
        void* slot=colour ? scene.colour : scene.normal;
        if(slot) {
            reinterpret_cast<Wrap>(image+kWrap)(out,&slot);
            if(colour)++scene.colours;else ++scene.normals;
            // Parallel FMEX jobs can fetch several colours before the first
            // normal. Announce the transition to both arrays being in use.
            if(colour ? (scene.colours==1 && scene.normals) : (scene.normals==1 && scene.colours))
                Log("SWATLAS first streaming FMEX bound both private arrays");
        } else *out={};
    } __finally {ReleaseSRWLockExclusive(&guard);}
    return out;
}

bool Install() noexcept {
    if(active.load(std::memory_order_acquire))return true;
    if(!SupportedGame()) {Log("SWATLAS unavailable: unexpected FMEX or RAB loader");return false;}
    // InstallStreamWorld runs before InstallMapPacks. Do not claim its
    // lookup sites twice. MapStem passes through until both are installed.
    static_assert(IsArraySite(kColourSite.call) && IsArraySite(kNormalSite.call));
    bool changed=false;
    if(!RedirectCall(image+kMapStem.call,image+kStem,reinterpret_cast<void*>(&MapStem),changed) || !changed) {
        Log("SWATLAS unavailable at %#x, private keys disabled",kMapStem.call);return false;
    }
    active.store(true,std::memory_order_release);
    return true;
}

void SceneOver() noexcept {
    AcquireSRWLockExclusive(&guard);
    if(scene.tried) {
        Log("SWATLAS released colour=%u normal=%u",scene.colours,scene.normals);
        // A failed open may have obtained a manager prior to the error.
        if(At<void*>(scene.holder,sizeof(void*))) {
            __try {reinterpret_cast<Close>(image+texpool::kReleaseRab)(scene.holder);}
            __except(EXCEPTION_EXECUTE_HANDLER){Log("SWATLAS archive release failed");}
        }
        scene={};
    }
    ReleaseSRWLockExclusive(&guard);
}
} // namespace crew::streamatlas
