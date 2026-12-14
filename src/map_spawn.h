// A map object made mid-mission the map load's own way (docs/streamworld-objects-re.md §1-§5; the probe
// streamworld_objects.cpp proved each step in game and keeps its own copy of these): a fragment's Preload (0x111020 ->
// 0x1169B0, any thread with the Havok router up), the object (cinfo 0x125AF0, factory 0x111C50 -> a weak_ptr the scene
// owns), its MapMgr +0xD8 entry (Preload -> object: the attach reads it back unchecked), the Preload attached (slot 0
// 0x159310). Removal: scene Delete, the weak_ptr expires (the dtor detaches), the entry erased, the Preload let go.
// Game thread for everything but MakePreload. No fault handler around the game's calls: a fault inside may hold one of
// its locks, and the crash dump says more than a game left half-locked.
#pragma once
#include "edf_layout.h"
#include "map_packs.h"
#include "memory.h"
#include "plugin_log.h"
#include "scene_object.h"
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::mapspawn {
constexpr std::size_t kMapMgr=0x20B2990,kMgrMapb=0x10,kMgrMapo=0x18,kMgrResource=0x28,kMgrObjectCount=0x150;
constexpr std::size_t kResourceCache=0x60,kMapbRecordCount=0x24;
constexpr std::size_t kMostRecords=1u<<20;
constexpr unsigned kMakePreload=0x111020,kCinfoCtor=0x125AF0,kSetSgo=0x52720,kFactory=0x111C50,kLookup=0x18DD30;
constexpr unsigned kHktType=0x176AB48,kModelType=0x176AB40;   // L"hkt", L"mb"
constexpr unsigned kPreloadVtbl=0x176C168,kPreloadAttach=0x159310,kPreloadDetach=0x159370;
constexpr std::size_t kMgrPreloadMap=0xD8,kMapNodeNext=0,kMapNodeKey=0x10,kMapNodeValue=0x18;
constexpr unsigned kMapInsert=0x112ED0,kMapFind=0x11E790,kMapErase=0x1243D0,kPropertyRead=0x17D86E;
inline constexpr unsigned char kMapInsertSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57};
inline constexpr unsigned char kMapFindSig[]={0x4C,0x8B,0xD1,0x44,0x0F,0xB6,0xCA,0x49,0xBB,0xB3,0x01,0x00,0x00,0x00,0x01,0x00};
inline constexpr unsigned char kMapEraseSig[]={0x40,0x55,0x56,0x41,0x56,0x48,0x83,0xEC,0x40,0x49,0x8B,0xE8,0x4C,0x8B,0xF2,0x48};
inline constexpr unsigned char kPropertyReadSig[]={0x48,0x8B,0x0D,0x1B,0x51,0xF3,0x01,0xE8,0x16,0x0F,0xFA,0xFF,0x48,0x8B,0x50,0x30};
inline constexpr unsigned char kMakePreloadSig[]={0x40,0x53,0x48,0x83,0xEC,0x40,0x48,0x8B,0x44,0x24,0x78,0x48,0x8B,0xD9,0x48,0x89};
inline constexpr unsigned char kCinfoCtorSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x48};
inline constexpr unsigned char kSetSgoSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xDA,0x48,0x8B,0xF9};
inline constexpr unsigned char kFactorySig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x57};
inline constexpr unsigned char kLookupSig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C};
inline constexpr unsigned char kAttachSig[]={0x48,0x89,0x5C,0x24,0x10,0x56,0x48,0x83,0xEC,0x20,0x33,0xDB,0x48,0x8B,0xF1,0x48};
inline constexpr unsigned char kDetachSig[]={0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x33,0xFF,0x48,0x8B,0xD9,0x48};
inline constexpr unsigned char kHktTypeBytes[]={'h',0,'k',0,'t',0,0,0};
inline constexpr unsigned char kModelTypeBytes[]={'m',0,'b',0,0,0};
// The MapObject (0x125C80): +0x188 destroyed (byte), +0x19C hp (float; the ctor copies def +0x18 there and to +0x198).
constexpr std::size_t kObjDestroyed=0x188,kObjHp=0x19C,kObjSpan=0x200;
// cinfo (0x125AF0): +0x30 MapMgr, +0x38 SGO, +0x40 record, +0x48 def, +0x60 Preload; at least 0x68 (the stock frame).
constexpr std::size_t kCinfoSize=0x100,kCinfoMgr=0x30,kCinfoSgo=0x38,kCinfoRecord=0x40,kCinfoDef=0x48,kCinfoPreload=0x60;
// Havok's live bodies (streamworld_shift.cpp, streamworld_objects.cpp the same).
constexpr std::size_t kHavokGlobal=0x20B2958,kHolders[2]={0x68,0x188};
constexpr std::size_t kBodies=0x38,kBodyCount=0x40,kBodySize=0xB0,kBodyId=0x50,kBodyFlags=0x54;
constexpr std::uint32_t kMostBodies=1u<<20;

struct Shared { void* ptr; unsigned char* ctrl; };
using MakePreloadFn=Shared*(__fastcall*)(Shared*,std::uint32_t,const void*,const void*,void*,void*);
using CinfoCtorFn=void*(__fastcall*)(void*,const void*,std::uint32_t);
using SetSgoFn=void*(__fastcall*)(void*,const void*);
using FactoryFn=Shared*(__fastcall*)(void*,Shared*,const float*,void*);
using PreloadSlotFn=void(__fastcall*)(void*);
struct MapPlace { unsigned char* node; bool fresh; };
using MapInsertFn=MapPlace*(__fastcall*)(void*,MapPlace*,const void* const*);
using MapFindFn=void*(__fastcall*)(void*,const void*);
using MapEraseFn=void*(__fastcall*)(void*,void*,void*);

inline volatile LONG* Uses(unsigned char* c) noexcept { return reinterpret_cast<volatile LONG*>(c+8); }
inline volatile LONG* Weaks(unsigned char* c) noexcept { return reinterpret_cast<volatile LONG*>(c+0xC); }
inline void DropWeak(unsigned char* c) noexcept {
    if(c && InterlockedDecrement(Weaks(c))==0)reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(c,0)[1])(c);
}
inline void DropStrong(unsigned char* c) noexcept {
    if(!c || InterlockedDecrement(Uses(c))!=0)return;
    reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(c,0)[0])(c);
    DropWeak(c);
}
inline bool Alive(unsigned char* c) noexcept { return c && *Uses(c)>0; }

// The code this was written for (once; logged under `tag` when not).
inline bool PrintsOk(const char* tag) noexcept {
    static int state=0;
    if(state)return state==1;
    const bool code=Matches(kMakePreload,kMakePreloadSig,sizeof kMakePreloadSig) && Matches(kCinfoCtor,kCinfoCtorSig,sizeof kCinfoCtorSig) &&
                    Matches(kSetSgo,kSetSgoSig,sizeof kSetSgoSig) && Matches(kFactory,kFactorySig,sizeof kFactorySig) &&
                    Matches(kLookup,kLookupSig,sizeof kLookupSig) && mappacks::RouterPrintsOk() &&
                    Matches(kPreloadAttach,kAttachSig,sizeof kAttachSig) && Matches(kPreloadDetach,kDetachSig,sizeof kDetachSig) &&
                    Matches(kHktType,kHktTypeBytes,sizeof kHktTypeBytes) && Matches(kModelType,kModelTypeBytes,sizeof kModelTypeBytes) &&
                    Matches(kMapInsert,kMapInsertSig,sizeof kMapInsertSig) && Matches(kMapFind,kMapFindSig,sizeof kMapFindSig) &&
                    Matches(kMapErase,kMapEraseSig,sizeof kMapEraseSig) && Matches(kPropertyRead,kPropertyReadSig,sizeof kPropertyReadSig) &&
                    Matches(scene::kDeleteObject,scene::kDeleteObjectEntry,sizeof scene::kDeleteObjectEntry);
    state=code && At<const void*>(image,kPreloadVtbl)==image+kPreloadAttach && At<const void*>(image,kPreloadVtbl+8)==image+kPreloadDetach ? 1 : 2;
    if(state==2)Log("%s refused: EDF.dll's map placement code is not what this was written for",tag);
    return state==1;
}

// The open map: MapMgr, its mapb / mapo, its MapResource, the record count (null mgr: none).
struct Map { unsigned char *mgr=nullptr,*mapb=nullptr,*mapo=nullptr,*resource=nullptr; std::uint32_t records=0; };
inline Map MapNow() noexcept {
    Map m;
    unsigned char* const mgr=At<unsigned char*>(image,kMapMgr);
    if(!mgr || !Readable(mgr,kMgrObjectCount+8))return m;
    unsigned char* const mapb=At<unsigned char*>(mgr,kMgrMapb);
    unsigned char* const mapo=At<unsigned char*>(mgr,kMgrMapo);
    unsigned char* const res=At<unsigned char*>(mgr,kMgrResource);
    if(!mapb || !mapo || !res || !Readable(mapb,0x40) || !Readable(mapo,0x10) || !Readable(res,kResourceCache+8))return m;
    const std::int32_t n=At<std::int32_t>(mapb,kMapbRecordCount);
    if(n<=0 || static_cast<std::size_t>(n)>kMostRecords)return m;
    m.mgr=mgr;m.mapb=mapb;m.mapo=mapo;m.resource=res;m.records=static_cast<std::uint32_t>(n);
    return m;
}

// A Preload of the fragment's record `local` (any thread; a worker's needs mappacks::RouterUp first). Null: none made.
inline Shared MakePreload(const unsigned char* mapb,const unsigned char* mapo,std::uint32_t local,const Map& map) noexcept {
    Shared out{};
    reinterpret_cast<MakePreloadFn>(image+kMakePreload)(&out,local,mapb,mapo,map.resource,map.mgr);
    return out;
}
inline bool IsStructurePreload(const void* p) noexcept { return p && At<const void*>(p,0)==image+kPreloadVtbl; }

// The object made from `preload` (game thread): the cinfo (`cinfo` kCinfoSize bytes the caller keeps while the object
// lives), the factory, the MapMgr +0xD8 entry, the attach. `object` the weak_ptr (null ptr: the factory made none),
// `node` the entry (erase it with Unregister before the Preload goes). False when nothing was attached.
inline bool Spawn(const Map& map,const Shared& preload,unsigned char* cinfo,const unsigned char* entry,const unsigned char* record,
                  const unsigned char* def,const unsigned char* sgo,std::uint32_t external,const float matrix[16],Shared& object,
                  unsigned char*& node) noexcept {
    std::memset(cinfo,0,kCinfoSize);
    reinterpret_cast<CinfoCtorFn>(image+kCinfoCtor)(cinfo,entry,external);
    Put<void*>(cinfo,kCinfoMgr,map.mgr);
    reinterpret_cast<SetSgoFn>(image+kSetSgo)(cinfo+kCinfoSgo,sgo);
    Put<const void*>(cinfo,kCinfoRecord,record);
    Put<const void*>(cinfo,kCinfoDef,def);
    Put<void*>(cinfo,kCinfoPreload,preload.ptr);
    alignas(16) float m[16];
    std::memcpy(m,matrix,sizeof m);
    Shared weak{};
    reinterpret_cast<FactoryFn>(image+kFactory)(scene::ObjectManager(),&weak,m,cinfo);
    object=weak;
    node=nullptr;
    if(!weak.ptr)return false;
    MapPlace at{};
    const void* const key=preload.ptr;
    reinterpret_cast<MapInsertFn>(image+kMapInsert)(map.mgr+kMgrPreloadMap,&at,&key);
    if(!at.node || !Readable(at.node,kMapNodeValue+8) || At<const void*>(at.node,kMapNodeKey)!=key)return false;
    Put<void*>(at.node,kMapNodeValue,weak.ptr);
    node=at.node;
    if(reinterpret_cast<MapFindFn>(image+kMapFind)(map.mgr,key)!=weak.ptr)return false;
    reinterpret_cast<PreloadSlotFn>(At<void**>(preload.ptr,0)[0])(preload.ptr);
    return true;
}
// The entry erased (before its Preload is let go: the next Preload may get the same address). False: the node no longer
// holds this Preload (left alone).
inline bool Unregister(const Map& map,unsigned char*& node,const void* preload) noexcept {
    unsigned char* const n=node;
    node=nullptr;
    if(!n)return true;
    if(!Readable(n,kMapNodeValue+8) || At<const void*>(n,kMapNodeKey)!=preload)return false;
    reinterpret_cast<MapEraseFn>(image+kMapErase)(map.mgr+kMgrPreloadMap,n,At<void*>(n,kMapNodeNext));
    return true;
}

// Havok's live bodies in both holders (-1: not readable).
inline long LiveBodies() noexcept {
    long n=0;
    const auto g=At<unsigned char*>(image,kHavokGlobal);
    if(!g)return -1;
    __try {
        for(const std::size_t holder:kHolders) {
            const unsigned char* const h=At<const unsigned char*>(g,holder);
            if(!h)continue;
            const std::uint32_t count=At<std::uint32_t>(h,kBodyCount);
            const auto bodies=At<const unsigned char*>(h,kBodies);
            if(!bodies || count>kMostBodies)continue;
            for(std::uint32_t i=0;i<count;++i) {
                const unsigned char* const b=bodies+std::size_t{i}*kBodySize;
                if((At<std::uint32_t>(b,kBodyFlags)&3u) && (At<std::uint32_t>(b,kBodyId)&0xFFFFFFu)==i)++n;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) { return -1; }
    return n;
}
}  // namespace crew::mapspawn
