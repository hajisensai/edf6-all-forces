#pragma once
#include "wind_ground_sources.h"
#include "plume_material.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>

namespace crew::windground {
// Dimensionless drag weights used by the map solver, independent of the
// thermal conductivity and strength used to dig or heat the same material.
inline float Roughness(int material) noexcept {
    switch(material) {
        case plume::kWater: return .012f;
        case plume::kMetal: case plume::kIce: return .045f;
        case plume::kConcrete: case plume::kPaving: return .08f;
        case plume::kSand: return .15f;
        case plume::kRock: return .36f;
        case plume::kGrass: return .46f;
        default: return .22f;
    }
}

struct Domain {
    float minX,minZ,sizeX,sizeZ;
    unsigned nx,nz;
    bool streamed;
    bool Valid() const noexcept {
        return nx && nz && nx<=96 && nz<=96 && sizeX>0 && sizeZ>0 &&
               std::fabs(minX)<1.e9f && std::fabs(minZ)<1.e9f &&
               std::fabs(minX+sizeX)<1.e9f && std::fabs(minZ+sizeZ)<1.e9f;
    }
    bool Same(const Domain& b) const noexcept {
        return minX==b.minX && minZ==b.minZ && sizeX==b.sizeX && sizeZ==b.sizeZ &&
               nx==b.nx && nz==b.nz && streamed==b.streamed;
    }
};

// A coarse pass samples one representative per tile. Each following pass
// halves the tile width, down to an independent measurement at every
// solver cell centre. Never march the whole map on a single game tick.
class Survey {
    Domain domain_{};
    std::vector<Cell> grid_;
    std::shared_ptr<const Map> current_;
    std::uint64_t serial_=0;
    unsigned x_=0,z_=0,stride_=1,age_=0;
    bool dirty_=false,complete_=false;
    void Begin(const Domain& d) {
        grid_.assign(d.nx*d.nz,Cell{});
        current_.reset();
        domain_=d;
        x_=z_=age_=0;
        complete_=dirty_=false;
        stride_=1;
        while(stride_*8<=(std::max)(d.nx,d.nz))stride_*=2;
    }
    // Recycle one 96 x 96 buffer after its last external reader releases
    // it. A weak handle from an older frame still refers to the old
    // control block, never to the recycled snapshot's contents.
    struct Spare {
        std::atomic<Map*> slot{nullptr};
        ~Spare() {delete slot.load();}
    };
    std::shared_ptr<Spare> spare_;
    void Publish() {
        if(!spare_)spare_=std::make_shared<Spare>();
        auto* storage=spare_->slot.exchange(nullptr);
        if(!storage)storage=new Map;
        std::shared_ptr<Map> next(storage,[pool=spare_](Map* m) noexcept {
            delete pool->slot.exchange(m);
        });
        next->nx=domain_.nx;next->nz=domain_.nz;
        next->cells=grid_;next->revision=++serial_;
        current_=std::move(next);
        dirty_=false;age_=0;
    }
public:
    void Clear() noexcept {
        current_.reset();grid_.clear();domain_={};
        dirty_=complete_=false;
    }
    bool Complete() const noexcept {return complete_;}
    bool Covers(const Domain& d) const noexcept {return domain_.Same(d);}
    bool Fine() const noexcept {return stride_==1;}
    // Sampling may be deferred. A definite miss (open map edge) does
    // advance the cursor and clears any coarser estimate at that point.
    template<class Read,class Expired>
    std::shared_ptr<const Map> Advance(const Domain& d,Read read,Expired expired) {
        if(!d.Valid()){Clear();return {};}
        if(!d.Same(domain_))Begin(d);
        bool level=false;
        ++age_;
        const unsigned budget=complete_ ? 3u : 48u;
        for(unsigned i=0;i<budget;++i) {
            if(i && expired())break;
            const unsigned endX=(std::min)(x_+stride_,d.nx);
            const unsigned endZ=(std::min)(z_+stride_,d.nz);
            const double wx=d.minX+(.5*double(d.sizeX))*(x_+endX)/d.nx;
            const double wz=d.minZ+(.5*double(d.sizeZ))*(z_+endZ)/d.nz;
            Cell value{};
            const auto status=read(wx,wz,value);
            if(status==Result::busy)break;
            if(status==Result::found && std::isfinite(value.y) && std::isfinite(value.roughness)) {
                value.roughness=std::clamp(value.roughness,0.f,1.f);value.known=true;
            } else value={};
            for(unsigned z=z_;z<endZ;++z)for(unsigned x=x_;x<endX;++x) {
                auto& before=grid_[z*d.nx+x];
                if(value.known!=before.known || value.y!=before.y || value.roughness!=before.roughness) {
                    before=value;dirty_=true;
                }
            }
            x_=endX;
            if(x_<d.nx)continue;
            x_=0;z_=endZ;
            if(z_<d.nz)continue;
            z_=0;level=true;
            if(stride_==1){complete_=true;break;}
            stride_/=2;
        }
        // Publish complete coarse levels promptly and partial refinements
        // at most five times a second at normal game speed. Readers retain
        // the previous version without a lock or game object references.
        if(dirty_ && (level || age_>=12 || !current_))Publish();
        return current_;
    }
};

// Room coordinates remain unchanged when the game's local origin moves.
// Only the static-world backend needs local x/z and a y correction.
template<class Placed,class Ray>
inline Result LocalSample(double x,double z,const float* moved,Cell& out,Placed placed,Ray ray) noexcept {
    const float lx=static_cast<float>(x+double(moved[0]));
    const float lz=static_cast<float>(z+double(moved[2]));
    int kind=plume::kSoil;
    float y=0.f;
    auto status=placed(lx,lz,y,kind);
    if(status==Result::missing)status=ray(lx,lz,y,kind);
    if(status==Result::found)out={y-moved[1],Roughness(kind),true};
    return status;
}
} // namespace crew::windground
