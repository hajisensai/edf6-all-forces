// The hknp body quality upgrade's pure part (body_quality.cpp; docs/re/map-redesign-re-havok.md §2): the stock quality
// library as this EDF.dll builds it, which presets cast their motion continuously, the remap table ragdoll reads go
// through, and the code the four ragdoll read sites are redirected to. No game memory here: tests/body_quality_test.cpp
// checks it offline, and against EDF.dll's bytes when one is given.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace crew::bodyquality {
// ---- the quality library (world+0x930; world = *(g+0x68), g = *(EDF+0x20B2958); the write interface at world+0x18) ----
constexpr std::size_t kWorldLibrary=0x930;
constexpr std::size_t kLibEntries=0x20,kEntryStride=0x30;
// Entry fields (hknpBodyQuality reflection, the entry ctor 0xDF84C0).
constexpr std::size_t kEntryPriority=0x18,kEntrySupported=0x1C,kEntryRequested=0x20,kEntryCacheThreshold=0x24,
                      kEntryRangePolicy=0x28,kEntryWeldPolicy=0x2C;

// hknpBodyQuality::Flags (the reflected names / values arrays).
constexpr std::uint32_t kFlagForceGsk=0x2,kFlagHigherQualitySolving=0x40,kFlagNeighborWelding=0x80,
                        kFlagMotionWelding=0x100,kFlagTriangleWelding=0x200,kFlagContactCaching=0x400,
                        kFlagLinearOnlyLookAhead=0x800,kFlagFrictionEstimation=0x2000,kFlagClipAngularVelocity=0x10000,
                        kFlagDiscreteAabbExpansion=0x20000;
// hknpMotionRangeBreachPolicy (reflection 0x18A17E0).
enum Policy : std::int32_t { kNone=0,kClipSphere=1,kClipAabb=2,kLinearCast=3,kDeflectedLinearCast=4,kFullCast=5 };

// The 14 presets 0xE13BA0 fills (hknpBodyQualityId; worldCinfo +0x84 = 1, +0xD4 = +0xD5 = 0 as the game builds the
// world, 0x11AD340). `supported` as the ctor leaves it (0xFFFFFFFF less what it clears).
enum Id : std::uint8_t {
    kStatic=0,kDebris,kDebrisTriangleWelded,kDynamic,kNeighborWelded,kMotionWelded,kTriangleWelded,kWelded,kCritical,
    kVehicle,kCharacter,kGrenade,kProjectile,kFullCastId,kPresetCount
};
struct Preset {
    const char* name;
    std::uint32_t requested,supported;
    std::int32_t rangePolicy,weldPolicy;
};
constexpr std::uint32_t kAll=0xFFFFFFFFu;
constexpr Preset kStock[kPresetCount]={
    {"STATIC",                 0,       kAll&~0x800u,   kClipSphere,          kClipSphere},
    {"DEBRIS",                 0x25C08, kAll&~0x10040u, kClipSphere,          kClipSphere},
    {"DEBRIS_TRIANGLE_WELDED", 0x25E08, kAll&~0x10040u, kClipSphere,          kClipSphere},
    {"DYNAMIC",                0x20C08, kAll,           kClipSphere,          kClipSphere},
    {"NEIGHBOR_WELDED",        0x20C80, kAll,           kClipSphere,          kClipSphere},
    {"MOTION_WELDED",          0x20902, kAll&~0x400u,   kClipSphere,          kClipSphere},
    {"TRIANGLE_WELDED",        0x20E08, kAll,           kClipSphere,          kClipSphere},
    {"WELDED",                 0x20982, kAll&~0x400u,   kClipSphere,          kClipSphere},
    {"CRITICAL",               0x10440, kAll,           kLinearCast,          kLinearCast},
    {"VEHICLE",                0x180,   kAll&~0x400u,   kDeflectedLinearCast, kDeflectedLinearCast},
    {"CHARACTER",              0x80,    kAll&~0x400u,   kDeflectedLinearCast, kDeflectedLinearCast},
    {"GRENADE",                0x10180, kAll&~0x400u,   kLinearCast,          kLinearCast},
    {"PROJECTILE",             0x10182, kAll&~0x400u,   kLinearCast,          kLinearCast},
    {"FULL_CAST",              0x2100,  kAll,           kFullCast,            kFullCast},
};

// How continuously a preset keeps a fast body out of the ground: discrete AABB expansion (DEBRIS..WELDED) is the
// tunnelling one, then the breach policy (clip sphere < linear cast < deflected linear cast < full cast).
constexpr int Continuity(const Preset& p) noexcept {
    return ((p.requested&kFlagDiscreteAabbExpansion) ? 0 : 8)+p.rangePolicy;
}
constexpr int Continuity(unsigned id) noexcept { return id<kPresetCount ? Continuity(kStock[id]) : -1; }

// The quality a body of quality `q` is moved to: `target` when q is a stock dynamic preset that casts less
// continuously than it; else q (STATIC, a preset already as good, a user quality >= 14, 0xFF invalid).
constexpr std::uint8_t Upgrade(unsigned q,unsigned target) noexcept {
    if(q==kStatic || q>=kPresetCount || target==kStatic || target>=kPresetCount)return static_cast<std::uint8_t>(q&0xFF);
    return static_cast<std::uint8_t>(Continuity(q)<Continuity(target) ? target : q);
}

// The ragdoll remap table (256 entries, the byte the four sites read indexes it): identity when off.
inline void BuildTable(std::uint8_t* table,bool on,unsigned target) noexcept {
    for(unsigned q=0;q<256;++q)table[q]=on ? Upgrade(q,target) : static_cast<std::uint8_t>(q);
}

// Whether a library entry is the stock preset `id` (the fields the upgrade relies on; the float and priority are not).
struct Entry { std::uint32_t supported,requested; std::int32_t rangePolicy,weldPolicy; };
constexpr bool IsStock(const Entry& e,unsigned id) noexcept {
    return id<kPresetCount && e.supported==kStock[id].supported && e.requested==kStock[id].requested &&
           e.rangePolicy==kStock[id].rangePolicy && e.weldPolicy==kStock[id].weldPolicy;
}

// ---- the four ragdoll quality reads (each feeds the write interface's setBodyQuality, slot 37 0xE51280) ----
// rax = the ragdoll part data, its quality byte at +0xCC.
//   0x6ED44A (0x6ED3F0 ragdoll SetQuality's loop), 0x6EDFC3 (0x6EDF90), 0x6EE9D7 (0x6EE980): movzx r8d, byte [rax+0xCC]
//   0x6ED57E (0x6ED480 mode 4, dynamic): movzx edx, word [rax+0xCC], then call 0x6ED2D0 which takes only dl.
constexpr std::size_t kRagdollQuality=0xCC;
struct Site { unsigned rva; bool edx; };
constexpr Site kSites[]={{0x6ED44A,false},{0x6EDFC3,false},{0x6EE9D7,false},{0x6ED57E,true}};
constexpr std::size_t kSiteCount=sizeof(kSites)/sizeof(kSites[0]);
constexpr unsigned char kR8Read[]={0x44,0x0F,0xB6,0x80,0xCC,0x00,0x00,0x00};   // movzx r8d, byte [rax+0xCC]
constexpr unsigned char kEdxRead[]={0x0F,0xB7,0x90,0xCC,0x00,0x00,0x00};       // movzx edx, word [rax+0xCC]
constexpr unsigned kWrapperCall=0x6ED585,kWrapperSetQuality=0x6ED2D0;          // right after 0x6ED57E's read
inline const unsigned char* StockBytes(const Site& s) noexcept { return s.edx ? kEdxRead : kR8Read; }
inline std::size_t StockSize(const Site& s) noexcept { return s.edx ? sizeof(kEdxRead) : sizeof(kR8Read); }

// The code a site calls instead (reached by a rel32 call, returns to the site's end): the stock read, then the read
// value looked up in `table`. Touches only the destination register (rax pushed / popped), no flags, no call.
//   r8 site:  movzx r8d,byte [rax+0xCC]; push rax; mov rax,imm64; movzx r8d,byte [rax+r8]; pop rax; ret
//   edx site: movzx edx,byte [rax+0xCC]; push rax; mov rax,imm64; movzx edx,byte [rax+rdx]; pop rax; ret
// (the edx site reads the byte: 0x6ED2D0 uses dl only.)
constexpr std::size_t kCaveSize=8+1+10+5+1+1;
inline std::size_t BuildCave(const Site& s,std::uint64_t table,unsigned char* out) noexcept {
    std::size_t n=0;
    if(s.edx) {
        const unsigned char read[]={0x0F,0xB6,0x90,0xCC,0x00,0x00,0x00};
        std::memcpy(out+n,read,sizeof(read));n+=sizeof(read);
    } else {
        std::memcpy(out+n,kR8Read,sizeof(kR8Read));n+=sizeof(kR8Read);
    }
    out[n++]=0x50;
    out[n++]=0x48;out[n++]=0xB8;std::memcpy(out+n,&table,8);n+=8;
    if(s.edx) {
        const unsigned char look[]={0x0F,0xB6,0x14,0x10};
        std::memcpy(out+n,look,sizeof(look));n+=sizeof(look);
    } else {
        const unsigned char look[]={0x46,0x0F,0xB6,0x04,0x00};
        std::memcpy(out+n,look,sizeof(look));n+=sizeof(look);
    }
    out[n++]=0x58;
    out[n++]=0xC3;
    return n;
}

// ---- the write interface (vtable 0x18BC740 at world+0x18) ----
constexpr std::size_t kIfaceVtable=0x18BC740;
constexpr std::size_t kSlotSetQuality=37,kSlotAddFlags=43,kSlotClearFlags=44;     // 0xE51280, 0xE4ED90, 0xE4EC90
constexpr unsigned kSetQualityFn=0xE51280,kAddFlagsFn=0xE4ED90,kClearFlagsFn=0xE4EC90;
// hknpBody::Flags bit 0x2000 (the plan's FLIP_BACKFACE): where the engine reads it is not known; experimental.
constexpr std::uint32_t kBodyFlagFlipBackface=0x2000;

// The native writer masks the body ID to a slot (0xE512EA). Validate
// the full generation and the live bits as 0xDAC200 does before writing.
constexpr std::uint32_t kIndexMask=0xFFFFFF;
constexpr bool LiveChassis(std::uint32_t requested,std::uint32_t actual,std::uint32_t flags) noexcept {
    return (requested&kIndexMask)!=kIndexMask && requested==actual && (flags&3u)!=0;
}

struct Changed {
    const void* wrapper;
    std::uint32_t id;
    std::uint8_t original,applied;
    bool flipped;
};

// One restoration record per body slot in the current world. An older
// generation cannot give its quality to a new occupant. Grow only when
// a previously untracked body actually needs a change, before touching
// Havok. Failure to reserve storage must not trigger two native writes.
class ChassisLedger {
    std::vector<Changed> rows;
public:
    void Clear() noexcept {std::vector<Changed>{}.swap(rows);}
    Changed* Track(const void* wrapper,std::uint32_t id,std::uint8_t now,bool need) noexcept {
        const auto index=id&kIndexMask;
        auto at=std::lower_bound(rows.begin(),rows.end(),index,[](const Changed& row,std::uint32_t n) {
            return (row.id&kIndexMask)<n;
        });
        const Changed fresh{wrapper,id,now,now,false};
        if(at!=rows.end() && (at->id&kIndexMask)==index) {
            if(at->id==id && at->wrapper==wrapper && at->applied==now)return &*at;
            if(!need){rows.erase(at);return nullptr;}
            *at=fresh;
            return &*at;
        }
        if(!need)return nullptr;
        try {return &*rows.insert(at,fresh);}
        catch(...){return nullptr;}
    }
    void Drop(Changed* row) noexcept {rows.erase(rows.begin()+(row-rows.data()));}
};

// Not upgraded: ShellCase_RB (vtable 0x17A6B28, built by 0x2C5560 at 0x2C58C7 as DEBRIS) is the ejected shell
// casing, cosmetic and numerous; it stays DEBRIS.
constexpr unsigned kShellCaseVtableLea=0x2C559D,kShellCaseVtable=0x17A6B28;
}  // namespace crew::bodyquality
