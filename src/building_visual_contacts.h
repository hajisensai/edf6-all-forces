#pragma once
#include "building_structure_data.h"
#include <cstdint>

namespace buildingmotion {
// Choose among authored contact patches which still coincide in world space. A fixture
// crossing a stationary wall and a departing floor stays with the wall. When both
// supports are moving keep the current pose owner, then prefer the larger contact.
struct VisualSupport {
    int island=-2; // -2 unsupported, -1 standing, >=0 moving island
    std::uint32_t ordinal=0;
    unsigned contacts=0;
    float area=0;
    void Consider(int candidate,std::uint32_t id,float gapSquared,float patchArea,int previous) noexcept {
        if(!(gapSquared<=0.0025f))return; // 5 cm tolerance for quantized contacts and pose roundoff
        const auto rank=[previous](int index){return index==-1 ? 2 : index==previous ? 1 : 0;};
        if(island==-2 || rank(candidate)>rank(island) ||
           (rank(candidate)==rank(island) && (patchArea>area || (patchArea==area && id<ordinal)))) {
            island=candidate;ordinal=id;area=patchArea;
        }
    }
};

template<class Separation>
std::vector<VisualSupport> ChooseVisualSupports(const buildingdata::Model& model,
        const std::vector<std::uint8_t>& present,const std::vector<int>& owner,Separation gapSquared) {
    std::vector<VisualSupport> result(model.parts.size());
    for(const auto& edge:model.links) {
        const bool a=model.VisualOnly(edge.a),b=model.VisualOnly(edge.b);
        if(a==b)continue;
        const unsigned visual=a ? edge.a : edge.b,solid=a ? edge.b : edge.a;
        auto& choice=result[visual];
        ++choice.contacts;
        if(!present[solid])continue;
        float area=0;
        for(unsigned j=1;j+1<edge.count;++j)
            area+=static_cast<float>(std::fabs(buildingdata::Turn(model.supports[edge.first],
                model.supports[edge.first+j],model.supports[edge.first+j+1])));
        choice.Consider(owner[solid],solid,gapSquared(visual,solid,edge.spot),area,owner[visual]);
    }
    return result;
}
}
