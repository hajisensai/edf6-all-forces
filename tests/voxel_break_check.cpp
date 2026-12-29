// A broken building's picture against its matter, whatever building it is (tools/voxel_break.py gives them: the installed game's and the
// generated ones). Blasts all over it; then somebody looks round from inside each hole and into it from outside. What is met and drawn
// nowhere near, and what is drawn with nothing there to meet, both by how far off.
//   stdin, a building at a time: u32 lengths of the grid (voxel_core.h Encode), its forms (EncodeForms) and the triangles, then those; a
//   triangle is nine i32, 1/256 m. stdout: a line each.
#include "voxel_collision.h"
#include "voxel_core.h"
#include "voxel_core_detail.h"
#include "voxel_forms.h"
#include "voxel_surface_drawn.h"
#include <fcntl.h>
#include <io.h>
#include <random>

namespace {
using namespace drawn;
constexpr int kBlasts=8,kEyes=6,kLines=160;
constexpr double kSight=8;                                   // m
constexpr double kSteps[]={0.05,0.1,0.2,0.35,0.5,1.0};
constexpr int kStep=static_cast<int>(std::size(kSteps));
bool Take(void* to,std::size_t n) { return std::fread(to,1,n,stdin)==n; }

std::shared_ptr<const std::vector<StockMesh>> Mesh(const std::vector<std::int32_t>& corners) {
    auto out=std::make_shared<std::vector<StockMesh>>(1);
    StockMesh& m=(*out)[0];
    m.layout=scene::Generated();
    m.toBuilding[0]=m.toBuilding[4]=m.toBuilding[8]=1;
    const float one=1;
    for(std::size_t t=0;t+9<=corners.size();t+=9)for(std::size_t k=0;k<3;++k) {
        std::vector<unsigned char> v(static_cast<std::size_t>(m.layout.stride));
        for(std::size_t a=0;a<3;++a) {
            const float x=static_cast<float>(corners[t+k*3+a])/kUnit;
            std::memcpy(&v[static_cast<std::size_t>(m.layout.position)+a*4],&x,4);
        }
        std::memcpy(&v[static_cast<std::size_t>(m.layout.weight)],&one,4);
        m.vertices.insert(m.vertices.end(),v.begin(),v.end());
        m.indices.push_back(static_cast<std::uint32_t>(m.indices.size()));
    }
    return out;
}
// (Where the ground is, at 0, one stands on that.)
// How far a place is from the nearest matter, m; not further than `most`.
double ToMatter(const std::vector<Prism>& all,const std::vector<Block>& boxes,const float (&p)[3],double most) {
    double least=most;
    for(std::size_t i=0;i<all.size();++i) {
        const Block& b=boxes[i];
        double box=0;
        for(int a=0;a<3;++a){const double by=(std::max)({0.0f,b.low[a]-p[a],p[a]-b.high[a]});box+=by*by;}
        if((box=std::sqrt(box))>=least)continue;
        if(!b.forms){least=box;continue;}
        const Prism& q=all[i];
        bool in=true;
        for(int s=0;s<q.sides && in;++s)in=q.planes[s][0]*p[0]+q.planes[s][1]*p[1]+q.planes[s][2]*p[2]<=q.planes[s][3];
        if(in)return 0;
        const int n=q.count/2;
        const auto at=[&](int k) { return V3{q.corners[k][0],q.corners[k][1],q.corners[k][2]}; };
        const V3 v{p[0],p[1],p[2]};
        const auto face=[&](int x,int y,int z) { least=(std::min)(least,ToTriangle(v,drawn::Triangle{{at(x),at(y),at(z)}})); };
        for(int k=1;k+1<n;++k){face(0,k,k+1);face(n,n+k,n+k+1);}
        for(int k=0;k<n;++k){const int e=(k+1)%n;face(k,e,n+e);face(k,n+e,n+k);}
    }
    return least;
}
struct Worst { double off=0;float at[3]{};int form=-2;Cell cell{},before{};int seen=-1; };
struct Row { int holes=0,eyes=0,lines=0,ghost[kStep]{},bare[kStep]{};int kinds[7]{};Worst worstGhost,worstBare; };
// A bar of the steel's stands out into the break to be seen, and nobody meets it. A girder's own faces have the same tile.
bool Thin(const Quad4& q) {
    return IsBar(q) && (std::min)(Length(q.v[1].at-q.v[0].at),Length(q.v[3].at-q.v[0].at))<0.12;
}
void Count(double off,int (&to)[kStep]) { for(int k=0;k<kStep;++k)to[k]+=off>kSteps[k]; }

bool Look(const Grid& whole,const std::shared_ptr<const std::vector<StockMesh>>& meshes,std::uint32_t seed,Row* row) {
    auto shell=std::make_shared<Shell>();
    if(!CutShell(whole,*meshes,shell.get())){std::puts("no shell");return false;}
    auto grid=std::make_shared<Grid>(whole);
    std::mt19937 rnd(seed);
    std::uniform_real_distribution<float> u(0,1);
    std::vector<std::uint32_t> outer;
    for(std::uint32_t i=0;i<whole.cells.size();++i)if(IsSolid(whole.cells[i]) && (whole.cells[i]&kShell))outer.push_back(i);
    if(outer.empty()){std::puts("nothing outside");return false;}
    struct Hole { float at[3]; };
    std::vector<Hole> holes;
    Dirty dirty;
    for(int n=0;n<kBlasts;++n) {
        const std::uint32_t i=outer[rnd()%outer.size()];
        const std::int32_t x=static_cast<std::int32_t>(i)%whole.size.x,z=static_cast<std::int32_t>(i)/whole.size.x%whole.size.z,y=static_cast<std::int32_t>(i)/whole.size.x/whole.size.z;
        Carve c;
        c.kind=CarveKind::blast;c.seed=static_cast<std::uint32_t>(rnd());c.seq=static_cast<std::uint32_t>(n+1);
        c.centre={whole.origin.x+x*whole.cell.x+whole.cell.x/2,whole.origin.y+y*whole.cell.y+whole.cell.y/2,whole.origin.z+z*whole.cell.z+whole.cell.z/2};
        const auto reach=static_cast<std::uint16_t>(16+rnd()%28);
        for(std::uint16_t& r:c.reach)r=reach;
        if(Apply(*grid,c,&dirty).removed==0)continue;
        holes.push_back({{static_cast<float>(c.centre.x)/kUnit,static_cast<float>(c.centre.y)/kUnit,static_cast<float>(c.centre.z)/kUnit}});
    }
    row->holes=static_cast<int>(holes.size());
    std::vector<ChunkId> chunks;
    const Int3 all=grid->Chunks();
    for(ChunkId c=0;c<static_cast<ChunkId>(all.x*all.y*all.z);++c)chunks.push_back(c);
    SurfaceMemory memory;
    auto plan=std::make_shared<SurfacePlan>();
    grid->version=1;
    PlanSurface(*grid,shell.get(),chunks,&memory,plan.get());
    Surface surface;
    if(!surface.Build(g_context.Get(),{grid,shell,meshes,scene::Generated(),plan})){std::puts("not built");return false;}
    surface.Flip();
    const auto shown=surface.Shown();
    const auto cell=[&](V3 p) { return InCells(*grid,p); };
    std::vector<drawn::Triangle> triangles;std::size_t inside_=0;
    const auto add=[&](const Seen& a,const Seen& b,const Seen& c) { triangles.push_back({{cell(a.at),cell(b.at),cell(c.at)}}); };
    const auto take=[&](const Drawn& d) { for(const Quad4& q:d.quads)if(!Thin(q)){add(q.v[0],q.v[1],q.v[2]);add(q.v[0],q.v[2],q.v[3]);}for(const auto& t:d.whole)add(t[0],t[1],t[2]); };
    take(Read(shown.get(),kInsideMesh,scene::Generated()));
    inside_=triangles.size();
    take(Read(shown.get(),0,(*meshes)[0].layout,(*meshes)[0].vertices.size()));
    const Bins bins(triangles);
    const std::vector<Block> boxes=Blocks(*grid);
    std::vector<Prism> prisms;
    for(const Block& b:boxes)prisms.push_back(PrismOf(b));
    Met met(grid);
    // The same of the building before anything hit it: what its own model does not show, or shows with nothing there, is not the break's.
    const auto intact=std::make_shared<Grid>(whole);
    std::vector<drawn::Triangle> ownTriangles;
    {
        SurfaceMemory first;
        auto plain=std::make_shared<SurfacePlan>();
        PlanSurface(*intact,shell.get(),chunks,&first,plain.get());
        Surface own;
        if(!own.Build(g_context.Get(),{intact,shell,meshes,scene::Generated(),plain})){std::puts("not built whole");return false;}
        own.Flip();
        for(const auto& t:Read(own.Shown().get(),0,(*meshes)[0].layout,(*meshes)[0].vertices.size()).whole)ownTriangles.push_back({{cell(t[0].at),cell(t[1].at),cell(t[2].at)}});
    }
    const Bins ownBins(ownTriangles);
    Met ownMet(intact);
    const double size=(std::min)({grid->cell.x,grid->cell.y,grid->cell.z})/static_cast<double>(kUnit);
    const auto free_=[&](const float* p) {
        const float low[3]={p[0]-0.1f,p[1]-0.1f,p[2]-0.1f},high[3]={p[0]+0.1f,p[1]+0.1f,p[2]+0.1f};
        float at=1;
        if(met.Ray(low,high,&at))return false;
        const V3 v=cell({p[0],p[1],p[2]});
        for(int s=0;s<6;++s) {                                 // nor in what is drawn: the back of it is nobody's sight
            const V3 way{s==0 ? 1.0 : s==1 ? -1.0 : 0.0,s==2 ? 1.0 : s==3 ? -1.0 : 0.0,s==4 ? 1.0 : s==5 ? -1.0 : 0.0};
            const Sight t=First(bins,v,way,kSight/size);
            if(t.hit && !t.front && t.at<3)return false;
        }
        return true;
    };
    for(const Hole& h:holes)for(int e=0;e<kEyes;++e) {
        float eye[3]{};
        const bool inside=e%2==0;
        bool found=false;
        for(int n=0;n<12 && !found;++n) {
            const float turn=u(rnd)*6.2831853f,off=inside ? u(rnd)*0.8f : 2+u(rnd)*3;
            eye[0]=h.at[0]+std::cos(turn)*off;eye[1]=h.at[1]+(inside ? (u(rnd)-0.5f) : u(rnd)*2);eye[2]=h.at[2]+std::sin(turn)*off;
            found=free_(eye);
            // Not in a room nobody got into: it sees the hole.
            bool sees=false;
            for(int k=0;found && !sees && k<8;++k) {
                const float to[3]={h.at[0]+(u(rnd)-0.5f),h.at[1]+(u(rnd)-0.5f),h.at[2]+(u(rnd)-0.5f)};
                float at=1;
                sees=!met.Ray(eye,to,&at);
            }
            found=sees;
        }
        if(!found)continue;
        ++row->eyes;
        for(int n=0;n<kLines;++n) {
            V3 way{u(rnd)-0.5,u(rnd)-0.5,u(rnd)-0.5};
            if(!inside)way=V3{h.at[0]+(u(rnd)-0.5)*2.4-eye[0],h.at[1]+(u(rnd)-0.5)*2.4-eye[1],h.at[2]+(u(rnd)-0.5)*2.4-eye[2]};
            const double l=Length(way);
            if(l<1e-3)continue;
            way=way*(1/l);
            const V3 from{eye[0],eye[1],eye[2]},to=from+way*kSight;
            const float end[3]={static_cast<float>(to.x),static_cast<float>(to.y),static_cast<float>(to.z)};
            float at=1;
            const bool hit=met.Ray(eye,end,&at);
            const V3 a=cell(from),c=cell(to);
            const double cells=Length(c-a);
            const Sight sight=First(bins,a,(c-a)*(1/cells),cells);
            const double metAt=hit ? at*kSight : 1e9,seenAt=sight.hit && sight.at<=cells ? sight.at/cells*kSight : 1e9;
            if(!hit && seenAt>1e8)continue;
            ++row->lines;
            if(std::fabs(metAt-seenAt)<=kSteps[0])continue;
            const V3 p=from+way*(std::min)(metAt,seenAt);
            const float where[3]={static_cast<float>(p.x),static_cast<float>(p.y),static_cast<float>(p.z)};
            double off=std::fabs(metAt-seenAt);
            if(metAt<seenAt) {
                const V3 v=cell(p);
                const int o[3]={static_cast<int>(std::floor(v.x/8)),static_cast<int>(std::floor(v.y/8)),static_cast<int>(std::floor(v.z/8))};
                for(int k=0;k<27 && off>kSteps[0];++k) {
                    const auto some=bins.at.find({o[0]+k%3-1,o[1]+k/3%3-1,o[2]+k/9-1});
                    if(some!=bins.at.end())for(const drawn::Triangle* t:some->second)off=(std::min)(off,ToTriangle(v,*t)*size);
                }
                Count(off,row->ghost);
            } else {off=(std::min)(ToMatter(prisms,boxes,where,off),static_cast<double>(std::fabs(where[1])));Count(off,row->bare);}
            if(off>kSteps[4]) {
                if(metAt>=seenAt) {
                    std::size_t of=0;double least=1e9;
                    const V3 v=cell(p);
                    for(std::size_t k=0;k<triangles.size();++k){const double d=ToTriangle(v,triangles[k]);if(d<least){least=d;of=k;}}
                    const bool model=of>=inside_;
                    double was=1e9;
                    const V3 back=p-way*0.02;
                    const float a0[3]={static_cast<float>(back.x),static_cast<float>(back.y),static_cast<float>(back.z)};
                    float t0=1;
                    if(ownMet.Ray(a0,end,&t0))was=t0*Length(to-back);
                    ++row->kinds[!model ? 0 : was>kSteps[4] ? 5 : 1];
                } else {
                    const V3 v=cell(p+way*0.02);
                    const Int3 q{static_cast<std::int32_t>(std::floor(v.x)),static_cast<std::int32_t>(std::floor(v.y)),static_cast<std::int32_t>(std::floor(v.z))};
                    double was=1e9;
                    const int o[3]={static_cast<int>(std::floor(v.x/8)),static_cast<int>(std::floor(v.y/8)),static_cast<int>(std::floor(v.z/8))};
                    for(int k=0;k<27;++k) {
                        const auto some=ownBins.at.find({o[0]+k%3-1,o[1]+k/3%3-1,o[2]+k/9-1});
                        if(some!=ownBins.at.end())for(const drawn::Triangle* t:some->second)was=(std::min)(was,ToTriangle(v,*t)*size);
                    }
                    const V3 back=cell(p-way*0.02);
                    const Int3 b{static_cast<std::int32_t>(std::floor(back.x)),static_cast<std::int32_t>(std::floor(back.y)),static_cast<std::int32_t>(std::floor(back.z))};
                    const Cell there=grid->At(b.x,b.y,b.z);
                    if(!IsSolid(there) && VoidOf(there)==Void::outside && was>kSteps[4])++row->kinds[6];
                    else ++row->kinds[!grid->Inside(q.x,q.y,q.z) || !IsSolid(grid->At(q.x,q.y,q.z)) ? 2 : detail::FormOf(*grid,q,grid->At(q.x,q.y,q.z))<0 ? 3 : 4];
                }
            }
            Worst& worst=metAt<seenAt ? row->worstGhost : row->worstBare;
            if(off>worst.off) {
                worst.off=off;
                for(int k=0;k<3;++k)worst.at[k]=where[k];
                const V3 v=cell(p+way*0.02);
                const Int3 q{static_cast<std::int32_t>(std::floor(v.x)),static_cast<std::int32_t>(std::floor(v.y)),static_cast<std::int32_t>(std::floor(v.z))};
                worst.cell=grid->At(q.x,q.y,q.z);
                worst.form=grid->Inside(q.x,q.y,q.z) ? detail::FormOf(*grid,q,worst.cell) : -3;
                const V3 w=cell(p-way*0.02);
                const Int3 b{static_cast<std::int32_t>(std::floor(w.x)),static_cast<std::int32_t>(std::floor(w.y)),static_cast<std::int32_t>(std::floor(w.z))};
                worst.before=grid->At(b.x,b.y,b.z);worst.seen=grid->Inside(b.x,b.y,b.z) ? memory.seen[grid->Index(b.x,b.y,b.z)]+(memory.open.empty() ? 0 : memory.open[grid->Index(b.x,b.y,b.z)]*1000) : -1;
                if(!memory.form.empty() && grid->Inside(b.x,b.y,b.z))worst.seen+=1000000*(memory.form[grid->Index(b.x,b.y,b.z)]==-2 ? 2 : memory.form[grid->Index(b.x,b.y,b.z)]>=0 ? 1 : 0);
            }
        }
    }
    return true;
}
}  // namespace

int main(int count,char** argument) {
    _setmode(_fileno(stdin),_O_BINARY);
    const std::uint32_t seed=count>1 ? static_cast<std::uint32_t>(std::atoi(argument[1])) : 1;
    D3D_FEATURE_LEVEL level{};
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&g_device,&level,&g_context)) || !Surface::InitDevice(g_device.Get())) {
        std::puts("no device");
        return 1;
    }
    std::uint64_t frame=0;
    std::uint32_t length[3];
    while(Take(length,sizeof length)) {
        std::vector<unsigned char> bytes(length[0]),forms(length[1]);
        std::vector<std::int32_t> corners(std::size_t{length[2]}*9);
        if(!Take(bytes.data(),bytes.size()) || !Take(forms.data(),forms.size()) || !Take(corners.data(),corners.size()*4))return 1;
        Grid grid;
        Row r;
        if(!Decode(bytes.data(),bytes.size(),&grid) || (!forms.empty() && !Attach(&grid,DecodeForms(forms.data(),forms.size()))))std::puts("not a grid");
        else if(Look(grid,Mesh(corners),seed,&r)) {
            std::printf("ok %d %d %d",r.holes,r.eyes,r.lines);
            for(const int v:r.ghost)std::printf(" %d",v);
            for(const int v:r.bare)std::printf(" %d",v);
            for(const Worst* w:{&r.worstGhost,&r.worstBare})std::printf(" %.3f %.2f %.2f %.2f %d %d %d %d",w->off,w->at[0],w->at[1],w->at[2],w->form,static_cast<int>(w->cell),static_cast<int>(w->before),w->seen);
            for(const int v:r.kinds)std::printf(" %d",v);
            std::printf(" %.3f\n",static_cast<double>((std::max)({grid.cell.x,grid.cell.y,grid.cell.z}))/kUnit);
        }
        std::fflush(stdout);
        Surface::Retire(frame+=100);
    }
    return 0;
}
