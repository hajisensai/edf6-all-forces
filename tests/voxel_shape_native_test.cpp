// Voxel buildings: the shapes EDF.dll's own Havok makes of our blocks (src/voxel_havok_shape.cpp) reach as far as the blocks do,
// every way a block has a face. The DLL is mapped and not started: its imports, a thread's block and a heap are put in by hand.
#define NOMINMAX
#include "voxel_havok_shape.h"
#include "voxel_forms.h"
#include "havok_shape_fixture.h"
#include <chrono>
#include <cmath>

namespace {
using namespace havok_fixture;
using namespace crew::voxel;

// How far a shape goes along `n`: its corners and the round over them. A compound's instance: turned and put.
struct alignas(16) Instance { float rotation[4],place[3];std::uint32_t flags;float scale[3];std::uint32_t id;std::int64_t child,rest; };
const Byte* ChildOf(const Instance& in) { return reinterpret_cast<const Byte*>(&in.child)+in.child; }     // from where it is written
const Instance* InstancesOf(const Byte* compound) {
    std::int64_t offset=0;
    std::memcpy(&offset,compound+0x48,8);
    return reinterpret_cast<const Instance*>(compound+0x48+offset);
}
float Reach(const Instance& in,const float n[3]) {
    const Byte* const child=ChildOf(in);
    const float* const q=in.rotation;
    const auto turned=[&](const float v[3],float out[3]) {
        const float t[3]{2*(q[1]*v[2]-q[2]*v[1]),2*(q[2]*v[0]-q[0]*v[2]),2*(q[0]*v[1]-q[1]*v[0])};
        out[0]=v[0]+q[3]*t[0]+q[1]*t[2]-q[2]*t[1];
        out[1]=v[1]+q[3]*t[1]+q[2]*t[0]-q[0]*t[2];
        out[2]=v[2]+q[3]*t[2]+q[0]*t[1]-q[1]*t[0];
    };
    std::int32_t offset=0,count=0;
    std::memcpy(&offset,child+0x40,4);std::memcpy(&count,child+0x44,4);count&=0xFFFF;
    float radius=0,most=-1e9f;
    std::memcpy(&radius,child+0x20,4);
    for(int c=0;c<count;++c) {
        float v[3],p[3];
        std::memcpy(v,child+0x40+offset+12*c,12);
        turned(v,p);
        most=(std::max)(most,(p[0]+in.place[0])*n[0]+(p[1]+in.place[1])*n[1]+(p[2]+in.place[2])*n[2]);
    }
    return most+radius;
}

Plate PlateOf(int axis,int depth,std::initializer_list<Int3> corners) {
    Plate p{};
    p.axis=static_cast<std::uint8_t>(axis);p.corners=static_cast<std::uint8_t>(corners.size());p.depth=static_cast<std::int16_t>(depth);
    int c=0;
    for(const Int3 at:corners){p.at[c][0]=static_cast<std::int16_t>(at.x);p.at[c][1]=static_cast<std::int16_t>(at.y);p.at[c][2]=static_cast<std::int16_t>(at.z);++c;}
    return p;
}
}  // namespace

int main(int argc,char** argv) {
    if(!Start(argc,argv)){std::puts("SKIP: supported EDF.dll required");return 77;}
    Check(havok::ShapesMatch(),"every function is what was read");
    if(failed!=0)return 1;

    const auto forms=std::make_shared<Forms>();
    forms->plates={
        PlateOf(1,-46,{{0,0,0},{0,0,512},{480,260,512},{480,260,0}}),                       // a roof's: square corners, a steep fall
        PlateOf(1,-46,{{0,0,0},{0,0,300},{200,40,0}}),
        PlateOf(0,51,{{0,0,0},{0,128,0},{60,128,200},{90,60,300},{60,0,200}}),              // of a wall that is not along the cells
        PlateOf(2,-51,{{0,0,0},{128,0,30},{256,128,60},{256,300,60},{128,420,30},{0,420,0},{-90,300,-21},{-90,128,-21}}),
        PlateOf(0,-40,{{0,0,0},{0,0,512},{0,512,512},{0,512,0}}),                           // along a line after all
    };
    std::vector<Block> blocks;
    for(std::uint32_t p=0;p<forms->plates.size();++p)for(int i=0;i<2;++i)
        blocks.push_back({{0,0,0},{1,1,1},forms,p,{3.0f*static_cast<float>(p)+0.25f,7.0f*static_cast<float>(i),-2.5f}});
    blocks.push_back({{1,2,3},{1.5f,2.2f,6},{},0,{}});

    havok::Shapes shapes;
    const char* refused=nullptr;
    Byte* const made=static_cast<Byte*>(shapes.Make(blocks,&refused));
    Check(made!=nullptr && refused==nullptr,"a shape is made of all");
    if(made==nullptr)return 1;
    const Instance* const instances=InstancesOf(made);
    float worst=0;
    for(std::size_t i=0;i<blocks.size();++i) {
        const Prism prism=PrismOf(blocks[i]);
        for(int k=0;k<prism.sides;++k) {
            const float off=Reach(instances[i],prism.planes[k])-prism.planes[k][3];
            worst=(std::max)(worst,std::abs(off));
            if(std::abs(off)>0.012f)std::printf("  block %zu side %d: %.4f m off\n",i,k,off);
        }
    }
    std::printf("voxel_shape_native: a face lies %.4f m from its block's at most\n",worst);
    Check(worst<=0.012f,"every face is where the block's is");
    Check(ChildOf(instances[0])==ChildOf(instances[1]) && ChildOf(instances[4])==ChildOf(instances[5]),"one shape of a plate for all its places");
    Byte* const again=static_cast<Byte*>(shapes.Make(blocks,&refused));
    Check(again!=nullptr && ChildOf(InstancesOf(again)[0])==ChildOf(instances[0]),"and for the next shape too");
    havok::Release(again);havok::Release(made);

    const auto began=std::chrono::steady_clock::now();
    constexpr int kTimes=200;
    for(int i=0;i<kTimes;++i)havok::Release(shapes.Make(blocks,&refused));
    std::printf("voxel_shape_native: %.1f us a shape of %zu\n",std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-began).count()/kTimes,blocks.size());
    blocks[0].at[1]=std::nanf("");
    Check(shapes.Make(blocks,&refused)==nullptr && refused!=nullptr,"a block that is no number is refused");
    std::printf("voxel_shape_native: %d checks, %d failed\n",checks,failed);
    std::fflush(stdout);
    ExitProcess(failed==0 ? 0 : 1);         // the DLL was never started: nothing of it may run at the end
}
