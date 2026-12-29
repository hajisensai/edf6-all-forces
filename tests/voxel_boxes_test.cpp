// The collision's boxes (src/voxel_boxes.cpp): their union is exactly the solid cells, and the dirty chunks are all there is
// to make anew.
#include "voxel_core_fixture.h"
#include <cstring>

using namespace voxeltest;

namespace {
bool Same(const std::vector<Box>& a,const std::vector<Box>& b) {
    return a.size()==b.size() && (a.empty() || std::memcmp(a.data(),b.data(),a.size()*sizeof(Box))==0);
}
std::size_t Exact(const Grid& g) {
    std::vector<std::uint8_t> covered(g.cells.size(),0);
    std::vector<Box> boxes(3),again;        // what `out` held is dropped
    const Int3 chunks=g.Chunks();
    const auto n=static_cast<ChunkId>(chunks.x*chunks.y*chunks.z);
    std::size_t total=0;
    bool inside=true;
    for(ChunkId c=0;c<n;++c) {
        Boxes(g,c,boxes);Boxes(g,c,again);
        Check(Same(boxes,again),"the same boxes for the same cells");
        total+=boxes.size();
        const Int3 at=ChunkAt(chunks,c);
        for(const Box& b:boxes) {
            inside=inside && b.size[0]>0 && b.size[1]>0 && b.size[2]>0 && b.low[0]+b.size[0]<=kChunk && b.low[1]+b.size[1]<=kChunk && b.low[2]+b.size[2]<=kChunk;
            for(int y=0;y<b.size[1];++y)for(int z=0;z<b.size[2];++z)for(int x=0;x<b.size[0];++x) {
                const Int3 p{at.x*kChunk+b.low[0]+x,at.y*kChunk+b.low[1]+y,at.z*kChunk+b.low[2]+z};
                if(g.Inside(p.x,p.y,p.z))++covered[g.Index(p.x,p.y,p.z)];
                else inside=false;
            }
        }
    }
    bool exact=true;
    for(std::size_t i=0;i<covered.size();++i)exact=exact && covered[i]==(IsSolid(g.cells[i]) ? 1 : 0);
    Check(inside,"a box stays in its chunk and grid");
    Check(exact,"every solid cell in one box, no empty one in any");
    return total;
}
}  // namespace

int main() {
    Grid full=Blank({32,16,16});
    Fill(full,{0,0,0},{32,16,16},Solid(Material::concrete));
    Check(Exact(full)==2,"a whole chunk is one box");
    std::vector<Box> out(1);
    Boxes(full,2,out);
    Check(out.empty(),"no such chunk");
    Boxes(Grid{},0,out);
    Check(out.empty(),"no grid");
    // Two walls and a floor: three boxes, not three hundred cells.
    Grid room=Blank({16,16,16});
    Fill(room,{0,0,0},{16,1,16},Solid(Material::slab));
    Fill(room,{0,1,0},{1,16,16},Solid(Material::masonry));
    Fill(room,{0,1,15},{16,16,16},Solid(Material::curtain));
    Check(Exact(room)==3,"a room's corner");
    // Noise, the worst there is, at sizes that end inside a chunk.
    Rng rng{99};
    for(int i=0;i<200;++i) {
        Grid g=Blank({1+rng.Below(40),1+rng.Below(40),1+rng.Below(40)});
        const std::int32_t of=1+rng.Below(9);
        for(std::size_t c=0;c<g.cells.size();++c)if(rng.Below(10)<of) {
            g.cells[c]=Solid(static_cast<Material>(1+rng.Below(kMaterials-1)),(rng.Next()&1)!=0,(rng.Next()&1)!=0);
            g.health[c]=kWhole;
        } else g.cells[c]=Empty(static_cast<Void>(rng.Below(3)));
        Exact(g);
    }
    // A building shot to pieces: only the chunks an event marks are made anew, and all chunks' boxes are right.
    Grid g=Office({44,61,44});
    const std::size_t whole=Exact(g);
    const Int3 chunks=g.Chunks();
    std::vector<std::vector<Box>> kept(static_cast<std::size_t>(chunks.x)*static_cast<std::size_t>(chunks.y)*static_cast<std::size_t>(chunks.z));
    for(std::size_t c=0;c<kept.size();++c)Boxes(g,static_cast<ChunkId>(c),kept[c]);
    for(int i=0;i<250;++i) {
        Dirty d;
        Apply(g,RandomEvent(g,rng),&d);
        Solved solved;
        Resolve(g,{},&d,&solved);
        for(const ChunkId c:d.cells)Boxes(g,c,kept[c]);
        for(std::size_t c=0;c<kept.size();++c){Boxes(g,static_cast<ChunkId>(c),out);Check(Same(out,kept[c]),"a changed chunk was not marked");}
        if(i%25==0)Exact(g);
    }
    std::printf("voxel_boxes: %zu boxes in the office whole\n",whole);
    return Done("voxel_boxes");
}
