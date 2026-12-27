// A streamed landscape shares a small library of paired near/far preloads.
// Positions and IDs are pure functions of the map and block. Only the rows
// backing a live or prefetching block stay resident; the room's destruction
// ledger stores stable IDs, never this machine's allocation order.
#pragma once
#include "streamworld_fringe.h"
#include "streamworld_props_logic.h"
#include <array>

namespace crew::swprops {
namespace fringe=sw::fringe;

// A positive 63-bit object ID, the high bit reserved for BuildingId. Signed
// block coordinates are losslessly encoded, including those west/south of 0.
// 24 bits per axis covers the stream's +/-100,000,000 m coordinate contract.
constexpr std::uint64_t kFringeId=std::uint64_t{1}<<62;
constexpr std::int32_t kFringeBias=1<<23;
constexpr std::uint32_t kRows=128;
inline std::uint64_t DistrictId(sw::BlockKey key,std::uint32_t lot) noexcept {
    if(key.x< -kFringeBias || key.x>=kFringeBias || key.z< -kFringeBias || key.z>=kFringeBias ||
       !lot || lot>=16384)return 0;
    return kFringeId|(static_cast<std::uint64_t>(key.x+kFringeBias)<<38)|
           (static_cast<std::uint64_t>(key.z+kFringeBias)<<14)|lot;
}
inline bool DistrictBlock(std::uint64_t id,sw::BlockKey& key) noexcept {
    if(id>>62!=1 || !(id&16383))return false;
    key.x=static_cast<std::int32_t>((id>>38)&0xffffff)-kFringeBias;
    key.z=static_cast<std::int32_t>((id>>14)&0xffffff)-kFringeBias;
    return true;
}

class LiveTable final : public Table {
    struct District {
        std::vector<Prop> nearRows;
        std::vector<Far> farRows;
    };
    std::shared_ptr<const fringe::Landscape> land_;
    struct Parcel {
        sw::BlockKey key{};
        std::vector<Prop> rows;
    };
    // Separate from the mutable tier slots. Repeated reinforcement, spawn
    // and late-join checks at the same place share immutable samples only.
    mutable std::array<std::shared_ptr<const Parcel>,64> cache_{};
    using Group=std::vector<std::uint16_t>;
    std::array<Group,4> choices_;
    std::map<sw::BlockKey,std::uint32_t> active_;
    std::vector<std::unique_ptr<District>> districts_;
    // Bounded memo of completely empty keys. Never rescan the city's centre
    // every tick, or retain all of the blocks visited on a long flight.
    std::array<sw::BlockKey,128> vacant_{};
    unsigned remember_=0,filled_=0;
public:
    bool Generated() const noexcept {return static_cast<bool>(land_);}
    bool Authored(double x,double z) const noexcept {return land_ && land_->Inside(x,z);}
    // Called on the loader before publication. A bad catalog must not turn
    // a decorative distance model into a second colliding structure.
    bool Bind(std::shared_ptr<const fringe::Landscape> land) {
        if(land_ || !land || !land->Valid() || Props() || Fars() || Templates()%2)return false;
        std::array<Group,4> choices;
        constexpr const char* kinds[]{"house_","shop_","farm_","tree_"};
        for(std::size_t i=0;i<Templates();i+=2) {
            const auto& nearT=Template(i);
            const auto& farT=Template(i+1);
            const char* n=nearT.Name();
            unsigned k=0;
            while(k<choices.size() && std::strncmp(kinds[k],n,std::strlen(kinds[k]))!=0)++k;
            if(k==choices.size() || std::string("far_")+n!=farT.Name() ||
               !nearT.hull || !VisualOnly(i+1) || farT.parts!=1 ||
               (k==3)!=(nearT.stems>0))return false;
            for(std::uint32_t j=0;j<nearT.parts;++j)
                if(!detail::WideField(nearT.PartName(j,kNameHkt)) ||
                   !detail::WideField(nearT.PartName(j,kNameHkMdb)) ||
                   !detail::WideField(nearT.PartName(j,kNameHkHkt)))return false;
            for(std::uint32_t j=0;j<nearT.hull;++j) {
                float pt[3]{};nearT.HullPoint(j,pt);
                if(std::hypot(pt[0],pt[2])>(k==3 ? 7.f : 14.f))return false;
            }
            choices[k].push_back(static_cast<std::uint16_t>(i));
        }
        for(const auto& group:choices)if(group.empty())return false;
        choices_=std::move(choices);land_=std::move(land);
        return true;
    }
private:
    std::shared_ptr<const Parcel> Lookup(const sw::BlockKey& key) const {
        const auto slot=(static_cast<unsigned>(key.x)&7u)+((static_cast<unsigned>(key.z)&7u)<<3);
        auto hit=std::atomic_load(&cache_[slot]);
        if(hit && hit->key==key)return hit;
        auto next=std::make_shared<Parcel>();
        next->key=key;
        Generate(key,next->rows);
        std::shared_ptr<const Parcel> view=std::move(next);
        std::atomic_store(&cache_[slot],view);
        return view;
    }
    // This part also runs on script threads and on late-join state lookups.
    // It has no dependency on block residency, destruction, origin or camera.
    void Generate(const sw::BlockKey& key,std::vector<Prop>& out) const {
        out.clear();
        if(!land_ || std::fabs(sw::BlockCentreX(key))>kMostCoord+sw::kBlock ||
           std::fabs(sw::BlockCentreZ(key))>kMostCoord+sw::kBlock)return;
        const auto x=sw::BlockOriginX(key),z=sw::BlockOriginZ(key);
        if(land_->Inside(x,z) && land_->Inside(x+sw::kBlock,z+sw::kBlock))return;
        const auto rows=land_->Lots(key);
        out.reserve(rows.size());
        for(const auto& lot:rows) {
            const auto id=DistrictId(key,lot.id);
            const auto k=static_cast<unsigned>(lot.use);
            if(!id || k>=choices_.size() || !std::isfinite(lot.x+lot.z+lot.yaw) ||
               std::fabs(lot.x)>=kMostCoord || std::fabs(lot.z)>=kMostCoord ||
               land_->Inside(lot.x,lot.z) || sw::BlockOf(lot.x,lot.z)!=key ||
               lot.radius<(k==3 ? 7. : 14.))continue;
            const auto& group=choices_[k];
            // Mix *both* signed coordinates; two neighbouring blocks must
            // not cycle through the identical row of house types.
            auto h=static_cast<std::uint32_t>(key.x)*0x7feb352du ^
                   static_cast<std::uint32_t>(key.z)*0x846ca68bu ^ lot.id*0x9e3779b9u ^ land_->Data().seed;
            h^=h>>16;h*=0x7feb352du;h^=h>>15;
            Prop item{};
            item.id=id;item.x=lot.x;item.z=lot.z;
            item.yaw=static_cast<float>(std::remainder(lot.yaw,6.283185307179586));
            item.tpl=group[h%group.size()];
            out.push_back(item);
        }
    }
public:
    void Prime(const fringe::Landscape* land,const sw::BlockKey& key) const {
        if(land && land_.get()==land)Lookup(key);
    }
    void Copies(const sw::BlockKey& key,std::vector<Prop>& out) const {out=Lookup(key)->rows;}
    bool Vacant(const sw::BlockKey& key) const noexcept {
        for(unsigned i=0;i<filled_;++i)if(vacant_[i]==key)return true;
        return false;
    }
    // Below, only the game thread. Hold page indices until after the last
    // worker using them and the last queued object in the block have gone.
    bool Prepare(const sw::BlockKey& key) {
        if(!land_)return Table::Find(key).count!=0;
        if(active_.count(key))return true;
        if(Vacant(key))return false;
        const auto parcel=Lookup(key);
        if(parcel->rows.empty()) {
            vacant_[remember_]=key;
            if(filled_<vacant_.size())++filled_;
            if(++remember_==vacant_.size())remember_=0;
            return false;
        }
        if(parcel->rows.size()>kRows)return false;
        auto page=std::make_unique<District>();
        page->nearRows=parcel->rows;
        std::size_t slot=0;
        while(slot<districts_.size() && districts_[slot])++slot;
        if(slot>=kMostProps/kRows)return false;
        if(slot==districts_.size())districts_.emplace_back();
        const auto first=static_cast<std::uint32_t>(slot*kRows);
        auto& far=page->farRows;
        far.reserve(page->nearRows.size());
        for(auto& prop:page->nearRows) {
            prop.group=first+1+static_cast<std::uint32_t>(far.size());
            far.push_back({prop.x,prop.dy,prop.z,prop.yaw,static_cast<std::uint16_t>(prop.tpl+1),1,key});
        }
        active_.emplace(key,first);
        districts_[slot]=std::move(page);
        return true;
    }
    void Release(const sw::BlockKey& key) noexcept {
        const auto it=active_.find(key);
        if(it!=active_.end()) {districts_[it->second/kRows].reset();active_.erase(it);}
    }
    void LeaveAll() noexcept {active_.clear();districts_.clear();remember_=filled_=0;}
    Bucket Find(const sw::BlockKey& key) const noexcept {
        if(!land_)return Table::Find(key);
        const auto it=active_.find(key);
        if(it==active_.end())return {key,0,0};
        return {key,it->second,static_cast<std::uint32_t>(districts_[it->second/kRows]->nearRows.size())};
    }
    Bucket FarsOf(const sw::BlockKey& key) const noexcept {return land_ ? Find(key) : Table::FarsOf(key);}
    const Prop& PropAt(std::size_t i) const noexcept {
        return land_ ? districts_[i/kRows]->nearRows[i%kRows] : Table::PropAt(i);
    }
    const Far& FarAt(std::size_t i) const noexcept {
        return land_ ? districts_[i/kRows]->farRows[i%kRows] : Table::FarAt(i);
    }
    std::uint32_t Storeys(std::uint64_t id) const {
        const auto count=[this](std::uint16_t t) {
            const auto* m=Structure(t);
            return m ? static_cast<std::uint32_t>(m->parts.size()) : 0u;
        };
        if(!land_) {
            const auto i=Table::PropNamed(id);
            return i<0 ? 0 : count(Table::PropAt(static_cast<std::size_t>(i)).tpl);
        }
        sw::BlockKey key{};
        if(!DistrictBlock(id,key))return 0;
        // The host may report a collapse outside this machine's loaded ring.
        // Validate against the very same parcel as a returning player would.
        const auto parcel=Lookup(key);
        for(const auto& p:parcel->rows)if(p.id==id)return count(p.tpl);
        return 0;
    }
};
// Combine a salvo's predictions by 64 m squares. The circumscribing disc
// still contains the edge of every footprint. This queue can be called while
// holding the terrain lock: no native reads, allocation or terrain callbacks.
struct ImpactArea {
    std::int32_t col=0,row=0;
    double radius=0;
    std::uint64_t until=0;   // requested hold in the queue, game-clock deadline after promotion
    bool changed=false;
    std::uint64_t published=0; // deadline last actually sent to affected units
    double X() const noexcept {return col*64.+32.;}
    double Z() const noexcept {return row*64.+32.;}
    bool Touches(const double box[4]) const noexcept {return PointBoxDistance(X(),Z(),box)<=radius;}
};
struct ImpactAreas {
    std::array<ImpactArea,128> regions{};
    unsigned used=0;
    void Add(double x,double z,double radius,unsigned ms=2000) noexcept {
        if(!std::isfinite(x+z+radius) || std::fabs(x)>=kMostCoord || std::fabs(z)>=kMostCoord || !(radius>=0.))return;
        Merge({static_cast<std::int32_t>(std::floor(x/64.)),static_cast<std::int32_t>(std::floor(z/64.)),
               std::clamp(radius,12.,512.)+46.,(std::max)(ms,2000u),true});
    }
    // A support call often predates the destination block by several
    // terrain publications. Replay outstanding requests on a new district.
    void Advance(const ImpactAreas& incoming,std::uint64_t now,bool replay) noexcept {
        for(unsigned i=0;i<used;) {
            if(regions[i].until<=now){regions[i]=regions[--used];continue;}
            regions[i++].changed=replay;
        }
        for(unsigned i=0;i<incoming.used;++i) {
            ImpactArea r=incoming.regions[i];
            r.until+=now;
            Merge(r);
        }
        // A stationary lock may be reported every tick. Keep its precise
        // deadline but only revisit nearby parts as their grant nears expiry.
        // This also delivers the last extension if firing has since stopped.
        for(unsigned i=0;i<used;++i) {
            auto& r=regions[i];
            if(r.changed || (r.until>r.published && r.published<=now+250u)) {
                r.changed=true;r.published=r.until;
            }
        }
    }
private:
    void Merge(ImpactArea next) noexcept {
        unsigned oldest=0;
        for(unsigned i=0;i<used;++i) {
            auto& got=regions[i];
            if(got.col==next.col && got.row==next.row) {
                got.changed=got.changed || next.radius>got.radius;
                got.radius=(std::max)(got.radius,next.radius);
                got.until=(std::max)(got.until,next.until);
                return;
            }
            if(got.until<regions[oldest].until)oldest=i;
        }
        if(used<regions.size())regions[used++]=next;
        else if(next.until>regions[oldest].until)regions[oldest]=next;
    }
};
} // namespace crew::swprops
