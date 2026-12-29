// The map terrain decoded once per FMB (the user, 2026-10-07: an 8 GB machine ran out of memory on the 3 x 3 big map;
// "optimise it, the terrain must stay the same for everyone"). Every placement of an .fmb piece (Preload_Fmex, ctor
// 0x1527D0) builds its own FieldRender (obj+0x10D8), whose Initialize (0x10E8B0) CMPL-decodes the FMB again and makes a
// vertex buffer, index buffers and the 1 m splat buffer for every chunk (task 0x10C7B0 -> 0x10D8A0): about 699 MB for
// the plain's ground, 1.3 GB a copy of its block; measured 16.7 GB committed on the big test range against 4.7 GB stock.
// The FMB bytes themselves are shared by name; the decoded chunks are not.
//
// A chunk (FieldRender::PolygonChunk, a 0x1A0 make_shared block, data L at +0x10) holds per-instance state: its render
// object at L+0x30 (an umbra object registered by Initialize: chunk index L+0xA0 / +0xF4, owner FieldRender L+0xA8,
// world OBB L+0xB0..0xEF, world matrix L+0x100..0x13F) and the geometry (VB L+0x140, meshes L+0x168..0x187). The draw
// (render object slot 1, 0x10EE90) reads the geometry only through L+0xF8, which the game sets to L itself. So a later
// instance of the same FMB gets small chunks of its own (empty geometry) whose L+0xF8 is the first instance's chunk:
// the same terrain drawn at its own place, with its own culling, its own materials (the FieldRender's, from the FMB).
//  - the first instance of an FMB to finish Initialize is the donor: its chunk array (FieldRender+8, count +0x18, 16-byte
//    {chunk, control block}) is kept, each chunk with one more reference, while any instance of the FMB lives;
//  - an instance whose Initialize starts after that gets, from the chunk task (call 0x1106B0), a fresh chunk for each
//    polygon chunk (types 1 and 2) instead of a decode: the empty chunk constructor 0x10C130, then the fields the task
//    writes after its own build (0x10CA9B..0x10CC44), the geometry pointer at the donor's chunk; a type 0 node (no
//    geometry, no render object) is shared as it is;
//  - when the donor's piece is destroyed (vtable 0x176BF88 slot 2, 0x153E50) its render objects are taken out of umbra
//    first (0x1104E0, the game's own deactivation): its chunks outlive it for the other instances and must not be drawn
//    with an owner that is gone; the kept references go when the FMB's last instance does.
// ini TerrainShare=0 turns it off. All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "edf_layout.h"
#include "plugin_log.h"
#include "world.h"
#include "streamworld.h"
#include "streamworld_fringe.h"
#include "fieldshare_splat.h"
#include <new>
#include "memory.h"
#include <cstdint>
#include <cstring>
#include <atomic>
#include <unordered_map>
#include <vector>

namespace crew {
namespace {
constexpr std::size_t kInitSite=0x152E1A,kInitSigAt=0x152E01,kInit=0x10E8B0;
constexpr std::size_t kTaskSite=0x1106B0,kTaskSigAt=0x1106A0,kTask=0x10C7B0;
constexpr std::size_t kVtable=0x176BF88,kDtorSlot=2,kDtor=0x153E50;
constexpr std::size_t kNew=0x12D85B0,kEmptyChunk=0x10C130,kChunkBlockVtbl=0x1769868,kDeactivate=0x1104E0,kObbW=0x1765B90;
constexpr std::size_t kDelete=0x12D85EC;
constexpr std::size_t kFieldRender=0x10D8,kChunks=8,kChunkCount=0x18;
constexpr std::size_t kChunkBlock=0x1A0,kParamWorld=0x40;
const unsigned char kInitSig[]={0x4C,0x8D,0x8D,0xE0,0x00,0x00,0x00,0x4D,0x8B,0x45,0x40,0x48,0x8D,0x15,0xDD,0x41,0xFE,0x01,
                                0x49,0x8D,0x8F,0xD8,0x10,0x00,0x00,0xE8,0x91,0xBA,0xFB,0xFF};
const unsigned char kTaskSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x45,0x8B,0x00,0x48,0x83,0xC1,0x08,0x48,0x8B,0xDA,0xE8};
const unsigned char kDtorSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x8B,0xDA,0x48,0x8B,0xF9,0x48,0x81,0xC1,0x40,0x12,0x00,0x00};
const unsigned char kEmptyChunkSig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xF9};

using InitFn=std::uint64_t(__fastcall*)(unsigned char*,void*,const void*,unsigned char*);
using TaskFn=void**(__fastcall*)(void**,void**,int);
using DtorFn=void*(__fastcall*)(unsigned char*,unsigned);
using NewFn=void*(__fastcall*)(std::size_t);
using DeleteFn=void(__fastcall*)(void*,std::size_t);
using ChunkCtorFn=void(__fastcall*)(unsigned char*);
using DeactivateFn=void(__fastcall*)(unsigned char*);

struct Ref { unsigned char* chunk; unsigned char* block; };
struct Entry {
    const void* fmb=nullptr;
    std::shared_ptr<const void> pool;
    std::shared_ptr<const void> retired;  // separate from live movable slots
    const void* source=nullptr;           // compared by identity only while the donor lives
    void* device=nullptr;
    std::unique_ptr<unsigned char[]> flat;
    std::size_t bytes=0;
    unsigned char* donor=nullptr;   // the donor's FieldRender
    std::vector<Ref> chunks;        // the donor's chunks, one reference each held here
    terrain_splat::Bank* building=nullptr; // transient, joins all tasks before Initialize returns
    int users=0;                    // live instances on it, the donor's included
    int copies=0;                   // instances that took its chunks (this mission, for the log)
    int waiting=0;                  // instances waiting on its donor's decode
    DWORD loader=0;                 // never wait for our own nested Initialize
    bool ready=false;               // the donor's chunks are in
    bool failed=false;              // the donor had none: nothing shared
    HANDLE done=nullptr;            // set when the donor's Initialize is over
};
SRWLOCK lock=SRWLOCK_INIT;
std::unordered_map<const void*,Entry*> byFmb;               // an FMB's entry while any instance of it lives
std::unordered_map<const unsigned char*,Entry*> byRender;   // an instance's FieldRender -> the entry it uses
std::unordered_map<const unsigned char*,Entry*> pending;    // a FieldRender inside Initialize -> the entry to copy
bool installed=false;
std::atomic<int> logged{0};
constexpr int kMostLogged=24;

void AddRef(unsigned char* block) noexcept { if(block)_InterlockedIncrement(reinterpret_cast<volatile long*>(block+8)); }

// The game's shared_ptr release: the object at the last use, the block at the last weak.
void Release(unsigned char* block) noexcept {
    if(!block)return;
    auto vtbl=*reinterpret_cast<void(__fastcall***)(unsigned char*)>(block);
    if(_InterlockedDecrement(reinterpret_cast<volatile long*>(block+8))==0) {
        vtbl[0](block);
        if(_InterlockedDecrement(reinterpret_cast<volatile long*>(block+0xC))==0)vtbl[1](block);
    }
}

// A chunk of `fr` for chunk `index`, drawing `donor`'s geometry: as the task builds one (0x10D8A0's block, then the
// fields 0x10CA9B..0x10CC44 write), its geometry pointer at the donor's chunk.
bool CopyChunk(unsigned char* fr,const unsigned char* param,int index,const Ref& donor,void** out) noexcept {
    unsigned char* block=nullptr;
    bool constructed=false;
    __try {
        block=static_cast<unsigned char*>(reinterpret_cast<NewFn>(image+kNew)(kChunkBlock));
        if(!block)return false;
        std::memset(block,0,0x10);
        *reinterpret_cast<const void**>(block)=image+kChunkBlockVtbl;
        *reinterpret_cast<int*>(block+8)=1;
        *reinterpret_cast<int*>(block+0xC)=1;
        unsigned char* const c=block+0x10;
        reinterpret_cast<ChunkCtorFn>(image+kEmptyChunk)(c);
        constructed=true;
        const unsigned char* const d=donor.chunk;
        *reinterpret_cast<int*>(c)=*reinterpret_cast<const int*>(d);
        std::memcpy(c+0x10,d+0x10,0x20);   // the chunk's model-space box: centre, half extents (clamped)
        const float* w=reinterpret_cast<const float*>(param+kParamWorld);
        const float* centre=reinterpret_cast<const float*>(d+0x10);
        const float* half=reinterpret_cast<const float*>(d+0x20);
        const float* k=reinterpret_cast<const float*>(image+kObbW);
        float obb[16];
        for(int i=0;i<4;++i) {
            obb[i]=half[0]*w[i];
            obb[4+i]=half[1]*w[4+i];
            obb[8+i]=half[2]*w[8+i];
            obb[12+i]=centre[0]*w[i]+centre[1]*w[4+i]+centre[2]*w[8+i]+k[i]*w[12+i];
        }
        *reinterpret_cast<std::int64_t*>(c+0xA0)=index;
        *reinterpret_cast<unsigned char**>(c+0xA8)=fr;
        std::memcpy(c+0xB0,obb,sizeof(obb));
        *reinterpret_cast<int*>(c+0xF0)=0;
        *reinterpret_cast<int*>(c+0xF4)=index;
        *reinterpret_cast<const unsigned char**>(c+0xF8)=d;   // the geometry: the donor's
        std::memcpy(c+0x100,w,0x40);
        out[0]=c;out[1]=block;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        // A failed copy must not leave its allocation behind when the stock task takes over.
        if(constructed)Release(block);
        else if(block)reinterpret_cast<DeleteFn>(image+kDelete)(block,kChunkBlock);
        return false;
    }
}

// Called under the exclusive lock. A completed entry can also lose its last owner while a waiter is waking up;
// a failed wait then drops the final pin, and must release the cache just as the last destructor would.
Entry* UnusedEntry(Entry* e) {
    if(e->users || e->waiting || (!e->ready && !e->failed))return nullptr;
    if(auto it=byFmb.find(e->fmb);it!=byFmb.end() && it->second==e)byFmb.erase(it);
    return e;
}

void DeleteEntry(Entry* e) noexcept {
    if(!e)return;
    for(const Ref& ref:e->chunks)Release(ref.block);
    if(e->done)CloseHandle(e->done);
    delete e;
}

InitFn realInit=nullptr;
TaskFn realTask=nullptr;
DtorFn realDtor=nullptr;
#include "fieldshare_splat.inc"

// The first instance of an FMB to start Initialize is its donor (registered at once, "not ready"); one starting after
// it waits for the donor's decode and then takes its chunks. The wait is safe: each Initialize decodes on worker threads
// of its own (0x65A70 / 0x65B90 build them, 0x65F10 waits on their events), so a waiting loader thread starves nothing,
// and nothing of this file is held while it waits. Without the wait, the loader's four parallel tasks let half the copies
// start before the donor was done, each decoding all of it again (2026-10-08: 4 of the ground's 8 copies).
constexpr DWORD kWaitMs=60000;   // a donor never ending its Initialize: the copy decodes by itself (logged)

// Only the generated 8x8 flat pool layout. Compare the whole encoded
// chunk table and payload, plus the trailing material tables. A different
// version or a modified block takes the normal per-file path.
std::size_t PoolBytes(const void* data) noexcept {
    if(!data || !Readable(data,44))return 0;
    std::uint32_t h[11]{};
    std::memcpy(h,data,sizeof(h));
    if(h[0]!=0x424D46u || h[1]!=0x110 || h[2]!=127 || h[3]!=44 || h[4]<552 ||
       h[4]>h[5] || h[5]>h[6] || h[6]>h[8] || h[7]!=256 || h[9]!=15 || h[8]>(4u<<20))return 0;
    const std::size_t bytes=h[8]+28u*h[9];
    return Readable(data,bytes) ? bytes : 0;
}

// IG_HEIGEN507_2 and the airport copies have identical chunks and layers,
// but different plant cells. In particular 0x140570 still reads the original
// plant table and MAPO heights even when this render surface is parked far
// below the streamed one. Share only what 0x10C7B0 builds. Never substitute
// the incoming file, change an activation, or hash a live editable plain.
// Fingerprint covers header, full table, all compressed leaves and layer
// records up to (excluding) table 2 of the supported stock file.
constexpr std::uint32_t kPlainHeader[]={
    0x00424D46u,0x110u,935u,44u,115365856u,115366416u,165409400u,256u,165413496u,27u,2342608u};
constexpr unsigned kPlainBytes=kPlainHeader[5];
constexpr unsigned char kPlainDigest[]={
    0x33,0x33,0xA5,0x3C,0xE2,0x09,0x15,0x18,0xF3,0x1D,0xF3,0xFA,0x39,0x76,0xB8,0x72,
    0xE4,0xBB,0xA0,0x5B,0xFF,0x37,0x07,0x65,0x12,0x48,0x2F,0x89,0xBF,0xAC,0x46,0xEB};

bool PlainMatches(const void* fmb,unsigned bytes,const unsigned char (&expected)[32]) noexcept {
    const auto hash=content::LoadHash();
    if(!hash || !Readable(fmb,bytes))return false;
    unsigned char digest[32]{};
    return hash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,static_cast<PUCHAR>(const_cast<void*>(fmb)),bytes,
                digest,static_cast<ULONG>(sizeof(digest)))>=0 && !std::memcmp(digest,expected,sizeof(digest));
}

// The four seamless sides of the installed plain. These still have
// different geometry and tables. Never share their leaf objects across
// pieces. Only identical material arrays within each verified piece qualify.
struct Side {unsigned bytes;unsigned char digest[32];};
constexpr Side kSides[]={
    {21183344,{0xE4,0x73,0x18,0x56,0x9B,0xCD,0x4E,0x13,0xEF,0xE0,0x1D,0x90,0xC4,0x39,0x3B,0xDD,
               0x08,0x85,0x66,0xCB,0x5E,0x43,0x64,0xF0,0xCC,0xE1,0xC1,0x9B,0x28,0xB8,0xC2,0xD3}},
    {21947576,{0x19,0xC9,0xA0,0x8F,0x4C,0xDF,0x99,0xCE,0xD9,0xB9,0x82,0xBB,0xE8,0x5B,0x82,0xB0,
               0xF9,0x2A,0x67,0x9E,0x1F,0xE9,0x8F,0x2D,0x91,0x51,0x89,0x2E,0x0C,0x24,0x17,0x2E}},
    {21113916,{0x65,0x2D,0x9F,0x0B,0xC6,0x5D,0xD6,0xE5,0xDC,0xE0,0xFE,0xAE,0x6F,0xCE,0x6A,0xE2,
               0xFD,0xF5,0x05,0xBA,0xD1,0xE9,0x54,0x97,0x8E,0xD3,0xB1,0x1C,0x83,0x79,0xB4,0xC7}},
    {21159900,{0x74,0x22,0xAE,0xB3,0x0D,0x81,0x40,0xDF,0xB3,0x1E,0x7D,0x52,0x93,0x35,0x0F,0x70,
               0x0F,0x9C,0x02,0x2F,0x7F,0x8B,0x80,0xBE,0x05,0x82,0x17,0x31,0xD1,0x7E,0xC2,0x14}},
};

struct ParkedSource {
    std::shared_ptr<const void> owner;
    const Side* side=nullptr; // no inter-file geometry reuse on the four side pieces
    explicit operator bool() const noexcept {return owner!=nullptr;}
};

ParkedSource RetiredPlain(void* device,const void* fmb,const unsigned char* param) noexcept {
    if(!device || !param || !Readable(param+kParamWorld,64) ||
       reinterpret_cast<const float*>(param+kParamWorld)[13]!=-40000.f ||
       !Readable(fmb,sizeof(kPlainHeader)))return {};
    auto owner=StreamWorldFringeLoading();
    if(!owner || !owner->Valid() || owner->Data().kind!=streamworld::fringe::Kind::Plain ||
       !owner->Data().streamedCore)return {};
    if(std::memcmp(fmb,kPlainHeader,sizeof(kPlainHeader))) {
        // Partition any side candidate from live placements of the same
        // file. Only the donor hashes it and only a full match opens a bank.
        if(splats::installed)for(const auto& side:kSides)
            if(At<unsigned>(fmb,0x14)==side.bytes)return {owner,&side};
        return {};
    }
    // Ordinary repeated placements already have one immutable file owner.
    // Never read from a saved pointer or hold either cache lock while hashing.
    AcquireSRWLockShared(&lock);
    const auto it=byFmb.find(owner.get());
    const bool known=it!=byFmb.end() && it->second->donor && it->second->device==device &&
                     it->second->source==fmb && it->second->retired.get()==owner.get();
    ReleaseSRWLockShared(&lock);
    if(!known && !PlainMatches(fmb,kPlainBytes,kPlainDigest))return {};
    return {owner,nullptr};
}

std::uint64_t __fastcall InitHook(unsigned char* fr,void* device,const void* fmb,unsigned char* param) {
    if(!Cfg().terrainShare)return realInit(fr,device,fmb,param);
    const auto bytes=PoolBytes(fmb);
    auto pool=bytes && param ? StreamPoolIdentity(reinterpret_cast<const float*>(param+kParamWorld)) : nullptr;
    auto retired=bytes ? ParkedSource{} : RetiredPlain(device,fmb,param);
    Entry* e=nullptr;
    bool donor=false,otherSource=false;
    AcquireSRWLockExclusive(&lock);
    if(pool) {
        const auto it=byFmb.find(pool.get());
        if(it!=byFmb.end() && (it->second->bytes!=bytes || std::memcmp(it->second->flat.get(),fmb,bytes)))
            pool.reset();
    }
    const void* key=pool ? pool.get() : (retired && !retired.side ? retired.owner.get() : fmb);
    if(auto it=byFmb.find(key);it!=byFmb.end()) {
        e=it->second;
        if(e->device!=device || e->pool!=pool || e->retired!=retired.owner ||
           (!e->ready && e->loader==GetCurrentThreadId())) {
            ReleaseSRWLockExclusive(&lock);
            return realInit(fr,device,fmb,param);
        }
        otherSource=e->source!=fmb;
    } else {
        e=new(std::nothrow) Entry{};
        if(!e) {
            ReleaseSRWLockExclusive(&lock);
            return realInit(fr,device,fmb,param);
        }
        if(pool) {
            e->flat.reset(new(std::nothrow) unsigned char[bytes]);
            if(!e->flat) {
                ReleaseSRWLockExclusive(&lock);
                delete e;
                return realInit(fr,device,fmb,param);
            }
            std::memcpy(e->flat.get(),fmb,bytes);
            e->bytes=bytes;e->pool=pool;
        }
        e->fmb=key;e->donor=fr;
        e->source=fmb;e->device=device;e->retired=retired.owner;
        e->loader=GetCurrentThreadId();
        e->done=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        try {donor=e->done && byFmb.emplace(key,e).second;}
        catch(...) {} // a failed cache insertion must never strand the loader lock
        if(!donor) {
            ReleaseSRWLockExclusive(&lock);
            DeleteEntry(e);
            return realInit(fr,device,fmb,param);
        }
    }
    if(!donor)++e->waiting;   // keeps the entry (and its event) while this one waits on it
    ReleaseSRWLockExclusive(&lock);
    if(donor) {
        std::unique_ptr<terrain_splat::Bank> bank;
        if(splats::installed && retired && splats::Compatible() &&
           (!retired.side || PlainMatches(fmb,retired.side->bytes,retired.side->digest)))
            bank.reset(new(std::nothrow) terrain_splat::Bank(reinterpret_cast<terrain_splat::DestroyFn>(image+splats::kDestroy)));
        if(bank) {
            AcquireSRWLockExclusive(&lock);
            try {if(pending.emplace(fr,e).second)e->building=bank.get();}
            catch(...) {} // stock decode remains available
            ReleaseSRWLockExclusive(&lock);
        }
        const std::uint64_t r=realInit(fr,device,fmb,param);
        AcquireSRWLockExclusive(&lock);
        if(e->building){pending.erase(fr);e->building=nullptr;}
        const auto first=*reinterpret_cast<unsigned char**>(fr+kChunks);
        const auto count=*reinterpret_cast<std::size_t*>(fr+kChunkCount);
        bool published=false;
        if(first && count && count<100000) {
            try {
                e->chunks.reserve(count);
                published=byRender.emplace(fr,e).second;
            } catch(...) {}
        }
        if(published) {
            for(std::size_t i=0;i<count;++i) {
                const Ref ref{*reinterpret_cast<unsigned char**>(first+i*16),*reinterpret_cast<unsigned char**>(first+i*16+8)};
                AddRef(ref.block);
                e->chunks.push_back(ref);
            }
            e->ready=true;
            ++e->users;
        } else {
            byFmb.erase(key);   // nothing to share: the instances after it decode by themselves
            e->failed=true;
        }
        SetEvent(e->done);
        Entry* const orphan=UnusedEntry(e);
        ReleaseSRWLockExclusive(&lock);
        DeleteEntry(orphan);
        if(bank)Log("TERRAIN parked splat arrays: chunks=%zu kept=%u reused=%u payloadBytes=%llu races=%u",count,
                    bank->saved,bank->hits.load(),static_cast<unsigned long long>(bank->bytes.load()),bank->races.load());
        return r;
    }
    const bool signalled=WaitForSingleObject(e->done,kWaitMs)==WAIT_OBJECT_0;
    AcquireSRWLockExclusive(&lock);
    --e->waiting;
    bool share=false,registered=false;
    if(signalled && e->ready) {
        try {
            registered=byRender.emplace(fr,e).second;
            share=registered && pending.emplace(fr,e).second;
        } catch(...) {}
        if(share){++e->users;++e->copies;}
        else if(registered)byRender.erase(fr);
    }
    Entry* const orphan=UnusedEntry(e);
    const int copies=e->copies;
    const std::size_t n=e->chunks.size();
    ReleaseSRWLockExclusive(&lock);
    DeleteEntry(orphan);
    if(!signalled)Log("TERRAIN %p: the donor of FMB %p not done in %lu ms: decoded by itself",fr,fmb,kWaitMs);
    const std::uint64_t r=realInit(fr,device,fmb,param);
    if(share) {
        AcquireSRWLockExclusive(&lock);
        pending.erase(fr);
        ReleaseSRWLockExclusive(&lock);
        if(pool && (copies==1 || copies%32==0 || copies==143))
            Log("TERRAIN shared stream pool: copies=%d chunks=%zu sourceBytes=%zu",copies,n,bytes);
        if(retired && !retired.side && otherSource)
            Log("TERRAIN shared parked plain: copies=%d chunks=%zu renderBytes=%u separatePlants=1",copies,n,kPlainBytes);
        if(logged.fetch_add(1)<kMostLogged)Log("TERRAIN %p: FMB %p drawn from %zu shared chunks (copy %d)",fr,fmb,n,copies);
    }
    return r;
}

void** __fastcall TaskHook(void** cap,void** out,int index) {
    unsigned char* const fr=static_cast<unsigned char*>(cap[1]);
    Ref donor{};
    terrain_splat::Bank* bank=nullptr;
    AcquireSRWLockShared(&lock);
    if(auto it=pending.find(fr);it!=pending.end() && index>=0) {
        bank=it->second->building;
        if(static_cast<std::size_t>(index)<it->second->chunks.size())donor=it->second->chunks[index];
    }
    ReleaseSRWLockShared(&lock);
    if(!donor.chunk)return splats::Task(bank,cap,out,index);
    const int type=*reinterpret_cast<const int*>(donor.chunk);
    if(type!=1 && type!=2) {   // a node without geometry or render object: the same one
        AddRef(donor.block);
        out[0]=donor.chunk;out[1]=donor.block;
        return out;
    }
    if(CopyChunk(fr,static_cast<const unsigned char*>(cap[3]),index,donor,out))return out;
    return splats::Task(nullptr,cap,out,index);
}

void* __fastcall DtorHook(unsigned char* self,unsigned flags) {
    unsigned char* const fr=self+kFieldRender;
    Entry* e=nullptr;
    AcquireSRWLockExclusive(&lock);
    bool donor=false;
    if(auto it=byRender.find(fr);it!=byRender.end()) {
        e=it->second;byRender.erase(it);
        donor=e->donor==fr;
        if(donor){e->donor=nullptr;e->source=nullptr;}
    }
    ReleaseSRWLockExclusive(&lock);
    if(donor) {
        // Its chunks stay for the other instances: out of umbra now, while their owner is still alive.
        __try { reinterpret_cast<DeactivateFn>(image+kDeactivate)(fr); } __except(EXCEPTION_EXECUTE_HANDLER){}
    }
    void* const r=realDtor(self,flags);
    if(!e)return r;
    Entry* gone=nullptr;
    AcquireSRWLockExclusive(&lock);
    --e->users;
    gone=UnusedEntry(e);
    ReleaseSRWLockExclusive(&lock);
    DeleteEntry(gone);
    return r;
}
}  // namespace

bool SharedPoolLeaf(const unsigned char* render,const unsigned char* chunk,const unsigned char* source) noexcept {
    const auto index=*reinterpret_cast<const std::uint64_t*>(chunk+0xA0);
    AcquireSRWLockShared(&lock);
    const auto it=byRender.find(render);
    const bool ok=it!=byRender.end() && it->second->pool && index<it->second->chunks.size() &&
                  it->second->chunks[index].chunk==source;
    ReleaseSRWLockShared(&lock);
    return ok;
}
bool InstallTerrainShare() noexcept {
    __try {
        if(!Matches(kInitSigAt,kInitSig,sizeof(kInitSig)) || !Matches(kTaskSigAt,kTaskSig,sizeof(kTaskSig)) ||
           !Matches(kDtor,kDtorSig,sizeof(kDtorSig)) || !Matches(kEmptyChunk,kEmptyChunkSig,sizeof(kEmptyChunkSig))) {
            Log("TERRAIN share: unexpected EDF.dll code: every placement decodes its own terrain");
            return false;
        }
        realInit=reinterpret_cast<InitFn>(image+kInit);
        realTask=reinterpret_cast<TaskFn>(image+kTask);
        realDtor=reinterpret_cast<DtorFn>(image+kDtor);
        bool changed=false;
        const bool task=edf::RedirectCall(image+kTaskSite,image+kTask,reinterpret_cast<void*>(&TaskHook),changed);
        const bool dtor=task && PatchVtableSlot(reinterpret_cast<void**>(image+kVtable)+kDtorSlot,image+kDtor,
                                                reinterpret_cast<void*>(&DtorHook));
        // Initialize last: nothing is shared before the task and the destructor take part.
        const bool init=dtor && edf::RedirectCall(image+kInitSite,image+kInit,reinterpret_cast<void*>(&InitHook),changed);
        installed=task && dtor && init;
        if(installed)Log("HOOK parked terrain weight sharing=%d",splats::Install());
        Log("HOOK terrain share=%d (task=%d dtor=%d init=%d; ini TerrainShare=%d)",installed,task,dtor,init,Cfg().terrainShare);
        return installed;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void ResetTerrainShare() noexcept {
    AcquireSRWLockShared(&lock);
    const std::size_t live=byFmb.size();
    ReleaseSRWLockShared(&lock);
    if(live && Cfg().debug)Log("TERRAIN %zu FMB(s) still shared at the mission's start (their pieces live on)",live);
    logged=0;
}
}  // namespace crew
