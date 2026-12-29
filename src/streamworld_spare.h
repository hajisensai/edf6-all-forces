// Native height fields for isolated physics support. These constructors
// belong to EDF.dll 0x678CCB46. Check every call target before using it.
#pragma once
#include "streamworld_logic.h"
namespace crew::streamworld::spare {
constexpr unsigned kAllocate=0x97A6B0,kGeometry=0xDFCB80,kHeightShape=0xDFC880,kInfo=0x11B0780,kBody=0x11AC750;
constexpr unsigned kRetain=0x978F20,kRelease=0x978FB0,kStringDtor=0x9840C0,kInfoDtor=0xDA0A90;
constexpr unsigned kShapeVtbl=0x18AE6E8,kSamplesTotal=kSamples*kSamples;
struct Signature {unsigned entry;unsigned char head[8];};
constexpr Signature code[]={
    {kAllocate,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C}},
    {kGeometry,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74}},
    {kHeightShape,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C}},
    {kInfo,{0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x4C}},
    {kBody,{0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41}},
    {kRetain,{0x48,0x83,0x79,0x08,0x00,0x74,0x0B,0xB8}},
    {kRelease,{0x48,0x83,0x79,0x08,0x00,0x74,0x1A,0x48}},
    {kStringDtor,{0x48,0x83,0xEC,0x28,0x48,0x8B,0x01,0xA8}},
    {kInfoDtor,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B}}
};
// Same samples as BuildBlock. A distant collision tile has no private
// vertex arrays, yet retains its exact geometry, folds and cached edits.
inline void Grid(const GroundState& ed,BlockKey k,double originY,std::vector<std::uint16_t>& q) {
    const double ox=BlockOriginX(k),oz=BlockOriginZ(k);
    const auto* terrain=ed.BaseTerrain().get();
    const double lift=ed.BlockLift(k);
    std::vector<double> depth;
    ed.BlockDepths(k,depth);
    q.resize(kSamplesTotal);
    for(int j=0;j<kSamples;++j)for(int i=0;i<kSamples;++i) {
        const double x=ox+i*kCell,z=oz+j*kCell;
        const double dug=depth.empty() ? 0. : depth[static_cast<std::size_t>(j+1)*(kSamples+2)+i+1];
        const double y=(terrain ? terrain->Deck(x,z) : ed.Base(x,z))-dug-(originY+lift);
        q[static_cast<std::size_t>(j)*kSamples+i]=QuantizeNear(y);
    }
}
// The explicit seam fixture represents the same physical surface in a
// different vertical frame. Refuse clipping the lower end of the grid.
// Ordinary terrain always uses a zero offset here.
inline bool Recode(std::vector<std::uint16_t>& q,int steps) noexcept {
    if(!steps)return true;
    if(q.empty() || steps< -65535 || steps>65535)return false;
    if(steps>0 && int(*std::min_element(q.begin(),q.end()))<steps)return false;
    if(steps<0 && int(*std::max_element(q.begin(),q.end()))>65535+steps)return false;
    for(auto& h:q)h=static_cast<std::uint16_t>(int(h)-steps);
    return true;
}
// A lowland in a geographic profile may already be only 100 m above
// the storage floor. Select the other direction at creation. Refits
// must then keep that exact signed representation for the body's life.
inline bool ChooseFrame(std::vector<std::uint16_t>& q,int& steps) noexcept {
    if(Recode(q,steps))return true;
    if(steps<=0 || !Recode(q,-steps))return false;
    steps=-steps;
    return true;
}
struct Binding {
    const void* world=nullptr;
    const void* shape=nullptr;
    const void* samples=nullptr;
    std::uint32_t id=kNoBodyId,filter=0;
    std::uint16_t material=0xffff;
    std::uint8_t quality=0xff;
    bool Matches(const Binding& b) const noexcept {
        return world && shape && samples && id!=kNoBodyId && material!=0xffff && (filter&31u)==17u &&
               world==b.world && shape==b.shape && samples==b.samples && id==b.id &&
               filter==b.filter && material==b.material && quality==b.quality;
    }
};
} // namespace crew::streamworld::spare
