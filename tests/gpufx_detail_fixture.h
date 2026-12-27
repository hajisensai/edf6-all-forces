#pragma once
#include "gpufx/gpufx_world_detail.h"

// Large off-camera wing plus a fine window frame on the sun ray. The
// wing consumes all 96 ranked slots. The frame's original strip triangles
// are each below the distance-independent 0.1 m² area threshold.
namespace crew::gpufx::worldgeo::fixture {
struct Facade {
    static constexpr unsigned kWing=96,kFrame=480,kTotal=kWing+kFrame;
    std::shared_ptr<Shapes> owner=std::make_shared<Shapes>();
    static void Tile(IndexedPiece& p,float x,float y,float side) {
        const auto n=static_cast<unsigned>(p.vertices.size());
        p.vertices.insert(p.vertices.end(),{{x,y,2},{x,y+side,2},{x+side,y,2},{x+side,y+side,2}});
        if(p.strip) {
            for(unsigned i:{0u,1u,2u,3u})p.indices.push_back(static_cast<std::uint16_t>(n+i));
            p.indices.push_back(0xffffu);
        } else for(unsigned i:{0u,1u,2u,2u,1u,3u})p.indices.push_back(static_cast<std::uint16_t>(n+i));
    }
    bool Build(unsigned detail=kFrame) {
        if(detail<32 || detail>kFrame)return false;
        auto& model=owner->physical[L"facade"];
        model.resize(2);
        for(int y=0;y<6;++y)for(int x=0;x<8;++x)
            Tile(model[0],-50.f+2.f*x,-6.f+2.f*y,2.f);
        model[1].strip=true;
        for(int y=0;y<16;++y)for(int x=0;x<16;++x)
            if(x<6 || x>=10 || y<6 || y>=10)Tile(model[1],7.f+.25f*x,-2.f+.25f*y,.25f);
        model[1].indices.resize(detail/2*5+(detail%2 ? 3u : 0u));
        auto& skin=owner->names[L"facade"];
        for(const auto& p:model)if(!skin.Add(p.vertices,p.indices.data(),p.indices.size(),p.strip))return false;
        skin.Finish();
        return skin.faces.size()==kWing && skin.sourceFaces==kWing+detail;
    }
    bool Place(Mesh& base,DetailPlan& plan,float dx=0,Vec3 eye={},float dy=0,float dz=0) const {
        const buildingdata::Part envelope{{-50,-6,2},{11,6,2},{-19.5f,0,2},30,1};
        const Placement transform{{dx,dy,dz},buildingmotion::Orientation({})};
        const PartFrame frame{};
        const auto& skin=owner->names.at(L"facade");
        const auto before=base.size();
        if(!ExactPart(skin,frame,envelope,transform,nullptr,eye,base,rays::kMaxExtra))return false;
        plan.Include(owner,L"facade",skin,frame,transform,base.size()-before);
        return true;
    }
};
// Match a recorded city workload by counts. These are synthetic panels,
// not captured game meshes. The fallback remains exactly 32,768 faces.
inline std::shared_ptr<const Mesh> City(bool instanced) {
    Facade a,b;
    if(!a.Build(61) || !b.Build(62))return {};
    Mesh base;
    for(unsigned i=0;i<2010;++i) {
        const float x=float(i%67)*8.f-268.f,z=float(i/67)*8.f-120.f;
        if(!Triangle(base,{x,-14,z},{x+8,-14,z},{x,-14,z+8},{.22f,.25f,.23f}))return {};
    }
    DetailPlan plan;
    for(unsigned i=0;i<280;++i) {
        const auto& wall=i<225 ? a : b;
        if(!wall.Place(base,plan,4.1f*(float(i%20)-10.f),{},4.1f*(float(i/20)-7.f),float(i%7)))return {};
    }
    if(base.size()!=28890 || plan.wanted!=17135 || plan.parts.size()!=280)return {};
    auto result=plan.Build(base);
    if(!result || instanced)return result;
    auto primary=std::make_shared<Mesh>(result->begin(),result->end());
    return primary;
}
} // namespace crew::gpufx::worldgeo::fixture
