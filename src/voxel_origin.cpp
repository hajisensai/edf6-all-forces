// voxel_origin.h: a recipe's building, and what holds a part that is not the grid's.
#include "voxel_origin.h"
#include "voxel_core.h"
#include "voxel_source.h"
#include <algorithm>

namespace crew::voxel {
namespace {
class OfRecipe final : public Origin {
public:
    explicit OfRecipe(std::shared_ptr<const std::vector<unsigned char>> recipe) : recipe_(std::move(recipe)) {}
    bool Read() {
        Recipe r;
        if(!ReadRecipe(recipe_->data(),recipe_->size(),&r) || r.rings.empty() || r.rings[0].empty())return false;
        std::int32_t low[2]{INT32_MAX,INT32_MAX},high[2]{INT32_MIN,INT32_MIN};
        for(const Corner& c:r.rings[0]) {
            low[0]=(std::min)(low[0],c.x);low[1]=(std::min)(low[1],c.z);
            high[0]=(std::max)(high[0],c.x);high[1]=(std::max)(high[1],c.z);
        }
        const std::int64_t top=std::int64_t{r.ground}+std::int64_t{r.storey}*r.storeys+r.over+r.roof;
        box_.low[0]=static_cast<float>(low[0])/kUnit;box_.low[1]=static_cast<float>(r.bottom)/kUnit;box_.low[2]=static_cast<float>(low[1])/kUnit;
        box_.high[0]=static_cast<float>(high[0])/kUnit;box_.high[1]=static_cast<float>(top)/kUnit;box_.high[2]=static_cast<float>(high[1])/kUnit;
        box_.bottom=r.bottom;
        return true;
    }
    Source Take() const override {
        return [recipe=recipe_](Grid* out,std::string* why) {
            Recipe r;
            const char* unsound="";
            if(!ReadRecipe(recipe->data(),recipe->size(),&r) || !Build(r,out)){*why="its recipe makes no building";return false;}
            if(!Sound(*out,&unsound)){*why=unsound;return false;}
            return true;
        };
    }
    bool Same(const Origin& other) const noexcept override {
        const auto* const o=dynamic_cast<const OfRecipe*>(&other);
        return o!=nullptr && *o->recipe_==*recipe_;
    }
private:
    std::shared_ptr<const std::vector<unsigned char>> recipe_;
};
}  // namespace

std::shared_ptr<const Origin> OriginOf(const unsigned char* recipe,std::size_t bytes) {
    if(recipe==nullptr || bytes==0)return nullptr;
    auto o=std::make_shared<OfRecipe>(std::make_shared<const std::vector<unsigned char>>(recipe,recipe+bytes));
    if(!o->Read())return nullptr;
    return o;
}

std::uint32_t Holding(const Grid& g,const StockPart& p) noexcept {
    const std::int32_t cell[3]={g.cell.x,g.cell.y,g.cell.z},origin[3]={g.origin.x,g.origin.y,g.origin.z},size[3]={g.size.x,g.size.y,g.size.z};
    std::int32_t from[3]{},to[3]{};
    for(int a=0;a<3;++a) {
        if(p.low[a]>p.high[a] || cell[a]<=0)return 0;
        const auto at=[&](std::int32_t v) noexcept { const std::int32_t d=v-origin[a];return d>=0 ? d/cell[a] : -((-d+cell[a]-1)/cell[a]); };
        from[a]=(std::max)(at(p.low[a])-1,0);to[a]=(std::min)(at(p.high[a])+1,size[a]-1);
    }
    std::uint32_t n=0;
    for(std::int32_t y=from[1];y<=to[1];++y)for(std::int32_t z=from[2];z<=to[2];++z)for(std::int32_t x=from[0];x<=to[0];++x) {
        const Cell c=g.cells[g.Index(x,y,z)];
        n+=IsSolid(c) && MaterialOf(c)!=Material::rubble ? 1u : 0u;
    }
    return n;
}

std::vector<std::uint32_t> Loosened(const Grid& g,const std::vector<StockPart>& rest) {
    std::vector<std::uint32_t> out;
    if(rest.empty())return out;
    const bool any=std::any_of(g.cells.begin(),g.cells.end(),[](Cell c) { return IsSolid(c) && MaterialOf(c)!=Material::rubble; });
    for(std::uint32_t i=0;i<rest.size();++i)if(!any || (rest[i].cells!=0 && Holding(g,rest[i])*2<rest[i].cells))out.push_back(i);
    return out;
}

}  // namespace crew::voxel
