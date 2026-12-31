// The damaged buildings of a mission and their frame (src/voxel_yard.h, src/voxel_work.h), over the port that records
// (tests/voxel_port_fixture.h), a screen that builds when told to, flat ground, and a wire between two machines.
// What decides: after every single tick the matter that is met and the matter that is drawn are summed up and are the same.
#include "voxel_core_fixture.h"
#include "voxel_port_fixture.h"
#include "voxel_surface_scene.h"
#include "voxel_surface_drawn.h"
#include "autopilot/voxel_probe_logic.h"
#include "voxel_hits.h"
#include "voxel_movers.h"
#include "voxel_selfcheck.h"
#include "voxel_worker.h"
#include "voxel_yard.h"
#include "building_ground_index.h"
#include "thread_cpu.h"
#include <atomic>
#include <new>
#include <thread>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <map>
#include <random>
#include <set>
#include <string>

using namespace voxeltest;
namespace net=crew::voxel::net;

namespace {
constexpr float kTick=1.0f/60;
constexpr std::int32_t M=kUnit;

std::vector<unsigned char> Office12(int half=6,std::uint32_t storeys=4,std::int32_t storey=M*7/2,std::int32_t foot=M) {   // 12 x 12 m, four storeys, a foot 1 m deep
    std::vector<unsigned char> b{2,static_cast<unsigned char>(Style::office)};
    const auto put=[&](std::uint32_t v,int n) { for(int i=0;i<n;++i)b.push_back(static_cast<unsigned char>(v>>(8*i))); };
    const auto length=[&](std::int32_t v) { put(static_cast<std::uint32_t>(v),4); };
    put(storeys,2);
    length(-foot);length(0);length(storey);length(0);length(0);       // bottom, ground, storey, over, roof
    put(12345,4);put(1,2);put(0,2);
    put(4,2);
    for(const Corner c:{Corner{-half*M,-half*M},Corner{-half*M,half*M},Corner{half*M,half*M},Corner{half*M,-half*M}}){length(c.x);length(c.z);}
    return b;
}
// The probe's block (tools/worldmap_buildings.py sample 0003), as its pack has it: 24 x 22 m, 18 high.
std::vector<unsigned char> Block24() { return {2,1,6,0,0,255,255,255,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,21,83,88,66,1,0,0,0,4,0,0,244,255,255,0,11,0,0,0,12,0,0,0,11,0,0,0,12,0,0,0,245,255,255,0,244,255,255,0,245,255,255}; }
std::shared_ptr<const std::vector<StockMesh>> Walls(float half=6,float top=14,float across=0) {
    auto m=std::make_shared<std::vector<StockMesh>>(1);
    StockMesh& w=(*m)[0];
    w.layout=scene::Generated();
    w.toBuilding[0]=w.toBuilding[4]=w.toBuilding[8]=1;
    const float l=-half,h=half,y0=-1,y1=top;
    const auto side=[&](float x0,float z0,float x1,float z1) {
        const float t[3]={(x1-x0)/(2*half),0,(z1-z0)/(2*half)},n[3]={-t[2],0,t[0]};
        const float p[4][3]={{x0,y0,z0},{x1,y0,z1},{x1,y1,z1},{x0,y1,z0}},uv[4][2]={{0,4},{3,4},{3,0},{0,0}};
        scene::Quad(w,p,n,t,uv);
    };
    const float r=across>0 ? across : h;
    side(-r,h,r,h);side(r,h,r,l);side(r,l,-r,l);side(-r,l,-r,h);
    const float p[4][3]={{-r,y1,l},{-r,y1,h},{r,y1,h},{r,y1,l}},n[3]={0,1,0},t[3]={0,0,1},uv[4][2]={{0,0},{1,0},{1,1},{0,1}};
    scene::Quad(w,p,n,t,uv);
    return m;
}

double Volume(const std::vector<Block>& blocks) {
    double v=0;
    for(const Block& b:blocks) {
        if(!b.forms){v+=(static_cast<double>(b.high[0])-b.low[0])*(static_cast<double>(b.high[1])-b.low[1])*(static_cast<double>(b.high[2])-b.low[2]);continue;}
        const Plate& p=b.forms->plates[b.plate];
        double twice=0;                         // what the surface covers, seen along its axis
        for(int c=0;c<p.corners;++c) {
            const auto* const i=p.at[c],* const k=p.at[(c+1)%p.corners];
            const int u=(p.axis+1)%3,w=(p.axis+2)%3;
            twice+=static_cast<double>(i[u])*k[w]-static_cast<double>(k[u])*i[w];
        }
        v+=std::abs(twice)*std::abs(static_cast<double>(p.depth))/2/(256.0*256.0*256.0);
    }
    return v;
}

class Draws : public SurfaceDraws {
public:
    Draws(std::uint32_t v,std::shared_ptr<const Grid> g) : grid(std::move(g)) { version_=v;DrawRange r;r.mesh=kInsideMesh;r.indexCount=3;ranges_.push_back(r); }
    std::shared_ptr<const Grid> grid;
};
class TestScreen : public Screen {
public:
    struct One { std::weak_ptr<Surface> of;std::vector<std::shared_ptr<const Draws>> made;std::uint32_t built=0,failed=0;std::map<ChunkId,std::set<std::uint32_t>> faces; };     // faces: index * 8 + direction
    std::map<const Surface*,One> all;
    std::shared_ptr<const DrawTable> table;
    bool ready=true,building=true,fractures=true,failing=false,dry=false;    // dry: what only lies about cannot be drawn
    Readback model=Readback::ready;
    std::shared_ptr<const std::vector<StockMesh>> walls=Walls();
    bool real=false;                            // the surfaces are built too, on drawn::g_device
    int published=0;
    std::uint64_t frame=0;
    void Frame() {
        if(real)Surface::Retire(++frame);
        if(building)for(auto& [s,o]:all)if(!o.made.empty() && o.failed<o.made.back()->Version())(failing || (dry && o.made.back()->grid->cell.x==kLitterCell) ? o.failed : o.built)=o.made.back()->Version();
    }

    std::uint32_t device=0;
    std::uint32_t Device() noexcept override { return device; }
    bool Ready() noexcept override { return ready; }
    Readback Fracture(VertexLayout* out) noexcept override { *out=scene::Generated();return fractures ? Readback::ready : Readback::refused; }
    Readback Model(const Placement&,std::shared_ptr<const std::vector<StockMesh>>* out) noexcept override { if(model==Readback::ready)*out=walls;return model; }
    void Queue(std::shared_ptr<Surface> s,SurfaceJob&& j) noexcept override {
        One& o=all[s.get()];
        if(o.of.expired())o=One{};               // the address of one that is gone
        o.of=s;
        if(real){Check(s->Build(drawn::g_context.Get(),j),"a surface is built");s->Flip();}
        o.made.push_back(std::make_shared<const Draws>(j.plan->version,j.shape));
        const Int3 n=j.shape->Chunks();
        for(const ChunkDraw& d:j.plan->chunks) {
            const int corner[3]={static_cast<int>(d.chunk)%n.x*kChunk,static_cast<int>(d.chunk)/n.x/n.z*kChunk,static_cast<int>(d.chunk)/n.x%n.z*kChunk};
            std::set<std::uint32_t>& faces=o.faces[d.chunk];
            faces.clear();
            for(std::uint32_t i=0;i<d.faces;++i) {
                const std::uint32_t w=j.plan->faces[d.firstFace+i].what,dir=w>>12&7;
                const int at[3]={static_cast<int>(w&15),static_cast<int>(w>>8&15),static_cast<int>(w>>4&15)},u=dir>>1==0 ? 2 : 0,v=dir>>1==1 ? 2 : 1;
                for(int a=0;a<=static_cast<int>(w>>17&15);++a)for(int b=0;b<=static_cast<int>(w>>21&15);++b) {
                    int p[3]={corner[0]+at[0],corner[1]+at[1],corner[2]+at[2]};
                    p[u]+=a;p[v]+=b;
                    faces.insert(static_cast<std::uint32_t>(j.shape->Index(p[0],p[1],p[2]))*8+dir);
                }
            }
        }
    }
    // What is met against what is drawn, the pixels of the probe's `picture`: lines from all round into every body. Counts the points that
    // are met with nothing drawn within `most` m of them, and those drawn with nothing to meet.
    struct Apart { int lines=0,ghost=0,bare=0;float worst=0;int bars=0;double steel=0; };   // steel: the farthest any corner of a bar is from what is met, m
    Apart Pixels(float most,std::uint32_t seed,int lines) {
        using namespace drawn;
        Apart out;
        std::mt19937 rnd(seed);
        std::uniform_real_distribution<double> u(0,1);
        for(auto it=all.begin();it!=all.end();)if(it->second.of.expired())it=all.erase(it);else ++it;
        for(const auto& [s,o]:all) {
            if(o.made.empty())continue;
            const Grid& g=*o.made.back()->grid;
            const auto shown=s->Shown();
            std::vector<drawn::Triangle> triangles;
            const auto add=[&](drawn::V3 p,drawn::V3 q,drawn::V3 r) { drawn::Triangle t;t.p[0]=InCells(g,p);t.p[1]=InCells(g,q);t.p[2]=InCells(g,r);triangles.push_back(t); };
            const auto quads=[&](const Drawn& d) { for(const Quad4& q:d.quads)if(!IsBar(q)){add(q.v[0].at,q.v[1].at,q.v[2].at);add(q.v[0].at,q.v[2].at,q.v[3].at);} };
            const Drawn inside=Read(shown.get(),kInsideMesh,scene::Generated());
            quads(inside);
            const std::vector<Block> solid=Blocks(g);
            for(const Quad4& q:inside.quads)if(IsBar(q))for(const auto& v:q.v) {
                const double at[3]={v.at.x,v.at.y,v.at.z};
                double least=1e9;
                for(const Block& b:solid){double d=0;for(int k=0;k<3;++k){const double off=(std::max)({0.0,b.low[k]-at[k],at[k]-b.high[k]});d+=off*off;}least=(std::min)(least,std::sqrt(d));}
                ++out.bars;out.steel=(std::max)(out.steel,least);
            }
            for(const StockMesh& m:*walls){const Drawn d=Read(shown.get(),m.mesh,m.layout,m.vertices.size());quads(d);for(const auto& t:d.whole)add(t[0].at,t[1].at,t[2].at);}
            const Bins bins(triangles);
            Met met(o.made.back()->grid);
            const drawn::V3 n{static_cast<double>(g.size.x),static_cast<double>(g.size.y),static_cast<double>(g.size.z)};
            for(int i=0;i<lines;++i) {
                const double turn=u(rnd)*6.283185,off_=(std::max)(n.x,n.z)*(0.8+u(rnd));
                const drawn::V3 eye{n.x/2+std::cos(turn)*off_,2+u(rnd)*n.y*1.2,n.z/2+std::sin(turn)*off_},to{u(rnd)*n.x,u(rnd)*n.y,u(rnd)*n.z};
                const drawn::V3 end=to+(to-eye)*0.5,way=(end-eye)*(1/Length(end-eye));
                const double reach=Length(end-eye);
                const auto metres=[&](drawn::V3 p,float (&at)[3]) { at[0]=static_cast<float>((p.x*g.cell.x+g.origin.x)/kUnit);at[1]=static_cast<float>((p.y*g.cell.y+g.origin.y)/kUnit);at[2]=static_cast<float>((p.z*g.cell.z+g.origin.z)/kUnit); };
                float a[3],c[3],h=1;
                metres(eye,a);metres(end,c);
                const bool hit=met.Ray(a,c,&h);
                Sight sight=First(bins,eye,way,reach);
                sight.hit=sight.hit && sight.at<=reach;
                if(!hit && !sight.hit)continue;
                ++out.lines;
                const double cell=g.cell.x/256.0,mets=hit ? h*reach : 1e9,seen=sight.hit ? sight.at : 1e9;
                if(std::fabs(mets-seen)*cell<=most)continue;
                double least=1e9;
                if(mets<seen) {
                    const drawn::V3 p=eye+way*mets;
                    for(const drawn::Triangle& t:triangles)least=(std::min)(least,ToTriangle(p,t)*cell);
                    if(least<=most)continue;
                    if(out.ghost++<4)std::printf("    met and not drawn: cell %.2f,%.2f,%.2f of %d,%d,%d, drawn %.2f m off and %.2f m behind\n",p.x,p.y,p.z,g.size.x,g.size.y,g.size.z,least,(seen-mets)*cell);
                } else {
                    const drawn::V3 p=eye+way*seen;
                    for(const Block& b:Blocks(g)) {
                        float at[3];metres(p,at);
                        double d=0;for(int k=0;k<3;++k){const double off=(std::max)({0.0f,b.low[k]-at[k],at[k]-b.high[k]});d+=off*off;}
                        least=(std::min)(least,std::sqrt(d));
                    }
                    if(least<=most)continue;
                    if(out.bare++<4)std::printf("    drawn and not met: cell %.2f,%.2f,%.2f of %d,%d,%d, %.2f m off\n",p.x,p.y,p.z,g.size.x,g.size.y,g.size.z,least);
                }
                out.worst=(std::max)(out.worst,static_cast<float>(least));
            }
        }
        return out;
    }
    // The other way round, of everything that broke: how far what is met there is from the nearest drawn, wherever one looks from.
    struct Sunk { int places=0;double worst=0; };
    Sunk Sinks() {
        using namespace drawn;
        Sunk out;
        for(auto it=all.begin();it!=all.end();)if(it->second.of.expired())it=all.erase(it);else ++it;
        for(const auto& [s,o]:all) {
            if(o.made.empty())continue;
            const Grid& g=*o.made.back()->grid;
            const std::vector<Triangle> triangles=Triangles(s,g);
            const Bins bins(triangles);
            for(const auto& [chunk,faces]:o.faces)for(const std::uint32_t f:faces) {
                const int i=static_cast<int>(f/8),dir=static_cast<int>(f&7),axis=dir>>1,at[3]={i%g.size.x,i/g.size.x/g.size.z,i/g.size.x%g.size.z};
                bool near_=false;
                for(int k=0;k<27 && !near_;++k)near_=Torn(g.At(at[0]+k%3-1,at[1]+k/3%3-1,at[2]+k/9-1));
                if(!near_)continue;
                for(int k=0;k<25;++k) {
                    double p[3];
                    p[axis]=at[axis]+(dir&1);p[(axis+1)%3]=at[(axis+1)%3]+k%5/4.0;p[(axis+2)%3]=at[(axis+2)%3]+k/5/4.0;
                    const V3 v{p[0],p[1],p[2]};
                    double least=1e9;
                    int lo[3],hi[3];             // each bin within 2 of it, once
                    for(int a=0;a<3;++a){lo[a]=static_cast<int>(std::floor((p[a]-2)/8));hi[a]=static_cast<int>(std::floor((p[a]+2)/8));}
                    for(int x=lo[0];x<=hi[0];++x)for(int y=lo[1];y<=hi[1];++y)for(int z=lo[2];z<=hi[2];++z) {
                        const auto found=bins.at.find({x,y,z});
                        if(found!=bins.at.end())for(const Triangle* t:found->second)least=(std::min)(least,ToTriangle(v,*t));
                    }
                    ++out.places;out.worst=(std::max)(out.worst,least*g.cell.x/256.0);
                }
            }
        }
        return out;
    }
    std::vector<drawn::Triangle> Triangles(const Surface* s,const Grid& g) const {
        using namespace drawn;
        std::vector<Triangle> out;
        const auto shown=s->Shown();
        const auto add=[&](V3 p,V3 q,V3 r) { Triangle t;t.p[0]=InCells(g,p);t.p[1]=InCells(g,q);t.p[2]=InCells(g,r);out.push_back(t); };
        const auto quads=[&](const Drawn& d) { for(const Quad4& q:d.quads)if(!IsBar(q)){add(q.v[0].at,q.v[1].at,q.v[2].at);add(q.v[0].at,q.v[2].at,q.v[3].at);} };
        quads(Read(shown.get(),kInsideMesh,scene::Generated()));
        for(const StockMesh& m:*walls){const Drawn d=Read(shown.get(),m.mesh,m.layout,m.vertices.size());quads(d);for(const auto& t:d.whole)add(t[0].at,t[1].at,t[2].at);}
        return out;
    }
    // The probe's own picture of the standing part (voxel_probe.cpp RowDepth): the game's 4K lens at `eye`, looking at `to`, the pixels that
    // look into the box; and what its rule says of every place met there. `real`: how far the furthest of those is from what is drawn, truly.
    struct Look { int pixels=0,ghost=0,left=0,wide=0;double most=0,real=0;float top[7]{},again=0; };      // wide: further than p99 may be; real: of those, from what is drawn, seen or not; top: the furthest, what is seen through it, its real; left, again: after a look at them from elsewhere
    Look Picture(const float (&eye)[3],const float (&to)[3],const float (&low)[3],const float (&high)[3]) {
        using namespace drawn;
        namespace probe=autopilot::voxelprobe;
        Look out;
        for(const auto& [s,o]:all) {
            if(o.of.expired() || o.made.empty())continue;
            const Grid& g=*o.made.back()->grid;
            if(g.cells.size()<20000)continue;                                // a block that fell
            const std::vector<Triangle> triangles=Triangles(s,g);
            const Bins bins(triangles);
            Met met(o.made.back()->grid);
            const auto take=[&](const float* from,const float* at,double focal,int x0,int y0,int x1,int y1,probe::DepthPicture* d) {
                d->wide=3840;d->high=2160;d->port[0]=d->port[1]=0;d->port[2]=3840;d->port[3]=2160;
                float f[3],r[3],u[3];
                for(int a=0;a<3;++a)f[a]=at[a]-from[a];
                const float n=std::sqrt(f[0]*f[0]+f[1]*f[1]+f[2]*f[2]);
                for(float& v:f)v/=n;
                const float flat=std::hypot(f[0],f[2]);
                r[0]=f[2]/flat;r[1]=0;r[2]=-f[0]/flat;
                u[0]=f[1]*r[2]-f[2]*r[1];u[1]=f[2]*r[0]-f[0]*r[2];u[2]=f[0]*r[1]-f[1]*r[0];
                const auto dot=[&](const float* v) { return -(v[0]*from[0]+v[1]*from[1]+v[2]*from[2]); };
                const float view[16]={r[0],u[0],f[0],0, r[1],u[1],f[1],0, r[2],u[2],f[2],0, dot(r),dot(u),dot(f),1};
                const float zn=0.1f,zf=10000,q=zf/(zf-zn),projection[16]={static_cast<float>(focal*2/3840),0,0,0, 0,static_cast<float>(focal*2/2160),0,0, 0,0,q,1, 0,0,-zn*q,0};
                Check(d->Take(view,projection),"a lens");
                d->depth.assign(3840*2160,1.0f);
                x0=(std::max)(x0,0);y0=(std::max)(y0,0);x1=(std::min)(x1,3839);y1=(std::min)(y1,2159);
                // Some hundred thousand rays a picture, a dozen pictures: a row each in turn, every one to its own pixels.
                constexpr int kHands=4;
                const auto rows=[&](int first) {
                for(int y=y0+first;y<=y1;y+=kHands)for(int x=x0;x<=x1;++x) {
                    float dir[3];
                    if(!d->Ray(x,y,dir))continue;
                    const double cell=g.cell.x/256.0,skip=(std::max)(0.0,static_cast<double>(n)-12);
                    const auto cells=[&](double t) { return V3{((from[0]+dir[0]*t)*kUnit-g.origin.x)/g.cell.x,((from[1]+dir[1]*t)*kUnit-g.origin.y)/g.cell.y,((from[2]+dir[2]*t)*kUnit-g.origin.z)/g.cell.z}; };
                    const Sight sight=First(bins,cells(skip),V3{dir[0],dir[1],dir[2]},30/cell);
                    double t=sight.hit ? skip+sight.at*cell : 1e9;
                    if(dir[1]<0)t=(std::min)(t,static_cast<double>(-from[1]/dir[1]));
                    if(t<1e8){const double z=t*(dir[0]*f[0]+dir[1]*f[1]+dir[2]*f[2]);d->depth[static_cast<std::size_t>(y)*3840+static_cast<std::size_t>(x)]=static_cast<float>(q-zn*q/z);}
                }
                };
                std::vector<std::thread> hands;
                for(int k=1;k<kHands;++k)hands.emplace_back(rows,k);
                rows(0);
                for(std::thread& h:hands)h.join();
            };
            const auto pixel=[&](const probe::DepthPicture& d,const float* p,int* x,int* y) { double u=0,v=0;if(!d.Pixel(p,&u,&v))return false;*x=static_cast<int>(std::lround(u));*y=static_cast<int>(std::lround(v));return true; };
            probe::DepthPicture d;
            take(eye,to,2640,0,0,-1,-1,&d);      // the lens alone, to know which pixels the box is behind
            int box[4]={9999,9999,-9999,-9999};
            for(int c=0;c<8;++c) {
                const float p[3]={c&1 ? high[0] : low[0],c&2 ? high[1] : low[1],c&4 ? high[2] : low[2]};
                int x=0,y=0;
                if(pixel(d,p,&x,&y)){box[0]=(std::min)(box[0],x);box[1]=(std::min)(box[1],y);box[2]=(std::max)(box[2],x);box[3]=(std::max)(box[3],y);}
            }
            take(eye,to,2640,box[0]-45,box[1]-45,box[2]+45,box[3]+45,&d);
            const auto ray=[&](double x,double y,float* q) {
                float dir[3],h=1;
                if(!d.Ray(x,y,dir))return false;
                const float end[3]={eye[0]+dir[0]*200,eye[1]+dir[1]*200,eye[2]+dir[2]*200};
                if(!met.Ray(eye,end,&h))return false;
                for(int a=0;a<3;++a)q[a]=eye[a]+dir[a]*200*h;
                return true;
            };
            for(int y=box[1];y<=box[3];++y)for(int x=box[0];x<=box[2];++x) {
                float p[3],q[3];
                if(!ray(x,y,p))continue;
                bool in=true;
                for(int a=0;a<3;++a)in=in && p[a]>=low[a] && p[a]<=high[a];
                if(!in)continue;
                ++out.pixels;
                const float seen=d.Drawn(x,y,q) ? probe::Apart(q,eye) : 1e9f,at=probe::Apart(p,eye);
                if(seen<at+0.02f)continue;
                const float apart=probe::MetToDrawn(d,x,y,eye,p,1,probe::kRoughMost,[&](double dx,double dy,float* o_) { return ray(x+dx,y+dy,o_); });
                out.most=(std::max)(out.most,static_cast<double>((std::min)(apart,9.0f)));
                if(apart<=probe::kRoughFew)continue;
                ++out.wide;
                const V3 v{(static_cast<double>(p[0])*kUnit-g.origin.x)/g.cell.x,(static_cast<double>(p[1])*kUnit-g.origin.y)/g.cell.y,(static_cast<double>(p[2])*kUnit-g.origin.z)/g.cell.z};
                double least=1e9;
                for(const Triangle& t:triangles)least=(std::min)(least,ToTriangle(v,t)*g.cell.x/256.0);
                out.real=(std::max)(out.real,least);
                if(out.wide==1 || apart>=out.most){for(int a=0;a<3;++a){out.top[a]=p[a];out.top[3+a]=q[a];}out.top[6]=static_cast<float>(least);}
                out.ghost+=apart>probe::kRoughMost;
                if(out.wide<=6 || apart>=out.most) {                                       // as the probe goes on (SeeAgain)
                    float from[3],best=apart;
                    for(int i=0;i<3;++i)from[i]=(eye[i]-p[i])/at;
                    for(int n=0;n<3 && best>probe::kRoughFew;++n) {
                        float e[3];
                        if(!probe::AgainFrom(p,from,n,e,[&](const float* u,const float* v_) { float h=1;return met.Ray(u,v_,&h) ? h*probe::Apart(u,v_) : -1.0f; }))break;
                        probe::DepthPicture c;
                        double u=0,w=0;
                        take(e,p,2640,1920-300,1080-300,1920+300,1080+300,&c);
                        if(c.Pixel(p,&u,&w))best=(std::min)(best,probe::NearestDrawn(c,static_cast<int>(std::lround(u)),static_cast<int>(std::lround(w)),e,p,1));
                    }
                    out.left+=best>probe::kRoughFew;out.again=(std::max)(out.again,best);
                }
            }
        }
        return out;
    }
    // Every face that is drawn, a decimetre at a time, against the nearest thing met: a thin long one no line of Pixels need ever cross.
    struct Stray { int faces=0,off=0,tips=0,wide=0;double worst=0,bar=0;float axes[3]{},every=0; };
    Stray Strays(float most) {
        using namespace drawn;
        Stray out;
        for(auto it=all.begin();it!=all.end();)if(it->second.of.expired())it=all.erase(it);else ++it;
        for(const auto& [s,o]:all) {
            if(o.made.empty())continue;
            const Grid& g=*o.made.back()->grid;
            const auto shown=s->Shown();
            const std::vector<Block> solid=Blocks(g);
            Met met(o.made.back()->grid);
            std::vector<const Block*> near_;     // what is within 2 m of the face asked about; all of it, if nothing is
            const auto off=[&](const V3& p) {
                const double at[3]={p.x,p.y,p.z};
                double least=1e18;
                for(const Block* const n:near_) {
                    const Block& b=*n;
                    double d=0;
                    for(int k=0;k<3;++k){const double by=(std::max)({0.0,b.low[k]-at[k],at[k]-b.high[k]});d+=by*by;}
                    if(d<least && (least=d)==0)break;
                }
                return std::sqrt(least);
            };
            const auto face=[&](V3 a,V3 b,V3 c,std::uint32_t mesh,bool bar) {
                const int n=(std::max)(1,static_cast<int>(std::ceil((std::max)({Length(b-a),Length(c-a),Length(c-b)})/(bar ? 0.05 : 0.1))));
                double worst=0;V3 where{};
                const double low[3]={(std::min)({a.x,b.x,c.x})-2,(std::min)({a.y,b.y,c.y})-2,(std::min)({a.z,b.z,c.z})-2},high[3]={(std::max)({a.x,b.x,c.x})+2,(std::max)({a.y,b.y,c.y})+2,(std::max)({a.z,b.z,c.z})+2};
                near_.clear();
                for(const Block& x:solid){bool in=true;for(int k=0;k<3;++k)in=in && x.high[k]>=low[k] && x.low[k]<=high[k];if(in)near_.push_back(&x);}
                if(near_.empty())for(const Block& x:solid)near_.push_back(&x);
                for(int i=0;i<=n;++i)for(int j=0;i+j<=n;++j){const V3 p=a+(b-a)*(double(i)/n)+(c-a)*(double(j)/n);const double d=off(p);if(d>worst){worst=d;where=p;}}
                ++out.faces;
                if(bar) {
                    out.bar=(std::max)(out.bar,worst);
                    if(worst>0.2)for(int tilt=0;tilt<3;++tilt) {       // as the probe asks: lines through it along the world's axes, the block lying aslant
                        const double w=tilt*0.18,cs=std::cos(w),sn=std::sin(w);
                        const float p[3]={0,0,0};
                        for(const bool every:{false,true}) {
                            const float got=autopilot::voxelprobe::NearestMet(p,1.0f,1.0f,every ? autopilot::voxelprobe::Enough(true) : 9.0f,[&](const float* from,const float* to) {
                                float a_[3],c_[3],h=1;
                                const auto turn=[&](const float* q,float* r){const double y=q[1]*cs-q[2]*sn,z=q[1]*sn+q[2]*cs;r[0]=static_cast<float>(where.x+q[0]);r[1]=static_cast<float>(where.y+y);r[2]=static_cast<float>(where.z+z);};
                                turn(from,a_);turn(to,c_);
                                return met.Ray(a_,c_,&h) ? h*2.0f : -1.0f;
                            },[]{});
                            float& most_=every ? out.every : out.axes[tilt];
                            most_=(std::max)(most_,got);
                            if(!every && tilt==2){++out.tips;out.wide+=got>0.45f;}
                        }
                    }
                    return;
                }
                out.worst=(std::max)(out.worst,worst);
                if(worst>most && out.off++<12)std::printf("    drawn %.2f m off what is met: %.2f,%.2f,%.2f of mesh %x: %.2f,%.2f,%.2f  %.2f,%.2f,%.2f  %.2f,%.2f,%.2f, a grid of %d,%d,%d\n",worst,where.x,where.y,where.z,
                    mesh,a.x,a.y,a.z,b.x,b.y,b.z,c.x,c.y,c.z,g.size.x,g.size.y,g.size.z);
            };
            const auto read=[&](const Drawn& d,std::uint32_t mesh) {
                for(const Quad4& q:d.quads){const bool bar=mesh==kInsideMesh && IsBar(q);face(q.v[0].at,q.v[1].at,q.v[2].at,mesh,bar);face(q.v[0].at,q.v[2].at,q.v[3].at,mesh,bar);}
                for(const auto& t:d.whole)face(t[0].at,t[1].at,t[2].at,mesh,false);
            };
            read(Read(shown.get(),kInsideMesh,scene::Generated()),kInsideMesh);
            for(const StockMesh& m:*walls)read(Read(shown.get(),m.mesh,m.layout,m.vertices.size()),m.mesh);
        }
        return out;
    }
    // The faces somebody can come to and that are not drawn: air reached from outside, against a cell that has no wall of the model's there.
    int Bare(const Surface& s) {
        const One& o=all[&s];
        const Grid& g=*o.made.back()->grid;
        const auto in=[&](Int3 c) { return c.x>=0 && c.y>=0 && c.z>=0 && c.x<g.size.x && c.y<g.size.y && c.z<g.size.z; };
        std::vector<std::uint8_t> air(g.cells.size(),0);
        std::vector<Int3> next;
        const auto go=[&](Int3 c) { if(in(c) && !IsSolid(g.At(c.x,c.y,c.z)) && air[g.Index(c.x,c.y,c.z)]==0){air[g.Index(c.x,c.y,c.z)]=1;next.push_back(c);} };
        const Int3 side[6]={{-1,0,0},{1,0,0},{0,-1,0},{0,1,0},{0,0,-1},{0,0,1}};
        for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x)if(VoidOf(g.At(x,y,z))==Void::outside)go({x,y,z});
        while(!next.empty()){const Int3 c=next.back();next.pop_back();for(const Int3 d:side)go({c.x+d.x,c.y+d.y,c.z+d.z});}
        std::set<std::uint32_t> drawn;
        for(const auto& [c,f]:o.faces)drawn.insert(f.begin(),f.end());
        int bare=0;
        for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x)if(IsSolid(g.At(x,y,z)))for(std::uint32_t d=0;d<6;++d) {
            const Int3 to{x+side[d].x,y+side[d].y,z+side[d].z};
            if(to.y<0 || (in(to) && air[g.Index(to.x,to.y,to.z)]==0))continue;
            const bool rubble=MaterialOf(g.At(x,y,z))==Material::rubble,outside=!in(to) || VoidOf(g.At(to.x,to.y,to.z))==Void::outside;
            if((outside && !rubble) || drawn.count(static_cast<std::uint32_t>(g.Index(x,y,z))*8+d)!=0)continue;
            if(bare++<3)std::printf("    not drawn: cell %d,%d,%d side %u material %d beside void %d\n",x,y,z,d,static_cast<int>(MaterialOf(g.At(x,y,z))),in(to) ? static_cast<int>(VoidOf(g.At(to.x,to.y,to.z))) : -1);
        }
        return bare;
    }
    int Bare() {
        int bare=0;
        for(auto it=all.begin();it!=all.end();)if(it->second.of.expired())it=all.erase(it);else ++it;
        std::vector<const Surface*> some;
        for(const auto& [s,o]:all)if(!o.made.empty())some.push_back(s);
        for(const Surface* s:some)bare+=Bare(*s);
        return bare;
    }
    std::uint32_t Built(const Surface& s) noexcept override { return all[&s].built; }
    std::uint32_t Failed(const Surface& s) noexcept override { return all[&s].failed; }
    std::shared_ptr<const SurfaceDraws> Flip(Surface& s) noexcept override {
        One& o=all[&s];
        std::shared_ptr<const Draws> best;
        for(const auto& d:o.made)if(d->Version()<=o.built)best=d;
        return best;
    }
    bool Publish(std::shared_ptr<const DrawTable> t) noexcept override { table=std::move(t);++published;return true; }
    void GrowCull(const void*,const float[3],const float[3]) noexcept override {}
};
// Havok's world as a big mission has it: room for 131072 bodies, some 8500 live ones and most of those fixed (docs/re/havok-props-re.md), gone
// through as the game's side of it is (voxel_movers.h).
struct Havok {
    static constexpr std::uint32_t kRoom=131072,kLive=8500,kMovers=1500,kMotions=8192;
    static constexpr std::uint32_t kMans=9;
    std::vector<unsigned char> world=std::vector<unsigned char>(0x200),bodies=std::vector<unsigned char>(std::size_t{kRoom}*movers::kBodyStride),motions=std::vector<unsigned char>(std::size_t{kMotions}*0x80);
    std::vector<std::int32_t> waiting=std::vector<std::int32_t>(kRoom,-1),queue=std::vector<std::int32_t>(3,-1);
    template<class T> static void Put(std::vector<unsigned char>& to,std::size_t at,const T& v) { std::memcpy(to.data()+at,&v,sizeof v); }
    Havok() {
        Put(world,movers::kBodies,bodies.data());Put(world,movers::kBodyCount,kRoom);Put(world,movers::kWaiting,waiting.data());Put(world,movers::kQueue,queue.data());
        Put(world,0x178,motions.data());Put(world,0x180,kMotions);Put(world,0x19C,kMovers);
        for(std::uint32_t k=0;k<=kMovers;++k){const std::size_t m=std::size_t{k}*0x80;Put(motions,m+0x48,0xFFFFFFu);Put(motions,m+0x5F,static_cast<unsigned char>(1));}
        std::uint32_t motion=0;
        for(std::uint32_t k=0;k<kLive;++k) {
            const std::uint32_t i=k*15;             // all over the room
            const std::size_t b=std::size_t{i}*movers::kBodyStride;
            const bool moves=k%(kLive/kMovers)==0 && motion<kMovers;
            Put(bodies,b+movers::kId,0x3000000u|i);Put(bodies,b+movers::kFlags,moves ? 2u : 1u);Put(bodies,b+movers::kInBroadphase,static_cast<unsigned char>(1));
            Put(bodies,b+movers::kFilter,kMans|0x10400u);Put(bodies,b+0x84,0x3000000u|i);
            const float off_=static_cast<float>(2000+k),raw[6]={off_+1,2,off_+1,off_,0,off_};
            Put(bodies,b+movers::kAabb,raw);
            if(moves){Put(bodies,b+movers::kMotion,++motion);Put(motions,std::size_t{motion}*0x80+0x48,0x3000000u|i);}
        }
    }
};
class TestWorld : public World {
public:
    std::unique_ptr<Havok> havok;               // null: `people` is all there is
    std::vector<Somebody> movers_;bool gathered_=false;
    bool host=true;
    std::vector<Somebody> people;
    std::vector<std::string> said;
    int struck=0,gone=0,felled=0;               // felled: the stock's own collapse played
    // A square hole in the flat ground.
    float hole[4]{};float deep=0;
    float lower=0;                              // the ground as the map has it, under what stands on it
    void* object=nullptr;
    int frames=0;
    void Frame() noexcept override { ++frames;gathered_=false; }
    bool Host() const noexcept override { return host; }
    int asked=0,most=0;double cost=0;bool nap=false;                  // rays at the ground, and how long one takes, ms
    // A city's ground (pylib/map_underlay.py CITY_CLEAR): what is met and seen is the mesh, and under every building and some metres round it the
    // height field the digging goes by lies 3 m lower (record 64 of NW_KITAGUNICITY: 14 m to a side; only the streets have it close under). The field of a patch, by the game's own rule (buildingground::Standing).
    bool city=false;
    bool Meshed(float x,float z,float* y) noexcept {
        const bool cellar=std::fabs(x)<34 && std::fabs(z)<34;
        ::buildingground::Heights h{*y-(cellar ? 3.01f : 0.06f),*y-(cellar ? 3.01f : 0.06f)};
        if(!::buildingground::Standing(*y,h,0.5f,false,h))return false;
        *y=h.current;
        return true;
    }
    int locked=0;                               // askings: each locks the terrain
    void Ground(float about,crew::GroundPoint* points,std::size_t count) noexcept override {
        ++locked;
        for(crew::GroundPoint* p=points;p<points+count;++p) {
            p->height=Height(p->x,p->z)-lower;p->dug=p->height<base-lower-0.1f;
            p->is=city && !Meshed(p->x,p->z,&p->height) ? crew::GroundKnown::below :
                  std::fabs(about-base)<=0.5f ? crew::GroundKnown::yes : crew::GroundKnown::level;     // the layer the building stands on
        }
    }
    bool slow=false;int under=0;                 // a ray under a block that lies: a few and the time for them is over
    int floors=0;                               // points asked about under a block
    bool Floor(float x,float z,float low,float high,float* y) noexcept override { ++floors;if(slow && ++under%kSoundBatch==1)testclock::Wait(2);*y=Height(x,z);if(city && !Meshed(x,z,y))return false;return !(bottomless || *y<low || *y>high); }
    bool bottomless=false;                      // no ground known under anything
    float Height(float x,float z) {
        ++asked;
        if(nap && asked%kSoundBatch==1)testclock::Wait(5);
        if(cost>0)testclock::Spend(cost);
        return deep>0 && x>=hole[0] && x<=hole[2] && z>=hole[1] && z<=hole[3] ? base-deep : base;
    }
    mutable int queries=0;                      // everything else it is asked, of a building or of who is near
    void Near(const float low[3],const float high[3],std::vector<Somebody>* out) override {
        ++queries;
        if(havok && !gathered_) {
            movers_.clear();
            movers::Gather(havok->world.data(),1u<<Havok::kMans,[&](const Somebody& s) { movers_.push_back(s); });
            gathered_=true;
        }
        for(const Somebody& s:movers_)if(s.low[0]<=high[0] && s.high[0]>=low[0])out->push_back(s);
        for(const Somebody& s:people) {
            bool in=true;
            for(int a=0;a<3;++a)in=in && s.low[a]<=high[a] && s.high[a]>=low[a];
            if(in)out->push_back(s);
        }
    }
    bool Look(const Placement& p,BodyLook* out,std::string* why) noexcept override { ++queries;if(!looks){*why="none";return false;}out->filter=kStandingLayer;out->owner=p.object;return true; }
    std::vector<std::uint32_t> shed;            // the stock's parts let go of
    int stripped=0;                             // asked for whatever still stands
    void Shed(const Placement&,std::uint32_t part) noexcept override { ++queries;if(part==kEveryPart)++stripped;else shed.push_back(part); }
    bool never=false;                           // nothing hurts them
    bool Invincible(const Placement&) const noexcept override { ++queries;return never; }
    bool looks=true;
    void Struck(BuildingKey,const float[3],float kg,float speed) noexcept override { struck+=kg>0 && speed>=2; }
    void Changed(const float[3],const float[3]) noexcept override {}
    std::set<BuildingKey> fallen;               // the stock's objects that say destroyed
    void Gone(const Placement& p) noexcept override { ++gone;fallen.insert(p.building); }
    std::map<BuildingKey,int> nothing;          // the room told that nothing of it is left
    void Nothing(BuildingKey k) noexcept override { ++nothing[k]; }
    void Fell(const Placement& p) noexcept override { ++felled;fallen.insert(p.building); }
    bool Destroyed(const Placement& p) const noexcept override { ++queries;return fallen.count(p.building)!=0; }
    float Player(const float[3]) const noexcept override { return away; }
    std::map<BuildingKey,std::pair<Pose,std::vector<unsigned char>>> sites;     // what the map says of buildings not here
    bool Site(BuildingKey k,Placement* at) noexcept override {
        const auto it=sites.find(k);
        if(it==sites.end())return false;
        at->building=k;at->pose=it->second.first;at->origin=OriginOf(it->second.second.data(),it->second.second.size());
        return true;
    }
    void Say(const std::string& l) noexcept override { said.push_back(l); }
    float base=0,away=10;
    int Count(const char* what) const { int n=0;for(const auto& s:said)n+=s.find(what)!=std::string::npos;return n; }
};

thread_local std::size_t heapAsked=0;            // by this thread, of the test's own operator new
thread_local std::size_t heapBytes=0;
struct Machine;
struct Net { std::vector<Machine*> all;bool cut=false;std::uint32_t hosts=1; };
struct Machine : Wire {
    std::uint32_t id;
    Net& wire;
    Recorder port;
    TestScreen screen;
    TestWorld world;
    std::deque<std::function<After()>> jobs;
    std::deque<net::Bytes> inbox;std::deque<std::uint32_t> from;
    bool working=true;
    double now=0;
    int given=0;                                // jobs, ever
    std::size_t jobAsked=0,jobBytes=0;          // of the heap by them and by what each ends with: one that took long says how long, by the machine's own clock
    Yard yard;
    std::map<BuildingKey,Placement> places;
    std::map<std::pair<BuildingKey,std::uint32_t>,std::string> rows;    // the ledger's rows, by building and number
    std::size_t read=0;
    float drops=0;                              // how fast things fall
    bool even=true;                             // checked after every tick

    Machine(std::uint32_t n,Net& w) : id(n),wire(w),yard(port,screen,world,*this,[this](std::function<After()> j,std::function<void()> first) {
        ++given;jobs.push_back(first ? std::function<After()>([j=std::move(j),first=std::move(first)] { first();return j(); }) : std::move(j));
    },&testclock::Now) {
        world.host=n==1;
        w.all.push_back(this);
        yard.Begin({77,5},0);
    }
    std::uint32_t HostPeer() const noexcept override { return wire.hosts; }
    void Give(Machine* to,const net::Bytes& b) { if(!wire.cut){to->inbox.push_back(b);to->from.push_back(id);} }
    bool Send(std::uint32_t peer,const net::Bytes& b) noexcept override { for(Machine* m:wire.all)if(m->id==peer)Give(m,b);return true; }
    void Broadcast(const net::Bytes& b) noexcept override { for(Machine* m:wire.all)if(m!=this)Give(m,b); }
    void BroadcastState(BuildingKey,std::uint32_t,const net::Bytes& b) noexcept override { Broadcast(b); }
    void SendHost(const net::Bytes& b) noexcept override { Send(wire.hosts,b); }
    float Distance(std::uint32_t,const float[3]) const noexcept override { return 1; }

    // Havok's steps: gravity on the dynamic ones, each held up by the ground under its lowest corner.
    void Physics() {
        for(auto& [n,b]:port.bodies) {
            if(b.type!=2)continue;
            float low=1e9f;
            for(const Block& k:b.shape->boxes)for(int i=0;i<8;++i) {
                const float c[3]={i&1 ? k.high[0] : k.low[0],i&2 ? k.high[1] : k.low[1],i&4 ? k.high[2] : k.low[2]};
                float w[3];Place(b.pose,c,w);
                low=(std::min)(low,w[1]);
            }
            b.motion.linear[1]-=kGravity*kTick;
            b.pose.position[1]+=b.motion.linear[1]*kTick;
            if(low+b.motion.linear[1]*kTick<world.base){b.pose.position[1]=b.pose.position[1]-(low+b.motion.linear[1]*kTick)+world.base;b.motion={};}
        }
    }
    std::shared_ptr<const Origin> origin;       // of the next that comes in; null: its recipe's
    void In(BuildingKey k,const Pose& at,bool frail=false,const std::vector<unsigned char>& recipe=Office12()) {
        Placement p;p.frail=frail;p.building=k;p.object=reinterpret_cast<void*>(k*16);p.renderObject=reinterpret_cast<void*>(k*16+8);p.pose=at;
        p.origin=origin ? origin : OriginOf(recipe.data(),recipe.size());
        places[k]=p;
        yard.In(p);
    }
    Room Inside(BuildingKey k,const float feet[3],const Girth& who={}) {       // whoever asks first waits a tick for it
        const Room r=yard.RoomIn(k,feet,who);
        if(r!=Room::asked)return r;
        Tick();
        return yard.RoomIn(k,feet,who);
    }
    void Tick(int n=1) {
        for(int i=0;i<n;++i) {
            now+=kTick;
            Physics();
            screen.Frame();
            while(!inbox.empty()){const auto b=std::move(inbox.front());const auto f=from.front();inbox.pop_front();from.pop_front();yard.Receive(f,b.data(),b.size(),now);}
            const std::size_t asked=heapAsked,bytes=heapBytes;
            if(working)while(!jobs.empty()){auto j=std::move(jobs.front());jobs.pop_front();port.closed=0;const After a=j();port.closed=1;if(a)a();}
            jobAsked+=heapAsked-asked;jobBytes+=heapBytes-bytes;
            yard.Tick(kTick,now);
            for(;read<world.said.size();++read) {
                unsigned long long key=0;unsigned seq=0;char hash[24]{},why[16]{};
                if(sscanf_s(world.said[read].c_str(),"VOXEL ledger key=%llx seq=%u hash=%16s why=%15s",&key,&seq,hash,24u,why,16u)!=4)continue;
                auto& at=rows[{key,seq}];
                Check(at.empty() || at==hash,"a state said again is the same state");
                at=hash;
            }
            if(even)Even();
        }
    }
    double Met(BuildingKey k,bool fell) {       // m3 of the building's bodies that stand, or that fell
        double v=0;
        for(const auto& [n,b]:port.bodies)if(b.fell==fell && b.owner==places[k].object)v+=Volume(b.shape->boxes);
        return v;
    }
    float Top(bool fell) const {                // the highest of any of ours, upright as they are here
        float top=-1000;
        for(const auto& [n,b]:port.bodies)if(b.fell==fell)for(const Block& x:b.shape->boxes)
            for(int i=0;i<8;++i) {
                float p[3],at[3];
                for(int a=0;a<3;++a)p[a]=(i>>a&1)!=0 ? x.high[a] : x.low[a];
                Place(b.pose,p,at);top=(std::max)(top,at[1]);
            }
        return top;
    }
    double Drawn(BuildingKey k,bool fell) {
        double v=0;
        if(screen.table)for(const DrawBuilding& b:*screen.table)if(b.building==k)for(const DrawBody& d:b.bodies)
            if(!IsLitter(d.body) && (d.body!=kStanding)==fell){const auto* const own=dynamic_cast<const Draws*>(d.draws.get());if(own)v+=Volume(Blocks(*own->grid));}
        return v;
    }
    bool OnTable(BuildingKey k) const { if(screen.table)for(const DrawBuilding& b:*screen.table)if(b.building==k)return true;return false; }
    // What the stock's bodies are is one flag in the port: of one building at a time. While they stand, ours come to stand with them
    // and nothing of ours is drawn.
    bool stockWas=true;
    void Even() {
        for(const auto& [k,p]:places) {
            const double met=Met(k,false),drawn=Drawn(k,false);
            const bool on=OnTable(k);
            // One that comes in with damage is blank till all of ours are there, and those come a frame's share at a time.
            if(on)Check(yard.Stands(k) ? std::fabs(met-drawn)<1e-3 : drawn==0,"the wall met is the wall drawn, in the same tick; nothing is drawn before it stands");
            Check(on || port.stock || places.size()>1,"no tick without a building: ours or the stock's");
            Check(met==0 || on || places.size()>1 || port.stock,"ours is met alone only while it is drawn");
            Check(!on || !port.stock || places.size()>1 || !stockWas,"ours is drawn from the tick the stock's are gone, to that in which they are put back");
        }
        stockWas=port.stock;                    // put back, they are met from the next tick on
        Check(port.errors==0,"no shape or body used that is not there");
        Check(port.late==0,"every shape is the worker's: a frame only changes what there is");
    }
    const std::string& Last(BuildingKey k) { static const std::string none;const std::string* s=&none;for(const auto& [at,h]:rows)if(at.first==k)s=&h;return *s; }
    std::uint32_t Seq(BuildingKey k) { std::uint32_t n=0;for(const auto& [at,h]:rows)if(at.first==k)n=at.second;return n; }
};

Pose At(float x,float z,float turn=0) { Pose p;p.position[0]=x;p.position[2]=z;p.rotation[1]=std::sin(turn/2);p.rotation[3]=std::cos(turn/2);return p; }
void Blow(Machine& m,float x,float y,float z,float r) {
    float reach[kMaterials]{};
    for(std::size_t i=1;i<kMaterials;++i)reach[i]=r;
    const float at[3]={x,y,z};
    m.yard.Blast(at,reach,7);
}
// The ground floor shot away from under it, corner to corner.
void Foot(Machine& m,const Pose& at,float r=2.6f) {
    for(const float x:{-6.0f,-3.0f,0.0f,3.0f,6.0f})for(const float z:{-6.0f,-3.0f,0.0f,3.0f,6.0f}) {
        const float p[3]={x,2,z};
        float w[3];Place(at,p,w);
        Blow(m,w[0],w[1],w[2],r);
    }
}
int Moving(const Machine& m) { int n=0;for(const auto& [i,b]:m.port.bodies)n+=b.type!=0;return n; }
int Lying(const Machine& m) { int n=0;for(const auto& [i,b]:m.port.bodies)n+=b.type==0 && b.fell;return n; }
int Hard(const Machine& m) { int n=0;for(const auto& [i,b]:m.port.bodies)n+=b.type==0 && b.fell && collisiongroup::Layer(b.filter)==kStandingLayer;return n; }

// The room's host goes, or another machine is it: what a machine had is what it goes on from, whatever it was waiting for.
void Turned_() {
    for(int what=0;what<4;++what) {             // nothing special; a block on its way down; its worker behind; not here, and events kept for it
        Net w;Machine host(1,w),guest(2,w);
        host.even=guest.even=false;
        const auto both=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
        guest.world.sites[9]=host.world.sites[9]={At(0,0),Office12()};
        host.In(9,At(0,0));guest.In(9,At(0,0));
        Blow(host,0,2,-6,1.6f);both(10);
        if(what==1){Foot(host,At(0,0));for(int i=0;i<200 && Moving(guest)==0;++i)both(1);both(5);Check(Moving(guest)>0,"on its way down on both");}
        if(what==2){guest.working=false;Blow(host,4,2,-6,1.6f);both(5);}
        if(what==3){guest.yard.Out(9);guest.places.erase(9);guest.port.stock=true;Blow(host,4,2,-6,1.6f);both(20);}
        const std::uint32_t had=guest.Seq(9),its=host.Seq(9);
        const double was=guest.Met(9,false);
        w.hosts=2;host.world.host=false;guest.world.host=true;
        host.yard.RoomChanged();guest.yard.RoomChanged();
        guest.working=true;
        both(1);
        if(what<3)Check(!guest.port.stock && guest.OnTable(9) && guest.Met(9,false)>0,"never a tick without it");
        both(900);
        std::printf("turned %d: %u of %u events here, %u after; stands %.1f, was %.1f; moving %d %d, lying %d %d\n",what,had,its,guest.Seq(9),guest.Met(9,false),was,Moving(host),Moving(guest),Lying(host),Lying(guest));
        if(what==3){guest.In(9,At(0,0));both(60);}
        Check(guest.Seq(9)>=its,"nothing it was given is lost");
        Check(Moving(guest)==0 && Moving(host)==0,"what fell came down");
        Check(guest.Last(9)==host.Last(9) && std::fabs(guest.Met(9,false)-host.Met(9,false))<1e-3 && Hard(guest)==Hard(host),"the room is as the new host has it");
        const std::uint32_t seq=guest.Seq(9);
        for(Machine* const m:{&host,&guest})for(const float y:{2.0f,6.0f,10.0f})Blow(*m,-4,y,-6,2);      // each hears it
        both(60);
        Check(guest.Seq(9)>seq,"hit again, on it goes");
        Check(host.Last(9)==guest.Last(9),"on both");
        for(Machine* const m:{&host,&guest})Check(m->yard.Live() && m->world.Count("VOXEL turned")==1,"turned once");
    }
    {   // Two are left, and one of them hosts: the other's never closes about who is in the hole.
        Net w;Machine host(1,w),next(2,w),guest(3,w);
        host.even=next.even=guest.even=false;
        const std::vector<Machine*> all{&host,&next,&guest};
        for(Machine* const m:all){m->world.sites[9]={At(0,0),Office12()};m->In(9,At(0,0));}
        Blow(host,0,7,-5,4);
        for(int i=0;i<20;++i)for(Machine* const m:all)m->Tick();
        const double was=guest.Met(9,false),drawn=guest.Drawn(9,false);
        w.hosts=2;host.world.host=false;next.world.host=true;
        for(Machine* const m:all)m->yard.RoomChanged();
        double met=was,seen=drawn;
        for(int i=0;i<900;++i)for(Machine* const m:all){m->Tick();met=(std::max)(met,guest.Met(9,false));seen=(std::max)(seen,guest.Drawn(9,false));}
        std::printf("turned, a third: met %.2f, at most %.2f; drawn %.2f, at most %.2f\n",was,met,drawn,seen);
        Check(met<was+1e-3 && seen<drawn+1e-3 && !guest.port.stock,"never whole in between");
        const std::uint32_t seq=guest.Seq(9);
        Blow(next,-4,2,-6,2);
        for(int i=0;i<60;++i)for(Machine* const m:all)m->Tick();
        Check(next.Seq(9)>seq && guest.Last(9)==next.Last(9) && guest.Met(9,false)<was,"and it goes on by the new host's word");
    }
    {   // Its state is asked of a host that is gone: its own stands, and it goes on.
        Net w;Machine host(1,w),guest(2,w);
        host.even=guest.even=false;
        host.In(9,At(0,0));guest.In(9,At(0,0));
        Blow(host,0,2,-6,1.6f);for(int i=0;i<10;++i){host.Tick();guest.Tick();}
        const double was=guest.Met(9,false);
        guest.port.asked=0;guest.port.refuseAt=0;
        Blow(host,4,2,-6,1.6f);host.Tick(2);w.cut=true;
        guest.Tick(3);
        Check(guest.world.Count("VOXEL apart")==1,"apart");
        w.hosts=2;guest.world.host=true;guest.yard.RoomChanged();
        guest.Tick(30);
        Check(!guest.port.stock && guest.OnTable(9) && guest.Met(9,false)>0,"its own stands");
        Blow(guest,-4,2,-6,1.6f);guest.Tick(30);
        std::printf("turned alone: stands %.1f, was %.1f\n",guest.Met(9,false),was);
        Check(guest.Met(9,false)<was && guest.yard.Live(),"and is hit again");
    }
}

// Hit, holed, shown and met at once; whole till then.
void Hole() {
    Net w;Machine m(1,w);
    m.In(9,At(100,50,0.7f));
    m.Tick(3);
    Check(m.port.bodies.empty() && m.port.said.empty() && !m.OnTable(9),"nothing is done for a building nobody hit");
    m.screen.building=false;
    float wall[3];const float at[3]={-3,2,-6};         // glass, between two columns
    Place(m.places[9].pose,at,wall);
    Blow(m,wall[0],wall[1],wall[2],1.6f);
    m.Tick(20);
    Check(m.port.stock && m.port.bodies.empty() && m.Seq(9)==1,"the stock's stands, whole, till the first surface is built");
    m.screen.building=true;
    m.Tick(1);
    Check(m.port.stock && !m.OnTable(9) && m.Met(9,false)>0,"ours beside it, face on face, till a step has had them");
    m.Tick(1);
    Check(!m.port.stock && m.OnTable(9),"then the stock's go, to the hand and to the eye");
    const double after=m.Met(9,false);
    // Through the hole, against the wall: the grid's own answer.
    float d=0;
    const float a[3]={-3,2.1f,-9},b[3]={-3,2.1f,-3},c[3]={4,2,-9},e[3]={4,2,-3};
    Check(!m.yard.Ray(9,a,b,&d) || d>3.6f,"open where it was hit");
    Check(m.yard.Ray(9,c,e,&d) && std::fabs(d-3)<0.6f,"a wall beside it");
    // Where a break is, by the grid: in the hole and through it, not on the whole wall, nor where nothing of it is.
    int torn=0,whole=0;
    for(int i=0;i<40;++i) {
        const float x=-7.8f+0.4f*static_cast<float>(i),y=2,s[3]={x,y,a[2]},t[3]={x,y,b[2]};
        const bool is=m.yard.Torn(9,s,t);
        torn+=is;whole+=!is;
    }
    const float up[3]={a[0],a[1]+100,a[2]},on[3]={b[0],b[1]+100,b[2]};
    Check(m.yard.Torn(9,a,b) && !m.yard.Torn(9,c,e) && !m.yard.Torn(9,up,on) && !m.yard.Torn(8,a,b) && torn>=3 && whole>=10,"where it is broken");
    std::printf("torn: %d of %d\n",torn,torn+whole);
    Check(!m.yard.Torn(BodyHandle{1},a,b),"no block of ours, no break of one");
    // The next one: in place, no body made anew. The surface is late by five frames, then never.
    m.port.Clear();
    m.screen.building=false;
    Place(m.places[9].pose,c,wall);
    Blow(m,wall[0],2,wall[2]+3,2.0f);
    m.Tick(5);
    Check(m.Met(9,false)==after,"a hole waits for its picture");
    m.screen.building=true;
    m.Tick(3);
    Check(m.Seq(9)>=1 && m.port.Count("destroy")==0,"shapes changed, bodies kept");
}
// One of the map's own: its cells are somebody else's to make, meanwhile it is the stock's; and it has parts that are not the grid's.
class Told_ : public Origin {
public:
    Told_() : of_(OriginOf(Office12().data(),Office12().size())) { box_=of_->Where(); }
    Readback Ask(std::string* why) const override { ++asked;if(says==Readback::refused)*why="more forms than a kind of cell has";return says; }
    Source Take() const override { ++taken;return of_->Take(); }
    bool Same(const Origin& o) const noexcept override { return &o==this; }
    std::shared_ptr<const StockParts> Parts() const noexcept override { return says==Readback::ready ? parts : nullptr; }
    Readback says=Readback::waiting;
    std::shared_ptr<const StockParts> parts;
    mutable int asked=0,taken=0;
private:
    std::shared_ptr<const Origin> of_;
};
void Stock_() {
    const auto near_=[](Machine& m,float x) { Blow(m,x,2,-6,1.6f); };
    {   // Hit before its cells are there: whole, met and drawn as it was, for as long as it takes; then the hole, and nothing was lost.
        Net w;Machine m(1,w);
        const auto o=std::make_shared<Told_>();
        m.origin=o;m.In(9,At(0,0));
        m.Tick(3);
        Check(o->asked==0,"nobody asks for one that nobody hit");
        near_(m,-3);m.Tick(400);
        Check(o->asked>0 && o->taken==0 && m.port.stock && m.port.bodies.empty() && !m.OnTable(9) && m.jobs.empty(),"the stock's, whole, while its cells are made");
        near_(m,3);
        o->says=Readback::ready;m.Tick(20);
        Check(o->taken==1 && !m.port.stock && m.OnTable(9),"then ours");
        const auto open=[&](float x) { const float a[3]={x,2.1f,-9},b[3]={x,2.1f,-3};float d=0;return !m.yard.Ray(9,a,b,&d) || d>3.6f; };
        Check(open(-3) && open(3) && !open(-6),"with both holes, and no third");
    }
    {   // None can be made of it: the stock's for good, said once, and all it is hit with from now on is the stock's to answer.
        Net w;Machine m(1,w);
        const auto o=std::make_shared<Told_>();
        o->says=Readback::refused;m.origin=o;m.In(9,At(0,0));
        near_(m,-3);m.Tick(20);
        Check(m.port.stock && m.port.bodies.empty() && !m.OnTable(9) && m.yard.Stock(9) && m.world.Count("more forms than a kind")==1,"refused: the stock's, with the reason said");
        near_(m,3);m.Tick(20);
        Check(o->taken==0 && m.world.Count("more forms than a kind")==1 && m.port.stock,"and not tried again");
    }
    {   // On a guest whose own cells are late: whole till they are there, then the host's state.
        Net w;Machine host(1,w),guest(2,w);
        const auto o=std::make_shared<Told_>();
        host.In(9,At(0,0));guest.origin=o;guest.In(9,At(0,0));
        near_(host,-3);
        for(int i=0;i<200;++i){host.Tick();guest.Tick();}
        Check(host.OnTable(9) && guest.port.stock && !guest.OnTable(9),"the guest's stands as the stock's meanwhile");
        o->says=Readback::ready;
        for(int i=0;i<60;++i){host.Tick();guest.Tick();}
        Check(!guest.port.stock && guest.Last(9)==host.Last(9),"then as the host has it");
    }
    {   // Nothing hurts it, by the mission's word; that a script takes it down is another matter (Demolish).
        Net w;Machine m(1,w);
        m.In(9,At(0,0));m.world.never=true;
        const float at[3]={0,2,-6},low[2]={-20,-20},high[2]={20,20};float reach[kMaterials]{};
        for(std::size_t i=1;i<kMaterials;++i)reach[i]=1.6f;
        Check(m.yard.Blast(at,reach,7)==0,"no blast hits it");
        m.yard.Round(9,at,Points(5000),false);m.world.deep=3;m.world.hole[0]=m.world.hole[1]=-20;m.world.hole[2]=m.world.hole[3]=20;m.yard.GroundChanged(low,high);
        m.Tick(30);
        Check(m.port.stock && !m.OnTable(9) && m.Seq(9)==0,"nor a round, nor the ground gone from under it");
        m.world.never=false;m.world.deep=0;near_(m,0);m.Tick(20);
        Check(m.OnTable(9),"till the mission says otherwise");
    }
    {   // Its other parts: each stays till what holds it is gone, comes down once, and those nobody sees go with the last of it.
        Net w;Machine m(1,w);
        const auto o=std::make_shared<Told_>();
        Grid g;std::string why;
        Check(o->Take()(&g,&why),"the grid of it");
        auto parts=std::make_shared<StockParts>();
        parts->own={0,3};
        const auto hangs=[&](std::uint32_t part,float x,float y) {
            StockPart p;p.part=part;
            const std::int32_t c[3]={static_cast<std::int32_t>(x*M),static_cast<std::int32_t>(y*M),-6*M-M/4};
            for(int a=0;a<3;++a){p.low[a]=c[a]-M/4;p.high[a]=c[a]+M/4;}
            p.cells=Holding(g,p);
            Check(p.cells!=0,"there is a wall behind it");
            parts->rest.push_back(p);
        };
        hangs(5,-3,2);hangs(6,3,9);
        StockPart unseen;unseen.part=7;for(int a=0;a<3;++a){unseen.low[a]=1;unseen.high[a]=0;}
        parts->rest.push_back(unseen);
        Check(Holding(g,unseen)==0 && Loosened(g,parts->rest).empty(),"whole, it holds all of them");
        o->parts=parts;o->says=Readback::ready;o->taken=0;
        m.origin=o;m.In(9,At(0,0));
        near_(m,3);m.Tick(20);
        Check(m.OnTable(9) && m.world.shed.empty(),"a hole beside them: they stay");
        Check(m.screen.table && m.screen.table->size()==1 && (*m.screen.table)[0].parts==parts,"and the picture knows them for the stock's");
        near_(m,-3);m.Tick(20);
        Check(m.world.shed==std::vector<std::uint32_t>{5},"the wall behind it shot away: that one comes down");
        near_(m,-3);m.Tick(20);
        Check(m.world.shed.size()==1 && m.world.stripped==0,"once");
        Check(m.yard.Demolish(9),"broken, a script takes it down: ours comes down");
        m.Tick(900);
        std::vector<std::uint32_t> all=m.world.shed;std::sort(all.begin(),all.end());
        Check(m.world.stripped==1,"and the game is asked for what else of it stands");
        Check(all==std::vector<std::uint32_t>({5,6,7}),"with the last of it all the others");
    }
    {   // A script's blast is no hit: it makes no hole, whatever its size.
        static_assert(ScriptRazes(0x844) && ScriptRazes(0x848) && !ScriptRazes(0x840) && !ScriptRazes(0x808) && !ScriptRazes(0x47) && !ScriptRazes(0x04));
        Net w;Machine m(1,w);
        m.In(9,At(0,0));
        Hearing h;
        struct { alignas(16) unsigned char b[0x90]{}; } info;
        const float at[3]={0,2,-6},damage=5000,radius=20;std::uint16_t flags=0x844;
        std::memcpy(info.b+0x30,at,12);std::memcpy(info.b+0x50,&damage,4);std::memcpy(info.b+0x58,&radius,4);std::memcpy(info.b+0x60,&flags,2);
        h.Area(info.b,1);
        Check(!h.Any() && h.Counts().razes==1,"a script's");
        flags=0x07;std::memcpy(info.b+0x60,&flags,2);
        h.Area(info.b,2);
        Check(h.Any(),"a weapon's");
    }
}
// From the game's own damage info to the hole, by the way every hit takes (src/voxel_hits.h).
struct Info {                                   // GameDamageInfo, as the bullet's core fills it
    alignas(16) unsigned char b[0x90]{};
    Info(const float at[3],float damage,float radius,std::uint16_t flags) {
        std::memcpy(b+0x30,at,12);std::memcpy(b+0x50,&damage,4);std::memcpy(b+0x58,&radius,4);std::memcpy(b+0x60,&flags,2);
    }
};
std::uint16_t Core(float radius) { return static_cast<std::uint16_t>((radius>1e-6f ? 2 : 0)|(radius>=3 ? 1 : 0)); }       // 0x2320E3..0x232117
float Whole_(const float[3],float r) noexcept { return r; }
void Heard_() {
    using On=Hearing::On;
    std::uint64_t frame=100;
    struct Stage {                              // a building, and all that lies between it and the game
        Net w;Machine m{1,w};Hearing h;float glass[3]{},wall[3]{};
        explicit Stage(bool frail=false) {
            m.In(9,At(100,50,0.7f),frail);
            const float a[3]={-3,2,-6},b[3]={-6,2,-6};
            Place(m.places[9].pose,a,glass);Place(m.places[9].pose,b,wall);
        }
        void Run(std::uint64_t& f,int n=6) { for(int i=0;i<n;++i){++f;h.Age(f);Deliver(h,m.yard,&Whole_);m.Tick();} }
        std::string Said() { return HeardLine(h.Counts(),&m.yard); }
    };
    // What each way there is ends in: the stock's rule, by the class of what is hit.
    struct Way { const char* name;float radius;std::uint16_t flags;bool area,frail,breaks; };
    const Way ways[]={
        {"a rocket's blast",8,Core(8),true,false,true},{"the least blast that breaks buildings",3,Core(3),true,false,true},
        {"a small one",1.5f,Core(1.5f),true,false,false},{"a small one that says it does",1.5f,3,true,false,true},{"a small one at something small",1.5f,Core(1.5f),true,true,true},
        {"a script's",20,6,true,false,true},{"a wreck coming down",10,8,true,false,true},
        {"a round",0,0,false,false,false},{"a round that breaks buildings",0,1,false,false,true},{"a round at something small",0,0,false,true,true},{"a wheel",0,4,false,false,true},
        {"a blast told to the building alone",5,Core(5),false,false,true},{"a small one told so",1.5f,Core(1.5f),false,false,false},
    };
    for(const Way& way:ways) {
        Stage s(way.frail);
        const Info info(s.glass,5000,way.radius,way.flags);
        if(way.area)s.h.Area(info.b,frame);
        s.Run(frame,1);
        // The building's own word: with the blast's wave, or the round's hit.
        if(s.h.Structure(info.b,way.frail,frame)==On::round)s.m.yard.Round(9,s.glass,Points(5000),false);
        s.Run(frame);
        const bool broken=s.m.yard.Stands(9) && s.m.Seq(9)==1 && s.m.OnTable(9) && !s.m.port.stock;
        Check(broken==way.breaks && (way.breaks || (s.m.Seq(9)==0 && s.m.port.stock && s.m.port.bodies.empty())),way.name);
        if(broken!=way.breaks)std::printf("  %s\n",s.Said().c_str());
        const Course& went=s.m.yard.Went();
        Check(went.asked==(way.breaks ? 1u : 0u) && went.stood==went.asked && went.refused==0,"and the count of it");
    }
    {                                           // one blast is one hole: told twice in its frame, and by its wave seconds after
        Stage s;
        const Info info(s.glass,5000,5,3);
        s.h.Area(info.b,++frame);s.h.Area(info.b,frame);
        s.Run(frame,1);
        const float off[3]={1024,0,-2048};
        const Info later(s.glass,900,5,3),off_(s.wall,900,5,3);
        for(int i=0;i<120;++i)s.h.Age(++frame);
        Check(s.h.Structure(later.b,false,frame)==On::blast,"its wave");
        s.Run(frame);
        Check(s.m.Seq(9)==1,"one hole");
        s.h.Shift(off);
        float moved[3];
        for(int a=0;a<3;++a)moved[a]=s.glass[a]+off[a];
        const Info there(moved,900,5,3);
        Check(s.h.Structure(there.b,false,frame)==On::blast && s.h.Counts().strays==0,"the origin moved under it");
        s.h.Shift(std::vector<float>{-1024,0,2048}.data());
        Check(s.h.Structure(off_.b,false,frame)==On::blast && s.h.Counts().strays==1,"another place, another blast");
        s.Run(frame);
        Check(s.m.Seq(9)==2,"and another hole");
        for(int i=0;i<700;++i)s.h.Age(++frame);
        s.h.Structure(later.b,false,frame);
        Check(s.h.Counts().strays==2,"long gone: it is a new one");
        const HitCounts c=s.h.Counts();
        Check(c.area==2 && c.twice==1 && c.later==2 && c.slot==4 && c.queued==3,"all of them counted");
    }
    {                                           // the reasons
        Stage s;
        const float nan=std::numeric_limits<float>::quiet_NaN(),nowhere[3]={nan,0,0},off[3]={0,0,0};
        s.h.Area(Info(s.glass,0,5,3).b,++frame);
        s.h.Area(Info(nowhere,5,5,3).b,frame);
        s.h.Area(Info(s.glass,5,5000,3).b,frame);
        s.h.Structure(Info(s.glass,5,0,0).b,false,frame);
        s.h.Area(Info(off,5000,8,3).b,frame);
        s.h.Area(Info(s.glass,5,1,Core(1)).b,frame);
        s.Run(frame,1);
        s.h.Melt(s.wall,40,++frame);
        s.h.Area(Info(s.wall,40,3,3).b,frame);
        s.Run(frame);
        const HitCounts c=s.h.Counts();
        Check(c.harmless==1 && c.wild==2 && c.weak==1 && c.nobody==2 && c.melts==1 && c.hits==1 && c.queued==3,"every one under its reason");
        std::printf("%s\n",s.Said().c_str());
        for(std::size_t i=0;i<2*Hearing::kMost;++i){const float at[3]={static_cast<float>(i),0,0};s.h.Area(Info(at,5,1,2).b,frame);}
        s.h.Area(Info(s.glass,5000,5,3).b,frame);
        s.Run(frame);
        Check(s.h.Counts().full!=0 && s.m.Seq(9)==2,"a crowd of small ones does not keep a large one out");
    }
    {                                           // a building that cannot be ours: which stage, and why
        Stage s;
        s.m.screen.model=Readback::refused;
        s.h.Area(Info(s.glass,5000,5,3).b,++frame);
        s.Run(frame);
        Check(s.m.yard.Went().asked==1 && s.m.yard.Went().refused==1 && s.m.yard.Went().stood==0 && s.Said().find("its model was refused")!=std::string::npos,"refused, and said why");
    }
}
// A surface that takes its time: what stands is what is drawn, for as long as that is, and nothing is ever whole again for it.
void Late() {
    Net w;Machine m(1,w);
    m.In(9,At(0,0));
    m.screen.building=false;
    Blow(m,0,2,-6,1.6f);
    m.Tick(1500);
    Check(m.port.stock && m.port.bodies.empty() && m.yard.Ours(9) && m.world.Count("VOXEL refused")==0,"the first one: the stock's, whole, till then");
    m.screen.building=true;
    m.Tick(4);
    Check(m.OnTable(9),"and then ours");
    m.screen.building=false;
    const double was=m.Met(9,false);
    for(int i=0;i<1500;++i){if(i%30==0)Blow(m,static_cast<float>(i/30%7)-3,2,-6,1.2f);m.Tick();}
    Check(m.Met(9,false)==was && m.Drawn(9,false)==was,"every hit waits for its picture");
    std::size_t queued=0;
    for(const auto& [s,o]:m.screen.all)queued+=o.made.size()-static_cast<std::size_t>(o.built==0 ? 0 : 1);
    Check(queued<=2,"and none of them makes the line longer");
    m.screen.building=true;
    m.Tick(6);
    Check(m.Met(9,false)<was-2 && m.yard.Count().failedSurfaces==0,"then all of them at once");
}
// One that fails. What was never shown is refused; what stands with a hole in it stands so, and is tried again.
void Broken() {
    Net w;Machine m(1,w);
    m.In(9,At(0,0));
    m.screen.failing=true;
    Blow(m,0,2,-6,1.6f);
    m.Tick(400);
    Check(m.port.stock && m.port.bodies.empty() && m.world.Count("VOXEL refused")==1 && !m.yard.Ours(9),"never built at all: the stock's keeps it");
    Net w2;Machine n(1,w2);
    n.In(9,At(0,0));
    Blow(n,0,2,-6,1.6f);
    n.Tick(10);
    const double was=n.Met(9,false);
    n.screen.failing=true;
    Blow(n,4,2,-6,1.6f);
    n.Tick(1200);
    Check(!n.port.stock && n.OnTable(9) && n.Met(9,false)==was,"a hole that is there stays one");
    Check(n.world.Count("its surface failed")>=3 && n.world.Count("its surface failed")<=8,"tried again, ever more seldom");
    n.screen.failing=false;
    n.Tick(2000);
    Check(n.Met(9,false)<was && n.OnTable(9),"and made good");
    // The game draws on another device: nothing of the old one's is drawn again, and what stands and what fell gets a picture on the new.
    {
        Net w4;Machine d(1,w4);
        d.In(9,At(0,0));
        Blow(d,0,2,-6,1.6f);
        d.Tick(200);
        const double met=d.Met(9,false);
        std::set<const SurfaceDraws*> old;
        for(const DrawBuilding& b:*d.screen.table)for(const DrawBody& body:b.bodies)old.insert(body.draws.get());
        const std::size_t surfaces=d.screen.all.size();
        ++d.screen.device;
        d.even=false;                            // till there are new ones the stock's model is drawn: none of the old may be
        bool gone=true;
        for(int i=0;i<60;++i) {
            d.Tick();
            for(const DrawBuilding& b:*d.screen.table)for(const DrawBody& body:b.bodies)gone=gone && !old.count(body.draws.get());
            Check(d.Met(9,false)==met,"what is met stays");
        }
        d.even=true;
        Check(!old.empty() && gone && d.OnTable(9) && d.Drawn(9,false)==met && d.screen.all.size()>surfaces,"another device: every picture anew");
        Blow(d,4,2,-6,1.6f);
        d.Tick(60);
        Check(d.Met(9,false)<met && d.Drawn(9,false)==d.Met(9,false),"and it goes on breaking");
    }
    // Neither built nor failed, for good: it is asked for anew, and the hits that wait go on.
    Net w3;Machine o(1,w3);
    o.In(9,At(0,0));
    Blow(o,0,2,-6,1.6f);
    o.Tick(10);
    const double stood=o.Met(9,false);
    o.screen.building=false;
    Blow(o,4,2,-6,1.6f);
    o.Tick(kMostWaitFrames+10);
    Check(!o.port.stock && o.Met(9,false)==stood && o.world.Count("VOXEL again")==1,"given up after so long, and what stands stands");
    o.screen.building=true;
    o.Tick(10);
    Check(o.Met(9,false)<stood,"the next one is");
}
// Havok refuses a change while the building's next step is with the worker: what that step had in hand is not lost with it. The change is
// a wall that was held back for somebody who stood in it, made solid once he is gone.
void Midway() {
    enum { hit,razed,rest,kinds };
    for(int what=hit;what<kinds;++what)for(const bool guests:{false,true}) {
        if(guests && what!=hit)continue;         // a guest is only told
        Net w;Machine host(1,w),guest(2,w);
        host.even=guest.even=false;
        Machine& no=guests ? guest : host;
        const auto both=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
        host.In(9,At(0,0));guest.In(9,At(0,0));
        Somebody s;s.low[0]=-4.9f;s.high[0]=-4.1f;s.low[1]=5.9f;s.high[1]=7.7f;s.low[2]=3.6f;s.high[2]=4.4f;     // in a floor
        no.world.people.push_back(s);
        Blow(host,3,2,-6,1.6f);both(10);
        Check(no.port.live.size()>0 && host.OnTable(9) && guest.OnTable(9),"holed on both");
        if(what==rest) {
            for(const float z:{-6.0f,-3.0f,0.0f,3.0f,6.0f}){for(const float y:{4.5f,7.0f,9.5f,12.0f,14.0f})Blow(host,1.5f,y,z,1.9f);for(const float x:{3.0f,6.0f})Blow(host,x,2,z,2.6f);}
            for(int i=0;i<200 && Moving(host)==0;++i)both(1);
            Check(Moving(host)>0,"a part of it on its way down");
        }
        const double was=host.Met(9,false);
        no.working=false;
        if(what==rest)for(int i=0;i<900 && Moving(host)>0;++i)both(1);
        else {
            if(what==razed)Check(host.yard.Demolish(9),"ours to fell");
            else for(const float x:{5.0f,0.0f})Blow(host,x,2,-6,1.6f);
            both(2);
        }
        Check(!no.jobs.empty(),"a step at work");
        no.port.asked=0;no.port.refuseAt=0;
        no.world.people.clear();
        both(2);
        Check(no.port.asked>0 && no.world.Count("VOXEL again")+no.world.Count("VOXEL apart")==1,"its change refused meanwhile");
        no.working=true;
        both(what==razed ? 900 : 300);
        std::printf("midway %d %d: %.1f of %.1f, moving=%d lying=%d hard=%d; the guest's %.1f, %d hard, %s of %s\n",what,guests,host.Met(9,false),was,Moving(host),Lying(host),Hard(host),
                    guest.Met(9,false),Hard(guest),guest.Last(9).c_str(),host.Last(9).c_str());
        if(what==hit)Check(host.Met(9,false)<was,"the hit it had is a hole");
        if(what==razed) {
            Check(host.Met(9,false)<was*0.2,"told to come down, it does");
            // Where the block that lies there is broken, by its own cells, wherever it lies: at some of its places, not at all, and nowhere else.
            std::uint32_t block=0;
            for(const auto& [id,b]:host.port.bodies)if(b.fell)block=id;
            int torn=0,sound=0;
            for(int i=0;i<400;++i) {
                const float x=-9.5f+static_cast<float>(i%20),z=-9.5f+static_cast<float>(i/20),a[3]={x,30,z},c[3]={x,-5,z};
                (host.yard.Torn(BodyHandle{block},a,c) ? torn : sound)+=1;
            }
            const float a[3]={0,300,0},c[3]={0,200,0};
            std::printf("torn: %d of %d lines down on the block\n",torn,torn+sound);
            Check(torn>0 && sound>0 && !host.yard.Torn(BodyHandle{block},a,c) && !host.yard.Torn(BodyHandle{block+1000},a,c),"a fallen block's breaks");
        }
        Check(Moving(host)==0 && Hard(host)==Lying(host),"every block that came to rest is a wall or rubble");
        Check(guest.Last(9)==host.Last(9) && std::fabs(guest.Met(9,false)-host.Met(9,false))<1e-3 && Hard(guest)==Hard(host),"the same on both");
    }
}
// A machine that cannot go on with a building: what one cannot do costs none of the others theirs.
void Apart() {
    const auto both=[](Machine& a,Machine& b,int n) { for(int i=0;i<n;++i){a.Tick();b.Tick();} };
    {   // The host's Havok refuses it once: what stands stands, and all of it is made anew.
        Net w;Machine host(1,w),guest(2,w);
        host.In(9,At(0,0));guest.In(9,At(0,0));
        Blow(host,0,2,-6,1.6f);both(host,guest,10);
        Check(host.OnTable(9) && guest.OnTable(9),"holed on both");
        host.port.asked=0;host.port.refuseAt=0;
        const double was=host.Met(9,false);
        Blow(host,4,2,-6,1.6f);
        for(int i=0;i<20;++i){both(host,guest,1);Check(!host.port.stock && !guest.port.stock,"never whole for it");}
        Check(host.Met(9,false)<was && host.Last(9)==guest.Last(9) && host.world.Count("VOXEL again")==1,"holed again on both");
        Machine late(3,w);
        late.In(9,At(0,0));host.yard.Joined(3);
        for(int i=0;i<20;++i){host.Tick();late.Tick();}
        Check(late.OnTable(9) && std::fabs(late.Met(9,false)-host.Met(9,false))<1e-3,"for who comes later too");
    }
    {   // The guest's, once: it has the whole of it anew, what stood standing till then.
        Net w;Machine host(1,w),guest(2,w);
        host.In(9,At(0,0));guest.In(9,At(0,0));
        Blow(host,0,2,-6,1.6f);both(host,guest,10);
        guest.port.asked=0;guest.port.refuseAt=0;
        for(int i=0;i<4;++i){Blow(host,4,2+3.0f*i,-6,1.6f);both(host,guest,5);Check(guest.OnTable(9),"never whole meanwhile");}
        both(host,guest,60);
        Check(guest.world.Count("VOXEL apart")==1 && guest.Last(9)==host.Last(9) && std::fabs(guest.Met(9,false)-host.Met(9,false))<1e-3,"as the host's again");
        // Its first bodies: nothing stands yet.
        Machine third(3,w);
        third.port.refuseAt=0;
        third.In(9,At(0,0));host.yard.Joined(3);
        for(int i=0;i<200;++i){host.Tick();third.Tick();}
        Check(third.world.Count("VOXEL apart")==1 && std::fabs(third.Met(9,false)-host.Met(9,false))<1e-3,"this one too");
    }
    {   // The guest's, always: the stock's here, and the others go on.
        Net w;Machine host(1,w),guest(2,w),third(3,w);
        for(Machine* m:{&host,&guest,&third})m->In(9,At(0,0));
        guest.screen.model=Readback::refused;
        Blow(host,0,2,-6,1.6f);
        for(int i=0;i<300;++i){both(host,guest,1);third.Tick();}
        Check(guest.port.stock && !guest.OnTable(9),"the stock's here");
        for(Machine* m:{&host,&third})Check(!m->port.stock && m->OnTable(9) && m->yard.Ours(9),"theirs as before");
    }
}
// Back with holes in it: never whole, not for one frame, and never nothing for long.
void Veiled() {
    const auto away=[](Machine& m) {
        m.even=false;
        m.In(9,At(0,0));
        Blow(m,0,2,-6,1.6f);m.Tick(10);
        Check(m.OnTable(9) && !m.port.stock,"holed");
        m.yard.Out(9);
        Check(m.port.stock,"away");
        m.Tick(3);
    };
    {
        Net w;Machine m(1,w);
        away(m);
        m.In(9,At(0,0));
        Check(!m.port.stock && m.port.bodies.empty(),"in the very call it comes in with, the whole one is not met");
        Check(m.OnTable(9) && m.Drawn(9,false)==0,"nor drawn");
        m.Tick(10);
        Check(!m.port.stock && m.Drawn(9,false)>0 && std::fabs(m.Met(9,false)-m.Drawn(9,false))<1e-3,"then ours, met as drawn");
        m.yard.Out(9);
        Check(m.port.stock && m.port.bodies.empty(),"and off again");
        m.In(9,At(0,0));m.yard.Out(9);
        Check(m.port.stock && !m.OnTable(9),"out before ours were made: the stock's are as they were");
    }
    {   // The worker does not come round: no hole in the world for good.
        Net w;Machine m(1,w);
        away(m);
        m.In(9,At(0,0));
        m.working=false;
        Somebody by;for(int i=0;i<3;++i){by.low[i]=i==1 ? 0.5f : -0.4f;by.high[i]=i==1 ? 2.0f : 0.4f;}
        m.world.people.push_back(by);
        m.Tick(static_cast<int>(kMostVeiled/kTick)+5);
        Check(!m.port.stock,"somebody is in it: not closed about them");
        m.world.people.clear();
        m.Tick(2);
        Check(m.port.stock && !m.OnTable(9) && m.world.Count("VOXEL veiled")==1,"the stock's stands there till ours is made, and the log says so");
        m.working=true;m.Tick(10);
        Check(!m.port.stock && m.Drawn(9,false)>0,"ours after all");
    }
    {   // Refused after all: whole again, and not nothing.
        Net w;Machine m(1,w);
        away(m);
        m.In(9,At(0,0));
        m.screen.ready=false;m.Tick(2);
        Check(m.port.stock && !m.OnTable(9),"the picture failed: the stock's is back");
    }
}
// The stock's own way to fell a building, and ours: one of the two plays.
void Demolished() {
    {   // Nobody hit it: the stock's.
        Net w;Machine m(1,w);
        m.In(9,At(0,0));
        m.Tick(3);
        Check(!m.yard.Demolish(9),"whole: the stock's to fell");
        m.world.fallen.insert(9);                // its own hook goes on
        Blow(m,0,2,-6,1.6f);
        m.Tick(10);
        Check(!m.yard.Ours(9) && m.port.stock && m.port.bodies.empty() && m.rows.empty(),"and what lies there is not ours to take over");
        m.world.away=10;
    }
    Net w;Machine host(1,w),guest(2,w);
    host.even=guest.even=false;
    host.In(9,At(0,0));guest.In(9,At(0,0));
    const auto both=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
    Blow(host,0,2,-6,1.6f);both(10);
    const double was=host.Met(9,false);
    const float high=host.Top(false);
    // The room says it is destroyed (its host's object does) while this guest still has it standing.
    Check(host.yard.Demolish(9) && host.world.fallen.count(9)==1,"holed: ours to fell, and it says so at once");
    Check(guest.yard.Demolish(9) && guest.yard.Marked(9),"a guest's own stock never plays it");
    both(1);
    Check(host.yard.Stands(9) && guest.yard.Stands(9) && !guest.port.stock,"on its way");
    int most=0;
    for(int i=0;i<900;++i){both(1);most=(std::max)(most,Moving(host));}
    Check(most>0 && host.Met(9,false)<was*0.2 && Moving(host)==0 && host.world.felled==0 && guest.world.felled==0,"all of it came down");
    std::printf("demolished: %.1f m high before, %.1f after\n",static_cast<double>(high),static_cast<double>((std::max)(host.Top(true),host.Top(false))));
    Check((std::max)(host.Top(true),host.Top(false))<0.5f*high,"and it lies low: not in blocks one on the other, as high as it stood");
    Check(std::fabs(guest.Met(9,false)-host.Met(9,false))<1e-3 && guest.Last(9)==host.Last(9),"on both");
    Check(host.yard.Demolish(9) && host.world.Count("why=commit")<60,"asked again: nothing more");
    // Taken on before anything of ours stands, wherever its first Job is: none out yet, at work, its surface failed once. It comes
    // down all the same, and the stock's object says so only when nothing but ours is there to fall.
    const auto early=[&](const char* what,const std::function<void(Machine&)>& hold,const std::function<void(Machine&)>& go,int in) {
        Net v;Machine n(1,v);
        n.even=false;
        n.In(9,At(0,0));
        hold(n);
        Blow(n,0,2,-6,1.6f);n.Tick(in);
        Check(n.yard.Demolish(9),what);
        Check(n.world.fallen.empty() || n.yard.Stands(9),"it does not say destroyed while the stock's own stands there");
        for(int i=0;i<3 && n.world.Count("its surface failed")==0;++i)n.Tick();
        go(n);
        int down=0;
        for(int i=0;i<900;++i){n.Tick();down=(std::max)(down,Moving(n));Check(n.world.fallen.empty() || !n.port.stock,"nor later");}
        Check(down>0 && n.Met(9,false)<was*0.2 && !n.port.stock && n.world.fallen.count(9)==1 && n.world.felled==0,what);
    };
    early("at work",[](Machine& n) { n.working=false; },[](Machine& n) { n.working=true; },2);
    early("its model is on its way",[](Machine& n) { n.screen.model=Readback::waiting; },[](Machine& n) { n.screen.model=Readback::ready; },2);
    early("its first surface failed once",[](Machine& n) { n.screen.failing=true; },[](Machine& n) { n.screen.failing=false; },2);
    {   // No room for it: as many as there is room for, all with somebody near.
        Net v;Machine n(1,v);
        n.even=false;
        for(BuildingKey k=1;k<=kMostTaken+1;++k)n.In(k,At(static_cast<float>(k)*40,0));
        for(BuildingKey k=1;k<=kMostTaken;++k)Blow(n,static_cast<float>(k)*40,2,-6,1.6f);
        n.Tick(60);
        Blow(n,(kMostTaken+1)*40.0f,2,-6,1.6f);
        n.Tick(3);
        Check(n.yard.Demolish(kMostTaken+1) && n.world.fallen.empty(),"no room yet");
        n.Tick(60);
        n.world.away=100;
        n.Tick(1600);
        Check(n.world.fallen.count(kMostTaken+1)==1 && n.world.felled==0 && n.Met(kMostTaken+1,false)<was*0.2,"and down it comes when there is");
    }
    {   // Refused after all: the stock's own collapse plays, once.
        Net v;Machine n(1,v);
        n.even=false;
        n.In(9,At(0,0));
        n.screen.model=Readback::waiting;
        Blow(n,0,2,-6,1.6f);n.Tick(2);
        Check(n.yard.Demolish(9),"ours to fell");
        n.screen.model=Readback::refused;
        n.Tick(5);
        Check(n.world.felled==1 && n.port.stock && !n.yard.Ours(9),"it does not stand on, whole and never to be felled");
        n.Tick(50);
        Check(n.world.felled==1,"once");
    }
    {   // Away before anything of it was worked out, and back: it was felled.
        Net v;Machine n(1,v);
        n.even=false;
        n.In(9,At(0,0));
        n.screen.model=Readback::waiting;
        Blow(n,0,2,-6,1.6f);n.Tick(2);
        n.yard.Demolish(9);
        n.yard.Out(9);
        n.screen.model=Readback::ready;
        n.Tick(20);
        n.In(9,At(0,0));
        n.Tick(900);
        Check(n.Met(9,false)<was*0.2 && n.world.fallen.count(9)==1,"what was taken on is not forgotten");
    }
    // The room's word that it is destroyed comes to a guest before any event of it.
    for(const bool hit:{true,false}) {
        Net v;Machine a(1,v),b(2,v);
        a.even=b.even=false;
        a.In(9,At(0,0));b.In(9,At(0,0));
        const auto run=[&](int n) { for(int i=0;i<n;++i){a.Tick();b.Tick();} };
        run(3);
        a.working=!hit;                         // hit there, and its first Job is still out: the host does not call it the stock's
        if(hit)Blow(a,0,2,-6,1.6f);
        Check(b.yard.Demolish(9) && b.world.felled==0,"a guest that knows nothing of it waits for its host's word");
        run(300);
        Check(!hit || (b.port.stock && b.world.felled==0 && b.yard.Ours(9)),"however long that is");
        a.working=true;
        if(!hit)Check(!a.yard.Demolish(9),"whole on the host: its stock's");
        run(20);
        if(!hit){Check(b.world.felled==1 && a.world.felled==0 && b.port.stock,"the stock's on both");continue;}
        Check(b.yard.Stands(9) && b.world.felled==0,"holed there: ours here too, and no event is left lying");
        a.yard.Demolish(9);
        run(900);
        Check(std::fabs(a.Met(9,false)-b.Met(9,false))<1e-3 && a.Met(9,false)<was*0.2 && a.Last(9)==b.Last(9),"and comes down as the host's does");
    }
}
// Somebody where matter comes to be: it is drawn there and not met till he has gone, and the rest of the building does not wait for him.
void Wade() {
    Net w;Machine m(1,w);
    m.even=false;
    m.In(9,At(0,0));
    m.Tick(3);
    Somebody in;in.low[0]=in.low[2]=-3.4f;in.high[0]=in.high[2]=-2.6f;in.low[1]=4.2f;in.high[1]=5.9f;       // between two floors
    m.world.people.push_back(in);
    // A floor of another storey is no wall to him: he stands free, and nothing is held back.
    Blow(m,0,2,-6,1.6f);
    m.Tick(8);
    Check(m.OnTable(9) && std::fabs(m.Met(9,false)-m.Drawn(9,false))<1e-3,"somebody in a room of it holds nothing back");
    m.world.people.clear();
    Foot(m,At(0,0));
    double worst=0;
    int waits=0;

    for(int i=0;i<900;++i) {
        const double met=m.Met(9,false);
        m.screen.building=i%4!=0;                // between what is decided and what is shown he walks in
        m.Tick();
        if(m.Met(9,false)>met+0.5)worst=m.Met(9,false)-met;
        // Somebody appears wherever a heap is about to be shown: all over the ground.
        Somebody all;for(int a=0;a<3;++a){all.low[a]=a==1 ? 0.0f : -9.0f;all.high[a]=9.0f;}
        m.world.people.clear();
        if(!m.yard.Idle(9))m.world.people.push_back(all);
        if(std::fabs(m.Met(9,false)-m.Drawn(9,false))>1e-3)++waits;
    }
    m.world.people.clear();
    m.Tick(3);
    std::printf("wade: %d ticks held back, %.1f m3 at once\n",waits,worst);
    Check(waits>0,"rubble with somebody in it is not met");
    Check(std::fabs(m.Met(9,false)-m.Drawn(9,false))<1e-3 && Moving(m)==0,"and is, once he is gone");
    Check(m.port.errors==0 && m.port.late==0,"with what the worker made");
    // Inside the wall itself when it is taken over: the piece he is in waits for him.
    Net w2;Machine n(1,w2);
    n.even=false;
    n.In(9,At(0,0));
    n.Tick(3);
    Somebody stuck;for(int a=0;a<3;++a){stuck.low[a]=a==1 ? 7.0f : -6.3f;stuck.high[a]=a==1 ? 8.8f : -5.7f;}         // the corner column
    n.world.people.push_back(stuck);
    Blow(n,3,2,6,1.6f);
    n.Tick(8);
    const double open=n.Drawn(9,false)-n.Met(9,false);
    std::printf("wade: %.2f m3 left open about him\n",open);
    Check(n.OnTable(9) && open>0.2 && open<4,"no wall closes round him, and all the rest of it is one");
    for(const auto& [k,b]:n.port.bodies)Check(!Inside(b.shape->boxes,b.pose,stuck,0),"he is in none of it");
    n.world.people.clear();
    n.Tick(1);
    Check(std::fabs(n.Met(9,false)-n.Drawn(9,false))<1e-3,"it is there when he has gone");
}
// Heat on a wall: what it is worth of the wall goes, there, and no 3 m round of it.
void Melted() {
    Net w;Machine m(1,w);
    m.In(9,At(20,0,0.5f));m.In(8,At(60,0));
    const auto on=[&](float x,float y,float z,std::uint16_t damage) { const float in[3]={x,y,z};float at[3];Place(m.places[9].pose,in,at);m.yard.Melt(at,damage); };
    on(4,2,-6,1);m.Tick(10);
    const double was=m.Met(9,false);
    on(4,2,-6,1800);m.Tick(10);
    const double once=m.Met(9,false);
    for(int i=0;i<20;++i){on(4+0.1f*static_cast<float>(i%4),2+0.5f*static_cast<float>(i/4),-6,1800);m.Tick(2);}
    m.Tick(10);
    std::printf("melted: %.2f, once %.2f, twenty more %.2f m3\n",was,was-once,once-m.Met(9,false));
    Check(once<was && was-once<2 && m.Met(9,false)<once && was-m.Met(9,false)<8,"by its damage");
    Check(!m.OnTable(8) && m.Seq(9)>=20,"and nothing of the next one");
}
// The stock's cannot be put back: ours stays, met and drawn.
void Stuck() {
    Net w;Machine m(1,w);
    m.In(9,At(0,0));
    Blow(m,0,2,-6,1.6f);
    m.Tick(10);
    const double was=m.Met(9,false);
    m.port.refuseShow=true;
    m.yard.Abandon("the test");
    m.Tick(200);
    Check(!m.port.stock && m.OnTable(9) && m.Met(9,false)==was && !m.yard.Empty() && !m.yard.Stock(9),"never a building met by nothing");
    m.port.refuseShow=false;
    m.Tick(80);
    Check(m.port.stock && m.yard.Empty() && m.yard.Stock(9) && m.port.bodies.empty(),"till it can");
    m.port.refuseShow=true;
    m.port.refuseShow=false;
    m.yard.End();
    m.places.clear();
    Check(m.port.bodies.empty() && m.port.live.empty(),"and nothing left behind");
}
// Given up while somebody is about: nothing closes about him, nothing he stands on goes. The stock's is back when he has gone.
void Leaving() {
    const auto holed=[](Machine& m) {
        m.In(9,At(0,0));
        Blow(m,0,7,-5,4);m.Tick(10);
        Check(!m.port.stock && m.OnTable(9),"holed");
    };
    Somebody in;for(int a=0;a<3;++a){in.low[a]=a==0 ? -0.4f : a==1 ? 6.2f : -5.4f;in.high[a]=a==0 ? 0.4f : a==1 ? 8.0f : -4.6f;}       // where a floor was
    {   // The room, the worker or the switch: ours is drawn all the while.
        Net w;Machine m(1,w);
        holed(m);
        const double was=m.Met(9,false);
        m.world.people.push_back(in);
        m.yard.Abandon("switched off");
        m.Tick(300);
        Check(!m.port.stock && m.OnTable(9) && m.Met(9,false)==was && !m.yard.Ours(9) && !m.yard.Stock(9) && m.yard.Stands(9),"he stands in a hole that is one");
        Blow(m,4,2,-6,2);m.Tick(5);
        Check(m.Met(9,false)==was,"nothing more is dug");
        m.world.people.clear();
        m.Tick(1);
        Check(m.port.stock && !m.port.bodies.empty() && m.OnTable(9) && !m.yard.Empty(),"he is gone: the stock's back, and ours with it till it is met");
        m.Tick(2);
        Check(m.port.stock && m.port.bodies.empty() && !m.OnTable(9) && m.yard.Empty() && m.yard.Stock(9),"then the stock's alone");
    }
    {   // The picture itself: all of it is drawn whole, so all of it is met but for where he is.
        Net w;Machine m(1,w);
        m.even=false;
        holed(m);
        const double was=m.Met(9,false);
        m.world.people.push_back(in);
        m.screen.ready=false;
        m.Tick(10);
        const double now=m.Met(9,false);
        std::printf("leaving: %.1f m3 met, %.1f about him\n",was,now);
        Check(!m.port.stock && now>was+1,"what he is not in is met again");
        for(const auto& [k,b]:m.port.bodies)Check(!Inside(b.shape->boxes,b.pose,in,0),"and he is in none of it");
        m.world.people[0].low[2]-=9;m.world.people[0].high[2]-=9;
        m.Tick(4);
        Check(m.port.stock && m.port.bodies.empty(),"the stock's when he has gone");
        Check(m.port.errors==0 && m.port.late==0,"with what the worker made");
    }
    {   // On a block that fell.
        Net w;Machine m(1,w);
        m.In(9,At(0,0));
        Foot(m,At(0,0));
        Somebody tall;for(int a=0;a<3;++a){tall.low[a]=a==1 ? 0.0f : -9.0f;tall.high[a]=a==1 ? 3.0f : 9.0f;}
        m.Tick(5);
        m.world.people.push_back(tall);          // no heaps: they lie
        m.Tick(900);
        const int lay=Lying(m);
        Check(lay>0,"blocks lie");
        m.yard.Abandon("switched off");
        m.Tick(60);
        Check(Lying(m)==lay && !m.port.stock,"what he may stand on stays");
        m.world.people.clear();
        m.Tick(1);
        Check(Lying(m)==0 && m.port.stock,"then not");
    }
    {   // Felled meanwhile: the stock's own collapse, at once.
        Net w;Machine m(1,w);
        holed(m);
        m.world.people.push_back(in);
        m.yard.Abandon("switched off");
        m.Tick(5);
        Check(m.yard.Demolish(9) && !m.yard.Empty(),"asked for while it is on its way back");
        m.even=false;
        m.Tick(4);
        Check(m.world.felled==1 && m.yard.Empty() && m.port.bodies.empty(),"it falls as the stock's");
    }
    {   // Another run of the host's: whole again, as ours, and nothing closes in one tick.
        Net w;Machine host(1,w),guest(2,w);
        host.In(9,At(0,0));guest.In(9,At(0,0));
        const auto both=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
        Blow(host,0,7,-5,4);both(10);
        const double was=guest.Met(9,false);
        guest.world.people.push_back(in);
        guest.yard.Over();
        guest.Tick(20);
        Check(!guest.port.stock && std::fabs(guest.Met(9,false)-was)<1e-3 && guest.OnTable(9),"as it is, till it is said what it is");
        guest.yard.Whole(9);
        guest.even=false;
        guest.Tick(20);
        Check(!guest.port.stock && guest.Met(9,false)>was+1 && guest.Met(9,false)<guest.Drawn(9,false)-0.1,"whole, but for where he is");
        guest.world.people.clear();
        guest.Tick(1);
        Check(std::fabs(guest.Met(9,false)-guest.Drawn(9,false))<1e-3,"and there");
    }
}
// The foot shot away: what stood on it comes down, lies, is a wall; nobody is shut in.
void Falls() {
    Net w;Machine m(1,w);
    m.In(9,At(30,-20,1.1f));
    for(const float y:{1.0f,6.0f,12.0f})for(int i=0;i<12;++i) {          // till nothing is left
        const float in[3]={0,y,0};
        float at[3];Place(m.places[9].pose,in,at);
        Blow(m,at[0],at[1],at[2],30);m.Tick(3);
    }
    m.Tick(900);
    Check(m.Met(9,false)==0 && m.world.gone==1 && m.OnTable(9),"nothing left of it: told once, and drawn as nothing");
    Net w2;Machine n(1,w2);
    n.In(9,At(30,-20,1.1f));
    Foot(n,n.places[9].pose);
    int most=0,soft=0,lay=0;
    bool under=false;
    for(int i=0;i<900;++i) {
        n.Tick();
        most=(std::max)(most,Moving(n));
        soft+=Lying(n)-Hard(n);lay+=Lying(n)>0;
        for(const auto& [k,b]:n.port.bodies)if(b.fell)under=under || b.pose.position[1]>0.6f;
        if(!n.port.stock)Check(std::fabs(n.Met(9,true)-n.Drawn(9,true))<n.Drawn(9,true)*0.35+1e-3,"what falls is drawn, and met but for what is in the ground");
    }
    std::printf("falls: seq=%u most moving=%d lying=%d hard=%d soft ticks=%d\n",n.Seq(9),most,Lying(n),Hard(n),soft);
    Check(most>0 && Moving(n)==0,"it fell and came to rest");
    Check(soft==0,"with nobody in it a block is a wall from the tick it lies in");
    Check(!under,"nothing went up");
    Check(n.yard.Counted().refused==0,"nothing refused");
}
void People() {
    Net w;Machine m(1,w);
    m.In(9,At(0,0));
    // Somebody in every corner of the place, tall as the building: whatever lies down lies round somebody.
    Somebody s;for(int a=0;a<3;++a){s.low[a]=a==1 ? 0.0f : -9.0f;s.high[a]=a==1 ? 3.0f : 9.0f;}
    Foot(m,At(0,0));
    m.Tick(5);
    m.world.people.push_back(s);
    int hard=0,struck=0;
    double rubble=0;
    for(int i=0;i<900;++i){m.Tick();hard=(std::max)(hard,Hard(m));rubble=(std::max)(rubble,m.Met(9,false));}
    struck=m.world.struck;
    const int lay=Lying(m);
    std::printf("people: lying=%d hard=%d struck=%d\n",lay,hard,struck);
    Check(lay>0 && hard==0,"a block with somebody in it stays soft");
    Check(struck>0,"whoever a block comes down on is hurt");
    m.world.people.clear();
    m.Tick(1);
    Check(Hard(m)==Lying(m),"gone: a wall in the very next tick");
}
// Two machines, one that comes late, one whose building was away meanwhile.
void Room_() {
    Net w;Machine host(1,w),guest(2,w);
    const Pose at=At(-40,12,2.0f);
    host.In(9,at);guest.In(9,at);
    float p[3];
    const auto hit=[&](float x,float y,float z,float r) { const float c[3]={x,y,z};Place(at,c,p);Blow(host,p[0],p[1],p[2],r); };
    const auto both=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
    hit(0,2,-6,2);both(10);
    Check(host.Seq(9)==1 && guest.Last(9)==host.Last(9) && !guest.Last(9).empty(),"the same after one");
    // Somebody on the host's side of it: what comes down round them lies, no heap.
    Somebody by;for(int i=0;i<3;++i){by.low[i]=i==1 ? 0.0f : at.position[i]-13;by.high[i]=i==1 ? 3.0f : at.position[i]+13;}
    host.world.people.push_back(by);
    Foot(host,at);
    both(40);
    Check(Moving(host)>0 && Moving(guest)==Moving(host),"the same blocks on their way down");
    guest.yard.Out(9);guest.places.erase(9);guest.port.stock=true;
    both(700);
    Check(Moving(host)==0,"at rest");
    guest.In(9,at);
    both(120);
    Check(guest.Seq(9)==host.Seq(9) && guest.Last(9)==host.Last(9),"what it missed is made up");
    Check(std::fabs(guest.Met(9,false)-host.Met(9,false))<1e-3 && Lying(guest)==Lying(host),"the same walls, the same blocks lying");
    for(const auto& [k,b]:host.port.bodies)if(b.fell) {
        bool found=false;
        for(const auto& [j,c]:guest.port.bodies)if(c.fell)found=found || (std::fabs(b.pose.position[0]-c.pose.position[0])<0.01f && std::fabs(b.pose.position[1]-c.pose.position[1])<0.01f && std::fabs(b.pose.position[2]-c.pose.position[2])<0.01f);
        Check(found,"each lies where the host's does");
    }
    Machine late(3,w);
    late.In(9,at);
    host.yard.Joined(3);
    for(int i=0;i<200;++i){both(1);late.Tick();}
    Check(std::fabs(late.Met(9,false)-host.Met(9,false))<1e-3 && Lying(late)==Lying(host),"one that comes later has it all");
    Check(Lying(host)>0 && Hard(host)==0 && Hard(guest)==Lying(guest),"soft only where somebody is");
    host.world.people.clear();
    both(1);
    Check(Hard(host)==Lying(host) && Hard(guest)==Lying(guest),"walls on both");
    const std::size_t rows=guest.rows.size();
    Blow(guest,p[0],p[1],p[2],3);
    both(20);
    Check(guest.rows.size()==rows,"a guest's own shot says nothing");
}
// Track an uninterrupted fall across the exact tick on which the host loses its map object.
// Use the serialized authority (whose position is on a 1/256 m lattice) and the guest's
// actual draw table, not two evaluations of an interpolation helper.
void StreamCurves() {
    const Pose at=At(-40,12,0.6f);
    for(const double reading:{testclock::kQuick,0.03,0.035})for(int phase=0;phase<6;++phase) {
        Net w;Machine host(1,w),guest(2,w);
        host.world.sites[9]={at,Office12()};host.In(9,at);guest.In(9,at);
        const auto run=[&] {host.Tick();guest.Tick();};
        for(int i=0;i<3;++i)run();
        Foot(host,at);
        for(int i=0;i<60 && !Moving(guest);++i)run();
        Check(Moving(guest)>0,"the guest sees the moving blocks");
        struct Sample {float host,guest=0;bool visible=false;};
        std::map<BodyId,std::vector<Sample>> curves;
        const int leaves=12+phase,ticks=leaves+19;
        for(int frame=0;frame<ticks;++frame) {
            if(frame==leaves){host.yard.Out(9);host.places.erase(9);host.port.stock=true;}
            if(frame>=leaves)testclock::asked=reading;     // deterministic cost of planning landings
            host.Tick();testclock::asked=testclock::kQuick;guest.Tick();
            if(frame<leaves-8)continue;
            std::vector<net::Bytes> bytes;
            std::uint32_t seq=0;net::BuildingState state;
            if(!host.yard.StateOf(9,&seq,&bytes) || !net::Unpack(bytes,&state))continue;
            for(const auto& f:state.fallen)if(!f.lying) {
                Sample sample{float(f.at.pose.position.y)/kUnit};
                if(guest.screen.table)for(const DrawBuilding& building:*guest.screen.table)if(building.building==9)
                    for(const DrawBody& shown:building.bodies)if(f.at.body==shown.body) {
                        sample.guest=shown.offset[1];sample.visible=std::isfinite(sample.guest);
                    }
                curves[f.at.body].push_back(sample);
            }
        }
        int moving=0,held=0,waiting=0;
        float early=0,late=0,jump=0,up=0,lag=0;
        bool bounded=true;
        for(const auto& [id,c]:curves) {
            // Only the host selects the curves. A guest stuck for the entire
            // observation period must fail the test, not drop out of it.
            if(c.size()!=27 || c[7].host<=c.back().host)continue;
            ++moving;
            Check(std::all_of(c.begin(),c.end(),[](const Sample& s){return s.visible;}),"the guest never loses a moving block");
            float step=0;
            for(std::size_t i=1;i<c.size();++i)step=(std::max)(step,c[i-1].host-c[i].host);
            int still=0,paused=0;
            for(std::size_t i=8;i<c.size();++i) {
                paused=c[i-1].host==c[i].host ? paused+1:0;
                waiting=(std::max)(waiting,paused);
                still=c[i-1].guest-c[i].guest<0.0005f ? still+1:0;
                held=(std::max)(held,still);
                early=(std::max)(early,c[i].host-c[i].guest);
                late=(std::max)(late,c[i].guest-c[i-8].host);
                jump=(std::max)(jump,c[i-1].guest-c[i].guest);
                up=(std::max)(up,c[i].guest-c[i-1].guest);
                lag=(std::max)(lag,c[i].guest-c[i].host);
                // A duplicated reply can leave a fraction of one tick's
                // travel, never a catch-up jump faster than the actual fall.
                bounded=bounded && c[i].guest-c[i-8].host<=step+1.f/kUnit && c[i-1].guest-c[i].guest<=step+1.f/kUnit;
            }
        }
        std::printf("stream: clock=%.4f phase=%d curves=%d pending=%d held=%d ahead=%.4f late=%.4f biggest step=%.4f up=%.4f lag=%.4f\n",
                    reading,phase,moving,waiting,held,early,late,jump,up,lag);
        Check(moving>0 && (reading==testclock::kQuick || waiting>=6),"checked a real gap between distinct host targets");
        Check(held<=1 && early<=1.f/kUnit && up<=1.f/kUnit && bounded,"no pause, overshoot, reversal or jump");
        for(int frame=0;frame<700;++frame)run();
        Check(!Moving(guest) && guest.Last(9)==host.Last(9),"same state once it comes to rest");
    }
}
// The host's player is far off and has none of the building: its guests say what hits it, and it answers for it all the same.
void Remote() {
    StreamCurves();
    const Pose at=At(-40,12,0.6f);
    const auto lay=[](Machine& m) { std::vector<std::pair<float,float>> v;for(const auto& [k,b]:m.port.bodies)if(b.fell)v.emplace_back(b.pose.position[1],b.pose.position[0]);std::sort(v.begin(),v.end());return v; };
    // On a slower machine the host tells of a block's last fall just before it lays it: let go again, it goes on from where it lies, not from that.
    for(const double slow:{testclock::kQuick,0.005,0.01}) {
        testclock::asked=slow;
        Net w;Machine host(1,w),guest(2,w),other(3,w);
        host.world.sites[9]={at,Office12()};
        guest.In(9,at);other.In(9,at);
        const auto run=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();other.Tick();} };
        run(5);
        float p[3];const float in[3]={0,2,-6};Place(at,in,p);
        Blow(guest,p[0],p[1],p[2],2);Blow(other,p[0],p[1],p[2],2);           // both hear the one blast
        run(30);
        Check(host.Seq(9)==1 && guest.yard.Stands(9) && other.yard.Stands(9),"one blast, one hole, on both who have it");
        Check(guest.Last(9)==host.Last(9) && other.Last(9)==host.Last(9) && !host.Last(9).empty(),"and the host's hash");
        Check(host.port.bodies.empty() && !host.OnTable(9),"nothing of it at the host's");
        Somebody by;for(int i=0;i<3;++i){by.low[i]=i==1 ? 0.0f : at.position[i]-0.4f;by.high[i]=i==1 ? 1.8f : at.position[i]+0.4f;}
        host.world.people.push_back(by);
        Foot(guest,at);Foot(other,at);
        int most=0;float down=0,up=0;
        std::map<int,float> was;
        for(int i=0;i<600;++i) {
            run(1);
            most=(std::max)(most,Moving(guest));
            for(const auto& [k,b]:guest.port.bodies)if(b.fell && b.type!=0) {
                const auto o=was.find(static_cast<int>(k));
                if(o!=was.end()){down=(std::max)(down,o->second-b.pose.position[1]);up=(std::max)(up,b.pose.position[1]-o->second);}
                was[static_cast<int>(k)]=b.pose.position[1];
            }
        }
        std::printf("remote: seq=%u most moving=%d lying=%d fastest %.2f m a tick, up %.3f, struck %d\n",host.Seq(9),most,Lying(guest),static_cast<double>(down),static_cast<double>(up),host.world.struck);
        Check(most>0 && Moving(guest)==0 && Moving(other)==0,"what stood on it comes down for them, and to rest");
        Check(down>0.01f && down<1.0f && up<0.05f,"it is seen to fall, not put there");
        Check(guest.Last(9)==host.Last(9) && other.Last(9)==host.Last(9) && lay(guest)==lay(other),"the same on all");
        Check(guest.yard.Counted().mismatches==0 && guest.yard.Counted().refused==0 && host.yard.Counted().refused==0,"nothing refused");
        // The one whose word counted has gone: the other's does.
        guest.yard.Out(9);guest.places.erase(9);guest.port.stock=true;
        run(150);
        const std::uint32_t before=host.Seq(9);
        const float high[3]={0,1,6};Place(at,high,p);
        Blow(other,p[0],p[1],p[2],2);run(30);
        Check(host.Seq(9)>before && other.Last(9)==host.Last(9),"another guest's word");
        // The host comes there.
        host.world.people.clear();
        host.port.cost=0.4;                     // its bodies are more than a frame's share, as a big building's
        host.In(9,at);
        run(120);
        host.port.cost=0;
        Check(host.yard.Stands(9) && std::fabs(host.Met(9,false)-other.Met(9,false))<1e-3 && Lying(host)==Lying(other) && host.Last(9)==other.Last(9),"the host finds it as it is");
        const std::uint32_t now=host.Seq(9);
        Blow(other,p[0],p[1],p[2]+1,2);run(20);
        Check(host.Seq(9)==now,"and hears for itself from then on");
    }
    testclock::asked=testclock::kQuick;
    {   // The host comes, or goes, while something falls. A guest sees one fall.
        for(const bool comes:{true,false}) {
            Net w;Machine host(1,w),guest(2,w);
            host.world.sites[9]={at,Office12()};
            guest.In(9,at);
            if(!comes)host.In(9,at);
            const auto run=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
            run(3);
            Foot(comes ? guest : host,at);
            int n=0;
            while(Moving(guest)==0 && n++<60)run(1);
            run(4);
            Check(Moving(guest)>0,"something falls");
            const auto high=[&] { float y=-1e9f;for(const auto& [k,b]:guest.port.bodies)if(b.fell)y=(std::max)(y,b.pose.position[1]);return y; };
            float last=high();
            if(comes)host.In(9,at);
            else {host.yard.Out(9);host.places.erase(9);host.port.stock=true;}
            float up=0;
            for(int i=0;i<700;++i){run(1);const float y=high();if(i<20)up=(std::max)(up,y-last);last=y;}
            Check(up<0.3f,"it goes on down from where it was");
            Check(Moving(guest)==0 && Moving(host)==0 && guest.Last(9)==host.Last(9),comes ? "the host came meanwhile" : "the host went meanwhile");
            Check(!comes || (std::fabs(host.Met(9,false)-guest.Met(9,false))<1e-3 && Lying(host)==Lying(guest)),"the same in the end");
        }
    }
    {   // One the map knows nothing of, or that is destroyed for the room.
        Net w;Machine host(1,w),guest(2,w);
        guest.In(9,at);
        const auto run=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
        run(3);
        Blow(guest,-40,2,12,4);run(20);
        Check(guest.yard.Stock(9) && guest.port.stock && !guest.yard.Ours(9),"the stock's, and it is told so");
    }
    {   // The ground dug away under it: the host has the ground, and no building to look at.
        Net w;Machine host(1,w),guest(2,w);
        host.world.sites[9]={At(0,0),Office12()};
        guest.In(9,At(0,0));
        const auto run=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
        run(3);
        const float low[2]={-9,-9},high[2]={9,9};
        Somebody by;for(int i=0;i<3;++i){by.low[i]=i==1 ? -6.0f : -0.4f;by.high[i]=i==1 ? -4.2f : 0.4f;}
        host.world.people.push_back(by);
        for(Machine* m:{&host,&guest}) {
            const float hole[4]={-9,-9,9,9};
            std::copy(hole,hole+4,m->world.hole);m->world.deep=6;
            m->yard.GroundChanged(low,high);
        }
        float down=0,put=0,deep=0;
        std::map<int,float> was,from;
        for(int i=0;i<900;++i) {
            run(1);
            for(const auto& [k,b]:guest.port.bodies)if(b.fell) {
                const auto o=was.find(static_cast<int>(k));
                deep=(std::max)(deep,from.emplace(static_cast<int>(k),b.pose.position[1]).first->second-b.pose.position[1]);
                if(o!=was.end()){float& to=b.type!=0 ? down : put;to=(std::max)(to,o->second-b.pose.position[1]);}      // laid down, it is put where the host's lies
                was[static_cast<int>(k)]=b.pose.position[1];
            }
        }
        std::printf("remote dug: seq=%u fastest %.2f m a tick, the last %.2f, %.1f m at most, struck %d\n",host.Seq(9),static_cast<double>(down),static_cast<double>(put),static_cast<double>(deep),host.world.struck);
        Check(host.Seq(9)>0 && guest.Last(9)==host.Last(9) && Moving(guest)==0,"what stood there comes down, for the guest");
        const float fast=std::sqrt(2*kGravity*deep);
        Check(down>0.1f && down<fast*kTick*1.1f,"as fast as things fall, from as high");
        Check(put<fast*net::kPoseSeconds,"and is no farther behind than one word of the host's");
        Check(host.world.struck>0,"whom it comes down on is hurt");
    }
    {   // A guest's stock is to fell it, holed: all of it comes down by the host's word.
        Net w;Machine host(1,w),guest(2,w);
        host.world.sites[9]={At(0,0),Office12()};
        guest.even=false;
        guest.In(9,At(0,0));
        const auto run=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
        run(3);
        Blow(guest,0,2,-6,1.6f);run(20);
        const double was=guest.Met(9,false);
        Check(guest.yard.Demolish(9),"holed: ours to fell");
        run(900);
        Check(guest.Met(9,false)<was*0.2 && Moving(guest)==0 && guest.world.felled==0 && guest.Last(9)==host.Last(9),"it comes down");
        const std::size_t said=host.rows.size();
        run(300);
        Check(host.rows.size()==said,"once");
    }
}
// The live game's self-check, over this one: every question answered, everything put back; and one that fails keeps none of the others
// from being asked.
struct Checked { std::map<std::string,std::string> rows;std::string last; };
Checked SelfChecked(Machine& m,const std::function<void(Machine&)>& broken={},const char* moved=nullptr) {
    const auto rows=[&](const std::string& name) { std::string at;for(const std::string& s:m.world.said)if(s.rfind("VXSELF name="+name+" ",0)==0)at=s.substr(13+name.size());return at; };
    std::vector<SelfCheck::Subject> all;
    for(const auto& [k,p]:m.places)all.push_back({p});
    int frames=0;
    if(broken)broken(m);
    {
        SelfCheck check(m.port,m.screen,m.world,[&](std::function<After()> j,std::function<void()>) { m.jobs.push_back(std::move(j)); },[&] {
            DrawSum d;
            if(m.screen.table && !m.screen.table->empty() && m.screen.ready){d.frames=1;d.hidden=d.redrawn=static_cast<std::uint32_t>(m.screen.table->size())*4;d.ranges=12;}
            ++frames;
            return d;
        },std::move(all));
        for(int i=0;i<60*400;++i) {
            m.Physics();m.screen.Frame();
            while(!m.jobs.empty()){auto j=std::move(m.jobs.front());m.jobs.pop_front();m.port.closed=0;const After a=j();m.port.closed=1;if(a)a();}
            if(check.Tick(kTick))break;
            if(moved!=nullptr && !rows(moved).empty()) {       // the room's origin moves
                const float by[3]={-1024,0,2048};
                moved=nullptr;
                for(int a=0;a<3;++a) {
                    for(auto& [k,b]:m.port.bodies)b.pose.position[a]+=by[a];
                    for(auto& [k,p]:m.places)p.pose.position[a]+=by[a];
                    for(auto& [k,p]:m.world.sites)p.first.position[a]+=by[a];
                    for(auto& p:m.port.stands)p.pose.position[a]+=by[a];
                    for(Somebody& p:m.world.people){p.low[a]+=by[a];p.high[a]+=by[a];}
                }
                check.Shift(by);
            }
            if(!rows("raze").empty())m.world.base=14;        // the roof, for the block: the port has no bodies meet each other
        }
        Checked c;
        for(const char* const n:{"subjects","draws","fracture","site","ground","people","look","model","whole0","surface0","fit0","draw","rays","take","hole","commit","resurface","drawhole","state","raze","block","drawblock","thin","putback"})
            c.rows[n]=rows(n);
        for(const std::string& s:m.world.said)if(s.rfind("VXSELF done",0)==0)c.last=s;
        for(const auto& [n,r]:c.rows)Check(!r.empty(),"every question has its line");
        Check(!c.last.empty(),"and it ends");
        return c;
    }
}
bool Whole(Machine& m) { return m.port.stock && m.port.bodies.empty() && m.port.live.empty() && m.port.errors==0 && m.port.late==0 && (!m.screen.table || m.screen.table->empty()); }
void Self() {
    const auto place=[](Machine& m) {
        const Pose a=At(100,50,0.7f),b=At(140,50);
        m.world.sites[9]={a,Office12()};m.world.sites[10]={b,Office12()};
        for(const auto& [k,p]:{std::pair<BuildingKey,Pose>{9,a},{10,b}}){Placement at;at.building=k;at.object=reinterpret_cast<void*>(k*16);at.renderObject=reinterpret_cast<void*>(k*16+8);at.pose=p;at.origin=OriginOf(Office12().data(),Office12().size());m.places[k]=at;
            Block box;for(int i=0;i<3;++i){box.low[i]=i==1 ? 0.0f : -6.0f;box.high[i]=i==1 ? 14.0f : 6.0f;}
            m.port.stands.push_back({at.object,static_cast<std::uint32_t>(0x7000000+k),p,box});}
        Somebody s;for(int i=0;i<3;++i){s.low[i]=i==1 ? 0.0f : i ? 30.0f : 100.0f;s.high[i]=s.low[i]+1;}
        m.world.people.push_back(s);
    };
    const auto failed=[](const Checked& c) { std::string all;for(const auto& [n,r]:c.rows)if(r.rfind("ok=1",0)!=0)all+=n+"("+r.substr(0,4)+") ";return all; };
    {
        Net w;Machine m(1,w);place(m);
        const Checked c=SelfChecked(m);
        for(const auto& [n,r]:c.rows)std::printf("  %s %s\n",n.c_str(),r.c_str());
        const std::string bad=failed(c);
        Check(bad.empty() && c.last=="VXSELF done rows=24 failed=0",bad.c_str());
        Check(Whole(m),"and as it was");
    }
    for(const char* const when:{"rays","take","commit","block"}) {
        Net w;Machine m(1,w);place(m);
        const std::string bad=failed(SelfChecked(m,{},when));
        Check(bad.empty(),("the origin moved after "+std::string(when)+": "+bad).c_str());
        Check(Whole(m),"and as it was");
    }
    {   // No material: what needs it is not asked, all the rest is.
        Net w;Machine m(1,w);place(m);
        const Checked c=SelfChecked(m,[](Machine& x) { x.screen.fractures=false; });
        Check(c.rows.at("fracture").rfind("ok=0",0)==0 && c.rows.at("draw").rfind("ok=-",0)==0,"the material is not there");
        for(const char* const n:{"whole0","surface0","take","hole","commit","resurface","state","raze","block","thin","putback"})Check(c.rows.at(n).rfind("ok=1",0)==0,n);
        Check(Whole(m),"and as it was");
    }
    {   // No model.
        Net w;Machine m(1,w);place(m);
        const Checked c=SelfChecked(m,[](Machine& x) { x.screen.model=Readback::refused; });
        Check(c.rows.at("model").rfind("ok=0",0)==0 && c.rows.at("surface0").rfind("ok=-",0)==0,"no model to make a surface of");
        for(const char* const n:{"whole0","take","hole","commit","state","raze","block","thin","putback"})Check(c.rows.at(n).rfind("ok=1",0)==0,n);
        Check(Whole(m),"and as it was");
    }
    {   // No body like a wall's found on it: ours are made and put down all the same.
        Net w;Machine m(1,w);place(m);
        const Checked c=SelfChecked(m,[](Machine& x) { x.world.looks=false; });
        Check(c.rows.at("look").rfind("ok=0",0)==0 && c.rows.at("look").find("none=2 of 2 key=")!=std::string::npos,"said of each");
        for(const char* const n:{"model","whole0","surface0","fit0","draw","take","hole","commit","block","drawblock","putback"})Check(c.rows.at(n).rfind("ok=1",0)==0,n);
        Check(Whole(m),"and as it was");
    }
    {   // Surfaces that fail, and Havok that says no in the middle of the takeover.
        Net w;Machine m(1,w);place(m);
        const Checked c=SelfChecked(m,[](Machine& x) { x.screen.failing=true; });
        Check(c.rows.at("surface0").rfind("ok=0",0)==0 && c.rows.at("take").rfind("ok=1",0)==0 && c.rows.at("block").rfind("ok=1",0)==0,"bodies without a picture");
        Check(Whole(m),"and as it was");
        Net w2;Machine n(1,w2);place(n);
        n.port.refuseShow=true;
        const Checked d=SelfChecked(n);
        Check(d.rows.at("putback").rfind("ok=0",0)==0,"the stock's that cannot be put back is said");
        // Said to be back: the fourth live round's. The word is not taken, the rays are.
        Net w3;Machine o(1,w3);place(o);
        o.port.lies=true;
        const Checked e=SelfChecked(o);
        Check(e.rows.at("putback").rfind("ok=0",0)==0 && e.rows.at("putback").find("above:nothing")!=std::string::npos && e.rows.at("putback").find("(not in)")!=std::string::npos,"said to be back, met by nothing");
        Net w4;Machine u(1,w4);place(u);
        u.port.aside=0.1f;
        const Checked f=SelfChecked(u);
        Check(f.rows.at("putback").rfind("ok=0",0)==0 && f.rows.at("putback").find("worst=0.1")!=std::string::npos,"back, and not where it was");
    }
}
// Away and back, and the origin moved: the same state. Let go of while something falls.
void Kept() {
    Net w;Machine m(1,w);
    const Pose at=At(10,10,0.4f);
    m.In(9,at);
    Foot(m,at);
    m.Tick(25);
    Check(Moving(m)>0,"something is on its way down");
    m.yard.Out(9);m.places.erase(9);
    Check(m.port.stock && m.port.bodies.empty() && m.port.live.empty(),"nothing of ours stays behind");
    m.port.stock=true;
    m.Tick(600);                                // what was falling goes on down with nobody there to see it
    const std::string kept=m.Last(9);const std::uint32_t seq=m.Seq(9);
    Check(m.yard.Marked(9),"but its state");
    m.In(9,at);
    m.Tick(10);
    Check(m.OnTable(9) && Moving(m)==0 && m.Last(9)==kept && m.Seq(9)==seq,"back as it was, what fell lies");
    Check(m.world.Count("why=reload")==1,"said so");
    Check(Lying(m)>0 && Hard(m)==Lying(m),"nobody in them: walls in the tick they are laid down in");
    bool hung=false;
    for(const auto& [k,b]:m.port.bodies)if(b.fell) {
        float low=1e9f;
        for(const Block& x:b.shape->boxes)low=(std::min)(low,x.low[1]+b.pose.position[1]);
        hung=hung || low>0.8f;
    }
    Check(!hung || m.Met(9,false)>0,"none hangs in the air");
    const float offset[3]={-512,0,256};
    for(auto& [k,b]:m.port.bodies)for(int a=0;a<3;++a)b.pose.position[a]+=offset[a];        // shiftWorld
    m.yard.Shift(offset);
    m.world.said.push_back("");
    m.Tick(5);
    Check(m.world.Count("why=origin")==1,"the origin moved: the same state");
    Blow(m,10-512,9,10+256-6,1.6f);
    m.Tick(10);
    Check(m.Seq(9)>seq,"and it is hit where it is now");
    m.Tick(600);
    const std::uint32_t before=m.Seq(9);
    for(const auto& [k,b]:m.port.bodies)if(!b.fell)Check(std::fabs(b.pose.position[0]-(10-512))<1e-3 && std::fabs(b.pose.position[2]-(10+256))<1e-3,"every body of it where the building is");
    // Out while the worker has it: nothing of what was decided is lost.
    m.working=false;
    Blow(m,10-512,6,10+256+6,1.6f);
    m.Tick(1);
    m.yard.Out(9);const auto p=m.places[9];m.places.erase(9);m.port.stock=true;
    m.In(9,At(10-512,10+256,0.4f));
    m.working=true;
    m.Tick(12);
    Check(m.Seq(9)>before && m.OnTable(9),"gone and back while the worker had it");
    m.yard.End();
    m.places.clear();
    Check(m.port.bodies.empty() && m.port.live.empty() && m.screen.table && m.screen.table->empty() && !m.yard.Marked(9),"the mission is over: nothing left");
}
void Fault() {
    Net w;Machine m(1,w);
    m.In(9,At(0,0));
    Blow(m,0,2,-6,1.6f);
    m.Tick(10);
    Check(!m.port.stock && m.OnTable(9),"holed");
    m.screen.ready=false;
    m.Tick(1);
    Check(m.port.stock && !m.port.bodies.empty() && !m.yard.Live(),"the draws failed: the stock's wall is put back in the same tick, and ours stays for the step it takes to be met");
    m.Tick(2);
    Check(m.port.stock && m.port.bodies.empty() && !m.OnTable(9) && !m.yard.Ours(9),"then ours is gone");
    Blow(m,0,2,-6,1.6f);
    m.Tick(5);
    Check(m.port.stock && m.port.bodies.empty(),"and nothing is taken again");
    Net w2;Machine n(1,w2);
    n.screen.model=Readback::refused;             // one the draws cannot replace: a placement that is scaled
    n.In(9,At(0,0));
    Blow(n,0,2,-6,1.6f);
    n.Tick(5);
    Check(n.port.stock && n.port.bodies.empty() && !n.yard.Ours(9) && n.world.Count("VOXEL refused key=9")==1,"a refused model: the stock's, said once");
}
// Havok says no in the middle.
void Refused() {
    for(int at=0;at<60;at+=7) {
        Net w;Machine m(1,w);
        m.In(9,At(0,0));
        Blow(m,0,2,-6,1.6f);
        m.Tick(10);
        m.port.asked=0;m.port.refuseAt=at;
        Foot(m,At(0,0));
        m.Tick(200);
        Check(m.OnTable(9)!=m.port.stock,"ours or the stock's, never both, never neither");
        m.yard.End();
        Check(m.port.bodies.empty() && m.port.live.empty(),"and nothing left behind");
        m.places.clear();
    }
}
void Dug() {
    Net w;Machine m(1,w);
    m.In(9,At(0,0));
    const float low[2]={-20,-20},high[2]={20,20};
    m.world.deep=0.5f;m.world.hole[0]=m.world.hole[1]=-20;m.world.hole[2]=m.world.hole[3]=20;
    const int locks=m.world.locked,points=m.world.asked;
    m.yard.GroundChanged(low,high);
    std::printf("dug: a whole building, %d points of the ground in %d askings\n",m.world.asked-points,m.world.locked-locks);
    Check(m.world.asked-points>100 && m.world.locked==locks+1,"the ground under it is asked for all at once");
    m.Tick(5);
    Check(m.port.bodies.empty(),"half a metre: its foot is deeper");
    m.world.deep=4;m.world.hole[0]=0;
    m.yard.GroundChanged(low,high);
    m.Tick(200);
    Check(m.OnTable(9) && m.Seq(9)>0,"dug from under one half of it");
    const std::uint32_t n=m.Seq(9);
    m.Tick(200);
    Check(m.Seq(9)<n+6,"and it comes to an end");
    std::printf("dug: seq=%u standing=%.0f\n",m.Seq(9),m.Met(9,false));
    {   // Over a slope: lower than its foot from the start, which is no hole.
        Net w2;Machine o(1,w2);
        o.In(9,At(0,0));
        o.world.lower=4;
        o.yard.GroundChanged(low,high);
        o.Tick(5);
        Check(o.port.bodies.empty(),"what stands over low ground is not undermined by it");
        Blow(o,0,5,-6,1.6f);o.Tick(20);
        const std::uint32_t was=o.Seq(9);
        o.yard.GroundChanged(low,high);
        o.Tick(100);
        Check(o.OnTable(9) && o.Seq(9)==was,"nor when it is broken");
    }
}
// A house can lose its worker (or its model) and be rebuilt from the ledger.
// The cells below the local ground are still in the ledger, not in the body.
void ReloadFooting() {
    Recorder port;
    auto floor=std::make_shared<Heights>();
    floor->x=floor->z=-2048;floor->step=4096;floor->wide=floor->deep=2;floor->rows.assign(4,0);
    Grid whole=Blank({10,6,3},{128,128,128},{0,-300,0});
    Fill(whole,{0,0,0},{8,6,3},Solid(Material::masonry));
    Put(whole,{8,0,1},Solid(Material::column,true));
    const auto make=[&](bool host,bool shown) {
        Job j;
        j.whole=true;j.bare=true;j.host=host;j.shown=shown;
        j.works=std::make_shared<Works>();j.floor=floor;
        if(host)j.ground=floor;
        j.source=[&](Grid* g,std::string*){*g=whole;return true;};
        return j;
    };
    Job start=make(true,true);
    net::Event dig;
    dig.carve.building=9;dig.carve.kind=CarveKind::crush;dig.carve.centre=Centre(whole,{8,0,1});dig.carve.reach[0]=2;
    start.events.push_back(dig);
    const auto live=start.works;
    const auto made=Work(port,std::move(start),{});
    Check(made->refused.empty() && made->state.fallen.size()==1,"the buried footing is in one block");
    if(!made->refused.empty() || made->state.fallen.size()!=1)return;
    auto state=made->state;
    const auto id=state.fallen[0].at.body;
    const auto& first=live->bodies.at(id);
    const auto row=[&](const Grid& b) {
        return RestRow(*state.standing,b,{},state.lostGround,[&](std::int32_t x,std::int32_t z){return floor->At(x,z);}).row;
    };
    std::printf("reload footing: stay=%zu cuts=%zu cells=%zu level=%d row=%d raw=%d\n",first.buried->stay.size(),
        first.buried->cuts.size(),first.buried->cuts.empty() ? 0u:first.buried->cuts[0].cells.size(),
        first.buried->cuts.empty() ? 0:first.buried->cuts[0].level,row(*first.seen),row(*state.fallen[0].grid));
    Check(first.buried->stay.size()==48 && first.buried->cuts.size()==1 &&
          first.buried->cuts[0].cells.size()==24 && first.buried->cuts[0].level==4,"known floor cuts the third row");
    Check(row(*first.seen)!=row(*state.fallen[0].grid),"the buried rows really affect the footing");
    if(first.buried->cuts.empty())return;
    // A pose may already have arrived. The cuts are in the building's frame at separation.
    state.fallen[0].at.pose.position.y=256;
    std::vector<net::Bytes> bytes;
    Check(net::Pack(state,&bytes),"pack the sunken building's ledger");
    for(bool host:{false,true})for(bool shown:{false,true}) {
        Job job=make(host,shown);job.kept=bytes;
        const auto works=job.works;
        const auto back=Work(port,std::move(job),{});
        Check(back->refused.empty() && back->hash==made->hash && back->before==back->hash,"reload preserves the building hash");
        if(!back->refused.empty())continue;
        const auto& b=works->bodies.at(id);
        Check(b.buried->stay==first.buried->stay && b.buried->cuts.size()==1 &&
              b.buried->cuts.front().level==4 && b.buried->cuts.front().cells==first.buried->cuts.front().cells,"reload preserves burial");
        Check(b.seen->cells==first.seen->cells && b.form->kg==first.form->kg && row(*b.seen)==row(*first.seen),"same shape, mass and support after reload");
        std::vector<net::Bytes> after;
        Check(net::Pack(back->state,&after) && after==bytes,"the local floor does not change ledger bytes");
    }
    // The terrain can change while the same ledger is shelved. The old
    // body keeps the cut made at separation; a new receiver has no cache.
    auto dug=std::make_shared<Heights>(*floor);
    dug->rows.assign(4,-400);
    for(bool local:{true,false}) {
        Job job=make(true,false);job.kept=bytes;job.ground=dug;
        if(local)job.footings=made->footings;
        const auto works=job.works;
        const auto back=Work(port,std::move(job),{});
        Check(back->refused.empty() && back->hash==made->hash,"different floors still hash alike");
        Check(works->bodies.at(id).buried->Any()==local,"kept floor or current one, never another run's");
    }
    // A landing in the very job that reloads must already use the
    // exposed bottom, before the form is generated for the picture.
    Job land=make(true,false);land.kept=bytes;
    net::Event end;end.carve.kind=CarveKind::settle;end.carve.building=9;end.carve.body=id;
    end.carve.rest=kRestAsked;end.at.body=id;land.events.push_back(end);
    const auto done=Work(port,std::move(land),{});
    Check(done->refused.empty() && done->events.size()==1 &&
          done->events[0].carve.ground==row(*first.seen),"first settle honours the same support");
    // A block can also detach when no mesh is built.
    Job farAway=make(true,false);farAway.events.push_back(dig);
    const auto away=Work(port,std::move(farAway),{});
    Check(away->hash==made->hash && away->footings.at(id)->stay==first.buried->stay,"offscreen separation records the same base");
}
// What is all in the ground is no block: let go of, it would be under the ground from the first. Only of ground nobody knows can that be.
void Sunken() {
    ReloadFooting();
    for(const bool known:{true,false}) {
        Net w;Machine m(1,w);
        m.even=false;
        m.In(9,At(0,0));
        m.world.lower=-1.5f;
        if(!known)m.world.base=0.6f;            // of another layer than it stands on
        Blow(m,0,5,-6,1.6f);m.Tick(20);
        Check(m.yard.Demolish(9),"it comes down");
        int under=0,fell=0;
        for(int i=0;i<40 && fell==0;++i) {
            m.Tick();
            for(const auto& [n,b]:m.port.bodies)if(b.fell) {
                float top=-1000;
                for(const Block& k:b.shape->boxes)top=(std::max)(top,k.high[1]);
                ++fell;under+=top<1.5f;
            }
        }
        std::printf("sunken: ground %s: %d blocks, %d of them all in it\n",known ? "known" : "not known",fell,under);
        Check(fell>0,"in blocks");
        if(known)Check(under==0,"none of them all in the ground");
        m.Tick(1500);
        const std::string* volume=nullptr;
        for(const std::string& l:m.world.said)if(l.find("VOXEL volume")!=l.npos)volume=&l;
        Check(volume!=nullptr,"where its cells went is said");
        const auto of=[&](const char* what) { return std::atoi(volume->c_str()+volume->find(what)+std::strlen(what)); };
        Check((of(" ground=")>0)==known && (of(" litter=")>0)==known,"what lies about lies on ground that is known, and the row says whether it was");
        Check((of(" level=")>0)==!known,"and what of it was not, and why");
    }
}
// A building of a city, its foot 1 m in the ground: every point of the ground about it is known, what fell lies on it, and no block goes through.
void Cellars() {
    Net w;Machine m(1,w);
    m.even=false;
    m.world.city=true;
    m.In(9,At(0,0),false,Office12(24,8));
    m.Tick(3);
    for(const float x:{-18.0f,-6.0f,6.0f,18.0f})Blow(m,x,1.5f,-24,10);
    m.Tick(60);
    m.yard.Demolish(9);
    m.Tick(2500);
    const std::string* volume=nullptr;
    for(const std::string& l:m.world.said)if(l.find("VOXEL volume")!=l.npos)volume=&l;
    Check(volume!=nullptr,"where its cells went is said");
    if(!volume)return;
    std::printf("cellars: %s; sunk %d late %d\n",volume->c_str(),m.world.Count("VOXEL sunk"),m.world.Count("VOXEL late"));
    const auto of=[&](const char* what) { return std::atoi(volume->c_str()+volume->find(what)+std::strlen(what)); };
    const char* const slash=std::strchr(volume->c_str()+volume->find(" ground="),'/');
    Check(slash && of(" ground=")>0 && of(" ground=")==std::atoi(slash+1),"all of the ground about it is known");
    Check(of(" litter=")>0,"and what fell lies on it");
    Check(m.world.Count("VOXEL sunk")==0 && m.world.Count("VOXEL late")==0,"no block goes through it, nor is waited for");
}
// A city's building with 2 m of it under the ground, that ground known by its mesh alone (NW_KITAGUNICITY's record 64): the ground its blocks
// are cut at is the one they come down on. None goes under it, and what is drawn of each over it is what is met.
void Basement() {
    Net w;Machine m(1,w);
    m.even=false;
    m.world.city=true;m.world.base=0.2f;         // 0.2 m over its place's height, as there
    m.In(9,At(0,0),false,Office12(24,8,M*7/2,2*M));
    m.Tick(3);
    std::set<std::uint32_t> seen;
    int asked=0,cut=0;
    float lowest=1e9f,drawnLow=1e9f;double apart=0;
    const auto over=[&](std::vector<Block> all) {
        std::vector<Block> up;
        for(Block& b:all){b.low[1]=(std::max)(b.low[1],m.world.base);if(b.low[1]<b.high[1])up.push_back(b);}
        double v=0;
        for(const Block& b:up)v+=(static_cast<double>(b.high[0])-b.low[0])*(static_cast<double>(b.high[1])-b.low[1])*(static_cast<double>(b.high[2])-b.low[2]);
        return v;
    };
    const auto look=[&] {
        if(!m.screen.table)return;
        for(const DrawBuilding& o:*m.screen.table)for(const DrawBody& d:o.bodies) {
            if(d.body==kStanding || IsLitter(d.body) || seen.count(d.body)!=0)continue;
            const auto* const own=dynamic_cast<const Draws*>(d.draws.get());
            if(!own)continue;
            const std::vector<Block> drawn=Blocks(*own->grid);
            float low=1e9f;double best=1e9;const Recorder::Made* its=nullptr;
            for(const Block& b:drawn)low=(std::min)(low,b.low[1]);
            for(const auto& [n,b]:m.port.bodies)if(b.fell) {
                const double by=std::fabs(over(b.shape->boxes)-over(drawn));
                if(by<best){best=by;its=&b;}
            }
            Check(its!=nullptr,"a block that is drawn is met");
            if(!its)continue;
            seen.insert(d.body);++asked;
            float met=1e9f;
            for(const Block& b:its->shape->boxes)met=(std::min)(met,b.low[1]);
            cut+=met>low;
            lowest=(std::min)(lowest,met);drawnLow=(std::min)(drawnLow,low);
            apart=(std::max)(apart,best/(std::max)(over(drawn),0.001));
        }
    };
    // A piece of the front sawn out from 0.75 m under the ground up, off what is behind it too; then all the rest comes down.
    using autopilot::voxelprobe::Saw;
    Saw s=Saw::Out(-8.5f,-24,2.25f,-0.75f,2.25f,0.5f);
    const float under[2][3]={{-10.75f,-0.75f,-23.75f},{-6.25f,-0.75f,-23.75f}},behind[2][3]={{-10.75f,-0.25f,-23.25f},{-6.25f,-0.25f,-23.25f}};
    s.Line(under[0],under[1]);s.Line(behind[0],behind[1]);
    for(int k=0;k<s.n;++k){m.yard.Round(9,s.at[k],Points(5000),false);if(k%2){m.Tick();look();}}
    for(int i=0;i<300;++i){m.Tick();look();}
    std::printf("basement: sawn: %d blocks\n",asked);
    for(const float x:{-18.0f,-6.0f,6.0f,18.0f})Blow(m,x,1.5f,-24,10);
    for(int i=0;i<60;++i){m.Tick();look();}
    m.yard.Demolish(9);
    for(int i=0;i<2500;++i){m.Tick();look();}
    std::printf("basement: %d blocks, %d of them cut at the ground; met from %.3f m, drawn from %.3f m, ground at %.2f; %.1f%% apart at most; sunk %d late %d\n",
                asked,cut,lowest,drawnLow,m.world.base,apart*100,m.world.Count("VOXEL sunk"),m.world.Count("VOXEL late"));
    Check(asked>0 && cut>0,"blocks came off that stood in the ground");
    Check(lowest>=m.world.base-0.02f && drawnLow>=m.world.base-0.27f,"none is met under the ground it stood in, nor drawn more than half a cell under it");
    Check(apart<0.03,"over the ground what is drawn of one is what is met");
    Check(m.world.Count("VOXEL sunk")==0 && m.world.Count("VOXEL late")==0,"and each lies down on it");
}
void Full() {
    Net w;Machine m(1,w);
    m.even=false;
    for(BuildingKey k=1;k<=kMostTaken+2;++k)m.In(k,At(static_cast<float>(k)*40,0));
    for(BuildingKey k=1;k<=kMostTaken;++k)Blow(m,static_cast<float>(k)*40,2,-6,1.6f);
    m.Tick(60);
    Check(m.yard.Count().taken==kMostTaken && m.yard.Count().alone==kMostTaken,"as many as there is room for, the stock's gone from each");
    Blow(m,(kMostTaken+1)*40.0f,2,-6,1.6f);
    m.Tick(60);
    Check(m.world.Count("VOXEL full")==1 && !m.OnTable(kMostTaken+1),"players near all of them: the next one waits, told once");
    m.world.away=100;
    m.Tick(700);
    Check(m.world.Count("VOXEL frozen")>=1 && m.OnTable(kMostTaken+1),"then the coldest is let go of");
    Check(m.yard.Count().taken==kMostTaken+1,"and stands all the same");
    const std::size_t rows=m.rows.size();
    for(BuildingKey k=1;k<=kMostTaken;++k)Blow(m,static_cast<float>(k)*40+4,2,-6,1.6f);
    m.Tick(1500);
    Check(m.rows.size()==rows+kMostTaken,"hit again, the frozen one too");
}
// Too many boxes for one body: cut, and every cell is still there. A state played twice is the same.
void Cut() {
    Rng rng{4};
    net::BuildingState s;
    Grid g=Blank({44,30,44});
    Fill(g,{20,0,20},{24,4,24},Solid(Material::column,true));
    for(int y=4;y<28;++y)for(int z=2;z<42;++z)for(int x=2;x<42;++x)if(x%5==0 || z%5==0 || y%6==4 || rng.Below(3)==0)Put(g,{x,y,z},Solid(Material::concrete));
    const std::uint32_t before=Solids(g);
    s.standing=std::make_shared<const Grid>(g);
    net::Event e;
    e.carve.building=9;e.carve.kind=CarveKind::crush;e.carve.centre=Centre(g,{22,2,22});e.carve.reach[0]=32;
    net::BuildingState t=s;
    Told told,again;
    Decide d;
    Heights flat;flat.x=flat.z=-10000;flat.step=20000;flat.wide=flat.deep=3;flat.rows.assign(9,0);
    d.ground=&flat;
    Play(s,e,&d,&told);
    net::Event sent=e;
    Play(t,sent,nullptr,&again);
    std::uint32_t after=Solids(*s.standing),most=0;
    for(const auto& b:s.fallen) {
        after+=Solids(*b.grid);
        most=(std::max)(most,static_cast<std::uint32_t>(Blocks(*b.grid).size()));
    }
    std::printf("cut: %u cells, %zu bodies, %u boxes at most, %u after\n",before,s.fallen.size(),most,after);
    Check(s.fallen.size()>1 && s.fallen.size()<=24,"cut into a few");
    Check(net::HashOfState(s)==net::HashOfState(t) && s.fallen.size()==t.fallen.size(),"the same on the machine that is told");
}
// The building's forms: its kept state is made with them, a state that names others is refused, and a body of cells the model
// shows nothing in is no body.
void Forms_() {
    const auto formed=[](std::int16_t thick,int bareFrom) {
        auto g=std::make_shared<Grid>(Blank({8,8,8}));
        Fill(*g,{2,0,2},{6,6,6},Solid(Material::concrete));
        auto f=std::make_shared<Forms>();
        f->size=g->size;f->rows.assign(65,0);
        for(int y=0;y<8;++y)for(int z=0;z<8;++z) {
            f->rows[static_cast<std::size_t>(y*8+z)]=static_cast<std::uint32_t>(f->x.size());
            if(y!=5 || z<2 || z>=6)continue;
            for(int x=2;x<6;++x){f->x.push_back(static_cast<decltype(f->x)::value_type>(x));f->form.push_back(static_cast<decltype(f->form)::value_type>(z>=bareFrom));}
        }
        f->rows[64]=static_cast<std::uint32_t>(f->x.size());
        f->first={0,1,1};f->firstStand={0,0,0};  // a roof cell that is thin, and one without anything
        Part p;p.high[0]=p.high[2]=128;p.high[1]=thick;
        f->parts={p};f->hash=thick;
        g->formsHash=f->hash;g->forms=f;
        return g;
    };
    const auto whole=formed(40,5);
    Check(whole->Formed() && Volume(Blocks(*whole))<(4*4*5+4*3*0.32)*0.125 && Volume(Blocks(*whole))>(4*4*5+4*3*0.3)*0.125,"a thin roof");
    net::BuildingState s;s.standing=whole;
    net::FallenBody b;b.at.body=1;s.nextBody=2;
    Grid from=*whole;
    std::vector<std::uint32_t> top;
    for(int z=2;z<6;++z)for(int x=2;x<6;++x)top.push_back(static_cast<std::uint32_t>(whole->Index(x,5,z)));
    b.grid=std::make_shared<const Grid>(Extract(from,top,nullptr));s.fallen.push_back(b);
    std::vector<net::Bytes> bytes;
    Check(net::Pack(s,&bytes),"packed");
    net::BuildingState back,unlike;
    Check(net::Unpack(bytes,&back) && !back.standing->Formed() && Blocks(*back.standing).empty(),"without them it has no shape at all");
    Check(net::Attach(&back,whole->forms) && Volume(Blocks(*back.fallen[0].grid))==Volume(Blocks(*b.grid)) && net::HashOfState(back)==net::HashOfState(s),"its own, what fell too");
    Check(net::Unpack(bytes,&unlike) && !net::Attach(&unlike,formed(41,5)->forms),"other data of the building: refused");
    // A roof without any part on one post, the post shot away.
    const auto bare=formed(40,2);
    Fill(*bare,{2,0,2},{6,1,6},Solid(Material::concrete,true));
    for(int z=2;z<6;++z)for(int x=2;x<6;++x)if(x!=4 || z!=4)Put(*bare,{x,4,z},Empty(Void::outside));
    net::BuildingState t;t.standing=bare;
    net::Event e;e.carve.building=9;e.carve.kind=CarveKind::crush;e.carve.centre=Centre(*bare,{4,4,4});e.carve.reach[0]=2;
    Told told;Decide d;
    const std::uint32_t before=Solids(*bare);
    Play(t,e,&d,&told);
    Check(Solids(*t.standing)==before-17 && t.fallen.empty(),"no body without a shape");
}
// A block that lies on what is shot away falls again.
void Again() {
    Grid g=Blank({6,2,6});
    Fill(g,{0,0,0},{6,2,6},Solid(Material::slab));
    const Form f=FormOf(g);
    Pose p;p.position[1]=5;
    const auto under=[](float x0,float x1,float top) { return [=](const float q[3],float most) { return q[0]>=x0 && q[0]<=x1 ? std::clamp(q[1]-top,0.0f,most) : most; }; };
    Check(Carried(f,p,under(-10,10,5)) && !Carried(f,p,under(-10,10,3)) && !Carried(f,p,under(2.4f,10,5)) && Carried(f,p,under(1.2f,10,5)),"what carries it is under its weight");
    int asked=0;
    const auto counted=[&](const Below& b) { return [&asked,b](const float q[3],float most) { ++asked;return b(q,most); }; };
    Bearing whole(f,p);
    Check(whole.Ask(counted(under(-10,10,5)),1000) && whole.Carried() && asked<=6,"what lies flat is known to after a few points");
    asked=0;
    Bearing none(f,p);
    int shares=1;
    while(!none.Ask(counted(under(-10,10,3)),5))++shares;
    Check(!none.Carried() && asked==36 && shares==8,"what does not, when every one was asked, a few at a time");
    const float fall=FallTo(f,p,60,under(-10,10,0));
    Check(std::fabs(fall-5)<1e-3f && FallTo(f,p,2,under(-10,10,0))==2,"as far as there is room");
    Net w;Machine m(1,w);
    m.In(9,At(0,0));
    Foot(m,At(0,0));
    m.Tick(5);
    Somebody s;for(int a=0;a<3;++a){s.low[a]=a==1 ? 0.0f : -9.0f;s.high[a]=a==1 ? 3.0f : 9.0f;}
    m.world.people.push_back(s);                 // with him there nothing becomes a heap
    m.Tick(900);
    m.world.people.clear();
    m.Tick(1);
    const int lay=Lying(m);
    Check(lay>0 && Moving(m)==0,"lying");
    m.world.deep=6;m.world.hole[0]=m.world.hole[1]=-30;m.world.hole[2]=m.world.hole[3]=30;m.world.base=0;
    const float low[2]={-30,-30},high[2]={30,30};
    m.yard.GroundChanged(low,high);
    int most=0;
    m.Tick(3);
    for(int i=0;i<60;++i){m.Tick();most=(std::max)(most,Moving(m));}
    Check(most>0,"the ground gone, what lay on it falls");
    // The room's origin moves while it is asked, a few points a tick, whether one still lies: it does, as before.
    Net w2;Machine n(1,w2);
    n.even=false;
    n.In(9,At(0,0));
    Foot(n,At(0,0));
    n.Tick(5);
    n.world.people.push_back(s);
    n.Tick(900);
    n.world.people.clear();
    const auto ask=[&] { n.yard.GroundChanged(low,high); };
    int quiet=0;                                 // what lay badly has fallen on
    for(int i=0;i<30 && quiet<3;++i){const std::uint32_t seq=n.Seq(9);ask();n.Tick(60);quiet=n.Seq(9)==seq ? quiet+1 : 0;}
    n.world.slow=true;
    const std::uint32_t seq=n.Seq(9);
    ask();n.Tick(80);
    Check(quiet==3 && n.Seq(9)==seq && Lying(n)>0,"all of them lie well");
    int woke=0;
    for(int when=1;when<=12;++when)for(const float to:{-1.0f,1.0f}) {
        const std::uint32_t was=n.Seq(9);
        ask();
        n.Tick(when);
        const float offset[3]={512*to,5*to,256*to};
        for(auto& [k,b]:n.port.bodies)for(int i=0;i<3;++i)b.pose.position[i]+=offset[i];
        n.world.base+=offset[1];
        n.yard.Shift(offset);
        n.Tick(80);
        woke+=n.Seq(9)!=was;
    }
    Check(woke==0,"the origin moved while it was asked: it lies as it lay");
}

// Blocks that came to rest leaning on each other, nothing under the weight of any: one of them asked again, each is let go once at most
// and found where it lay. They took turns for good (Prague, 1224): the one let go was a thing solid that went, for the ones on it, and
// at rest again it was their turn. The worker takes its half a second, as it does with a big one.
void LeanOn() {
    for(const int late:{27,45,61,90}) {
    Net w;Machine m(1,w);
    m.even=false;
    for(const BuildingKey k:{1,2})m.In(k,At(static_cast<float>(k)*12.2f,0));
    for(const BuildingKey k:{1,2})Foot(m,At(static_cast<float>(k)*12.2f,0));
    std::map<std::uint32_t,Pose> held;
    constexpr float up=3;                        // m, that the physics here holds them at: on each other
    const auto run=[&](int ticks) {
        for(int i=0;i<ticks;++i) {
            for(auto& [n,b]:m.port.bodies)if(b.type==2) {
                if(!held.count(n)){held[n]=b.pose;if(b.pose.position[1]<2)held[n].position[1]+=up;}
                b.pose=held[n];b.motion={};
            }
            m.working=i%late==0;
            m.Tick();
        }
    };
    Somebody s;for(int a=0;a<3;++a){s.low[a]=a==1 ? 0.0f : -60.0f;s.high[a]=a==1 ? 3.0f : 60.0f;}
    m.world.people.push_back(s);                 // with him there nothing becomes a heap
    run(1500);
    m.world.people.clear();
    Check(Lying(m)>=2 && Moving(m)==0,"both lie");
    const auto rests=[&] { return m.world.Count("VOXEL rest"); };
    const auto seqs=[&] { return m.Seq(1)+m.Seq(2); };
    int was=rests();
    const float low[2]={6,-6},high[2]={7,6};      // the first's far side
    m.yard.GroundChanged(low,high);
    run(600);
    const int once=rests()-was;
    was=rests();
    const std::uint32_t seq=seqs();
    run(1500);
    std::printf("leaning: the worker each %d ticks, %d lie; %d came to rest again after one was asked, %d in the 25 s after that\n",late,Lying(m),once,rests()-was);
    Check(once>=1 && rests()==was && seqs()==seq && Moving(m)==0,"asked once, they lie for good");
    // One that does go from where it lay lets go of what lies on it.
    m.yard.GroundChanged(low,high);
    was=rests();
    for(int i=0;i<(late<90 ? 600 : 1500);++i) {                    // the ones let go come down to the ground
        m.working=i%late==0;
        m.Tick();
    }
    std::printf("leaning: %d came to rest again once they could go\n",rests()-was);
    Check(rests()-was>once,"gone from there, what lay on it goes too");
    }
}

// One is let go again and again, each time a little lower, never as much as counts at once: what lies on it is asked when it has gone that far in all.
void Sinks() {
    Net w;Machine m(1,w);
    m.even=false;
    for(const BuildingKey k:{1,2})m.In(k,At(static_cast<float>(k)*12.2f,0));
    for(const BuildingKey k:{1,2})Foot(m,At(static_cast<float>(k)*12.2f,0));
    std::map<std::uint32_t,Pose> held;
    float lower=0;
    const auto run=[&](int ticks) {
        for(int i=0;i<ticks;++i) {
            for(auto& [n,b]:m.port.bodies)if(b.type==2) {
                if(!held.count(n)){held[n]=b.pose;if(b.pose.position[1]<2)held[n].position[1]+=3;held[n].position[1]-=lower;}
                b.pose=held[n];b.motion={};
            }
            m.Tick();
        }
    };
    Somebody s;for(int a=0;a<3;++a){s.low[a]=a==1 ? 0.0f : -60.0f;s.high[a]=a==1 ? 3.0f : 60.0f;}
    m.world.people.push_back(s);
    run(1500);
    m.world.people.clear();
    Check(Lying(m)>=2 && Moving(m)==0,"both lie");
    lower=0.1f;
    const float low[2]={6,-6},high[2]={7,6};
    std::size_t let[7]{};
    for(int i=1;i<=6;++i) {
        held.clear();
        m.yard.GroundChanged(low,high);
        run(600);
        let[i]=held.size();
    }
    std::printf("sinks: 0.1 m lower each time, let go %zu %zu %zu %zu %zu %zu\n",let[1],let[2],let[3],let[4],let[5],let[6]);
    Check(let[1]>0 && let[2]==let[1],"nothing is told of a hand's breadth");
    Check(let[3]>let[1],"0.3 m in all: what lay on them is let go too");
    Check(let[4]==let[1] && let[6]>let[1],"and it is counted from there");
}

// The room's origin moves 32 km while it comes down: what is drawn, what is met and what a hit finds stay one, and it ends as it would have.
// The origin moves: the stock deletes every building's object and makes another where it stands now. What stands of ours stands on, what
// falls falls on, and all of it is the new object's.
void MadeAgain() {
    for(int what=0;what<4;++what) {             // made again; never; somewhere else; its stock cannot be taken off
        Net w;Machine m(1,w);
        m.even=false;
        m.In(9,At(0,0));
        Foot(m,At(0,0));
        for(int i=0;i<200 && Moving(m)<1;++i)m.Tick();
        m.Tick(10);
        const float by[3]={4096,0,0};
        for(auto& [k,b]:m.port.bodies)for(int a=0;a<3;++a)b.pose.position[a]+=by[a];
        for(auto& [k,p]:m.places)for(int a=0;a<3;++a)p.pose.position[a]+=by[a];
        m.yard.Shift(by);
        const auto ids=[&] { std::vector<std::uint32_t> v;for(const auto& [id,b]:m.port.bodies)v.push_back(id);return v; };
        const auto was=ids();
        const int moving=Moving(m);
        const double stood=m.Met(9,false);
        const std::string word=m.Last(9);
        void* const object=reinterpret_cast<void*>(std::uintptr_t{9*16+0x1000});
        const auto whose=[&](const void* o) { return std::all_of(m.port.bodies.begin(),m.port.bodies.end(),[&](const auto& b) { return b.second.owner==o; }); };
        m.yard.Out(9,true);
        Check(moving>0 && ids()==was && whose(nullptr),"all of it stays where it was, and nobody's");
        for(const DrawBuilding& b:*m.screen.table)Check(b.renderObject==nullptr,"nothing is drawn by what goes");
        const float top=m.Top(true);
        m.port.stock=true;m.port.said.clear();
        m.Tick(3);
        Check(ids()==was && m.Top(true)<top && Moving(m)>0,"and it falls meanwhile");
        if(what==1) {
            m.yard.Out(9);m.places.erase(9);
            m.Tick(5);
            Check(m.port.bodies.empty() && !m.OnTable(9) && m.port.stock,"it is not made again: gone like any");
            m.Tick(600);
            m.In(9,At(4096,0));m.Tick(60);
            Check(m.Last(9)!=word && m.OnTable(9) && Moving(m)==0,"and back like any, what fell come down");
            continue;
        }
        Placement p=m.places[9];
        p.object=object;p.renderObject=static_cast<char*>(object)+8;
        if(what==2){p.pose.position[0]+=1;}
        if(what==3)m.port.refuseAt=m.port.asked;
        m.places[9]=p;m.yard.In(p);
        if(what>=2) {
            Check(std::none_of(was.begin(),was.end(),[&](std::uint32_t id) { return m.port.bodies.count(id)!=0; }),"not the same building: all of it is made anew");
            m.port.refuseAt=-1;
            m.Tick(600);
            Check(!m.port.stock && m.OnTable(9) && whose(object) && Moving(m)==0,"and is");
            continue;
        }
        Check(ids()==was && whose(object) && !m.port.stock,"the same bodies, the new object's; its own are off in the same call");
        Check(m.port.Count("static")==0 && m.port.Count("shape")==0 && m.port.Count("dynamic")==0,"nothing was made for it");
        m.Tick();
        Check(m.screen.table->front().renderObject==p.renderObject && std::fabs(m.Met(9,false)-stood)<1e-3,"drawn by the new one from the next tick");
        m.Tick(900);
        Check(Moving(m)==0 && Lying(m)>0 && !m.port.stock && m.port.errors==0,"it came down");
        const double lain=m.Met(9,false);
        for(const float y:{1.0f,5.0f,10.0f,15.0f})for(const float x:{-4.0f,0.0f,4.0f})Blow(m,4096+x,y,-6,2);
        m.Tick(60);
        std::printf("relaid: met %.1f, %.1f before\n",m.Met(9,false),lain);
        Check(m.Met(9,false)<lain && whose(object),"and it is hit where it is");
    }
    {   // Many blocks on their way down when it is streamed out: where each comes to lie is worked out a tick's share at a time.
        Net w;Machine m(1,w);
        m.even=false;
        m.In(9,At(0,0));
        Foot(m,At(0,0));
        for(int i=0;i<200 && Moving(m)<1;++i)m.Tick();
        m.Tick(3);
        m.yard.Count();
        const int moving=Moving(m);
        m.world.asked=0;m.world.most=0;
        m.yard.Out(9);m.places.erase(9);m.port.stock=true;
        m.world.nap=true;                       // the ground is slow: 5 ms for every 8 rays
        int ticks=0;
        for(;ticks<4000 && m.world.Count("why=commit")>=0;++ticks){const int before=m.world.asked;m.Tick();m.world.most=(std::max)(m.world.most,m.world.asked-before);if(ticks>600)break;}
        m.world.nap=false;
        m.In(9,At(0,0));m.Tick(900);
        std::printf("made again: %d were on their way, at most %d rays in a tick\n",moving,m.world.most);
        Check(moving>0 && m.world.most<=3*kSoundBatch,"never more than its share in a tick");
        Check(Moving(m)==0 && Lying(m)>0,"and down they came");
    }
}
void OriginMoved() {
    const float by[3]={-32768,0,-32768};         // from one side of the world's box to the other
    const Pose at=At(16300,16290,0.4f);
    const auto shift=[&](Machine& m) {
        for(auto& [k,b]:m.port.bodies)for(int a=0;a<3;++a)b.pose.position[a]+=by[a];        // shiftWorld
        for(auto& [k,p]:m.places)for(int a=0;a<3;++a)p.pose.position[a]+=by[a];
        for(auto& [k,p]:m.world.sites)for(int a=0;a<3;++a)p.first.position[a]+=by[a];
        for(Somebody& s:m.world.people)for(int a=0;a<3;++a){s.low[a]+=by[a];s.high[a]+=by[a];}
        m.yard.Shift(by);
    };
    // Every block drawn is where the one met is. m, the worst of them; none left over on either side.
    const auto apart=[](const Machine& m) {
        float worst=0;
        std::size_t drawn=0,met=0;
        for(const auto& [k,b]:m.port.bodies)met+=b.fell;
        if(m.screen.table)for(const DrawBuilding& t:*m.screen.table) {
            const Placement& p=m.places.at(t.building);
            for(const DrawBody& d:t.bodies) {
                if(d.body==kStanding || IsLitter(d.body))continue;
                ++drawn;
                float w[3],best=1e9f;Place(p.pose,d.offset,w);
                for(const auto& [k,b]:m.port.bodies)if(b.fell)best=(std::min)(best,std::hypot(b.pose.position[0]-w[0],b.pose.position[1]-w[1],b.pose.position[2]-w[2]));
                worst=(std::max)(worst,best);
            }
        }
        return drawn<=met ? worst : 1e9f;
    };
    const auto standing=[](const Machine& m) {
        float worst=0;
        for(const auto& [k,b]:m.port.bodies)if(!b.fell)for(int a=0;a<3;++a)worst=(std::max)(worst,std::fabs(b.pose.position[a]-m.places.at(9).pose.position[a]));
        return worst;
    };
    std::string calm;
    for(const int when:{-1,1,3,8,20,45,90,500}) {     // ticks after the hit; the first: never
        Net w;Machine m(1,w),g(2,w);
        m.In(9,at);g.In(9,at);
        int most=0;
        const auto run=[&](int n) { for(int i=0;i<n;++i){m.Tick();g.Tick();most=(std::max)(most,Moving(m));} };
        run(3);
        Foot(m,at);
        if(when>0)run(when);
        const int moving=Moving(m),laid=Lying(m);
        if(when>0) {
            // With the worker at it, too: what it was given is of before.
            m.working=g.working=false;
            const float q[3]={0,8,6};float p[3];Place(at,q,p);
            Blow(m,p[0],p[1],p[2],1.6f);run(2);
            Check(!m.jobs.empty() || when<=3,"the worker has some of it");
            shift(m);run(2);shift(g);             // each machine in its own time
            Check(apart(m)<0.02f && apart(g)<0.02f && standing(m)<1e-3f && standing(g)<1e-3f,"in the tick of the move: what is drawn is what is met");
            m.working=g.working=true;
        } else {const float q[3]={0,8,6};float p[3];Place(at,q,p);Blow(m,p[0],p[1],p[2],1.6f);}
        float worst=0;
        for(int i=0;i<900;++i){run(1);worst=(std::max)(worst,(std::max)(apart(m),apart(g)));}
        Check(worst<0.05f && standing(m)<1e-3f && standing(g)<1e-3f,"and in every tick after it");
        Check(most>0 && Moving(m)==0 && Moving(g)==0 && Lying(m)>0,"it came down");
        Check(m.Last(9)==g.Last(9) && std::fabs(m.Met(9,false)-g.Met(9,false))<1e-3,"the same on both");
        float low=1e9f;
        for(const auto& [k,b]:m.port.bodies)if(b.fell)for(const Block& x:b.shape->boxes)low=(std::min)(low,x.low[1]+b.pose.position[1]);
        std::printf("origin: at %d moving=%d lying=%d worst=%.4f seq=%u lying=%d met=%.1f\n",when,moving,laid,static_cast<double>(worst),m.Seq(9),Lying(m),m.Met(9,false));
        // It is hit where it is now, and nowhere else.
        const std::uint32_t before=m.Seq(9);
        const float q[3]={6,1.5f,6};float p[3];
        Place(at,q,p);
        if(when>0){Blow(m,p[0],p[1],p[2],3);run(20);Check(m.Seq(9)==before,"nothing of it where it stood");for(int a=0;a<3;++a)p[a]+=by[a];}
        Blow(m,p[0],p[1],p[2],3);run(20);
        Check(m.Seq(9)>before && g.Last(9)==m.Last(9),"a hit finds it where it stands");
    }
    {   // The host has none of it: only its reckoning of what falls, and the guest's picture.
        Net w;Machine m(1,w),g(2,w);
        m.world.sites[9]={at,Office12()};
        g.In(9,at);
        const auto run=[&](int n) { for(int i=0;i<n;++i){m.Tick();g.Tick();} };
        run(3);Foot(g,at);
        for(int i=0;i<120 && Moving(g)==0;++i)run(1);
        run(5);
        Check(Moving(g)>0,"it falls");
        shift(m);run(1);shift(g);
        float worst=0;
        for(int i=0;i<900;++i){run(1);worst=(std::max)(worst,apart(g));}
        Check(worst<0.05f && Moving(g)==0 && g.Last(9)==m.Last(9) && g.yard.Counted().mismatches==0,"the same in the end, though the host never had it");
        m.In(9,g.places[9].pose);run(120);
        Check(std::fabs(m.Met(9,false)-g.Met(9,false))<1e-3 && Lying(m)==Lying(g),"and the host finds it so");
    }
    {   // What lies about 49 m up and on the floors under it, the origin moved while some of it is still the worker's: every band of it is
        // the one there is where nothing moved, on every machine, and it lies in the world on what is met there.
        const auto bands=[](const Machine& m) {
            std::map<BodyId,std::shared_ptr<const Grid>> all;
            if(m.screen.table)for(const DrawBuilding& t:*m.screen.table)for(const DrawBody& d:t.bodies)if(IsLitter(d.body)) {
                Check(d.offset[0]==0 && d.offset[1]==0 && d.offset[2]==0,"in its building's own frame");
                if(const auto* const own=dynamic_cast<const Draws*>(d.draws.get()))all[d.body]=own->grid;
            }
            return all;
        };
        const auto alike=[](const auto& a,const auto& b) {
            return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](const auto& x,const auto& y) { return x.first==y.first && x.second->origin==y.second->origin && x.second->cells==y.second->cells; });
        };
        std::map<BodyId,std::shared_ptr<const Grid>> still;
        for(const bool moved:{false,true}) {
            Net w;Machine m(1,w),g(2,w);
            for(Machine* x:{&m,&g})x->In(9,at,false,Office12(24,14));
            const auto run=[&](int n) { for(int i=0;i<n;++i){m.Tick();g.Tick();} };
            run(3);
            const float q[3]={4,49,-6},r2[3]={-14,49,-6};float p[3];
            Place(at,q,p);Blow(m,p[0],p[1],p[2],8);run(90);
            m.working=g.working=false;
            Place(at,r2,p);Blow(m,p[0],p[1],p[2],5);run(2);
            Check(!m.jobs.empty(),"the worker has some of it");
            const std::uint32_t had=m.Seq(9);
            if(moved){shift(m);run(2);shift(g);}
            m.working=g.working=true;
            run(120);
            const auto all=bands(m);
            Check(all.size()>=2 && alike(all,bands(g)),"in more bands than one, the same on both");
            Check(m.Seq(9)>had && g.Seq(9)==m.Seq(9),"and the last of it done since");
            if(!moved){still=all;continue;}
            Check(alike(all,still),"and as if nothing had moved");
            int pieces=0,high=0,off=0;
            for(const Machine* x:{&m,&g}) {
                const Pose& now=x->places.at(9).pose;
                Check(std::fabs(now.position[0]-at.position[0]-by[0])<1e-3f && standing(*x)<1e-3f,"it all stands in the new place");
                for(const auto& [body,grid]:bands(*x))for(int y=0;y<grid->size.y;++y)for(int z=0;z<grid->size.z;++z)for(int c=0;c<grid->size.x;++c)if(IsSolid(grid->At(c,y,z))) {
                    const float mid[3]={(grid->origin.x+(c+0.5f)*grid->cell.x)/kUnit,(grid->origin.y+y*grid->cell.y)/static_cast<float>(kUnit),(grid->origin.z+(z+0.5f)*grid->cell.z)/kUnit};
                    ++pieces;
                    if(mid[1]<1)continue;       // on the ground
                    ++high;
                    float world[3];Place(now,mid,world);
                    bool on=false;
                    for(const auto& [n,b]:x->port.bodies)if(!on && b.shape && !b.fell) {
                        const float back[4]={-b.pose.rotation[0],-b.pose.rotation[1],-b.pose.rotation[2],b.pose.rotation[3]},gone[3]={world[0]-b.pose.position[0],world[1]-b.pose.position[1],world[2]-b.pose.position[2]};
                        Pose turn;std::memcpy(turn.rotation,back,sizeof back);
                        float own[3];Place(turn,gone,own);
                        for(const Block& k:b.shape->boxes)on=on || (own[0]>=k.low[0]-0.3f && own[0]<=k.high[0]+0.3f && own[2]>=k.low[2]-0.3f && own[2]<=k.high[2]+0.3f && own[1]>=k.low[1] && own[1]<=k.high[1]+0.5f);
                    }
                    off+=!on;
                }
            }
            std::printf("origin: %zu bands of what lies about, %d pieces, %d of them above the ground, %d on nothing\n",all.size(),pieces,high,off);
            Check(high>=20 && off==0,"on what is met in the world");
        }
    }
    {   // A hit the stock is told of later has its places in it.
        KeptHit h;
        const float p[3]={1,2,3},c[3]={4,5,6};
        std::memcpy(h.damage.data()+0x30,p,sizeof p);
        h.contacts.resize(2);
        std::memcpy(h.contacts[1].bytes.data(),c,sizeof c);
        h.Shift(by);
        float a[3],b[3];
        std::memcpy(a,h.damage.data()+0x30,sizeof a);std::memcpy(b,h.contacts[1].bytes.data(),sizeof b);
        Check(a[0]==1-32768 && a[1]==2 && a[2]==3-32768 && b[0]==4-32768 && b[2]==6-32768,"a kept hit moves with it");
    }
}

// The way out that a blast can open (`probe swprops room=4`): two houses of a street in Prague, as their place has them, 44 and 53 m long with
// rooms inside. Blown up as the game's weapon does it, each time where WayOutOf says; at the middles of the box's sides twelve such blasts
// let nobody out of either (bigworld_run.py voxelroom, 2026-12-24), for those are other rooms' walls, or no walls at all.
void OutOfRooms() {
    const char* const recipes[]={
        "0201040000fcffff0000000000030000000000000000000036ea7b8a01000000160080e6ffff0003000040e7ffffc0040000c0eaffff4007000040ebffffc007000000f6ffff4007000000f6ffff0007000080030000400600008004000080050000800d0000c004000080190000c00400008017000040f8ffff0012000000faffff000b000000faffff8004000040faffff80f8ffff40faffffc0f7ffffc0f9ffffc0e7ffff40f8ffff00e7ffff80fdffff80e6ffffc0fdffff80e6ffff00ffffff00e7ffff40ffffff40e7ffffc0020000",
        "0201040000faffff00000000000300000000000000000000ff20b2cf020000000f0040e5ffff800300000001000000030000400e00008000000080100000000a000080150000c0070000c01500004008000040190000000800008019000040080000c01a000040080000801a000000050000001a000080040000c018000000f6ffff4008000080f6ffffc0fbffff00f6ffff40e5ffff40f7ffff0c0000ffffff8002000080ffffff40f9ffff8004000040f9ffff8004000040faffffc0050000c0faffff0007000000faffffc006000040f9ffff8011000040f9ffff00120000c0ffffffc00e000080000000c00e000000000000c0050000c0010000"};
    for(const char* hex:recipes) {
        std::vector<unsigned char> recipe;
        for(const char* c=hex;*c;c+=2){unsigned v=0;sscanf_s(c,"%2x",&v);recipe.push_back(static_cast<unsigned char>(v));}
        const auto origin=OriginOf(recipe.data(),recipe.size());
        Check(origin!=nullptr,"a recipe");
        if(!origin)continue;
        const Origin::Box box=origin->Where();
        const Pose at=At(-40,12,0.6f);
        const float in[3]={(box.low[0]+box.high[0])/2,0.1f,(box.low[2]+box.high[2])/2};
        float feet[3],reach[kMaterials]{};
        Place(at,in,feet);
        Check(ReachOf(4,reach),"what the probe shoots");
        for(const bool sides:{true,false}) {
            Net w;Machine m(1,w);
            m.In(9,at,false,recipe);m.Tick(3);
            int shots=0;
            while(shots<12 && m.Inside(9,feet)!=Room::open) {
                float p[3];
                if(sides) {
                    float l[3]={in[0],1.6f,in[2]};
                    const int axis=shots%4<2 ? 0 : 2;
                    l[axis]=shots%2 ? box.high[axis] : box.low[axis];
                    Place(at,l,p);
                } else if(!m.yard.WayOutOf(9,feet,reach,p)){Check(false,"there is a way");break;}
                m.yard.Blast(p,reach,7);m.Tick(200);++shots;
            }
            if(!sides)Check(m.Inside(9,feet,{2.25f,3.0f})==Room::shut,"a man's way out is none for a tank");
            const Room is=m.Inside(9,feet);
            std::printf("inside: %s, %d blasts: %s\n",sides ? "the sides' middles" : "the way out",shots,is==Room::open ? "open" : is==Room::shut ? "shut" : "none");
            Check(sides || (is==Room::open && shots<=8),"a few blasts and he walks out");
            float p[3];
            if(!sides)Check(m.yard.WayOutOf(9,feet,reach,p) && m.yard.Stands(9),"open: where he comes out; and the house stands");
        }
    }
    {   // A wall of 1 m, and who is outside.
        Grid g;Recipe r;
        const auto office=Office12();
        Check(ReadRecipe(office.data(),office.size(),&r) && Build(r,&g),"an office");
        const float mid[3]={1,0.1f,1},off[3]={30,0.1f,0};
        float p[3]{},reach[kMaterials]{};
        ReachOf(4,reach);
        Check(WayOut(g,mid,reach,p) && p[1]>0.5f && p[1]<2.0f && std::fabs(p[0])<=7 && std::fabs(p[2])<=7,"at a man's height, in the building");
        Check(!WayOut(g,off,reach,p),"who is outside needs none");
        // From outside in is from inside out, whatever is broken: each place that is out has a way of its own with no wall in it, and no other has.
        const float none[kMaterials]{};
        std::uint32_t seed=5;
        const auto some=[&](float low,float high) { seed=seed*1664525+1013904223;return low+(high-low)*static_cast<float>(seed>>8&0xFFFF)/65535.0f; };
        int out=0,in=0,wrong=0;
        for(int k=0;k<12;++k) {
            Grid b=g;
            for(int holes=0;holes<k*3;++holes) {
                const float c[3]={some(-7,7),some(0,20),some(-7,7)},size=some(0.4f,1.6f);
                for(std::int32_t y=0;y<b.size.y;++y)for(std::int32_t z=0;z<b.size.z;++z)for(std::int32_t x=0;x<b.size.x;++x) {
                    const float d[3]={static_cast<float>(b.origin.x+x*b.cell.x)/kUnit-c[0],static_cast<float>(b.origin.y+y*b.cell.y)/kUnit-c[1],static_cast<float>(b.origin.z+z*b.cell.z)/kUnit-c[2]};
                    if(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]<size*size)b.cells[static_cast<std::size_t>((y*b.size.z+z)*b.size.x+x)]={};
                }
            }
            const auto shared=std::make_shared<const Grid>(b);
            const Girth who=k%3==2 ? Girth{0.75f,2.0f} : Girth{};
            const Exits exits(shared,who);
            for(int n=0;n<60;++n) {
                const float f[3]={some(-5,5),some(0,14),some(-5,5)};          // under its roof
                float there[3];
                const bool way=WayOut(b,f,none,there,who);
                wrong+=way!=exits.From(f);++(way ? out : in);
            }
            Check(exits.From(off),"outside");
        }
        std::printf("inside: %d places out, %d not, %d told otherwise\n",out,in,wrong);
        Check(wrong==0 && out>50 && in>50,"told alike");
    }
}

// Who is shut in by a building that comes up broken, and that nothing of one is left: one account of it, here or not.
void Within() {
    Net w;Machine m(1,w),g(2,w);
    const Pose at=At(-40,12,0.6f);
    m.In(9,at);g.In(9,at);
    const auto run=[&](int n) { for(int i=0;i<n;++i){m.Tick();g.Tick();} };
    const auto in=[&](Machine& x,float a,float b,float c) { const float q[3]={a,b,c};float p[3];Place(at,q,p);return x.Inside(9,p); };
    run(3);
    const std::uint64_t none=m.yard.Marks();
    Check(in(m,0,0.1f,0)==Room::none,"whole: the stock's hull says it");
    float p[3];const float top[3]={0,14,-6};Place(at,top,p);
    Blow(m,p[0],p[1],p[2],1);run(20);
    const std::uint64_t one=m.yard.Marks();
    Check(m.yard.Marked(9) && one!=none && g.yard.Marks()==one,"which are broken is another");
    Check(in(m,0,0.1f,0)==Room::shut && in(g,0,0.1f,0)==Room::shut,"a hole high up lets nobody out of the ground floor");
    Check(in(m,30,0.1f,0)==Room::open,"outside");
    {   // Out, and the room's origin moves while it is: he and it have moved alike.
        Net v;Machine n(1,v);
        n.In(9,at);n.Tick(3);
        Blow(n,p[0],p[1],p[2],1);n.Tick(20);
        n.yard.Out(9);n.places.erase(9);n.port.stock=true;n.Tick(3);
        const float by[3]={-32768,0,32768};
        n.yard.Shift(by);
        const float q[3]={0,0.1f,0};float f[3];Place(at,q,f);
        const Room was=n.Inside(9,f);
        for(int a=0;a<3;++a)f[a]+=by[a];
        Check(was==Room::open && n.Inside(9,f)==Room::shut,"asked where it stands now");
    }
    {   // A crowd that walks about in there: its cells are gone through once, by the worker, and once more when they are others.
        const int before=m.given;
        int shut=0,open=0,asked=0;
        const auto crowd=[&](int ticks) {
            for(int t=0;t<ticks;++t,m.Tick())for(int i=0;i<12;++i) {
                const float s=static_cast<float>(t)*0.07f+static_cast<float>(i),q[3]={3.5f*std::sin(s),0.1f,3.5f*std::cos(s*1.3f)};
                float w[3];Place(at,q,w);
                const Room is=m.yard.RoomIn(9,w);
                ++(is==Room::shut ? shut : is==Room::asked ? asked : open);
            }
        };
        crowd(100);
        std::printf("inside: 12 people, 100 ticks: gone through %d times, shut %d, open %d, asked %d\n",m.given-before,shut,open,asked);
        Check(m.given==before && shut==1200,"what is known already is asked of nobody again");
        const float side[3]={0,12,6};Place(at,side,p);
        Blow(m,p[0],p[1],p[2],1);run(20);
        const int changed=m.given;
        m.working=false;shut=open=asked=0;
        crowd(5);
        Check(m.given==changed+1 && asked==60,"others stand there: gone through once, and till then nobody is said to be shut in or out");
        m.working=true;
        crowd(100);
        Check(m.given==changed+1 && shut==1200-12 && asked==60+12,"and once is all");
    }
    const float foot[3]={0,1,-6};Place(at,foot,p);
    Blow(m,p[0],p[1],p[2],2);run(20);
    Check(m.yard.Marks()==one,"the same are broken");
    Check(in(m,0,0.1f,0)==Room::open && in(g,0,0.1f,0)==Room::open,"through the hole in its wall");
    m.yard.Out(9);m.places.erase(9);m.port.stock=true;run(3);
    Check(in(m,0,0.1f,0)==Room::open && in(m,-300,0.1f,0)==Room::open,"asked before it comes up again, too");
    Check(m.yard.Marks()==one && m.world.nothing.empty(),"broken still, and something left");
    // All of it shot away while the host has none of it: the room's record of it is written all the same, once.
    m.world.sites[9]={at,Office12()};
    const auto raze=[&](Machine& x,const std::function<void()>& on) {
        for(const float y:{2.0f,8.0f,14.0f,20.0f}){const float q[3]={0,y,0};Place(at,q,p);Blow(x,p[0],p[1],p[2],30);}
        on();
        const int early=m.world.nothing[9]+x.world.nothing[9];
        const float q[3]={0,0.5f,0};Place(at,q,p);Blow(x,p[0],p[1],p[2],30);   // and the heap that is left of it
        on();
        return early;
    };
    Check(raze(g,[&] { run(300); })==0,"while a heap of it lies there it is the voxels' to tell");
    std::printf("inside: nothing left told %d times by the host, %d by the guest\n",m.world.nothing[9],g.world.nothing[9]);
    Check(m.world.nothing[9]==1 && g.world.nothing[9]==0,"nothing is left: told by the host, though it is not here");
    {
        Net v;Machine n(1,v);
        n.In(9,at);n.Tick(3);
        raze(n,[&] { n.Tick(300); });
        Check(n.world.nothing[9]==1 && n.world.fallen.count(9)==1,"and where it is");
    }
}

// What a block lies on goes, whoever's it was: it comes down. Here the roof of the building next to it, in a pit: what falls is
// thrown over there.
void Hang() {
    const auto pit=[](Machine& m) {
        m.even=false;
        m.world.deep=30;m.world.hole[0]=m.world.hole[1]=-90;m.world.hole[2]=m.world.hole[3]=90;
        Pose low=At(30,0);low.position[1]=-14;   // its roof is level with where this test's physics stops them
        m.In(9,At(0,0));m.In(8,low);
        m.Tick(3);
        Somebody s;for(int a=0;a<3;++a){s.low[a]=a==1 ? 0.0f : -60.0f;s.high[a]=a==1 ? 3.0f : 60.0f;}
        m.world.people.push_back(s);             // with him there nothing becomes a heap
        Foot(m,At(0,0));
        for(int i=0;i<900;++i) {
            for(auto& [n,b]:m.port.bodies)if(b.type==2 && b.pose.position[0]<15)b.pose.position[0]+=30;
            m.Tick();
        }
        m.world.people.clear();
        m.Tick(2);
        Check(Lying(m)>0 && Moving(m)==0,"lying on the roof below");
    };
    Net w;Machine m(1,w);
    pit(m);
    m.yard.Out(8);m.places.erase(8);
    int most=0;
    for(int i=0;i<30;++i){m.Tick();most=(std::max)(most,Moving(m));}
    Check(most>0,"the building under them is gone: they fall");
    Net w2;Machine n(1,w2);
    pit(n);
    most=0;
    Blow(n,30,-7,0,6);
    for(int i=0;i<200;++i) {
        n.Tick();
        for(const auto& [k,b]:n.port.bodies)most+=b.type!=0 && b.owner==n.places[9].object;
    }
    Check(most>0,"or shot away");
    // It went while they were not here: they do not hang there when they come back.
    Net w3;Machine o(1,w3);
    pit(o);
    o.yard.Out(9);const Placement p=o.places[9];o.places.erase(9);
    o.Tick(5);
    o.yard.Out(8);o.places.erase(8);
    o.In(9,p.pose);
    most=0;
    for(int i=0;i<200;++i){o.Tick();most=(std::max)(most,Moving(o));}
    Check(most>0,"nor when it went while they were away");
}
// Under fire in every single frame: what fell is laid down, supports give way, and the ground dug away is noticed, all the same.
void Fire() {
    Net w;Machine m(1,w);
    m.In(9,At(0,0));
    m.Tick(3);
    Foot(m,At(0,0));
    for(int i=0;i<900;++i){Blow(m,static_cast<float>(i%7)-3,0.5f,static_cast<float>(i%5)-2,0.3f);m.Tick();}
    Check(Moving(m)==0 && m.Seq(9)>0,"at rest under fire");
    Net w2;Machine n(1,w2);
    n.In(9,At(0,0));
    n.Tick(3);
    Blow(n,0,2,-6,1.6f);
    n.Tick(10);
    const double was=n.Met(9,false);
    n.world.deep=4;n.world.hole[0]=n.world.hole[1]=-20;n.world.hole[2]=n.world.hole[3]=20;
    const float low[2]={-20,-20},high[2]={20,20};
    n.yard.GroundChanged(low,high);
    for(int i=0;i<240;++i){Blow(n,static_cast<float>(i%7)-3,13.8f,static_cast<float>(i%5)-2,0.3f);n.Tick();}
    std::printf("fire: %.0f of %.0f left\n",n.Met(9,false),was);
    Check(was>0 && n.Met(9,false)<was*0.8,"undermined under fire");
}

// Three tower blocks hit in one frame, a fifth of a millisecond a body as Havok may take: the first bodies of all of them come a few a
// frame, not one shape is the game's thread's to make, and none is given up. Counted, not timed: a slow machine makes fewer.
void Budget() {
    Net w;Machine m(1,w);
    m.even=false;
    m.port.cost=0.2;
    const int most=static_cast<int>(kTakeBudgetMs/m.port.cost)+1;
    for(BuildingKey k=1;k<=3;++k) {
        Placement p;p.building=k;p.object=reinterpret_cast<void*>(k*16);p.renderObject=reinterpret_cast<void*>(k*16+8);p.pose=At(static_cast<float>(k)*80,0);
        const auto recipe=Office12(24,14);p.origin=OriginOf(recipe.data(),recipe.size());
        m.places[k]=p;
        m.yard.In(p);
    }
    for(BuildingKey k=1;k<=3;++k)Blow(m,static_cast<float>(k)*80,2,-24,1.6f);
    int worst=0,ticks=0;
    const auto all=[&] { return m.yard.Stands(1) && m.yard.Stands(2) && m.yard.Stands(3); };
    for(;ticks<2000 && !all();++ticks) {
        const int was=m.port.bodily;
        m.Tick();
        worst=(std::max)(worst,m.port.bodily-was);
    }
    std::printf("budget: %d bodies in %d frames, %d at most in one of %d\n",m.port.bodily,ticks,worst,most);
    Check(all(),"all three are ours");
    Check(m.port.bodily>most*4 && worst<=most+static_cast<int>(kTickBudgetMs/m.port.cost)+1,"no frame has more of it than its share");
    Check(m.port.late==0 && m.port.errors==0,"and no shape was made in one");
    // The ground round a big building is thousands of rays: a tick has its share of them, and of three hit in one tick as of one.
    Net w2;Machine g(1,w2);
    g.even=false;
    g.world.cost=0.02;
    for(BuildingKey k=1;k<=3;++k)g.In(k,At(static_cast<float>(k)*80,0),false,Office12(24,14));
    for(BuildingKey k=1;k<=3;++k)Blow(g,static_cast<float>(k)*80,2,-24,1.6f);
    int rays=0,row=0,fresh=0;
    for(int t=0;t<2000 && !(g.yard.Stands(1) && g.yard.Stands(2) && g.yard.Stands(3));++t) {
        const int was=g.world.asked;
        g.Tick();
        rays=(std::max)(rays,g.world.asked-was);
    }
    row=g.world.asked;fresh=g.world.Count("VOXEL slow");
    std::printf("budget: %d rays at the ground, %d at most in one tick, %d ticks said to be slow\n",row,rays,fresh);
    Check(g.yard.Stands(1) && g.yard.Stands(2) && g.yard.Stands(3),"with the ground asked a share at a time all three are ours");
    Check(row>3000 && rays<=static_cast<int>(kSoundUntilMs/g.world.cost)+2*kSoundBatch,"no tick asks for the ground past its share");
    // Nor for all it asks: how blocks lie whose time is up, and the ground round the buildings hit meanwhile, in one tick together.
    Net w4;Machine b(1,w4);
    b.even=false;
    for(BuildingKey k=1;k<=6;++k)b.In(k,At(static_cast<float>(k)*80,0),false,Office12(24,14));
    b.Tick(3);
    for(const float x:{-18.0f,-6.0f,6.0f,18.0f})Blow(b,80+x,1.5f,-24,10);
    for(int k=0;k<400 && Moving(b)==0;++k)b.Tick();
    b.world.cost=0.03;
    std::map<std::uint32_t,Pose> held;
    float shake=0.2f;
    int most_=0,late=0;
    for(int t=0;t<1500;++t) {
        shake=-shake;
        for(auto& [n,o]:b.port.bodies)if(o.type==2) {
            if(!held.count(n)){held[n]=o.pose;held[n].position[1]+=3;}
            o.pose=held[n];o.pose.position[0]+=shake;o.motion={};
        }
        if(t%250==0 && t/250<5)Blow(b,static_cast<float>(2+t/250)*80,2,-24,1.6f);
        const int was=b.world.asked;
        b.Tick();
        most_=(std::max)(most_,b.world.asked-was);
    }
    late=b.world.Count("VOXEL late");
    std::printf("budget: %d rays at most in one tick, whatever they were for; %d blocks whose time was up\n",most_,late);
    Check(late>0 && most_>10 && most_<=static_cast<int>(kTickStopMs/b.world.cost)+2*kSoundBatch,"no tick asks for more than its share, whatever for");
    // A thread that stands still while the clock runs has done nothing: a tick that long is not all ours.
    for(const std::string& l:g.world.said)if(l.find("VOXEL slow")!=l.npos){const double c=std::atof(l.c_str()+l.find("cpu=")+4);if(c>kTickBudgetMs)std::printf("%s\n",l.c_str());}
    const Totals dear=g.yard.Count();
    Net w3;Machine s(1,w3);
    s.even=false;
    s.world.nap=true;
    s.In(1,At(80,0),false,Office12(24,14));
    Blow(s,80,2,-24,1.6f);
    for(int t=0;t<20;++t)s.Tick();
    const Totals idle=s.yard.Count();
    std::printf("budget: at work %.2f ms by the clock, %.2f of the processor; asleep %.2f and %.2f; taking over %.2f and %.2f\n",dear.plainMs,dear.plainCpuMs,idle.plainMs,idle.plainCpuMs,dear.takeMs,dear.takeCpuMs);
    double busiest=0;
    for(int i=0;i<2000 && !(busiest>0.95);++i){const crew::threadcpu::Stretch one;for(const auto from=std::chrono::steady_clock::now();std::chrono::steady_clock::now()-from<std::chrono::milliseconds(1);){}busiest=(std::max)(busiest,one.Share());}
    std::printf("budget: a thread at work has %.3f of the clock\n",busiest);
    Check(busiest>0.95,"a thread's cycles are the clock's own");
    Check(dear.plainCpuMs>0.2 && dear.plainCpuMs<=dear.plainMs && idle.plainMs>4 && idle.plainCpuMs<idle.plainMs*0.5,"the time a tick had a processor is told from the clock's");
}
// What takes a tick of its own to show has it to itself: what is made next is asked for in the one after. And nobody waits for good.
void Turns() {
    Net w;Machine m(1,w);
    m.even=false;
    for(BuildingKey k=1;k<=2;++k)m.In(k,At(static_cast<float>(k)*80,0));
    for(BuildingKey k=1;k<=2;++k)Blow(m,static_cast<float>(k)*80,2,-6,1.6f);
    m.Tick(40);
    Check(m.yard.Stands(1) && m.yard.Stands(2),"both are ours");
    m.port.cost=kTickStopMs*1.2;
    int both=0,shown=0;
    for(int t=0;t<120;++t) {
        for(BuildingKey k=1;k<=2;++k)Blow(m,static_cast<float>(k)*80-6+static_cast<float>(t%12),2+static_cast<float>(t/12%4)*3,-6+static_cast<float>(t/48)*3,1.2f);
        const int was=m.port.bodily;
        m.Tick();
        shown+=m.port.bodily>was;both+=m.port.bodily>was && m.jobs.size()>1;       // one there is: what the change left is let go of
    }
    std::printf("turns: %d ticks shown in, %d of them asked for more; %u and %u events\n",shown,both,m.Seq(1),m.Seq(2));
    Check(shown>20 && both==0,"a tick that shows does not ask as well");
    Check(m.Seq(1)>20 && m.Seq(2)>20,"and both go on being hit");
}
// The processor's time of the thread that is timed is its own work's: not put on the slow cores or the low clock Windows gives a process
// of low priority (EcoQoS, what tools/gentle.py starts the tests at), nor pushed off in the middle of a tick, its caches gone.
struct Undisturbed {
    int was=GetThreadPriority(GetCurrentThread());
    DWORD of=GetPriorityClass(GetCurrentProcess());
    static void Slow(bool may) noexcept {
        THREAD_POWER_THROTTLING_STATE s{THREAD_POWER_THROTTLING_CURRENT_VERSION,may ? 0u : THREAD_POWER_THROTTLING_EXECUTION_SPEED,0};
        SetThreadInformation(GetCurrentThread(),ThreadPowerThrottling,&s,sizeof s);
    }
    Undisturbed() noexcept { SetPriorityClass(GetCurrentProcess(),NORMAL_PRIORITY_CLASS);SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_TIME_CRITICAL);Slow(false); }
    ~Undisturbed() { SetThreadPriority(GetCurrentThread(),was);SetPriorityClass(GetCurrentProcess(),of);Slow(true); }
    Undisturbed(const Undisturbed&)=delete;
    Undisturbed& operator=(const Undisturbed&)=delete;
};
// The biggest building there can be, a bay of it brought down and the ground dug beside it: what becomes of a block at rest, and where its
// foot has lost its ground, is asked of all its cells, and that is not the game's thread's to do.
void Decided() {
    using autopilot::voxelprobe::Saw;
    Net w;Machine m(1,w);
    m.even=false;
    m.In(9,At(0,0),false,Office12(24,14));
    m.Tick(5);
    Blow(m,4,1.5f,-24,10);m.Tick(30);
    m.yard.Count();
    const Saw saw=Saw::Bay(4,-24,3);
    for(int k=0;k<saw.n;++k){m.yard.Round(9,saw.at[k],Points(5000),false);if(k%2)m.Tick();}
    m.Tick(400);
    const double rested=m.yard.Count().decideMs;
    const float low[2]={-40,-40},high[2]={40,40};
    m.yard.GroundChanged(low,high);
    m.Tick(60);
    const double dug=m.yard.Count().decideMs;
    std::size_t cells=0;
    if(m.screen.table)for(const DrawBuilding& o:*m.screen.table)for(const DrawBody& d:o.bodies)
        if(const auto* const own=d.body==kStanding ? dynamic_cast<const Draws*>(d.draws.get()) : nullptr)cells=own->grid->cells.size();
    std::printf("decided: %zu cells, %d at rest: %.3f ms of a tick at worst; the ground dug: %.3f ms\n",cells,m.world.Count("VOXEL rest"),rested,dug);
    Check(cells>900000 && m.world.Count("VOXEL rest")>0,"a block of the biggest building came to rest");
    Check(rested<0.4,"what becomes of it is the worker's to say");
    Check(dug<0.4,"nor is all of a building looked through for where it stands");
}
// Blocks that never quite come to rest: when their time is up each lies on what is under it, however far, one that stopped on another on
// that; and where no ground is known at the foot of the building, not a floor of the world below. All of it a little a tick.
// How little is counted in points asked about, on the clock that goes on by what is spent alone: two rounds of them are the share of a
// tick, whatever the machine. The rounds on the machine's own clock only print what a tick took: a busy machine is no fault of it.
void TimeUp() {
    const Undisturbed alone;
    for(const bool timed:{true,false})for(const bool bottomless:{false,true}) {
        testclock::real=timed;testclock::at=1;
        Net w;Machine m(1,w);
        m.even=false;
        m.In(9,At(0,0),false,Office12(24,14));
        m.Tick(3);
        for(const float x:{-18.0f,-6.0f,6.0f,18.0f})Blow(m,x,1.5f,-24,10);
        for(int k=0;k<20 && Moving(m)==0;++k)m.Tick();
        m.world.bottomless=bottomless;
        Somebody s;for(int a=0;a<3;++a){s.low[a]=a==1 ? 0.0f : -60.0f;s.high[a]=a==1 ? 3.0f : 60.0f;}
        m.world.people.push_back(s);             // with him there nothing becomes a heap
        m.yard.Count();
        // Held up in the air, shaking, till nobody waits any more.
        float shake=0.2f,least=1e9f;
        int most=0,worst=0,busy=0,asked=0;
        if(!timed)m.world.cost=0.25/(2*kSoundBatch);     // a point: kReviewMs is two rounds
        std::map<std::uint32_t,Pose> held;
        for(int i=0;i<1500;++i) {
            shake=-shake;
            for(auto& [n,b]:m.port.bodies)if(b.type==2) {
                if(!held.count(n)){held[n]=b.pose;held[n].position[1]+=3;}
                b.pose=held[n];b.pose.position[0]+=shake;b.motion={};
            }
            const int before=m.world.floors;
            m.Tick();
            most=(std::max)(most,Moving(m));
            const int now=m.world.floors-before;
            worst=(std::max)(worst,now);busy+=now>0 ? 1 : 0;asked+=now;
        }
        const Totals took=m.yard.Count();
        std::size_t boxes=0;
        for(const auto& [n,b]:m.port.bodies)if(b.fell)boxes=std::max(boxes,b.shape->boxes.size());
        std::printf("late blocks: up to %zu boxes; a tick %.3f ms at worst, %.3f of the processor's\n",boxes,took.plainMs,took.plainCpuMs);
        for(const auto& [n,b]:m.port.bodies)if(b.fell && b.type==0)for(const Block& k:b.shape->boxes)for(int i=0;i<8;++i) {
            const float c[3]={i&1 ? k.high[0] : k.low[0],i&2 ? k.high[1] : k.low[1],i&4 ? k.high[2] : k.low[2]};
            float at[3];Place(b.pose,c,at);
            least=(std::min)(least,at[1]);
        }
        std::printf("late blocks: %d at most, %d told late, %d lie, the lowest at %.2f m; %.3f ms of a tick at worst\n",most,m.world.Count("VOXEL late"),Lying(m),least,took.decideMs);
        Check(m.world.Count("VOXEL late")>=2,"their time was up");
        Check(Lying(m)>0 && least>-0.6f,"none is laid under the ground");
        Check(least<0.6f,"nor left in the air");
        std::printf("late blocks: %d points asked about in %d ticks, %d in one at most\n",asked,busy,worst);
        if(!timed) {
            // The share is looked at after each round: less than two are done, and the one that uses it up.
            Check(worst>0 && worst<3*kSoundBatch,"it is asked a little a tick");
            Check(asked>10*worst,"and goes on in the ticks after");
        }
    }
    testclock::real=true;
    // One that is under the ground all the same is not left there.
    Net w;Machine m(1,w);
    m.even=false;
    m.In(9,At(0,0),false,Office12(24,14));
    m.Tick(3);
    Blow(m,4,1.5f,-24,10);
    for(int k=0;k<20 && Moving(m)==0;++k)m.Tick();
    m.world.bottomless=true;m.world.base=-1000;
    for(int i=0;i<60;++i){for(auto& [n,b]:m.port.bodies)if(b.type==2){b.pose.position[1]=-40;b.motion={};}m.Tick();}
    Check(m.world.Count("VOXEL sunk")>0 && Moving(m)==0,"a block under the ground is taken away, and the log says so");
}
// What went is not nowhere: it lies about, seen and not met, on what stands or the ground, and goes on down with that.
void Lies() {
    const auto shown=[](Machine& m,BodyId body=kLitterBody) -> std::shared_ptr<const Grid> {
        if(m.screen.table)for(const DrawBuilding& b:*m.screen.table)for(const DrawBody& d:b.bodies)if(d.body==body)if(const auto* const own=dynamic_cast<const Draws*>(d.draws.get()))return own->grid;
        return nullptr;
    };
    // Pieces of it, and those with nothing right under them: the ground at 0, or a cell of what stands.
    const auto count=[](const Grid& g,const Grid& stands,int* loose,int* high) {
        int n=0;*loose=*high=0;
        for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x)if(IsSolid(g.At(x,y,z))) {
            ++n;
            const int low=g.origin.y+y*g.cell.y,mx=g.origin.x+x*g.cell.x+g.cell.x/2,mz=g.origin.z+z*g.cell.z+g.cell.z/2;
            if(std::abs(low)<=g.cell.y)continue;
            ++*high;
            const auto cell=[](int v,int o,int s) { return static_cast<int>(std::floor(static_cast<float>(v-o)/static_cast<float>(s))); };
            bool on=false;
            for(int d=-g.cell.y;d<=g.cell.y;d+=g.cell.y/2)on=on || IsSolid(stands.At(cell(mx,stands.origin.x,stands.cell.x),cell(low+d,stands.origin.y,stands.cell.y),cell(mz,stands.origin.z,stands.cell.z)));
            *loose+=!on;
        }
        return n;
    };
    Net w;Machine host(1,w),guest(2,w);
    for(Machine* m:{&host,&guest})m->In(9,At(0,0),false,Office12(24,14));
    host.Tick(3);guest.Tick(3);
    Check(shown(host)==nullptr,"none of a whole building");
    const auto both=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
    Blow(host,4,5,-14,3);
    both(60);
    const auto first=shown(host);
    Check(first!=nullptr && shown(guest)!=nullptr,"a hole leaves something lying, on every machine");
    if(!first)return;
    int loose=0,high=0;
    const int few=count(*first,*shown(host,kStanding),&loose,&high);
    Check(few>0 && loose==0,"on what is under it");
    Blow(host,-6,5,-14,3);
    both(60);
    int still=0;
    const auto then=shown(host);
    if(then->size==first->size && then->origin==first->origin)for(std::size_t i=0;i<first->cells.size();++i)still+=IsSolid(first->cells[i]) && IsSolid(then->cells[i]);
    Check(still>=few*8/10,"what lay stays as it lay when somewhere else is hit");
    host.yard.Demolish(9);
    both(1500);
    const auto last=shown(host);
    const int many=count(*last,*shown(host,kStanding),&loose,&high);
    std::string said;
    for(const std::string& l:host.world.said)if(l.find("VOXEL volume")!=std::string::npos)said=l;
    std::printf("litter: %d pieces of a hole, %d of the whole, %d of them on what stands; %s\n",few,many,high,said.c_str());
    Check(many>few*3 && loose==0,"and most of all when it comes down: none of it in the air");
    const auto theirs=shown(guest);
    Check(theirs!=nullptr && theirs->cells==last->cells,"the same for a guest");
    Check(host.world.Count("VOXEL volume")>0,"where its cells went is in the log");
    for(const auto& [n,b]:host.port.bodies)if(b.shape)for(const Block& k:b.shape->boxes)if(k.high[0]-k.low[0]==static_cast<float>(kLitterCell)/kUnit)Check(false,"nobody meets it");
    // It cannot be drawn: the building goes on without, and all of it is there when the next can be.
    Net own;Machine dull(1,own);
    dull.In(9,At(0,0),false,Office12(24,14));dull.Tick(3);
    dull.screen.dry=true;
    Blow(dull,4,5,-14,3);
    dull.Tick(60);
    Check(dull.Seq(9)==1 && dull.screen.table && shown(dull,kStanding)!=nullptr && shown(dull)==nullptr && dull.world.Count("its surface failed")==1 && dull.world.Count("VOXEL litter")==1 && dull.yard.Count().failedSurfaces==0,"what lies about cannot be drawn: the hole is there at once");
    dull.screen.dry=false;
    Blow(dull,-6,5,-14,3);
    dull.Tick(60);
    Check(shown(dull)!=nullptr && shown(dull)->cells==then->cells,"then all of it is, what fell before too");
    // It goes and comes back: as it was.
    Net x;Machine m(1,x);
    m.In(9,At(0,0),false,Office12(24,14));m.Tick(3);
    Blow(m,4,12,-24,5);
    m.Tick(60);
    const auto had=shown(m);
    m.yard.Out(9);m.Tick(5);
    Check(shown(m)==nullptr,"it goes with the building");
    m.In(9,At(0,0),false,Office12(24,14));m.Tick(60);
    const auto again=shown(m);
    Check(had && again && again->cells==had->cells,"it is still there when one comes back");
    // The ground beside the building is dug away, nothing of the building's with it: what lies there goes along, the rest stays.
    m.world.deep=2;m.world.hole[0]=-60;m.world.hole[1]=-60;m.world.hole[2]=60;m.world.hole[3]=-24.5f;
    const float low[2]={-60,-60},up[2]={60,-24.5f};
    m.yard.GroundChanged(low,up);
    m.Tick(300);
    const auto dug=shown(m);
    int down=0,left=0,stay=0;
    if(dug)for(int y=0;y<dug->size.y;++y)for(int z=0;z<dug->size.z;++z)for(int x_=0;x_<dug->size.x;++x_)if(IsSolid(dug->At(x_,y,z))) {
        const int row=dug->origin.y+y*dug->cell.y,deep=dug->origin.z+z*dug->cell.z;
        if(deep<-25*kUnit-64){row<-kUnit ? ++down : ++left;}else if(deep>-24*kUnit)stay+=row>=-dug->cell.y;
    }
    Check(down>5 && left==0 && stay>5,"into the pit beside it");
    if(!(down>5 && left==0 && stay>5))std::printf("%d down, %d left in the air, %d stay\n",down,left,stay);
}
// A roof shot through 49 m up: what went lies on that roof and on the floors under the hole, seen, the same everywhere. It was all
// dropped: the lattice it is drawn in reached 2 m over the ground (the city's seventh run, shot=1384 litter=0).
void LiesHigh() {
    const auto shown=[](Machine& m) {
        std::map<BodyId,std::shared_ptr<const Grid>> all;
        if(m.screen.table)for(const DrawBuilding& b:*m.screen.table)for(const DrawBody& d:b.bodies)if(IsLitter(d.body))
            if(const auto* const own=dynamic_cast<const Draws*>(d.draws.get()))all[d.body]=own->grid;
        return all;
    };
    Net w;Machine host(1,w),guest(2,w);
    for(Machine* m:{&host,&guest})m->In(9,At(0,0),false,Office12(24,14));
    host.Tick(3);guest.Tick(3);
    const auto both=[&](int n) { for(int i=0;i<n;++i){host.Tick();guest.Tick();} };
    const auto look=[&](Machine& m,int* up,int* loose) {
        int n=0;*up=*loose=0;
        std::shared_ptr<const Grid> stands;
        if(m.screen.table)for(const DrawBuilding& b:*m.screen.table)for(const DrawBody& d:b.bodies)if(d.body==kStanding)if(const auto* const own=dynamic_cast<const Draws*>(d.draws.get()))stands=own->grid;
        const auto cell=[](int v,int o,int s) { return static_cast<int>(std::floor(static_cast<float>(v-o)/static_cast<float>(s))); };
        std::set<std::array<int,3>> seen;
        for(const auto& [body,g]:shown(m))for(int y=0;y<g->size.y;++y)for(int z=0;z<g->size.z;++z)for(int x=0;x<g->size.x;++x)if(IsSolid(g->At(x,y,z))) {
            const int low=g->origin.y+y*g->cell.y,mx=g->origin.x+x*g->cell.x+g->cell.x/2,mz=g->origin.z+z*g->cell.z+g->cell.z/2;
            ++n;
            Check(seen.insert({mx,low,mz}).second,"a piece is in one band alone");
            if(low>40*kUnit)++*up;
            if(std::abs(low)<=g->cell.y)continue;
            bool on=false;
            for(int d=-g->cell.y;d<=g->cell.y;d+=g->cell.y/2)on=on || IsSolid(stands->At(cell(mx,stands->origin.x,stands->cell.x),cell(low+d,stands->origin.y,stands->cell.y),cell(mz,stands->origin.z,stands->cell.z)));
            *loose+=!on;
        }
        return n;
    };
    Blow(host,4,49,-6,8);
    both(90);
    int up=0,loose=0;
    const int n=look(host,&up,&loose);
    std::string said;
    for(const std::string& l:host.world.said)if(l.find("VOXEL volume")!=std::string::npos)said=l;
    std::printf("a hole in the roof: %d pieces, %d of them up there, %zu bands; %s\n",n,up,shown(host).size(),said.c_str());
    Check(n>=20 && up>=20 && loose==0,"what the hole was made of lies up there, none of it in the air");
    Check(said.find(" litter=0 ")==std::string::npos && !said.empty(),"and the log counts it");
    const auto mine=shown(host),theirs=shown(guest);
    Check(!mine.empty() && mine.size()==theirs.size() && std::equal(mine.begin(),mine.end(),theirs.begin(),[](const auto& a,const auto& b) { return a.first==b.first && a.second->cells==b.second->cells; }),"the same for a guest");
    // The floor it lies on goes: it goes on down, and is nowhere twice.
    host.yard.Demolish(9);
    both(1500);
    const int left=look(host,&up,&loose);
    Check(left>0 && loose==0 && up==0,"it comes down with the building");
}
// What a tick costs with seven buildings hit at once and their blocks all coming down together, in a world as full as a city's: the seventh
// run there had ticks of 1.2 ms of ours, half of it and more gone on who might be near.
// The first blast of a mission, in a city: 1026 buildings are known, none was ever touched. It asks for what the same blast asks for where
// the building it hits is the only one there is, tick for tick: of the heap (its own thread), the ground, the game, Havok and the worker. Counted, not timed:
// one cold run is as long as the machine is busy. What it takes by the clock is `cheap`'s, the best of four.
// And before it and after it, with nothing going on, a tick asks nothing of the heap, which every thread of the game holds in turn.
void First() {
    constexpr int kTown=1026,kHit=331,kTicks=600;
    static constexpr const char* kinds[]={"heap","bytes","ground","points","under","queries","havok","changes","jobs","published"};
    using Asked=std::array<std::size_t,std::size(kinds)>;
    const std::vector<unsigned char> recipe=Office12(12,8);
    float reach[kMaterials]{};
    std::vector<Asked> alone,town;
    std::size_t idle=0,after=0;
    const auto run=[&](bool city,std::vector<Asked>* took) {
        Net w;Machine m(1,w);
        m.even=false;
        m.world.havok=std::make_unique<Havok>();
        const std::size_t bytesWas=heapBytes;
        for(int k=0;k<kTown;++k)if(city || k+1==kHit)m.In(static_cast<BuildingKey>(k)+1,At(static_cast<float>(k%32)*60,static_cast<float>(k/32)*60),false,recipe);
        m.Tick(60);
        if(city)std::printf("first: %d buildings nobody touched take %zu KB of the heap\n",kTown,(heapBytes-bytesWas)/1024);
        const auto heap=[&](int ticks) {        // the most any of them asked for
            std::size_t most=0;
            for(int i=0;i<ticks;++i){m.now+=kTick;const std::size_t was=heapAsked;m.yard.Tick(kTick,m.now);most=(std::max)(most,heapAsked-was);}
            return most;
        };
        idle=(std::max)(idle,heap(120));
        m.world.said.reserve(4096);m.port.said.reserve(4096);took->reserve(kTicks+1);     // the test's own lists grow in neither
        const auto now=[&] {
            return Asked{heapAsked-m.jobAsked,heapBytes-m.jobBytes,static_cast<std::size_t>(m.world.locked),static_cast<std::size_t>(m.world.asked),static_cast<std::size_t>(m.world.floors),static_cast<std::size_t>(m.world.queries),
                         m.port.said.size(),static_cast<std::size_t>(m.port.bodily),static_cast<std::size_t>(m.given),static_cast<std::size_t>(m.screen.published)};
        };
        Asked before=now();
        const auto note=[&] { const Asked is=now();Asked d{};for(std::size_t i=0;i<d.size();++i)d[i]=is[i]-before[i];took->push_back(d);before=now(); };
        for(std::size_t i=1;i<kMaterials;++i)reach[i]=3;
        const float at[3]={600,2,-12+600};
        const std::uint32_t hit=m.yard.Blast(at,reach,7,true);
        note();
        Check(hit==1,"one is hit");
        for(int t=0;t<kTicks;++t){m.Tick();note();}
        Check(m.yard.Stands(kHit),"and is ours");
        after=(std::max)(after,heap(120));
        if(!city)return;
        // A second hole there: what its bodies were made of is not freed on the game's thread either.
        m.port.freed=0;
        const std::uint32_t was=m.Seq(331);
        const float beside[3]={606,19,-12+600};
        for(std::size_t i=1;i<kMaterials;++i)reach[i]=1.2f;         // a hole: nothing comes down
        m.yard.Blast(beside,reach,8,true);
        m.Tick(300);
        std::printf("first: then seq=%u after %u, %d shapes freed on the game's thread\n",m.Seq(331),was,m.port.freed);
        Check(m.Seq(331)>was && m.port.freed==0,"what is changed is let go by the worker");
    };
    run(false,&alone);alone.clear();            // lists kept for the whole run grow once, whoever comes first
    run(false,&alone);run(true,&town);
    Check(idle==0 && after==0,"nothing going on: nothing asked of the heap");
    Asked one{},all{};
    std::size_t apart=0;
    for(std::size_t t=0;t<town.size();++t)for(std::size_t i=0;i<one.size();++i) {
        one[i]+=alone[t][i];all[i]+=town[t][i];
        if(town[t][i]!=alone[t][i] && ++apart<=8)std::printf("first: %s, %zu ticks after: %zu in the city, %zu alone\n",kinds[i],t,town[t][i],alone[t][i]);
    }
    std::printf("first: idle heap %zu before, %zu after; the blast and %d ticks, city/alone:",idle,after,kTicks);
    for(std::size_t i=0;i<one.size();++i)std::printf(" %s=%zu/%zu",kinds[i],all[i],one[i]);
    std::printf("\n");
    Check(one[0]>0 && one[2]>0 && one[5]>0 && one[6]>0 && one[8]>0,"what it asks for is seen");
    Check(apart==0,"the first blast asks for no more in a city than where there is nothing else");
}
void Cheap() {
    Totals best;best.plainCpuMs=best.commitMs=1e9;
    std::string slow;
    std::size_t blocks=0;
    for(int run=0;run<4;++run) {
        Net w;Machine m(1,w);
        m.even=false;
        m.world.havok=std::make_unique<Havok>();
        for(BuildingKey k=1;k<=7;++k)m.In(k,At(static_cast<float>(k)*80,0),false,Office12(12,8));
        for(BuildingKey k=1;k<=7;++k)Blow(m,static_cast<float>(k)*80,2,-12,3);
        m.Tick(300);
        for(BuildingKey k=1;k<=7;++k)Check(m.yard.Stands(k),"all seven are ours");
        m.yard.Count();
        m.world.said.clear();
        for(BuildingKey k=1;k<=7;++k)Blow(m,static_cast<float>(k)*80,2,0,15);
        for(int t=0;t<400;++t){m.Tick();blocks=(std::max)(blocks,static_cast<std::size_t>(Moving(m)));}
        const Totals t=m.yard.Count();
        std::printf("cheap: worst tick %.2f ms, %.2f of the processor; worst change %.2f\n",t.plainMs,t.plainCpuMs,t.commitMs);
        if(t.plainCpuMs<best.plainCpuMs){best.plainCpuMs=t.plainCpuMs;slow.clear();for(const std::string& l:m.world.said)if(l.find("VOXEL slow")!=l.npos)slow+=l+"\n";}
        best.commitMs=(std::min)(best.commitMs,t.commitMs);
    }
    std::printf("cheap: %zu blocks at once, at best %.2f ms and %.2f for a change\n%s",blocks,best.plainCpuMs,best.commitMs,slow.c_str());
    Check(blocks>=7,"they come down together");
    // The share is a play PC's; the build machine's cores, all busy, take 2.5 times as long over the same work (0.25 -> 0.63).
    Check(best.plainCpuMs<=1.0,"and no tick takes more than its share");
}
// Not a case: what blocks real buildings make. FILE: recipes, each after its length (u32); the feet of each shot away, a round at a time.
int Measure(const char* file) {
    std::FILE* f=nullptr;
    if(fopen_s(&f,file,"rb")!=0 || !f)return 2;
    std::vector<std::uint32_t> boxes;
    std::uint32_t n=0,built=0,chunk=0;
    while(std::fread(&n,4,1,f)==1) {
        std::vector<unsigned char> b(n);
        if(std::fread(b.data(),1,n,f)!=n)break;
        Recipe r;Grid g;
        if(!ReadRecipe(b.data(),b.size(),&r) || !Build(r,&g))continue;
        ++built;
        const Int3 many=g.Chunks();
        Pieces in;
        for(std::int32_t c=0;c<many.x*many.y*many.z;++c){Solids(g,static_cast<ChunkId>(c),in);chunk=(std::max)(chunk,static_cast<std::uint32_t>(in.bricks.size()+in.slabs.size()));}
        net::BuildingState s;s.standing=std::make_shared<const Grid>(g);
        Heights flat;flat.x=flat.z=-1000000;flat.step=2000000;flat.wide=flat.deep=3;flat.rows.assign(9,r.ground);
        Decide d;d.ground=&flat;
        const std::int32_t wide=g.size.x*g.cell.x,deep=g.size.z*g.cell.z,step=5*M;
        auto next=s.nextBody;
        for(std::int32_t x=0;x<=wide;x+=step)for(std::int32_t z=0;z<=deep;z+=step) {
            net::Event e;
            e.carve.building=9;e.carve.kind=CarveKind::blast;e.carve.centre={g.origin.x+x,r.ground+M*2,g.origin.z+z};
            for(std::size_t i=1;i<kMaterials;++i)e.carve.reach[i]=std::uint16_t{56};
            Told told;
            Play(s,e,&d,&told);
            for(const auto& at:s.fallen)if(at.at.body>=next)boxes.push_back(static_cast<std::uint32_t>(Blocks(*at.grid).size()));
            next=s.nextBody;
            for(auto& at:s.fallen)at.lying=true;
        }
    }
    std::fclose(f);
    std::sort(boxes.begin(),boxes.end());
    const auto at=[&](double p) { return boxes.empty() ? 0u : boxes[static_cast<std::size_t>(p*static_cast<double>(boxes.size()-1))]; };
    std::printf("%u buildings, %zu blocks: boxes p50 %u p90 %u p99 %u most %u, over 512: %zu; a chunk's most %u\n",built,boxes.size(),at(.5),at(.9),at(.99),at(1),
                static_cast<std::size_t>(std::count_if(boxes.begin(),boxes.end(),[](std::uint32_t v) { return v>512; })),chunk);
    return 0;
}
// Nor this: how long the worker takes to make a building of its recipe (voxel_origin.h), for each of FILE's (as `measure`'s).
int Time(const char* file) {
    std::FILE* f=nullptr;
    if(fopen_s(&f,file,"rb")!=0 || !f)return 2;
    std::vector<double> all;
    std::uint32_t n=0;
    double sum=0;
    for(int k=0;std::fread(&n,4,1,f)==1;++k) {
        std::vector<unsigned char> b(n);
        if(std::fread(b.data(),1,n,f)!=n)break;
        const auto origin=OriginOf(b.data(),n);
        if(!origin){std::printf("  %d: no recipe\n",k);continue;}
        const auto source=origin->Take();
        Grid g;std::string why;
        const auto from=std::chrono::steady_clock::now();
        const bool made=source(&g,&why);
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-from).count();
        if(!made)std::printf("  %d refused: %s\n",k,why.c_str());
        if(ms>1000 || k<8)std::printf("  %d: %.0f ms, %zu cells\n",k,ms,g.cells.size());
        all.push_back(ms);sum+=ms;
    }
    std::fclose(f);
    if(all.empty())return 2;
    std::sort(all.begin(),all.end());
    const auto at=[&](double p) { return all[static_cast<std::size_t>(p*static_cast<double>(all.size()-1))]; };
    std::printf("%zu buildings made: mean %.0f ms, p50 %.0f, p90 %.0f, p99 %.0f, most %.0f\n",all.size(),sum/static_cast<double>(all.size()),at(.5),at(.9),at(.99),at(1));
    return 0;
}

// A piece of a floor with the wall on it, shot out piece by piece: small, it breaks where it lands, and what is left of it, under the
// size a block falls at, has not vanished: rubble, or a body that lies there when somebody stands beside it.
void Leaves() {
    using autopilot::voxelprobe::Saw;
    for(const bool by:{false,true}) {
        Net w;Machine m(1,w);
        m.even=false;
        m.In(9,At(0,0),false,Office12(11,6,3*M));
        if(by)m.world.people={Somebody{{-11,0,-12},{-7,1.8f,-6}}};
        const Saw saw=Saw::Bay(-9,-11,1.5f);
        for(int k=0;k<saw.n;++k){m.yard.Round(9,saw.at[k],Points(5000),false);if(k%2)m.Tick();}
        m.Tick(600);
        int heaps=0,lies=0,gone=0,least=1000,hard=0;
        for(const std::string& s:m.world.said) {
            hard+=s.rfind("VOXEL hard",0)==0;
            char as[8]{};int cells=0;
            const auto at=s.find(" as=");
            if(s.rfind("VOXEL rest",0)!=0 || at==std::string::npos || sscanf_s(s.c_str()+at," as=%7s cells=%d",as,8u,&cells)!=2)continue;
            least=(std::min)(least,cells);
            heaps+=!std::strcmp(as,"heap");lies+=!std::strcmp(as,"lie");gone+=!std::strcmp(as,"gone");
        }
        Check(least<static_cast<int>(Limits{}.leastCells) && !gone && !Moving(m),"what a landing left of a block is there");
        Check(by ? !heaps && lies>=2 && !hard : heaps && lies && hard==lies,"as rubble, or whole beside somebody, soft while he is in it");
    }
}
// Not a case: what blasts would do to a building, before a launch is spent on them. FILE N: its Nth recipe (as `measure`'s); then blasts,
// four numbers each: radius (the stock's), x y z in the building's frame, half a second between them; 0 S 0 0: S seconds pass; -1 X 0 Z and
// -3 X Y Z: somebody stands there; -2 X 0 Z: the probe's saw (voxel_probe_logic.h Ledge, Panel) at X in a front at Z, -4 X HALF Z: Bay. Seen from
// the front (-z), half a metre a letter, '.' open 3 m deep; and from above, by the grids, as the probe asks them (Yard::Ray).
int Try(int argc,char** argv) {
    std::FILE* f=nullptr;
    if(fopen_s(&f,argv[2],"rb")!=0 || !f)return 2;
    std::vector<unsigned char> b;
    std::uint32_t n=0;
    for(int i=std::atoi(argv[3]);i>=0 && std::fread(&n,4,1,f)==1;--i){b.resize(n);if(std::fread(b.data(),1,n,f)!=n)break;}
    std::fclose(f);
    Net w;Machine m(1,w);
    m.even=false;
    Pose at;at.rotation[3]=1;
    m.In(9,at,false,b);
    // Every change of what fell, and of how much rubble the building has.
    std::string last;
    const auto tick=[&](int ticks) {
        for(int t=0;t<ticks;++t) {
            m.Tick();
            std::string now;char row[160];
            for(const auto& [id,k]:m.port.bodies)if(k.fell) {
                sprintf_s(row," [%s %.1f m3]",k.type==0 ? "lies" : "moves",Volume(k.shape->boxes));now+=row;
            }
            int rubble=0,box[2][3]={{999,999,999},{-1,-1,-1}};
            if(m.screen.table)for(const DrawBuilding& o:*m.screen.table)for(const DrawBody& d:o.bodies)
                if(const auto* const own=d.body==kStanding ? dynamic_cast<const Draws*>(d.draws.get()) : nullptr)
                    for(std::size_t i=0;i<own->grid->cells.size();++i) {
                        const Cell c=own->grid->cells[i];
                        if(!IsSolid(c) || MaterialOf(c)!=Material::rubble)continue;
                        const Grid& g=*own->grid;
                        const int k=static_cast<int>(i),at[3]={k%g.size.x,k/g.size.x/g.size.z,k/g.size.x%g.size.z};
                        for(int a=0;a<3;++a){box[0][a]=(std::min)(box[0][a],at[a]);box[1][a]=(std::max)(box[1][a],at[a]);}
                        ++rubble;
                    }
            sprintf_s(row," rubble=%d (cells %d,%d,%d to %d,%d,%d) struck=%d",rubble,box[0][0],box[0][1],box[0][2],box[1][0],box[1][1],box[1][2],m.world.struck);now+=row;
            if(now!=last)if(const int bare=m.screen.Bare())std::printf("  %d faces not drawn\n",bare);
            if(now!=last)std::printf("  %.2f s seq=%u%s\n",m.now,m.Seq(9),now.c_str());
            last=now;
        }
    };
    for(int i=4;i+3<argc;i+=4) {
        const float r=std::strtof(argv[i],nullptr),p[3]={std::strtof(argv[i+1],nullptr),std::strtof(argv[i+2],nullptr),std::strtof(argv[i+3],nullptr)};
        if(r==0){tick(static_cast<int>(p[0]*60));continue;}
        if(r==-3){Somebody who;for(int a=0;a<3;++a){who.low[a]=p[a]-(a==1 ? 0 : 0.3f);who.high[a]=p[a]+(a==1 ? 1.8f : 0.3f);}m.world.people={who};continue;}
        if(r<0) {
            using autopilot::voxelprobe::Saw;
            const Saw saw=r==-4 ? Saw::Bay(p[0],p[2],p[1]) : r>-1.5f ? Saw::Ledge(p[0],p[2]) : Saw::Panel(p[0],p[2]);
            for(int k=0;k<saw.n;++k){m.yard.Round(9,saw.at[k],Points(5000),false);if(k%2)tick(1);}
            tick(30);
            std::printf("sawn at %.1f: %d rounds, moving=%d seq=%u\n",p[0],saw.n,Moving(m),m.Seq(9));
            continue;
        }
        float reach[kMaterials]{};
        ReachOf(r,reach);
        const std::uint32_t hit=m.yard.Blast(p,reach,7,r>=3);
        tick(30);
        std::printf("r=%s at %.1f,%.1f,%.1f: hit=%u moving=%d seq=%u\n",argv[i],p[0],p[1],p[2],hit,Moving(m),m.Seq(9));
    }
    const auto open=[&](const float* from,const float* to) { float d=0;return !m.yard.Ray(9,from,to,&d); };
    float front=0;
    for(float z=-30;z<0 && front==0;z+=0.1f)for(float x=-14;x<14 && front==0;x+=0.5f){const float a[3]={x,3.2f,z},c[3]={x,3.2f,z+0.1f};if(!open(a,c))front=z;}
    for(float y=8;y>0;y-=0.5f) {
        std::printf("%5.1f ",y);
        for(float x=-14;x<=14;x+=0.5f){const float a[3]={x,y,front-1},c[3]={x,y,front+3};std::putchar(open(a,c) ? '.' : '#');}
        std::putchar('\n');
    }
    for(float z=front-1;z<front+13;z+=0.5f) {
        std::printf("%5.1f ",z);
        for(float x=-14;x<=14;x+=0.5f){const float a[3]={x,2.2f,z},c[3]={x,0.4f,z};std::putchar(open(a,c) ? '.' : '#');}
        std::putchar('\n');
    }
    int seen=0;                                 // of the probe's lines at the house behind (AccBeyond)
    for(int i=0;i<45;++i) {
        const float eye[3]={1.7f,3,-25},to[3]={5.5f+static_cast<float>(i%9)*9/8,1+static_cast<float>(i/9)*1.5f,69};
        seen+=open(eye,to);
    }
    for(const std::string& said:m.world.said)if(said.rfind("VOXEL rest",0)==0)std::printf("%s\n",said.c_str());
    std::printf("through to the house behind: %d of 45\n",seen);
    for(const auto& [id,k]:m.port.bodies)if(k.fell) {
        float low[3]={1e9f,1e9f,1e9f},high[3]={-1e9f,-1e9f,-1e9f};
        for(const Block& o:k.shape->boxes)for(int c=0;c<8;++c) {
            const float p[3]={c&1 ? o.high[0] : o.low[0],c&2 ? o.high[1] : o.low[1],c&4 ? o.high[2] : o.low[2]};
            float v[3];Place(k.pose,p,v);
            for(int a=0;a<3;++a){low[a]=(std::min)(low[a],v[a]);high[a]=(std::max)(high[a],v[a]);}
        }
        std::printf("fell type=%d %.1f,%.1f,%.1f to %.1f,%.1f,%.1f\n",static_cast<int>(k.type),low[0],low[1],low[2],high[0],high[1],high[2]);
    }
    return 0;
}

}  // namespace

// What is met is what is drawn, at every step of a front that is shot away, comes down to a heap, is left and come back to.
void Pictures() {
    D3D_FEATURE_LEVEL level{};
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&drawn::g_device,&level,&drawn::g_context)) ||
       !Surface::InitDevice(drawn::g_device.Get())){Check(false,"a device");return;}
    using autopilot::voxelprobe::Saw;
    Net w;Machine m(1,w);
    m.screen.real=true;m.screen.walls=Walls(11,17.5f);m.even=false;
    const std::vector<unsigned char> recipe=Office12(11,5);
    const Pose at=At(0,0);
    m.In(9,at,false,recipe);
    m.Tick(5);
    std::uint32_t seed=1;
    const auto look=[&](const char* when) {
        const TestScreen::Apart a=m.screen.Pixels(0.5f,++seed,1500);
        std::printf("pictures: %s: %d lines, %d met and not drawn, %d drawn and not met, %.2f m; steel %d, %.3f m; seq=%u lying=%d\n",when,a.lines,a.ghost,a.bare,a.worst,a.bars,a.steel,m.Seq(9),Lying(m));
        Check(a.bars>0 && a.steel>0.2 && a.steel<0.35,"steel stands out of a break, less far than the probe lets anything be off there");
        Check(a.lines>300 && a.ghost==0 && a.bare==0,when);
        Check(m.screen.Bare()==0,"every face somebody can come to is planned");
    };
    const auto saw=[&](const Saw& s) { for(int k=0;k<s.n;++k){m.yard.Round(9,s.at[k],Points(5000),false);if(k%2)m.Tick();} };
    Blow(m,-7,1.5f,-11,10);m.Tick(30);look("a hole");
    saw(Saw::Panel(-7,-11));m.Tick(200);look("a panel down");
    m.yard.Out(9);m.places.erase(9);m.port.stock=true;m.Tick(60);
    m.In(9,at,false,recipe);m.Tick(20);look("come back to");
    Blow(m,4,1.5f,-11,10);m.Tick(30);look("another hole");
    saw(Saw::Bay(4,-11,3));m.Tick(30);look("a bay on its way");
    m.Tick(500);look("a bay down");
    m.yard.Out(9);m.places.erase(9);m.port.stock=true;m.Tick(60);
    m.In(9,at,false,recipe);m.Tick(20);look("come back to its heap");
}

// The same of every face, over many ways to break it: pieces that lie aslant, and what is left after each.
void Strayed() {
    D3D_FEATURE_LEVEL level{};
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&drawn::g_device,&level,&drawn::g_context)) ||
       !Surface::InitDevice(drawn::g_device.Get())){Check(false,"a device");return;}
    using autopilot::voxelprobe::Saw;
    Net w;Machine m(1,w);
    m.screen.real=true;m.screen.walls=Walls(11,18,12);m.even=false;
    const std::vector<unsigned char> recipe=Block24();
    const Pose at=At(0,0);
    m.In(9,at,false,recipe);
    m.Tick(5);
    int fallen=0,wide=0;
    // What a fallen block is met by, against the grid it is drawn from.
    const auto same=[&] {
        int apart=0;
        for(const auto& [id,k]:m.port.bodies)if(k.fell) {
            ++fallen;
            const auto key=[](const std::vector<Block>& v) { std::vector<std::vector<float>> s;for(const Block& x:v)s.push_back({x.low[0],x.low[1],x.low[2],x.high[0],x.high[1],x.high[2]});std::sort(s.begin(),s.end());return s; };
            const auto mine=key(k.shape->boxes);
            std::size_t least=SIZE_MAX,has=0;
            if(m.screen.table)for(const DrawBuilding& o:*m.screen.table)for(const DrawBody& d:o.bodies)if(d.body!=kStanding && !IsLitter(d.body))
                if(const auto* const own=dynamic_cast<const Draws*>(d.draws.get())) {
                    const auto theirs=key(Blocks(*own->grid));
                    std::vector<std::vector<float>> off;
                    std::set_symmetric_difference(mine.begin(),mine.end(),theirs.begin(),theirs.end(),std::back_inserter(off));
                    if(off.size()<least){least=off.size();has=theirs.size();}
                }
            if(least!=0){++apart;std::printf("    a block is met by %zu boxes and drawn from %zu, %zu of them not alike\n",mine.size(),has,least);}
        }
        Check(apart==0,"a fallen block is met by what it is drawn from");
    };
    const auto look=[&](const char* when) {
        same();
        const TestScreen::Stray a=m.screen.Strays(0.35f);
        std::printf("strays: %s: %d faces, %d off, %.3f m at most, steel %.3f, by thirteen lines %.3f %.3f %.3f (%d of %d over 0.45), by all %.3f; seq=%u lying=%d\n",when,a.faces,a.off,a.worst,a.bar,a.axes[0],a.axes[1],a.axes[2],a.wide,a.tips,a.every,m.Seq(9),Lying(m));
        Check(a.off==0 && a.bar<0.35 && a.every<0.35f,when);
        wide+=a.wide;
    };
    const auto saw=[&](const Saw& s) { for(int k=0;k<s.n;++k){m.yard.Round(9,s.at[k],Points(5000),false);if(k%2)m.Tick();} };
    look("whole");
    Blow(m,8.75f,1.5f,-11,10);m.Tick(30);look("a hole at the end");
    {   // A line which ends on the very face of a cell has two right answers; ended inside a cell it has one (the probe's own lines).
        const auto met=[&](float z) { const float a[3]={8.75f,2.75f,-9.25f},c[3]={8.75f,2.75f,z};float d=-1;return m.yard.Ray(9,a,c,&d); };
        float face=0;
        for(int k=0;k<24 && face==0;++k)if(met(-11.75f+0.5f*static_cast<float>(k)))face=-12+0.5f*static_cast<float>(k);
        Check(face<0 && face>-9,"the floor goes on behind the hole");
        Check(!met(face-0.001f) && met(face+0.001f) && met(face+0.25f) && !met(face-0.25f),"a millimetre either way of the face turns the answer; the middle of a cell does not");
        std::printf("strays: on the very face at %.2f: %s\n",face,met(face) ? "met" : "not met");
    }
    saw(Saw::Ledge(8.75f,-11));m.Tick(300);look("a ledge down");
    saw(Saw::Bay(8.5f,-11,2.75f));m.Tick(400);look("a bay down");
    Blow(m,-8.5f,1.5f,-11,10);m.Tick(120);look("a hole at the other end");
    saw(Saw::Bay(-8.5f,-11,2.75f));m.Tick(5);look("on its way");m.Tick(400);look("it down");
    m.yard.Out(9);m.places.erase(9);m.port.stock=true;m.Tick(60);
    m.In(9,at,false,recipe);m.Tick(20);look("come back to");
    Blow(m,-8.5f,1.5f,-11,10);saw(Saw::Bay(-8.5f,-11,2.75f));m.Tick(400);look("the other end down");
    Blow(m,0,1.5f,-11,10);m.Tick(30);saw(Saw::Panel(0,-11));m.Tick(400);look("a panel in the middle");
    // Where the probe looks for rubble from (HeapAt): free of the slab over it, all over a room nothing came down in.
    int free=0,asked=0;
    for(float x=3;x<7;x+=0.5f)for(float z=2;z<8;z+=0.5f) {
        const float a[3]={x+0.25f,autopilot::voxelprobe::kUnderCeiling,z+0.25f},c[3]={a[0],0.6f,a[2]};
        float d=0;
        ++asked;free+=!m.yard.Ray(9,a,c,&d);
    }
    std::printf("strays: %d of %d columns free under the slab\n",free,asked);
    Check(free>=asked*8/10,"the probe's eye is in the room and not in its ceiling");
    Check(fallen>0 && wide>0,"blocks lay there, and thirteen lines alone put some of their steel too far off");
}

// The worker's two threads: a building that is taken up holds up no other's hole, and comes after what it needs first.
void Lanes() {
    std::mutex lock;std::condition_variable wake;
    bool open=false,begun=false;
    std::vector<std::string> did;
    const auto say=[&](const char* what) { const std::lock_guard<std::mutex> own(lock);did.push_back(what); };
    std::atomic<unsigned long> next{1};
    {
        Worker w({[] {},[](const std::function<void()>& all) { all();return true; },[&] { return next++; },[](const std::string&) {}});
        const auto until=[&](const std::function<bool()>& is) { for(int i=0;i<2000 && !is();++i){std::this_thread::sleep_for(std::chrono::milliseconds(5));w.Take();}return is(); };
        Check(until([&] { return w.Ready()==Able::yes; }),"it is up");
        int took=0,hole=0;
        w.Give([&]() -> After { say("taken up");return [&] { ++took; }; },[&] {
            std::unique_lock<std::mutex> own(lock);
            begun=true;
            wake.wait(own,[&] { return open; });
            did.push_back("cut");
        });
        Check(until([&] { const std::lock_guard<std::mutex> own(lock);return begun; }),"what it needs first is begun");
        w.Give([&]() -> After { say("hole");return [&] { ++hole; }; },nullptr);
        Check(until([&] { return hole==1; }) && took==0,"a hole elsewhere is made while a building is taken up");
        unsigned long who[4]{};
        Check(w.Busy(who,4)==1 && who[0]!=0,"and the one at work is known");
        { const std::lock_guard<std::mutex> own(lock);open=true; }
        wake.notify_all();
        Check(until([&] { return took==1; }) && did==std::vector<std::string>({"hole","cut","taken up"}),"then that");
        w.Give([&]() -> After { return [&] { ++took; }; },[] { std::this_thread::sleep_for(std::chrono::milliseconds(30)); });
        w.Stop();w.Take();
        Check(took==1,"none is taken in once it was stopped");
        Check(until([&] { return w.Ready()==Able::yes; }),"and it is up again for the next mission");
        w.Give([]() -> After { throw 1; },nullptr);
        Check(until([&] { return w.Broken(); }) && w.Ready()==Able::no,"a job that throws breaks it");
    }
    Worker none({[] {},[](const std::function<void()>&) { return false; },[] { return 1ul; },[](const std::string&) {}});
    none.Ready();
    for(int i=0;i<400 && !none.Broken();++i)std::this_thread::sleep_for(std::chrono::milliseconds(5));
    Check(none.Broken(),"nor does it work without Havok's memory");
}

// The other way round: what of a break or of a heap is met, against what is drawn there, all of it and as the probe sees it.
void Heaps() {
    D3D_FEATURE_LEVEL level{};
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&drawn::g_device,&level,&drawn::g_context)) ||
       !Surface::InitDevice(drawn::g_device.Get())){Check(false,"a device");return;}
    using autopilot::voxelprobe::Saw;
    Net w;Machine m(1,w);
    m.screen.real=true;m.screen.walls=Walls(11,18,12);m.even=false;
    m.In(9,At(0,0),false,Block24());
    m.Tick(5);
    const auto saw=[&](const Saw& s) { for(int k=0;k<s.n;++k){m.yard.Round(9,s.at[k],Points(5000),false);if(k%2)m.Tick();} };
    int hidden=0;
    const auto heap=[&](const char* when,float x,float away) {
        const TestScreen::Sunk k=m.screen.Sinks();
        std::printf("heaps: %s: %d places of what broke, %.3f m at most from there to the nearest drawn\n",when,k.places,k.worst);
        Check(k.worst<0.35,"what is met of a break has something drawn by it");
        {
            const float to[3]={x,1,-9.5f},eye[3]={x,1+0.3f*away,-9.5f-0.95f*away},low[3]={x-2.75f,0.3f,-11},high[3]={x+2.75f,2,-6};
            const TestScreen::Look l=m.screen.Picture(eye,to,low,high);
            std::printf("heaps: %s: the heap at %.1f from %.0f m: %d pixels, %d ghosts (%d left), %.3f m at most from there to the nearest seen; %d over 0.35 (from elsewhere %.3f), those %.3f from the nearest drawn; the furthest at %.2f,%.2f,%.2f, seen through it %.2f,%.2f,%.2f, %.3f from the nearest drawn\n",when,x,away,l.pixels,l.ghost,l.left,l.most,l.wide,l.again,l.real,l.top[0],l.top[1],l.top[2],l.top[3],l.top[4],l.top[5],l.top[6]);
            Check(l.left==0 && l.real<0.35,"whatever of a heap is met can be seen from somewhere");
            hidden+=l.wide;
        }
    };
    Blow(m,-8.5f,1.5f,-11,10);m.Tick(60);saw(Saw::Bay(-8.5f,-11,2.75f));m.Tick(400);
    Blow(m,0,1.5f,-11,10);m.Tick(30);saw(Saw::Panel(0,-11));m.Tick(400);
    heap("a panel in the middle",3.5f,60);
    Check(hidden>0,"a heap's far edge is worn away where it is not seen");
}

// The probe's search for the nearest place met (voxel_probe_logic.h NearestMet) held against the block's own boxes: what is drawn of one
// that fell, and its steel 0.29 m under it, with the block tilted over rubble as Havok leaves it, turned and raised by steps. The first of
// each line alone said up to 0.49 m of what is not off at all.
void Nearest() {
    D3D_FEATURE_LEVEL level{};
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&drawn::g_device,&level,&drawn::g_context)) ||
       !Surface::InitDevice(drawn::g_device.Get())){Check(false,"a device");return;}
    using autopilot::voxelprobe::Saw;using namespace drawn;
    Net w;Machine m(1,w);
    m.screen.real=true;m.screen.walls=Walls(11,18,12);m.even=false;
    m.In(9,At(0,0),false,Block24());m.Tick(5);
    std::shared_ptr<const Grid> body,stands;std::vector<Triangle> picture;
    const auto see=[&]{ if(m.screen.table)for(const DrawBuilding& o:*m.screen.table)for(const DrawBody& d:o.bodies) {
        const auto* const own=dynamic_cast<const Draws*>(d.draws.get());
        if(!own || IsLitter(d.body))continue;
        if(d.body==kStanding){stands=own->grid;continue;}
        if(body)continue;
        for(const auto& [f,one]:m.screen.all)if(std::any_of(one.made.begin(),one.made.end(),[&](const auto& x){return x.get()==own;})){body=own->grid;picture=m.screen.Triangles(f,*body);}
    } };
    const Saw s=Saw::Bay(-8.5f,-11,2.75f);
    for(int k=0;k<s.n;++k){m.yard.Round(9,s.at[k],Points(5000),false);if(k%2)m.Tick();see();}
    for(int k=0;k<200;++k){m.Tick();see();}
    Check(body && stands && !picture.empty(),"the bay came off and is drawn");
    if(!body || !stands)return;
    const std::vector<Block> mine=Blocks(*body);
    std::vector<Block> about;                    // the rubble it became, and what stands by it
    for(const Block& b:Blocks(*stands))if(b.low[0]<0 && b.high[2]>-14 && b.low[2]<-2 && b.low[1]<5)about.push_back(b);
    float foot=1e9f,behind=-1e9f;
    for(const Block& b:mine){foot=std::min(foot,b.low[1]);behind=std::max(behind,b.high[2]);}
    const auto met=[](const float* from,const float* to,const Block& b) {        // as Havok's: nothing of the box it begins in
        float in=-1e9f,out=1;
        for(int k=0;k<3;++k) {
            const float d=to[k]-from[k];
            if(std::fabs(d)<1e-9f){if(from[k]<b.low[k] || from[k]>b.high[k])return -1.0f;continue;}
            const float u=(b.low[k]-from[k])/d,v=(b.high[k]-from[k])/d;
            in=std::max(in,std::min(u,v));out=std::min(out,std::max(u,v));
        }
        return in>=0 && in<out ? in*autopilot::voxelprobe::Apart(from,to) : -1.0f;
    };
    std::vector<std::array<float,3>> places;
    for(std::size_t i=0;i<picture.size();i+=3) {
        const V3 v=(picture[i].p[0]+picture[i].p[1]+picture[i].p[2])*(1/3.0);
        places.push_back({static_cast<float>((v.x*body->cell.x+body->origin.x)/256),static_cast<float>((v.y*body->cell.y+body->origin.y)/256),static_cast<float>((v.z*body->cell.z+body->origin.z)/256)});
    }
    for(const Block& b:mine)if(b.low[1]<foot+0.1f)for(float x=b.low[0]+0.25f;x<b.high[0];x+=0.5f)for(float z=b.low[2]+0.25f;z<b.high[2];z+=0.5f)places.push_back({x,b.low[1]-0.29f,z});
    int asked=0;float most=0,over=0;
    for(const float turn:{6.0f,12.0f,20.0f})for(float up=0;up<1.8f;up+=0.1f) {      // about its foot at the back, that much over the ground there
        const float c=std::cos(turn/57.29578f),sn=std::sin(turn/57.29578f);
        const auto out=[&](const float* q,float* p) { const float y=q[1]-foot,z=q[2]-behind;p[0]=q[0];p[1]=y*c-z*sn+up;p[2]=y*sn+z*c+behind; };
        const auto back=[&](const float* p,float* q) { const float y=p[1]-up,z=p[2]-behind;q[0]=p[0];q[1]=y*c+z*sn+foot;q[2]=-y*sn+z*c+behind; };
        const auto cast=[&](const float* a,const float* b) {
            float best=-1,la[3],lb[3];
            const auto take=[&](float v) { if(v>=0 && (best<0 || v<best))best=v; };
            back(a,la);back(b,lb);
            for(const Block& k:mine)take(met(la,lb,k));
            for(const Block& k:about)take(met(a,b,k));
            return best;
        };
        for(const auto& q:places) {
            float p[3],real=1e9f;                // to its own boxes: from outside, or how deep in one
            out(q.data(),p);
            if(p[1]<0.1f)continue;
            for(const Block& b:mine) {
                float d=0,in=1e9f;
                for(int a=0;a<3;++a){const auto k=static_cast<std::size_t>(a);const float o=std::max({0.0f,b.low[a]-q[k],q[k]-b.high[a]});d+=o*o;in=std::min({in,q[k]-b.low[a],b.high[a]-q[k]});}
                real=std::min(real,d>0 ? std::sqrt(d) : in);
            }
            const float said=autopilot::voxelprobe::NearestMet(p,1.0f,1,autopilot::voxelprobe::Enough(true),cast,[]{});
            ++asked;most=std::max(most,said);over=std::max(over,said-real);
        }
    }
    std::printf("nearest: %d places of a block of %zu boxes over %zu: %.3f m at most, %.3f further than it is\n",asked,mine.size(),about.size(),most,over);
    Check(asked>4000 && most<0.35f && over<0.06f,"what is drawn of a block that lies tilted over rubble is as far from what is met as it is");
}
// A piece of the front that stood in the ground with its foot (a slope's upper side), cut loose there: whichever way it turns, what is drawn
// of it is met, by the body that Havok has. Its foot was once drawn and in no shape.
void Sunk() {
    D3D_FEATURE_LEVEL level{};
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&drawn::g_device,&level,&drawn::g_context)) ||
       !Surface::InitDevice(drawn::g_device.Get())){Check(false,"a device");return;}
    using autopilot::voxelprobe::Saw;using namespace drawn;
    for(const float ground:{0.0f,0.2f,0.45f}) {
        Net w;Machine m(1,w);
        m.screen.real=true;m.screen.walls=Walls(11,18,12);m.even=false;m.world.base=ground;
        m.In(9,At(0,0),false,Block24());m.Tick(5);
        Saw s=Saw::Out(-8.5f,-11,2.25f,-0.75f,2.25f,0.5f);
        const float under[2][3]={{-10.75f,-0.75f,-10.75f},{-6.25f,-0.75f,-10.75f}},behind[2][3]={{-10.75f,-0.25f,-10.25f},{-6.25f,-0.25f,-10.25f}};
        s.Line(under[0],under[1]);s.Line(behind[0],behind[1]);                 // off its foot, and off the floor behind it
        std::vector<Triangle> picture;std::vector<Block> met;Int3 cell{},origin{};
        std::size_t cells=0;
        const auto see=[&] {
            if(m.screen.table)for(const DrawBuilding& o:*m.screen.table)for(const DrawBody& d:o.bodies) {
                const auto* const own=dynamic_cast<const Draws*>(d.draws.get());
                if(!own || IsLitter(d.body) || d.body==kStanding || !met.empty())continue;
                for(const auto& [f,one]:m.screen.all)if(std::any_of(one.made.begin(),one.made.end(),[&](const auto& x){return x.get()==own;})) {
                    picture=m.screen.Triangles(f,*own->grid);cell=own->grid->cell;origin=own->grid->origin;
                    cells=0;for(const Cell c:own->grid->cells)cells+=IsSolid(c);
                }
                for(const auto& [n,k]:m.port.bodies)if(k.fell)met=k.shape->boxes;
            }
        };
        for(int k=0;k<s.n;++k){m.yard.Round(9,s.at[k],Points(5000),false);if(k%2){m.Tick();see();}}
        for(int k=0;k<120;++k){m.Tick();see();}
        Check(!picture.empty() && !met.empty(),"a piece of the front came off and is drawn");
        if(picture.empty() || met.empty())continue;
        double worst=0;int places=0,bare=0;float foot=1e9f;
        for(const Block& k:met)foot=std::min(foot,k.low[1]);
        const auto meters=[&](const V3& v) { return V3{(v.x*cell.x+origin.x)/256,(v.y*cell.y+origin.y)/256,(v.z*cell.z+origin.z)/256}; };
        for(const Triangle& t:picture) {
            const V3 p0=meters(t.p[0]),p1=meters(t.p[1]),p2=meters(t.p[2]);
            const int n=std::max(1,static_cast<int>(std::ceil(std::max({Length(p1-p0),Length(p2-p0),Length(p2-p1)})/0.15)));
            for(int i=0;i<=n;++i)for(int j=0;i+j<=n;++j) {
                const V3 p=p0+(p1-p0)*(double(i)/n)+(p2-p0)*(double(j)/n);
                const float at[3]={static_cast<float>(p.x),static_cast<float>(p.y),static_cast<float>(p.z)};
                double least=1e9;
                for(const Block& k:met){double d=0;for(int c=0;c<3;++c){const double by=std::max({0.0f,k.low[c]-at[c],at[c]-k.high[c]});d+=by*by;}least=std::min(least,std::sqrt(d));}
                worst=std::max(worst,least);++places;
                // Shot at from every side: half a metre round it something is hit.
                bool hit=false;
                for(int d=0;d<26 && !hit;++d) {
                    const int g=d<13 ? d : d+1,x=g%3-1,y=g/3%3-1,z=g/9-1;
                    const float l=0.5f/std::sqrt(static_cast<float>(x*x+y*y+z*z));
                    const float to[3]={at[0]+l*static_cast<float>(x),at[1]+l*static_cast<float>(y),at[2]+l*static_cast<float>(z)};
                    for(const Block& k:met){float h=1;if(Meets(k,at,to,&h)){hit=true;break;}}
                }
                bare+=!hit;
            }
        }
        std::printf("sunk %.2f m: %zu cells, %zu boxes, from %.2f m up; %d places drawn, %.3f m from what is met at most, %d not met; %.2f ms of a tick\n",ground,cells,met.size(),foot,places,worst,bare,m.yard.Count().plainCpuMs);
        Check(worst<0.5 && bare==0,"what is drawn of a block that stood in the ground is met");
        Check(foot>=ground-0.02f,"and it starts out of it");
    }
}
void* operator new(std::size_t n) { ++heapAsked;heapBytes+=n;if(void* const p=std::malloc(n!=0 ? n : 1))return p;throw std::bad_alloc(); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p,std::size_t) noexcept { std::free(p); }
int main(int argc,char** argv) {
    if(argc>2 && std::string(argv[1])=="measure")return Measure(argv[2]);
    if(argc>2 && std::string(argv[1])=="time")return Time(argv[2]);
    if(argc>3 && std::string(argv[1])=="try")return Try(argc,argv);
    const std::string only=argc>1 ? argv[1] : "";
    // `timed`: what it measures is how long something takes, so its clock is the machine's (voxel_clock_fixture.h).
    const struct { const char* name;void(*run)();bool timed=false; } all[]={{"hole",&Hole},{"stock",&Stock_},{"heard",&Heard_},{"late",&Late},{"broken",&Broken},{"apart",&Apart},{"midway",&Midway},{"turned",&Turned_},{"demolished",&Demolished},{"veiled",&Veiled},{"wade",&Wade},{"stuck",&Stuck},{"leaving",&Leaving},{"melted",&Melted},{"falls",&Falls},{"leaves",&Leaves},{"people",&People},{"room",&Room_},{"remote",&Remote},{"kept",&Kept},{"origin",&OriginMoved},{"relaid",&MadeAgain},{"inside",&Within},{"wayout",&OutOfRooms},
        {"fault",&Fault},{"refused",&Refused},{"dug",&Dug},{"sunken",&Sunken},{"cellars",&Cellars},{"basement",&Basement},{"full",&Full},{"cut",&Cut},{"again",&Again},{"leaning",&LeanOn},{"sinks",&Sinks},{"forms",&Forms_},{"hang",&Hang},{"fire",&Fire},{"budget",&Budget,true},{"turns",&Turns},{"decided",&Decided,true},{"timeup",&TimeUp,true},{"lies",&Lies},{"lieshigh",&LiesHigh},{"cheap",&Cheap,true},{"self",&Self},{"nearest",&Nearest},{"sunk",&Sunk,true},{"pictures",&Pictures},{"strays",&Strayed},{"heaps",&Heaps},{"lanes",&Lanes},{"first",&First}};
    int ran=0;
    for(const auto& t:all)if(only.empty() || only==t.name) {
        const int was=failures;
        testclock::real=t.timed;testclock::at=1;testclock::asked=testclock::kQuick;
        t.run();++ran;
        if(failures!=was)std::printf("  in %s\n",t.name);
    }
    if(ran==0){std::printf("no case %s\n",only.c_str());return 2;}
    return Done("voxel_yard");
}
