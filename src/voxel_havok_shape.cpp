// voxel_havok_shape.h. Addresses: docs/voxel-havok-re.md, "盒和复合形状".
#define NOMINMAX
#include "voxel_havok_shape.h"
#include "voxel_havok_logic.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include <malloc.h>
#include <algorithm>
#include <iterator>

namespace crew::voxel::havok {
namespace {
using Byte=unsigned char;
constexpr unsigned kAddRef=0x978F20,kRelease=0x978FB0,kAllocate=0x97A6B0;
constexpr unsigned kCompoundCtor=0xDC3CF0,kCompoundReady=0xD65C40,kBoxMake=0xE0EDB0,kBoxConfig=0xDB1900,kHullMake=0x11A64D0;
constexpr unsigned kInstanceShape=0xDCF750,kInstanceDtor=0xDCF310,kInstancePlace=0xDCF7A0;

struct Print { unsigned at;unsigned size;Byte bytes[16]; };
constexpr Print kPrints[]={
    {kAddRef,12,{0x48,0x83,0x79,0x08,0x00,0x74,0x0B,0xB8,0x01,0x00,0x00,0x00}},
    {kRelease,14,{0x48,0x83,0x79,0x08,0x00,0x74,0x1A,0x48,0xC7,0xC0,0xFF,0xFF,0xFF,0xFF}},
    {kAllocate,15,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18}},
    {kCompoundCtor,12,{0x40,0x53,0x57,0x48,0x83,0xEC,0x48,0x48,0x89,0x74,0x24,0x40}},
    {kCompoundReady,14,{0x80,0xB9,0x08,0x01,0x00,0x00,0x01,0x75,0x15,0xBA,0x01,0x00,0x00,0x00}},
    {kBoxMake,15,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18}},
    {kBoxConfig,15,{0xB8,0xFF,0xFF,0xFF,0xFF,0xC7,0x01,0x0A,0xD7,0x23,0x3C,0x48,0x89,0x41,0x20}},
    {kHullMake,15,{0x48,0x8B,0xC4,0x53,0x48,0x81,0xEC,0x90,0x00,0x00,0x00,0x0F,0x29,0x70,0xE8}},
    {kInstanceShape,14,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x41,0x30,0x48,0x83,0xC1,0x30}},
    {kInstanceDtor,14,{0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x51,0x30}},
    {kInstancePlace,14,{0x0F,0x10,0x1A,0x4C,0x8B,0xC1,0xF3,0x0F,0x10,0x15,0xE2,0xE4,0xAE,0x00}},
};
template<class F> F Fn(unsigned rva) noexcept { return reinterpret_cast<F>(image+rva); }

struct alignas(16) Instance { float rotation[4],place[3];std::uint32_t flags;float scale[3];std::uint32_t id;std::int64_t child,rest; };
static_assert(sizeof(Instance)==0x40);
struct Info { Instance* instances;std::int32_t count,capacity;std::uint16_t zero;std::int32_t kind;std::uint64_t a,b; };
static_assert(sizeof(Info)==0x28 && offsetof(Info,kind)==0x14);
struct List {                                   // with what each instance holds of its shape
    Instance* at=nullptr;
    std::size_t made=0;
    explicit List(std::size_t n) noexcept : at(static_cast<Instance*>(_aligned_malloc(sizeof(Instance)*n,16))) {}
    ~List() { for(std::size_t i=0;i<made;++i)Fn<void(__fastcall*)(void*)>(kInstanceDtor)(&at[i]);_aligned_free(at); }
    List(const List&)=delete;
    List& operator=(const List&)=delete;
};

void* BoxOf(const float low[3],const float high[3]) noexcept {
    alignas(16) const float bounds[8]={low[0],low[1],low[2],0,high[0],high[1],high[2],0};
    alignas(16) Byte config[0x80]{};
    Fn<void*(__fastcall*)(void*)>(kBoxConfig)(config);
    void* box=nullptr;
    Fn<void*(__fastcall*)(void**,const float*,float,const void*)>(kBoxMake)(&box,bounds,RadiusOf(std::min({high[0]-low[0],high[1]-low[1],high[2]-low[2]})),config);
    return box;
}
// The game's own hull of points (what it makes its people's shape with). The radius is taken off its faces as a box's is.
void* HullOf(const Prism& prism) noexcept {
    alignas(16) float points[2*kCorners][4]{};
    for(int c=0;c<prism.count;++c)for(int a=0;a<3;++a)points[c][a]=prism.corners[c][a];
    void* hull=nullptr;
    Fn<bool(__fastcall*)(void**,const float*,int,float)>(kHullMake)(&hull,points[0],prism.count,RadiusOf(prism.planes[0][3]+prism.planes[1][3]));
    return hull;
}
}  // namespace

bool ShapesMatch() noexcept {
    for(const Print& p:kPrints)if(!Matches(p.at,p.bytes,p.size)) {
        Log("VOXEL havok: EDF+%X is not what was read: voxel collision off",p.at);
        return false;
    }
    return true;
}
void AddRef(void* shape) noexcept { Fn<void(__fastcall*)(void*)>(kAddRef)(shape); }
void Release(void* shape) noexcept { if(shape!=nullptr)Fn<void(__fastcall*)(void*)>(kRelease)(shape); }

// Under the lock. Always a hull: a turned box's ends are square to its face, and a roof's (cut straight down) then lie 7 cm off.
void* Shapes::MouldOf(const Block& block) noexcept {
    Kept* of=nullptr;
    for(Kept& k:kept_)if(!k.of.owner_before(block.forms) && !block.forms.owner_before(k.of)){of=&k;break;}
    if(of==nullptr) {
        try { kept_.push_back({block.forms,std::vector<void*>(block.forms->plates.size())}); } catch(...) { return nullptr; }
        of=&kept_.back();
    }
    void*& mould=of->moulds[block.plate];
    if(mould==nullptr) {
        Block still=block;
        for(float& v:still.at)v=0;
        mould=HullOf(PrismOf(still));
    }
    return mould;
}

void* Shapes::Make(const std::vector<Block>& blocks,const char** refused) noexcept {
    if(blocks.empty() || blocks.size()>kMostBoxes)return nullptr;
    List list(blocks.size());
    if(list.at==nullptr)return nullptr;
    AcquireSRWLockExclusive(&lock_);
    for(std::size_t i=0;i<kept_.size();)if(kept_[i].of.expired()) {
        for(void* const m:kept_[i].moulds)Release(m);
        if(i+1!=kept_.size())kept_[i]=std::move(kept_.back());
        kept_.pop_back();
    } else ++i;
    for(const Block& b:blocks) {
        if(!Sound(b)){*refused="a box";break;}
        void* const box=b.forms ? MouldOf(b) : BoxOf(b.low,b.high);
        if(box==nullptr)break;
        Instance& to=list.at[list.made++];
        to=Instance{{0,0,0,1},{0,0,0},0x0040FFFFu,{1,1,1},0xFFFFFFFFu,0,0};
        Fn<void(__fastcall*)(void*,void*)>(kInstanceShape)(&to,box);
        if(!b.forms){Release(box);continue;}    // the instance's now
        alignas(16) const float place[2][4]={{0,0,0,1},{b.at[0],b.at[1],b.at[2],0}};
        Fn<void(__fastcall*)(void*,const float*)>(kInstancePlace)(&to,place[0]);
    }
    ReleaseSRWLockExclusive(&lock_);
    if(list.made!=blocks.size())return nullptr;
    void* const room=Fn<void*(__fastcall*)(std::size_t)>(kAllocate)(0x110);
    if(room==nullptr)return nullptr;
    const Info info{list.at,static_cast<std::int32_t>(list.made),0,0,2,0,0};
    void* const shape=Fn<void*(__fastcall*)(void*,const Info*)>(kCompoundCtor)(room,&info);
    Fn<void(__fastcall*)(void*)>(kCompoundReady)(shape);
    return shape;
}

}  // namespace crew::voxel::havok
