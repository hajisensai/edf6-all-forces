// Custom ground vehicles (docs/feature-2026-12-01-ground-custom.md; the player, 2026-12-01: "地面载具（蜘蛛车，坦克和我们
// 新加的坦克，放空车，排除x系列）全弄成自定义和机甲一样，分成车体，武器/炮塔这样的，按类别来，车辆是车辆的，蜘蛛车是蜘蛛车的"):
// the parts (src/ground_parts.inc, generated from pylib/ground_parts.py) and the rules. Pure, no game, no Windows.
// support_loadout.h parses SupportVehicle_OWN_GROUND / OWN_CRAWLER into a GroundLoadout and packs it into the player
// vehicle's 64-bit variant (GroundVariantBits); player_vehicle.cpp swaps a call of the base request for the generated
// vehicle, as for the mech.
//   SupportVehicle_OWN_GROUND=<request>,<hull>,<slot 1>,<slot 2>,<slot 3>,<slot 4>,<engine>
//   (- the request's own hull / engine; a - slot: the weapon there as it comes)
// Two families never mixed: every request, hull, weapon and engine is a vehicle's or a crawler's. A hull, weapon or engine
// is never above the request's level (the lowest level of the stock requests / plugin calls carrying it).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cwchar>

namespace crew {
enum class GroundFamily : std::uint8_t { vehicle, crawler };
enum class GroundMount : std::uint8_t { main, twin, sub, side, arm, gatling };
struct GroundWeapon { const wchar_t* token; const wchar_t* label[4]; GroundFamily family; GroundMount mount; int level; };
struct GroundEngine { const wchar_t* token; const wchar_t* label[4]; GroundFamily family; int level; float powerW; };
// `accepts`: per slot the mounts it takes (bit = GroundMount), 0 none; `stock`: per slot its own weapon (-1 none);
// massKg / areaM2 / topMs: the real vehicle's (pylib/ground_parts.py Spec, with its source), topMs 0 a walker.
struct GroundHull { const wchar_t* token; const wchar_t* file; const wchar_t* label[4]; GroundFamily family; int level;
                    std::uint8_t accepts[4]; int stock[4]; int engine; float massKg,areaM2,topMs; bool plugin; };
struct GroundHullFile { const wchar_t* file; int hull; };
// `level`: the float its container is configured with (WEAPONTABLE column 4); `cents` the same in hundredths; `weapon`:
// its own weapon in each slot of its hull (-1 none).
struct GroundRequest { const wchar_t* token; const wchar_t* label[4]; const wchar_t* vehicle; float level; int cents; int hull;
                       int weapon[4]; };
#include "ground_parts.inc"
inline constexpr int kGroundWeaponCount=static_cast<int>(sizeof(kGroundWeapons)/sizeof(kGroundWeapons[0]));
inline constexpr int kGroundEngineCount=static_cast<int>(sizeof(kGroundEngines)/sizeof(kGroundEngines[0]));
inline constexpr int kGroundHullCount=static_cast<int>(sizeof(kGroundHulls)/sizeof(kGroundHulls[0]));
inline constexpr int kGroundRequestCount=static_cast<int>(sizeof(kGroundRequests)/sizeof(kGroundRequests[0]));
static_assert(kGroundRequestCount<128 && kGroundHullCount<32 && kGroundEngineCount<32 && kGroundWeaponCount<64,
              "the variant's fields (GroundVariantBits): 7, 5, 5 and 6 bits, 0 = none");

inline constexpr int kGroundSlots=4;
inline constexpr int kGroundFields=3+kGroundSlots;   // request, hull, four weapons, engine

struct GroundLoadout {
    int request=-1;                         // kGroundRequests index; -1 none (no loadout)
    int hull=-1;                            // kGroundHulls index; -1 the request's own
    int engine=-1;                          // kGroundEngines index; -1 the hull's own
    int weapon[kGroundSlots]{-1,-1,-1,-1};  // kGroundWeapons index; -1 as it comes
    constexpr bool On() const noexcept { return request>=0; }
    constexpr bool operator==(const GroundLoadout& o) const noexcept {
        if(request!=o.request || hull!=o.hull || engine!=o.engine)return false;
        for(int i=0;i<kGroundSlots;++i)if(weapon[i]!=o.weapon[i])return false;
        return true;
    }
    constexpr bool operator!=(const GroundLoadout& o) const noexcept { return !(*this==o); }
};

constexpr GroundFamily GroundFamilyOfRequest(int request) noexcept {
    return kGroundHulls[kGroundRequests[request].hull].family;
}
// The hull / engine it is made with (its own, or the request's / the hull's).
constexpr int GroundHullOf(const GroundLoadout& g) noexcept {
    return g.hull>=0 ? g.hull : g.request>=0 && g.request<kGroundRequestCount ? kGroundRequests[g.request].hull : -1;
}
constexpr int GroundEngineOf(const GroundLoadout& g) noexcept {
    const int h=GroundHullOf(g);
    return g.engine>=0 ? g.engine : h>=0 ? kGroundHulls[h].engine : -1;
}
// The weapon slot `slot` carries (-1 none): its own, else the request's (its own hull) or the hull's stock.
constexpr int GroundWeaponIn(const GroundLoadout& g,int slot) noexcept {
    if(slot<0 || slot>=kGroundSlots || g.request<0 || g.request>=kGroundRequestCount)return -1;
    if(g.weapon[slot]>=0)return g.weapon[slot];
    const int h=GroundHullOf(g);
    return h==kGroundRequests[g.request].hull ? kGroundRequests[g.request].weapon[slot] : kGroundHulls[h].stock[slot];
}

// `w` goes into slot `slot` of hull `h` (its family and the slot's mounts).
constexpr bool GroundWeaponFits(int w,int slot,int h) noexcept {
    if(w<0 || w>=kGroundWeaponCount || slot<0 || slot>=kGroundSlots || h<0 || h>=kGroundHullCount)return false;
    const GroundWeapon& x=kGroundWeapons[w];
    return x.family==kGroundHulls[h].family && (kGroundHulls[h].accepts[slot]>>static_cast<int>(x.mount)&1u);
}
constexpr bool GroundWeaponAllowed(int w,int slot,int h,int request) noexcept {
    return request>=0 && request<kGroundRequestCount && GroundWeaponFits(w,slot,h) && kGroundWeapons[w].level<=kGroundRequests[request].cents;
}
constexpr bool GroundHullAllowed(int h,int request) noexcept {
    return request>=0 && request<kGroundRequestCount && h>=0 && h<kGroundHullCount &&
           kGroundHulls[h].family==GroundFamilyOfRequest(request) && kGroundHulls[h].level<=kGroundRequests[request].cents;
}
constexpr bool GroundEngineAllowed(int e,int request) noexcept {
    return request>=0 && request<kGroundRequestCount && e>=0 && e<kGroundEngineCount &&
           kGroundEngines[e].family==GroundFamilyOfRequest(request) && kGroundEngines[e].level<=kGroundRequests[request].cents;
}
// Every rule the parser applies (pylib/ground_parts.py check); none: valid, else what is wrong.
enum class GroundFault : std::uint8_t { none, request, family, hull, hullLevel, weaponFit, weaponLevel, engine, engineLevel };
constexpr GroundFault GroundCheck(const GroundLoadout& g,GroundFamily family,int* slotOut=nullptr) noexcept {
    if(g.request<0 || g.request>=kGroundRequestCount)return GroundFault::request;
    if(GroundFamilyOfRequest(g.request)!=family)return GroundFault::family;
    if(g.hull<-1 || g.hull>=kGroundHullCount)return GroundFault::hull;
    if(g.hull>=0 && kGroundHulls[g.hull].family!=family)return GroundFault::hull;
    if(g.hull>=0 && !GroundHullAllowed(g.hull,g.request))return GroundFault::hullLevel;
    const int h=GroundHullOf(g);
    for(int i=0;i<kGroundSlots;++i) {
        const int w=g.weapon[i];
        if(w==-1)continue;
        if(slotOut)*slotOut=i;
        if(!GroundWeaponFits(w,i,h))return GroundFault::weaponFit;
        if(!GroundWeaponAllowed(w,i,h,g.request))return GroundFault::weaponLevel;
    }
    if(g.engine<-1 || g.engine>=kGroundEngineCount)return GroundFault::engine;
    if(g.engine>=0 && kGroundEngines[g.engine].family!=family)return GroundFault::engine;
    if(g.engine>=0 && !GroundEngineAllowed(g.engine,g.request))return GroundFault::engineLevel;
    return GroundFault::none;
}
constexpr bool GroundValid(const GroundLoadout& g,GroundFamily family) noexcept { return GroundCheck(g,family)==GroundFault::none; }
// The request as it comes.
constexpr GroundLoadout GroundStock(int request) noexcept {
    GroundLoadout g;
    if(request>=0 && request<kGroundRequestCount)g.request=request;
    return g;
}
// After the request changed: the hull / weapons / engine above its level (or no longer fitting) back to as they come.
constexpr GroundLoadout GroundWithRequest(const GroundLoadout& from,int request) noexcept {
    GroundLoadout g=from;
    g.request=request;
    if(g.hull>=0 && !GroundHullAllowed(g.hull,request))g.hull=-1;
    const int h=GroundHullOf(g);
    for(int i=0;i<kGroundSlots;++i)if(g.weapon[i]>=0 && !GroundWeaponAllowed(g.weapon[i],i,h,request))g.weapon[i]=-1;
    if(g.engine>=0 && !GroundEngineAllowed(g.engine,request))g.engine=-1;
    return g;
}
// After the hull changed: the weapons that no longer fit back to as they come.
constexpr GroundLoadout GroundWithHull(const GroundLoadout& from,int hull) noexcept {
    GroundLoadout g=from;
    g.hull=hull;
    const int h=GroundHullOf(g);
    for(int i=0;i<kGroundSlots;++i)if(g.weapon[i]>=0 && !GroundWeaponAllowed(g.weapon[i],i,h,g.request))g.weapon[i]=-1;
    return g;
}

// The variant's ground fields (support_loadout.h LoadoutVariant adds the vehicle and ground bits): bits 0-6 the request,
// 7-11 the hull, 12-16 the engine, 17-40 the four weapons, 6 bits each; 1-based, 0 = none / as it comes.
inline constexpr int kGroundVariantBits=41;
constexpr std::uint64_t GroundVariantBits(const GroundLoadout& g) noexcept {
    if(!g.On())return 0;
    std::uint64_t v=static_cast<std::uint64_t>(g.request+1)|static_cast<std::uint64_t>(g.hull+1)<<7|static_cast<std::uint64_t>(g.engine+1)<<12;
    for(int i=0;i<kGroundSlots;++i)v|=static_cast<std::uint64_t>(g.weapon[i]+1)<<(17+6*i);
    return v;
}
// Back (whatever a peer sent: every rule checked). False: not a loadout of this family.
constexpr bool GroundOfVariantBits(std::uint64_t v,GroundFamily family,GroundLoadout* out) noexcept {
    if(v>>kGroundVariantBits)return false;
    GroundLoadout g;
    g.request=static_cast<int>(v&127u)-1;g.hull=static_cast<int>((v>>7)&31u)-1;g.engine=static_cast<int>((v>>12)&31u)-1;
    for(int i=0;i<kGroundSlots;++i)g.weapon[i]=static_cast<int>((v>>(17+6*i))&63u)-1;
    if(!GroundValid(g,family))return false;
    if(out)*out=g;
    return true;
}

// --- The object files (the summon: player_vehicle.cpp; the drive: ground_drive.cpp) ---
namespace ground_detail {
inline const wchar_t* FileName(const wchar_t* path) noexcept {
    const wchar_t* name=path;
    for(const wchar_t* c=path;c && *c;++c)if(*c==L'/' || *c==L'\\')name=c+1;
    return name;
}
inline wchar_t Up(wchar_t c) noexcept { return c>=L'a' && c<=L'z' ? static_cast<wchar_t>(c-L'a'+L'A') : c; }
// `name` (any case) is `file`, or the stock-stores copy of it (tools/make_stock_stores.py: EDF6VC_<stem>_STORES.SGO, the
// object a stock request brings once the installer hung the stores on it).
inline bool SameVehicle(const wchar_t* name,const wchar_t* file) noexcept {
    if(!_wcsicmp(name,file))return true;
    static constexpr wchar_t kPre[]=L"EDF6VC_",kPost[]=L"_STORES.SGO";
    const std::size_t n=std::wcslen(name),f=std::wcslen(file),pre=7,post=11;
    if(f<4 || n!=pre+(f-4)+post)return false;
    for(std::size_t i=0;i<pre;++i)if(Up(name[i])!=kPre[i])return false;
    for(std::size_t i=0;i<f-4;++i)if(Up(name[pre+i])!=Up(file[i]))return false;
    for(std::size_t i=0;i<post;++i)if(Up(name[pre+f-4+i])!=kPost[i])return false;
    return true;
}
}  // namespace ground_detail
// The hull an object file is (one of a hull's files or their stores copies, any case); -1 none.
inline int GroundHullOfFile(const wchar_t* path) noexcept {
    if(!path)return -1;
    const wchar_t* name=ground_detail::FileName(path);
    for(const auto& f:kGroundHullFiles)if(ground_detail::SameVehicle(name,f.file))return f.hull;
    return -1;
}
// Which stock request a container configure is (its vehicle path, the stock file or its stores copy, and the level it is
// configured with: the pair is unique among the stock requests); -1 none.
inline int GroundRequestOf(const wchar_t* path,float level) noexcept {
    if(!path)return -1;
    const wchar_t* name=ground_detail::FileName(path);
    for(int i=0;i<kGroundRequestCount;++i)
        if(kGroundRequests[i].level==level && ground_detail::SameVehicle(name,kGroundRequests[i].vehicle))return i;
    return -1;
}
// A container configured for a stock request's vehicle of this family (its path's file): one of its requests.
inline bool IsGroundRequestFile(const wchar_t* path,GroundFamily family) noexcept {
    if(!path)return false;
    const wchar_t* name=ground_detail::FileName(path);
    for(const auto& r:kGroundRequests)
        if(kGroundHulls[r.hull].family==family && ground_detail::SameVehicle(name,r.vehicle))return true;
    return false;
}
// A table token (any case) back to its index; -1 none.
template<class Row,std::size_t N> int GroundIndexOf(const Row (&table)[N],const wchar_t* a,const wchar_t* b) noexcept {
    for(std::size_t i=0;i<N;++i) {
        const wchar_t* t=table[i].token;
        const wchar_t* p=a;
        for(;p<b && *t;++p,++t)if(ground_detail::Up(*p)!=*t)break;
        if(p==b && !*t)return static_cast<int>(i);
    }
    return -1;
}
}  // namespace crew
