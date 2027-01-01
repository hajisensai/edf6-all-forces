// voxel_city.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "voxel_city.h"
#include "building_parts.h"
#include "building_structure_runtime.h"
#include "config.h"
#include "edf_layout.h"
#include "map_spawn.h"
#include "memory.h"
#include "netprobe.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "streamworld_props.h"
#include "voxel_prebake.h"
#include "voxel_render_logic.h"
#include "voxel_stock.h"
#include "voxel_stock_look.h"
#include "voxel_world.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace crew::voxel {
namespace {
using Byte=unsigned char;
constexpr std::size_t kMostPrebaked=std::size_t{256}<<20;
constexpr std::size_t kObjects=0x140,kObjectCount=0x150;                // MapMgr's weak SceneObjects, one a record (0x11E880 finds one so)
constexpr std::size_t kObjEntry=0x1B8,kObjPlaced=0x1C0,kObjRecord=0x1A8;
constexpr double kTickMs=1.0;                                           // of looking at buildings a frame
bool CanRead(const void* p,std::size_t n) { return Readable(p,n); }

struct Loaded {
    std::shared_ptr<const Stock> stock;
    std::wstring map;
    std::unordered_map<std::uint32_t,Stock::Row> rows;
};
std::mutex loadLock;
std::shared_ptr<const Stock> file;                                      // open for as long as the game is
std::shared_ptr<const Loaded> loaded;
std::atomic<bool> on{false};
std::shared_ptr<const Loaded> Now() noexcept { const std::lock_guard<std::mutex> own(loadLock);return loaded; }

int level=THREAD_PRIORITY_NORMAL;                                       // the game thread's
Prebake& Makers() {
    static Prebake& p=*new Prebake(kMostPrebaked,[] { SetThreadPriority(GetCurrentThread(),level); },static_cast<int>(std::thread::hardware_concurrency()/4));     // never torn down: no thread is joined at the process's end
    return p;
}

Prebake::Made MakeOne(const Stock& stock,std::uint32_t placement,std::string* why) {
    Stock::Building b;
    const char* bad="";
    if(!stock.Make(placement,&b,&bad)){*why=bad!=nullptr ? bad : "";return nullptr;}
    auto parts=std::make_shared<StockParts>();
    parts->own=std::move(b.own);
    std::sort(parts->own.begin(),parts->own.end());
    parts->own.erase(std::unique(parts->own.begin(),parts->own.end()),parts->own.end());
    for(const Stock::Rest& r:b.rest) {
        StockPart p;
        p.part=r.part;
        for(int a=0;a<3;++a){p.low[a]=r.low[a];p.high[a]=r.high[a];}
        p.cells=Holding(b.grid,p);
        parts->rest.push_back(p);
    }
    auto made=std::make_shared<Prebaked>();
    made->grid=std::move(b.grid);
    made->parts=std::move(parts);
    made->bytes=BytesOf(made->grid);
    return made;
}

class OfStock final : public Origin {
public:
    OfStock(std::uint64_t which,std::uint32_t placement,const StockBox& b) : file_(which),placement_(placement) {
        for(int a=0;a<3;++a){box_.low[a]=static_cast<float>(b.low[a])/kUnit;box_.high[a]=static_cast<float>(b.high[a])/kUnit;}
        box_.bottom=b.bottom;
    }
    Readback Ask(std::string* why) const override {
        if(held_)return Readback::ready;
        const Readback r=Makers().Ask(placement_,&held_,why);
        if(r==Readback::ready)parts_=held_->parts;
        return r;
    }
    Source Take() const override {
        return [made=std::move(held_)](Grid* out,std::string* why) {
            if(!made){*why="its cells were not asked for";return false;}
            *out=made->grid;
            return true;
        };
    }
    bool Same(const Origin& other) const noexcept override {
        const auto* const o=dynamic_cast<const OfStock*>(&other);
        return o!=nullptr && o->file_==file_ && o->placement_==placement_;
    }
    std::shared_ptr<const StockParts> Parts() const noexcept override { return parts_; }
private:
    std::uint64_t file_;
    std::uint32_t placement_;
    mutable Prebake::Made held_;                // game thread
    mutable std::shared_ptr<const StockParts> parts_;
};

// ---------------------------------------------------------------------------------------------------- the mission's
struct Building { Placement at;std::uint32_t placement=0;Byte* ctrl=nullptr; };     // ctrl: a reference of our own (Hold)
struct City {
    std::shared_ptr<const Loaded> of;
    std::map<BuildingKey,Building> in;
    std::vector<Stock::Row> look;               // still to be looked at
    std::size_t next=0;
    double again=0,listed=0,saidAt=0;
    std::uint32_t other=0,none=0,odd=0;         // not the building that was baked; without voxels; its map's object or Preload is not as it should be
    struct After { BuildingKey key=0;bool fell=false; };
    std::vector<After> after;
};
std::unique_ptr<City> city;

// The object keeps its Preload in the picture and its bodies in the world. The stock lets one go soon after it said destroyed; what is
// left of ours is drawn and met as this one's, so it stays till the last of that is gone. Null: it is not there.
Byte* Hold(const Byte* slot,Byte** ctrl) noexcept {
    struct Strong { Byte* object;Byte* ctrl; } held{};
    reinterpret_cast<Strong*(__fastcall*)(Strong*,const Byte*)>(image+0x113A70)(&held,slot);
    *ctrl=held.ctrl;
    return held.object;
}

enum class Seen { absent, in, refused };
Seen LookIn(City& c,const Stock::Row& row,const Byte* objects,std::size_t count) {
    if(row.record>=count)return Seen::absent;
    Byte* ctrl=nullptr;
    Byte* const o=Hold(objects+std::size_t{row.record}*16,&ctrl);
    struct Drop { Byte*& c;~Drop() { mapspawn::DropStrong(c); } } drop{ctrl};
    if(o==nullptr)return Seen::absent;
    const auto odd=[&](const char* why) { if(c.odd++<8)Log("VOXEL CITY record=%u stays the stock's: %s",row.record,why);return Seen::refused; };
    if(!stock::IsStructure(o) || !Readable(o,mapspawn::kObjSpan,true))return odd("its object is no Structure");
    if(o[mapspawn::kObjDestroyed]!=0)return Seen::refused;
    const Byte* const preload=At<const Byte*>(o,stock::kObjectPreload);
    const Byte *const entry=At<const Byte*>(o,kObjEntry),*const placed=At<const Byte*>(o,kObjPlaced);
    if(!Readable(preload,stock::kPreloadSpan) || At<std::uint32_t>(preload,0x3C)!=row.record)return odd("its Preload is another's");
    std::uint64_t check=0;
    std::uint32_t parts=0;
    if(!CheckOf(placed,entry,&CanRead,&check,&parts))return odd("its parts cannot be read");
    if(check!=row.check){if(c.other++<8)Log("VOXEL CITY record=%u stays the stock's: another building stands there than was baked",row.record);return Seen::refused;}
    const Stock& stock=*c.of->stock;
    if(!stock.Has(row.placement)){if(c.none++<8)Log("VOXEL CITY record=%u stays the stock's: it has no voxels (placement %u)",row.record,row.placement);return Seen::refused;}
    // Every part a body of its own, or what is not the grid's would go with the root's.
    const Stock::Modes modes=stock.ModesOf(row.placement);
    std::int32_t n=0;
    const Byte* const list=stock::EntryParts(preload,&n);
    if(list==nullptr || modes.count!=parts || static_cast<std::uint32_t>(n)!=parts)return odd("its parts are not those of its voxels");
    for(std::uint32_t i=0;i<parts;++i) {
        const Byte* const is=stock::DescriptorOf(list,i);
        if(!Readable(is,2) || At<std::uint16_t>(is,0)!=buildingdata::BodyMode(modes.first[i],true))return odd("its parts have no bodies of their own");
    }
    float m[16];
    std::memcpy(m,o+0x60,sizeof m);
    render::Place turned;
    if(!render::FromMatrix(m,&turned))return odd("it stands scaled or sheared");
    const StockBox box=stock.BoxOf(row.placement);
    Building b;
    b.placement=row.placement;
    b.at.building=CityKey(row.record);b.at.record=row.record;b.at.object=o;b.at.renderObject=preload+0xC0;
    std::memcpy(b.at.pose.position,turned.t,sizeof b.at.pose.position);std::memcpy(b.at.pose.rotation,turned.q,sizeof b.at.pose.rotation);
    b.at.origin=std::make_shared<OfStock>(stock.Digest(),row.placement,box);
    b.ctrl=ctrl;
    c.in[b.at.building]=b;
    ctrl=nullptr;                               // ours from here on
    BuildingIn(b.at);
    return Seen::in;
}
void Release(City& c,std::map<BuildingKey,Building>::iterator it) noexcept {
    Byte* const ctrl=it->second.ctrl;
    c.in.erase(it);
    mapspawn::DropStrong(ctrl);
}
double Ms() noexcept {
    static const double rate=[] { LARGE_INTEGER f;QueryPerformanceFrequency(&f);return 1000.0/static_cast<double>(f.QuadPart); }();
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return static_cast<double>(n.QuadPart)*rate;
}
void DropObstacle(const Byte* object) noexcept {
    reinterpret_cast<void(__fastcall*)(Byte*,int,bool)>(image+0xEC160)(At<Byte*>(image,0x20B2AB8),At<int>(object,kObjRecord),true);
}
}  // namespace

void CityOn(const wchar_t* game) noexcept {
    try {
        const char* why="";
        const auto made=Stock::Open((std::wstring(game)+L"\\Mods\\MAP\\VOXEL_STOCK.VXST").c_str(),&why);
        if(!made)Log("VOXEL CITY no voxels of the game's own buildings (Mods\\MAP\\VOXEL_STOCK.VXST: %s): they fall as the stock's",why!=nullptr ? why : "");
        const std::lock_guard<std::mutex> own(loadLock);
        file=made;
    } catch(const std::exception& e) { Log("VOXEL CITY no voxels of the game's own buildings: %s",e.what()); }
    on.store(true);
}

void CityLoading(const wchar_t* map) noexcept {
    try {
        std::shared_ptr<const Loaded> made;
        const std::lock_guard<std::mutex> own(loadLock);
        if(file) {
            const Stock::Rows rows=file->MapOf(map);
            // This decision precedes construction of the native bodies. If
            // the cut-face material is absent, Own() cannot take over later.
            // Preserve native compound bodies and their collapse as a unit.
            if(rows.begin()!=rows.end() && !HasFracturePack()) {
                Log("VOXEL CITY missing fracture pack: keep authored collision map=%ls",map);
            } else if(rows.begin()!=rows.end()) {
                auto l=std::make_shared<Loaded>();
                l->stock=file;l->map=map;
                for(const Stock::Row& r:rows)l->rows.emplace(r.record,r);
                made=std::move(l);
            }
            Log("VOXEL CITY loading map=%ls rows=%zu",map,made ? made->rows.size() : std::size_t{0});
        }
        loaded=std::move(made);
    } catch(const std::exception& e) { Log("VOXEL CITY loading: %s: the map's buildings fall as the stock's",e.what()); }
}

CityModes CityWants(std::uint32_t record) noexcept {
    if(!on.load() || !((InSession() && !OnlineHostOnly()) || Cfg().voxelBuildings))return {};       // a guest: its host's word comes later
    const auto l=Now();
    if(!l)return {};
    const auto row=l->rows.find(record);
    if(row==l->rows.end() || !l->stock->Has(row->second.placement))return {};
    const Stock::Modes m=l->stock->ModesOf(row->second.placement);
    return {m.first,m.count};                   // the file's: never let go of
}

void CityTick(double now) {
    const Byte* const mgr=At<const Byte*>(image,mapspawn::kMapMgr);
    if(!city) {
        const auto l=Now();
        if(!l || mgr==nullptr || !Readable(mgr,kObjectCount+8))return;
        level=GetThreadPriority(GetCurrentThread());
        if(level==THREAD_PRIORITY_ERROR_RETURN)level=THREAD_PRIORITY_NORMAL;
        auto c=std::make_unique<City>();
        c->of=l;
        for(const auto& [record,row]:l->rows)c->look.push_back(row);
        std::sort(c->look.begin(),c->look.end(),[](const auto& a,const auto& b) { return a.record<b.record; });
        Makers().Begin([stock=l->stock](std::uint32_t p,std::string* why) { return MakeOne(*stock,p,why); });
        city=std::move(c);
    }
    City& c=*city;
    // Those the stock felled, by itself or by a script: out, and let go as it did.
    for(auto it=c.in.begin();it!=c.in.end();) {
        const auto at=it++;
        const Building& b=at->second;
        if(VoxelHolds(b.at.object) || (static_cast<const Byte*>(b.at.object)[mapspawn::kObjDestroyed]==0 && *mapspawn::Uses(b.ctrl)>1))continue;
        BuildingOut(at->first);
        Release(c,at);
    }
    if(!c.look.empty() && mgr!=nullptr && Readable(mgr,kObjectCount+8) && (c.next!=0 || now>=c.again)) {
        const std::size_t count=At<std::size_t>(mgr,kObjectCount);
        const Byte* const objects=At<const Byte*>(mgr,kObjects);
        const double until=Ms()+kTickMs;
        if(count!=0 && count<=0x100000 && Readable(objects,count*16))do {
            if(LookIn(c,c.look[c.next],objects,count)==Seen::absent)++c.next;
            else c.look.erase(c.look.begin()+static_cast<std::ptrdiff_t>(c.next));
        } while(c.next<c.look.size() && Ms()<until);
        if(c.next>=c.look.size()) {
            c.next=0;c.again=now+1;             // one that is not there yet is looked for again
            static_assert(sizeof(std::size_t)==8);
            if(now-c.saidAt>=30 || c.saidAt==0) {
                c.saidAt=now;
                Log("VOXEL CITY map=%ls rows=%zu in=%zu absent=%zu other=%u none=%u odd=%u",c.of->map.c_str(),c.of->rows.size(),c.in.size(),c.look.size(),c.other,c.none,c.odd);
            }
        }
    }
    if(now-c.listed>=1) {
        c.listed=now;
        std::vector<std::pair<float,std::uint32_t>> all;
        for(const auto& [key,b]:c.in)if(!VoxelStands(key))all.push_back({GameWorld().Player(b.at.pose.position),b.placement});
        std::sort(all.begin(),all.end());
        std::vector<std::uint32_t> list;
        list.reserve(all.size());
        for(const auto& [apart,p]:all)list.push_back(p);
        Makers().Want(std::move(list));
    }
}

int CityWorking(unsigned long* threads,int most) noexcept { return Makers().Busy(threads,most); }

void CityAfter() {
    if(!city || city->after.empty())return;
    const std::vector<City::After> now=std::move(city->after);          // each may set off more, for the next tick
    city->after.clear();
    for(const City::After& a:now) {
        const auto it=city->in.find(a.key);
        if(it==city->in.end())continue;
        auto* const o=static_cast<Byte*>(it->second.at.object);
        if(!Readable(o,mapspawn::kObjSpan,true))continue;
        if(a.fell)StreamWorldPropFell(o,it->second.at.pose.position);  // slot 15: the parts, and those linked to it
        else {
            alignas(16) Byte damage[0x90]{};
            std::memcpy(damage+0x30,it->second.at.pose.position,12);
            Put<float>(damage,0x3C,1.0f);
            reinterpret_cast<void(__fastcall*)(Byte*,Byte*)>(image+0x1278F0)(o,damage);
        }
        DropObstacle(o);
    }
}

void CityClear() noexcept {
    if(!city)return;
    Makers().End();
    while(!city->in.empty())Release(*city,city->in.begin());
    city.reset();
}

bool CitySite(BuildingKey key,Placement* at) noexcept {
    if(!city)return false;
    const auto it=city->in.find(key);
    if(it==city->in.end())return false;
    at->building=key;at->pose=it->second.at.pose;at->origin=it->second.at.origin;
    return true;
}
void CityGone(const Placement& at) noexcept { if(city)try { city->after.push_back({at.building,false}); } catch(...) {} }
void CityFell(const Placement& at) noexcept { if(city)try { city->after.push_back({at.building,true}); } catch(...) {} }
void CityShed(const Placement& at,std::uint32_t part) noexcept {
    auto* const o=static_cast<Byte*>(at.object);
    if(!stock::IsStructure(o))return;
    const Byte* const preload=At<const Byte*>(o,stock::kObjectPreload);
    if(!Readable(preload,stock::kPreloadSpan))return;
    const auto stands=reinterpret_cast<bool(__fastcall*)(const Byte*)>(image+0x17E7A0);      // al alone (voxel_stock_look.h Calls)
    if(part==World::kEveryPart) {
        for(Byte* const record:stock::Standing(preload,stands)) {
            Log("VOXEL CITY record=%u: a part nothing told of still stood: part=%d item=%d body=%#x",At<std::uint32_t>(preload,0x3C),stock::PartOf(preload,record),At<std::int32_t>(record,stock::kPartItem),
                At<std::uint32_t>(At<const Byte*>(record,stock::kPartFirst),stock::kWrapperBody));
            DropBuildingPart(o,record);
        }
        return;
    }
    Byte* const record=stock::RecordOf(preload,part);
    if(record==nullptr){Log("VOXEL CITY record=%u part=%u has no record of its own and stays",At<std::uint32_t>(preload,0x3C),part);return;}
    DropBuildingPart(o,record);
    if(stock::Stands(record,stands))Log("VOXEL CITY record=%u part=%u was let go of and is still in the world",At<std::uint32_t>(preload,0x3C),part);
}
std::string CitySaid() {
    if(!city)return {};
    const Prebake::Sum s=Makers().Count();
    char line[200];
    std::snprintf(line,sizeof line," city=%zu/%zu made=%u kept=%u MB=%zu asked=%u refused=%u worst_ms=%.0f waited_ms=%.0f",city->in.size(),city->of->rows.size(),
        s.made,s.kept,s.bytes>>20,s.asked,s.refused,s.worstMs,s.worstAskedMs);
    return line;
}

}  // namespace crew::voxel
