// A map object made mid-mission the map load's own way (docs/re/streamworld-objects-re.md §1-§5; the probe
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
// A collision entry's body in the world (0x17E720: the body handle's world +0x100 -> +0x58 has its id +0xF0).
constexpr unsigned kInWorld=0x17E720;
inline constexpr unsigned char kInWorldSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x48,0x8B,0xD9};
using InWorldFn=bool(__fastcall*)(const void*);
// The culling (docs/re/streamworld-objects-re.md §3): a Preload's ctor queues its three render objects' registration in
// MapMgr +0x1E8 (0x10A230 -> 0x10ACF0, 0x10A830 -> 0x10AEB0: raw pointers); each step's start runs the queue (0x705A60
// -> 0x11D9C0(MapMgr), under its lock +0x198, not while +0x19C says a load is on); 0x11B2880 takes a render object out
// (setCell(null), the user pointer cleared, released; nothing when not in), as the Preload's slot 1 does on each.
constexpr unsigned kCullFlush=0x11D9C0,kCullLeave=0x11B2880;
inline constexpr unsigned char kCullFlushSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,
    0x48,0x83,0xEC,0x20,0x48,0x8B,0xF1,0x48,0x8D,0xB9,0x98,0x01,0x00,0x00};
inline constexpr unsigned char kCullLeaveSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0x49,0x10,0x48,0x85,0xC9,0x74,0x28,0x33,0xD2};
constexpr std::size_t kMgrCullHeld=0x19C;
// The MapObject (0x125C80): +0x188 destroyed (byte), +0x19C hp (float; the ctor copies def +0x18 there and to +0x198).
constexpr std::size_t kObjDestroyed=0x188,kObjHp=0x19C,kObjSpan=0x200;
// The Preload_Structure's parts (+0x310, 0x120 each, +0x320 of them); a part's render object is one of the Preload's
// three (0x1594E0: by the byte at [part +0x110]: none / other +0xC0, 3 +0x180, 1 +0x240), its item there part +0x118
// (-1: none). An item is drawn while bit 0 of the u16 at [render +0x78] + item*0x50 + 0x24 is set (0x170B50 reads it);
// the one writer that clears it is the Structure's slot 3 (0x143680 -> 0x171E30 at 0x14371F), hiding the parts a hit
// broke off (slot 13 0x142E70 -> 0x1432E0 queues them at +0x1E0, their CrashModel requested).
constexpr std::size_t kPreloadParts=0x310,kPreloadPartCount=0x320,kPartStride=0x120,kPartRenderKind=0x110,kPartRenderItem=0x118;
constexpr std::size_t kPreloadRender[3]={0xC0,0x180,0x240},kRenderUmbra=0x10,kRenderItems=0x78,kItemStride=0x50,kItemFlags=0x24;
constexpr std::uint64_t kMostParts=256;
constexpr std::size_t kPreloadSpan=0x330;
inline const unsigned char* PartRender(const unsigned char* preload,const unsigned char* part) noexcept {
    const auto kind=At<const unsigned char*>(part,kPartRenderKind);
    if(!kind || !Readable(kind,1))return preload+kPreloadRender[0];
    return *kind==1 ? preload+kPreloadRender[2] : *kind==3 ? preload+kPreloadRender[1] : preload+kPreloadRender[0];
}
// Part j of a Structure Preload: 1 drawn, 0 hidden (broken off), -1 no render item / not readable.
inline int PartDrawn(const void* preload,std::uint64_t j) noexcept {
    const auto p=static_cast<const unsigned char*>(preload);
    if(!p || !Readable(p,kPreloadSpan))return -1;
    const auto parts=At<const unsigned char*>(p,kPreloadParts);
    if(!parts || j>=At<std::uint64_t>(p,kPreloadPartCount) || !Readable(parts+j*kPartStride,kPartStride))return -1;
    const unsigned char* const part=parts+j*kPartStride;
    const std::int32_t item=At<std::int32_t>(part,kPartRenderItem);
    if(item<0)return -1;
    const auto items=At<const unsigned char*>(PartRender(p,part),kRenderItems);
    const unsigned char* const flags=items ? items+static_cast<std::size_t>(item)*kItemStride+kItemFlags : nullptr;
    if(!flags || !Readable(flags,2))return -1;
    return (At<std::uint16_t>(flags,0)&1u) ? 1 : 0;
}
// The mapo entry's part (its place in the entry's list, 0x157580 reads it: Preload +0x18, +4 the list, +8 its length, each
// an offset from its own place) that record j of a Structure Preload is; -1: none. Record 0 is always the root (no entry
// of its own, +0x110 null; its draw item reads as the first part's) and only a part that can break off has a record
// (0x158D40), so record j is not entry part j.
inline int PartEntry(const void* preload,std::uint64_t j) noexcept {
    const auto p=static_cast<const unsigned char*>(preload);
    if(!p || !Readable(p,kPreloadSpan) || j>=At<std::uint64_t>(p,kPreloadPartCount))return -1;
    const auto parts=At<const unsigned char*>(p,kPreloadParts);
    const auto entry=At<const unsigned char*>(p,0x18);
    if(!parts || !Readable(parts+j*kPartStride,kPartStride) || !Readable(entry,12))return -1;
    const auto mine=At<const unsigned char*>(parts+j*kPartStride,kPartRenderKind);
    const std::int32_t list=At<std::int32_t>(entry,4),n=At<std::int32_t>(entry,8);
    if(!mine || !list || n<=0 || static_cast<std::uint64_t>(n)>kMostParts || !Readable(entry+list,static_cast<std::size_t>(n)*4))return -1;
    for(std::int32_t k=0;k<n;++k) {
        const unsigned char* const at=entry+list+k*4;
        if(at+At<std::int32_t>(at,0)==mine)return k;
    }
    return -1;
}
// ms since the Preload was last drawn in the main view (its render object's draw 0x1711D0, pass 1, stamps the counter at
// [+0xA8] + 8; 0x151580 reads it: over 1 s, the stock makes no debris of the building); -1: no stamp.
inline int DrawnAgoMs(const void* preload) noexcept {
    const auto p=static_cast<const unsigned char*>(preload);
    const auto stamp=p && Readable(p,kPreloadSpan) ? At<const unsigned char*>(p,0xA8) : nullptr;
    if(!stamp || !Readable(stamp,16))return -1;
    LARGE_INTEGER now{},rate{};
    QueryPerformanceCounter(&now);QueryPerformanceFrequency(&rate);
    const double ms=static_cast<double>(now.QuadPart-At<std::int64_t>(stamp,8))*1000.0/static_cast<double>(rate.QuadPart);
    return ms<0.0 ? 0 : ms>1.0e9 ? 1000000000 : static_cast<int>(ms);
}
inline std::uint64_t PartCount(const void* preload) noexcept {
    const auto p=static_cast<const unsigned char*>(preload);
    if(!p || !Readable(p,kPreloadSpan))return 0;
    const std::uint64_t n=At<std::uint64_t>(p,kPreloadPartCount);
    return n>kMostParts ? 0 : n;
}
// A Structure Preload's own bodies in the physics world: each part's havok_Body (the part's start) collision entries,
// the inline first one (Info +0x18, its body handle +0x98, filled when its first qword is) and the list at +0xA8 (node
// +0 next, Info +0x10, body handle Info +0x80). (streamworld_objects.cpp the same.)
template<class F> void EachBody(const void* preload,F&& f) noexcept {   // f(part, body handle)
    constexpr std::size_t kInlineEntry=0x18,kInlineBody=0x98,kEntryList=0xA8,kEntryInfo=0x10,kEntryBody=0x80;
    constexpr std::uint64_t kMostListed=4096;
    const std::uint64_t n=PartCount(preload);
    if(!n)return;
    const auto parts=At<const unsigned char*>(preload,kPreloadParts);
    if(!parts || !Readable(parts,static_cast<std::size_t>(n)*kPartStride))return;
    for(std::uint64_t k=0;k<n;++k) {
        const unsigned char* const body=parts+k*kPartStride;
        const void* const first=At<const void*>(body,kInlineEntry) ? At<const void*>(body,kInlineBody) : nullptr;
        if(first)f(k,first);
        const auto head=At<const unsigned char*>(body,kEntryList);
        if(!head)continue;
        std::uint64_t seen=0;
        for(auto node=At<const unsigned char*>(head,0);node && node!=head && seen<kMostListed;node=At<const unsigned char*>(node,0),++seen) {
            const void* const handle=At<const void*>(node,kEntryInfo+kEntryBody);
            if(handle)f(k,handle);
        }
    }
}
// How many of them 0x17E720 finds in the world, or waiting to be let in.
inline int OwnBodies(const void* preload) noexcept {
    const auto inWorld=reinterpret_cast<InWorldFn>(image+kInWorld);
    int bodies=0;
    EachBody(preload,[&](std::uint64_t,const void* handle){if(inWorld(handle))++bodies;});
    return bodies;
}
// A handle's body id, and whether the world has let it in (0x17E720's first question alone: one still waiting stops nothing).
inline std::uint32_t BodyId(const void* handle) noexcept { return At<std::uint32_t>(handle,0xF0)&0xFFFFFFu; }
inline bool BodyAdded(const void* handle) noexcept {
    void* const world=At<unsigned char*>(At<const unsigned char*>(handle,0x100),0x58)+0x20;
    return reinterpret_cast<int(__fastcall*)(void*,std::uint32_t)>(At<void* const*>(world,0)[0x70/8])(world,At<std::uint32_t>(handle,0xF0))!=0;
}
// Bit k: render object k (+0xC0 / +0x180 / +0x240) registered with umbra (drawn; 0x11B2870 reads the handle).
inline unsigned RenderRegistered(const void* preload) noexcept {
    const auto p=static_cast<const unsigned char*>(preload);
    unsigned m=0;
    if(!p || !Readable(p,kPreloadSpan))return 0;
    for(int k=0;k<3;++k)if(At<const void*>(p,kPreloadRender[k]+kRenderUmbra))m|=1u<<k;
    return m;
}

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
                    Matches(kInWorld,kInWorldSig,sizeof kInWorldSig) &&
                    Matches(kCullFlush,kCullFlushSig,sizeof kCullFlushSig) && Matches(kCullLeave,kCullLeaveSig,sizeof kCullLeaveSig) &&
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

// Every Preload built so far in the culling, or not (game thread, once before LeaveCulling): the queue run now, as the
// next step's start would. Without it a Preload let go as soon as it was built would be registered after it left.
inline bool CullingSettled(unsigned char* mgr) noexcept {
    if(!mgr || At<unsigned char>(mgr,kMgrCullHeld))return false;   // a load on: its queue stays put
    reinterpret_cast<void(__fastcall*)(void*)>(image+kCullFlush)(mgr);
    return true;
}
// A Preload's render objects out of the culling (game thread, after CullingSettled): no draw recorded from now on
// collects them. What an attached one's dtor already did (slot 1 0x159370) is nothing again. It may be freed once the
// draw that may be running is done (streamworld_props_logic.h RetireQueue).
inline void LeaveCulling(void* preload) noexcept {
    if(!IsStructurePreload(preload))return;
    for(const std::size_t render:kPreloadRender)
        reinterpret_cast<void(__fastcall*)(void*)>(image+kCullLeave)(static_cast<unsigned char*>(preload)+render);
}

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
