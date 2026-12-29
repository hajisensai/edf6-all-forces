// The voxel buildings' surface (src/voxel_surface.h): the plan against a naive walk of the cells, and the compute shaders run on
// WARP and read back: every face that is to be drawn and no other, no crack between chunks nor between the walls and the
// broken faces, nothing further than kMostApart cells from the collision's boxes and no box face without its surface,
// normals, coordinates, a version made of the last the same as one made at once, after a failure too, a fallen body's share of the walls,
// a snapshot that stays as it was. One part a run: voxel_surface_test <part> [--hardware]; without a name, all.
#include "voxel_surface_scene.h"
#include "voxel_surface_drawn.h"
#include "voxel_collision.h"
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>

using Microsoft::WRL::ComPtr;
using namespace crew::voxel;

static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

namespace {
using namespace drawn;

// The faces the header promises, walked cell by cell with nothing of the plan's code: x, y, z, direction.
using FaceAt=std::array<int,4>;
struct Promised { std::set<FaceAt> level,torn;std::uint32_t bars=0;std::vector<std::uint8_t> open; };       // open: by cell, air a break leads to
Promised Promise(const Grid& g) {
    Promised r;
    r.open.assign(g.cells.size(),0);
    std::vector<std::array<int,3>> queue;
    const auto beside=[](std::array<int,3> c,int dir) { c[static_cast<std::size_t>(dir/2)]+=dir%2 ? 1 : -1;return c; };
    const auto cell=[&](const std::array<int,3>& c) { return g.At(c[0],c[1],c[2]); };
    const auto reach=[&](const std::array<int,3>& c) {
        if(!g.Inside(c[0],c[1],c[2]) || IsSolid(cell(c)) || r.open[g.Index(c[0],c[1],c[2])])return;
        r.open[g.Index(c[0],c[1],c[2])]=1;queue.push_back(c);
    };
    for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x)if(!IsSolid(g.At(x,y,z)) && Torn(g.At(x,y,z)))reach({x,y,z});
    for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x)
        if(IsSolid(g.At(x,y,z)) && Torn(g.At(x,y,z)))for(int d=0;d<6;++d)reach(beside({x,y,z},d));
    for(std::size_t i=0;i<queue.size();++i) {
        const auto c=queue[i];
        for(int d=0;d<6;++d)reach(beside(c,d));
    }
    const auto base=[](int origin,int size) { return static_cast<int>(std::floor(double(origin)/size)); };
    for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x) {
        const std::array<int,3> p{x,y,z};
        const Cell c=cell(p);
        if(!IsSolid(c))continue;
        const bool rubble=MaterialOf(c)==Material::rubble;
        for(int dir=0;dir<6;++dir) {
            const auto q=beside(p,dir);
            const Cell next=cell(q);
            if(IsSolid(next) || (VoidOf(next)==Void::outside && !rubble))continue;
            if(!(g.Inside(q[0],q[1],q[2]) ? r.open[g.Index(q[0],q[1],q[2])]!=0 : rubble))continue;
            bool torn=false;
            for(int i=0;i<27;++i) {
                const int o[3]={i%3-1,(i/3)%3-1,i/9-1};
                if(o[dir/2]*(dir%2 ? 1 : -1)<0)continue;       // the face's own layer and the one it looks into
                torn=torn || Torn(g.At(x+o[0],y+o[1],z+o[2]));
            }
            (torn ? r.torn : r.level).insert({x,y,z,dir});
            if(Torn(next))r.bars+=static_cast<std::uint32_t>(6*Bars(MaterialOf(c),dir,{x+base(g.origin.x,g.cell.x),y+base(g.origin.y,g.cell.y),z+base(g.origin.z,g.cell.z)}));
        }
    }
    return r;
}

// A body followed over versions, as the runtime does.
struct Followed {
    Grid grid,whole;std::shared_ptr<const Shell> shell;std::shared_ptr<const std::vector<StockMesh>> meshes;
    SurfaceMemory memory;
    std::map<ChunkId,ChunkDraw> now;
    std::map<ChunkId,std::vector<ShellPiece>> pieces;
    std::vector<std::uint8_t> planned;          // by cell, a bit a direction: the inside's faces the records stand for
    std::unique_ptr<Surface> surface=std::make_unique<Surface>();
    VertexLayout inside=scene::Generated();
    SurfacePlan Plan(const std::vector<ChunkId>& faces) {
        SurfacePlan p;
        PlanSurface(grid,shell.get(),faces,&memory,&p);
        for(const ChunkDraw& c:p.chunks) {
            now[c.chunk]=c;
            pieces[c.chunk].assign(p.pieces.begin()+c.firstPiece,p.pieces.begin()+c.firstPiece+c.shellPieces);
            Note(p,c);
        }
        return p;
    }
    void Note(const SurfacePlan& p,const ChunkDraw& d) {
        planned.resize(grid.cells.size(),0);
        const Int3 at=ChunkAt(grid.Chunks(),d.chunk);
        const int low[3]={at.x*kChunk,at.y*kChunk,at.z*kChunk};
        for(int y=low[1];y<(std::min)(low[1]+kChunk,grid.size.y);++y)for(int z=low[2];z<(std::min)(low[2]+kChunk,grid.size.z);++z)
            for(int x=low[0];x<(std::min)(low[0]+kChunk,grid.size.x);++x)planned[grid.Index(x,y,z)]=0;
        for(std::uint32_t i=d.firstFace;i<d.firstFace+d.faces;++i) {
            const std::uint32_t w=p.faces[i].what;const int dir=int((w>>12)&7);
            for(int u=0;u<=int((w>>17)&15);++u)for(int v=0;v<=int((w>>21)&15);++v) {
                int c[3]={low[0]+int(w&15),low[1]+int((w>>8)&15),low[2]+int((w>>4)&15)};
                c[dir/2==0 ? 2 : 0]+=u;c[dir/2==1 ? 2 : 1]+=v;
                planned[grid.Index(c[0],c[1],c[2])]|=static_cast<std::uint8_t>(1u<<dir);
            }
        }
    }
    SurfaceJob Job(const SurfacePlan& p) const {
        return {std::make_shared<const Grid>(grid),shell,meshes,inside,std::make_shared<const SurfacePlan>(p)};
    }
    bool Build(const SurfacePlan& p) { return surface->Build(g_context.Get(),Job(p)); }
    std::uint32_t Quads() const { std::uint32_t n=0;for(const auto& c:now)n+=c.second.insideFaces;return n; }
    std::uint32_t Pieces() const { std::uint32_t n=0;for(const auto& c:now)n+=c.second.shellPieces;return n; }
};
Followed Follow(const scene::Building& b) {
    Followed f;
    f.grid=f.whole=b.grid;f.meshes=std::make_shared<const std::vector<StockMesh>>(b.meshes);
    const auto shell=std::make_shared<Shell>();
    CHECK(CutShell(f.grid,*f.meshes,shell.get()));
    f.shell=shell;
    return f;
}
std::vector<ChunkId> AllChunks(const Grid& g) {
    const Int3 c=g.Chunks();
    std::vector<ChunkId> all;
    for(ChunkId i=0;i<static_cast<ChunkId>(c.x*c.y*c.z);++i)all.push_back(i);
    return all;
}

// Cells from a point to the nearest solid cell's box.
double FromSolid(const Grid& g,V3 p) {
    const int c[3]={static_cast<int>(std::floor(p.x)),static_cast<int>(std::floor(p.y)),static_cast<int>(std::floor(p.z))};
    double best=9;
    for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x) {
        const int n[3]={c[0]+x,c[1]+y,c[2]+z};
        if(!IsSolid(g.At(n[0],n[1],n[2])))continue;
        const auto gap=[](double v,int low) { return v<low ? low-v : v>low+1 ? v-low-1 : 0.0; };
        best=(std::min)(best,Length({gap(p.x,n[0]),gap(p.y,n[1]),gap(p.z,n[2])}));
    }
    return best;
}
// The signed crossings of a line with the triangles: 0 for a closed surface, whatever the line. Pieces of one plane lap each
// other by half a millimetre: two crossings the same way at the same place are one.
template<class Counts> int Crossings(const std::vector<Triangle>& all,V3 from,V3 way,Counts&& counts) {
    std::vector<std::pair<double,int>> at;
    for(const Triangle& t:all) {
        const V3 e1=t.p[1]-t.p[0],e2=t.p[2]-t.p[0],h=Cross(way,e2);
        const double det=Dot(e1,h);
        if(std::fabs(det)<1e-14)continue;
        const V3 s=from-t.p[0],q=Cross(s,e1);
        const double u=Dot(s,h)/det,v=Dot(way,q)/det;
        if(u<0 || v<0 || u+v>1)continue;
        const double d=Dot(e2,q)/det;
        if(counts(t,from+way*d))at.emplace_back(d,det>0 ? 1 : -1);
    }
    std::sort(at.begin(),at.end());
    int sum=0;
    for(std::size_t i=0;i<at.size();++i)if(!i || at[i].second!=at[i-1].second || at[i].first-at[i-1].first>1e-4)sum+=at[i].second;
    return sum;
}

using Key=std::array<long long,3>;
Key KeyOf(V3 p) { return {std::llround(p.x*2000),std::llround(p.y*2000),std::llround(p.z*2000)}; }

// What is seen first along a ray from the open: a surface's front, or nothing where no cell is in the way. A back seen first is
// a look into the matter: a crack, whatever else lies there. The same for a heap against a wall, where a count of the
// surfaces crossed says nothing (the wall behind it is drawn too).

struct Extremes { double drawnToBox=0,boxToDrawn=0; };

// Everything that must hold of what is shown of `f`. `heaped`: rubble lies against a wall that stands.
Extremes Examine(const Followed& f,const char* name,bool heaped=false) {
    Extremes worst;
    const Grid& g=f.grid;
    const auto shown=f.surface->Shown();
    Drawn inside=Read(shown.get(),kInsideMesh,f.inside);
    std::vector<Drawn> walls;
    for(const StockMesh& m:*f.meshes)walls.push_back(Read(shown.get(),m.mesh,m.layout,m.vertices.size()));

    // As many as planned, and as many as there are.
    std::uint32_t pieces=0;
    const Promised promised=Promise(g);
    for(const Drawn& w:walls)pieces+=static_cast<std::uint32_t>(w.quads.size());
    CHECK(inside.quads.size()==f.Quads());
    CHECK(pieces==f.Pieces());

    std::vector<Triangle> drawn;        // cells; the bars left out
    std::vector<Triangle> shell;
    std::vector<std::array<V3,4>> level;std::set<FaceAt> covered;std::vector<bool> levelled;std::size_t moved=0;
    int badNormal=0,badFrame=0,badTile=0,badScale=0,badSide=0,badWeight=0,badWall=0,farther=0,bars=0;
    double own=0;
    const auto examine=[&](V3 p) {
        const double d=FromSolid(g,InCells(g,p));
        // The model itself, whole, is that far off at a sharp corner whose cells stop short of it: no further than it was there.
        if(d<=kMostApart+1e-3){worst.drawnToBox=(std::max)(worst.drawnToBox,d);return;}
        const double was=f.whole.cells.empty() ? 0 : FromSolid(f.whole,InCells(f.whole,p));
        if(d<=was+1e-3){own=(std::max)(own,d);return;}
        if(farther++<6){const V3 c=InCells(g,p);std::printf("  %.3f cells from any, %.3f when whole: %.3f %.3f %.3f\n",d,was,c.x,c.y,c.z);}
    };
    std::mt19937 random(12);
    std::uniform_real_distribution<double> unit(0,1);
    const V3 cell{g.cell.x/256.0,g.cell.y/256.0,g.cell.z/256.0};
    for(const Quad4& q:inside.quads) {
        const bool bar=IsBar(q);
        bars+=bar;
        int tile=-1;
        for(const Seen& v:q.v) {
            examine(v.at);
            if(std::fabs(Length(v.normal)-1)>2e-3)++badNormal;
            if(std::fabs(Dot(v.normal,v.tangent))>4e-3 || std::fabs(Length(v.tangent)-1)>4e-3 ||
               std::fabs(Dot(v.normal,v.binormal))>4e-3 || std::fabs(Length(v.binormal)-1)>4e-3)++badFrame;
            if(!(v.u>=0 && v.u<=1 && v.v>=0 && v.v<=1))++badTile;
            const int mine=static_cast<int>(v.u*kAtlasColumns)+static_cast<int>(v.v*kAtlasRows)*kAtlasColumns;
            if(tile>=0 && mine!=tile)++badTile;
            tile=mine;
            if(v.weight!=1.0f)++badWeight;
        }
        for(const int k:{1,2}) {
            Triangle t{{q.v[0].at,q.v[k].at,q.v[k+1].at}};
            const V3 n=Cross(t.p[1]-t.p[0],t.p[2]-t.p[0]);
            if(Length(n)>1e-7 && !bar)for(const int c:{0,k,k+1})if(Dot(n,q.v[c].normal)<=0) {
                if(badNormal<4)std::printf("  normal %.3f from its triangle's (area %.5f), the other vertex' %.3f\n",Dot(n,q.v[c].normal)/Length(n),Length(n)/2,Dot(q.v[0].normal,q.v[2].normal));
                ++badNormal;
            }
            for(int s=0;s<3;++s) {
                double a=unit(random),b=unit(random);
                if(a+b>1){a=1-a;b=1-b;}
                examine(t.p[0]+(t.p[1]-t.p[0])*a+(t.p[2]-t.p[0])*b);
            }
            if(!bar) {
                for(V3& p:t.p)p=InCells(g,p);
                drawn.push_back(t);
            }
        }
        if(bar)continue;
        // A rectangle nothing moved: its corners on the lattice (to the half millimetre it laps its neighbours by). The faces it
        // covers, each once; the pattern its true size (within the rounding to whole cells).
        std::array<V3,4> snapped;
        bool flat=true;
        for(std::size_t i=0;i<4;++i) {
            const V3 c=InCells(g,q.v[i].at);
            snapped[i]={std::round(c.x),std::round(c.y),std::round(c.z)};
            flat=flat && Length(c-snapped[i])<0.0025;
        }
        const V3 span=snapped[2]-snapped[0];
        levelled.push_back(flat && Length(span)>=1.2);
        if(!levelled.back()){++moved;continue;}
        level.push_back(snapped);
        // Counted without that half millimetre: a line through it would cross two of them.
        for(const std::size_t k:{std::size_t{1},std::size_t{2}})drawn[drawn.size()-3+k]={{snapped[0],snapped[k],snapped[k+1]}};
        const V3 n=q.v[0].normal;
        const int axis=std::fabs(n.x)>0.5 ? 0 : std::fabs(n.y)>0.5 ? 1 : 2,ahead=(axis==0 ? n.x : axis==1 ? n.y : n.z)>0;
        int l[3],h[3];
        for(int a=0;a<3;++a) {
            const auto of=[a](V3 v) { return static_cast<int>(a==0 ? v.x : a==1 ? v.y : v.z); };
            l[a]=(std::min)(of(snapped[0]),of(snapped[2]));h[a]=(std::max)(of(snapped[0]),of(snapped[2]));
        }
        if(l[axis]!=h[axis])++badSide;
        l[axis]-=ahead;h[axis]=l[axis]+1;
        for(int x=l[0];x<h[0];++x)for(int y=l[1];y<h[1];++y)for(int z=l[2];z<h[2];++z)if(!covered.insert({x,y,z,axis*2+ahead}).second)++badSide;
        // dP/du along the tangent, dP/dv along the binormal, a tile's metres to a tile's width.
        const V3 across=q.v[2].at-q.v[0].at;
        const double du=(q.v[2].u-q.v[0].u)*kAtlasColumns*(kTilePeriod+2*kTileGutter),dv=(q.v[2].v-q.v[0].v)*kAtlasRows*(kTilePeriod+2*kTileGutter);
        const double pu=Dot(across,q.v[0].tangent),pv=Dot(across,q.v[0].binormal);
        if(!(du/pu>0.8 && du/pu<1.25 && dv/pv>0.8 && dv/pv<1.25))++badScale;
    }
    CHECK(covered==promised.level);
    CHECK(moved==promised.torn.size()*4);
    CHECK(static_cast<std::uint32_t>(bars)==promised.bars);
    // The walls: every vertex shows the picture's own place, whether it moved or not.
    for(std::size_t m=0;m<walls.size();++m) {
        const StockMesh& mesh=(*f.meshes)[m];
        const float* k=mesh.toBuilding;
        const auto place=[&](V3 p) {
            return V3{p.x*k[0]+p.y*k[3]+p.z*k[6]+k[9],p.x*k[1]+p.y*k[4]+p.z*k[7]+k[10],p.x*k[2]+p.y*k[5]+p.z*k[8]+k[11]};
        };
        const std::size_t vertices=mesh.vertices.size()/static_cast<std::size_t>(mesh.layout.stride);
        for(const Quad4& q:walls[m].quads) {
            for(const Seen& v:q.v) {
                examine(place(v.at));
                double least=9;
                for(std::size_t s=0;s+3<vertices;s+=4) {
                    const Seen o=Vertex(mesh.vertices.data()+s*static_cast<std::size_t>(mesh.layout.stride),mesh.layout);
                    if(Dot(o.normal,v.normal)<0.99 || std::fabs(Dot(v.at-o.at,o.normal))>0.13)continue;      // a sharp corner is drawn in off its wall
                    const Seen a=Vertex(mesh.vertices.data()+(s+1)*static_cast<std::size_t>(mesh.layout.stride),mesh.layout);
                    const Seen b=Vertex(mesh.vertices.data()+(s+3)*static_cast<std::size_t>(mesh.layout.stride),mesh.layout);
                    const V3 x=a.at-o.at,y=b.at-o.at;
                    const double xx=Dot(x,x),xy=Dot(x,y),yy=Dot(y,y),det=xx*yy-xy*xy,px=Dot(v.at-o.at,x),py=Dot(v.at-o.at,y);
                    const double s1=(yy*px-xy*py)/det,s2=(xx*py-xy*px)/det;
                    const double u=o.u+(a.u-o.u)*s1+(b.u-o.u)*s2,w=o.v+(a.v-o.v)*s1+(b.v-o.v)*s2;
                    least=(std::min)(least,(std::max)(std::fabs(u-v.u),std::fabs(w-v.v)));
                }
                if(least>(mesh.layout.positionFormat==7 ? 0.02 : 0.002)) {
                    const V3 c=InCells(g,place(v.at));
                    if(badWall<4)std::printf("  wall uv off %.3f at %.3f %.3f %.3f\n",least,c.x,c.y,c.z);
                    ++badWall;
                }
                if(v.weight!=1.0f)++badWeight;
            }
            for(const int c:{1,2}){Triangle t{{place(q.v[0].at),place(q.v[c].at),place(q.v[c+1].at)}};for(V3& p:t.p)p=InCells(g,p);shell.push_back(t);}
        }
        for(const auto& w:walls[m].whole){Triangle t{{place(w[0].at),place(w[1].at),place(w[2].at)}};for(V3& p:t.p)p=InCells(g,p);shell.push_back(t);}
    }
    CHECK(badNormal==0);CHECK(badFrame==0);CHECK(badTile==0);CHECK(badScale==0);CHECK(badSide==0);CHECK(badWeight==0);CHECK(badWall==0);
    CHECK(farther==0);

    // No crack among the inside's faces: every edge has its other side; what has none is the rim, and lies on the walls.
    std::map<std::pair<Key,Key>,std::pair<int,std::pair<V3,V3>>> edges;
    const auto edge=[&](V3 a,V3 b) {
        const Key ka=KeyOf(a),kb=KeyOf(b);
        if(ka==kb)return;
        auto& e=ka<kb ? edges[{ka,kb}] : edges[{kb,ka}];
        e.first+=ka<kb ? 1 : -1;e.second={a,b};
    };
    // A rectangle beside faces in four: its edges are theirs, half a cell each, on one straight line.
    for(const auto& q:level)for(std::size_t i=0;i<4;++i) {
        const V3 a=q[i],b=q[(i+1)%4];
        const int n=static_cast<int>(std::lround(Length(b-a)*2));
        for(int k=0;k<n;++k)edge(a+(b-a)*(double(k)/n),a+(b-a)*(double(k+1)/n));
    }
    for(std::size_t i=0;i<drawn.size();i+=2) {
        if(levelled[i/2])continue;
        for(const std::size_t t:{i,i+1})for(int k=0;k<3;++k)edge(drawn[t].p[k],drawn[t].p[(k+1)%3]);
    }
    std::map<std::array<int,3>,std::vector<const Triangle*>> near8;
    const auto file=[&](const std::vector<Triangle>& from,std::map<std::array<int,3>,std::vector<const Triangle*>>& to,double pad) {
        for(const Triangle& t:from) {
            int l[3],h[3];
            for(int a=0;a<3;++a) {
                double v[3];for(int i=0;i<3;++i)v[i]=a==0 ? t.p[i].x : a==1 ? t.p[i].y : t.p[i].z;
                l[a]=static_cast<int>(std::floor((std::min)({v[0],v[1],v[2]})-pad));h[a]=static_cast<int>(std::floor((std::max)({v[0],v[1],v[2]})+pad));
            }
            for(int x=l[0];x<=h[0];++x)for(int y=l[1];y<=h[1];++y)for(int z=l[2];z<=h[2];++z)to[{x,y,z}].push_back(&t);
        }
    };
    const auto gapTo=[](const std::map<std::array<int,3>,std::vector<const Triangle*>>& in,V3 p) {
        double least=9;
        const auto at=in.find({static_cast<int>(std::floor(p.x)),static_cast<int>(std::floor(p.y)),static_cast<int>(std::floor(p.z))});
        if(at!=in.end())for(const Triangle* t:at->second)least=(std::min)(least,ToTriangle(p,*t));
        return least;
    };
    file(shell,near8,0.1);
    int open=0,rim=0;double widest=0;
    for(const auto& e:edges) {
        if(e.second.first==0)continue;
        const V3 a=e.second.second.first,b=e.second.second.second;
        double gap=0;
        for(const double t:{0.0,0.25,0.5,0.75,1.0})gap=(std::max)(gap,gapTo(near8,a+(b-a)*t));
        widest=(std::max)(widest,gap);
        if(gap>0.02 && open<8)std::printf("  open %.3f: %.3f %.3f %.3f - %.3f %.3f %.3f of %d %d %d\n",gap,a.x,a.y,a.z,b.x,b.y,b.z,g.size.x,g.size.y,g.size.z);
        if(gap>0.02)++open;else ++rim;
    }
    CHECK(open==0);

    // And as a whole: walls and inside together shut the matter in. Lines aimed at the seams (the rim, the chunks' planes) and
    // at random.
    std::vector<Triangle> all=shell;
    all.insert(all.end(),drawn.begin(),drawn.end());
    int leaks=0,lines=0,behind=0;
    std::vector<V3> aims;
    for(const auto& e:edges)if(e.second.first && unit(random)<0.4)aims.push_back((e.second.second.first+e.second.second.second)*0.5);
    for(int i=0;i<600;++i)aims.push_back({std::round(unit(random)*g.size.x/kChunk)*kChunk+(unit(random)-0.5)*0.02,unit(random)*g.size.y,unit(random)*g.size.z});
    for(int i=0;i<600;++i)aims.push_back({unit(random)*g.size.x,unit(random)*g.size.y,unit(random)*g.size.z});
    if(aims.size()>2400)aims.resize(2400);
    for(const V3& a:aims) {
        V3 way{unit(random)-0.5,unit(random)-0.5,unit(random)-0.5};
        way=way*(1/Length(way));
        const V3 at=a+V3{unit(random)-0.5,unit(random)-0.5,unit(random)-0.5}*0.05;
        ++lines;
        if(!Crossings(all,at,way,[](const Triangle&,V3) { return true; }))continue;
        // A heap against a wall that stands: the wall is drawn behind it all the same, one surface more than the matter has. A
        // line that still does not come out even without what lies in the heap is a leak.
        const Triangle* const walls2=all.data()+shell.size();
        const auto bare2=[&](const Triangle& t,V3 p) {
            if(&t>=walls2)return true;
            V3 n=Cross(t.p[1]-t.p[0],t.p[2]-t.p[0]);
            p=p+n*(0.5/(std::max)(Length(n),1e-12));
            // The heap as drawn reaches a little past its cells.
            for(int k=0;k<8;++k) {
                const Cell c=g.At(static_cast<int>(std::floor(p.x+(k&1 ? 0.35 : -0.35))),static_cast<int>(std::floor(p.y+(k&2 ? 0.35 : -0.35))),static_cast<int>(std::floor(p.z+(k&4 ? 0.35 : -0.35))));
                if(IsSolid(c) && MaterialOf(c)==Material::rubble)return false;
            }
            return true;
        };
        if(heaped && !Crossings(all,at,way,bare2)){++behind;continue;}
        ++leaks;
    }
    // The lines pass within 0.025 cells of the seams. Half floats put a wall's points up to 8 mm (0.016 cells) off at 16 m, as
    // the stock's own; with whole floats a line through an edge itself is all that is left.
    CHECK(leaks*1000<=lines*((*f.meshes)[0].layout.positionFormat==7 ? 12 : 2));
    // What is seen first from outside is always a front. Aimed at the seams.
    {
        const Bins bins(all);
        const V3 middle{g.size.x*0.5,g.size.y*0.5,g.size.z*0.5};
        const double away=Length(middle)+6;
        int backs=0,sights=0,folds=0;
        for(const V3& a:aims) {
            V3 way{unit(random)-0.5,unit(random)-0.5,unit(random)-0.5};
            way=way*(1/Length(way));
            const V3 at=a+V3{unit(random)-0.5,unit(random)-0.5,unit(random)-0.5}*0.05,from=at-way*(2*away);
            Sight s=First(bins,from,way,3*away);
            // Folded, not cracked: where the wall runs across the lattice, or at a broken rim, an inner face may reach out through the
            // wall it backs. The game draws no back; the wall is right behind it. Through a crack there is none for a while.
            if(s.hit && !s.front) {
                const Sight next=First(bins,from+way*(s.at+1e-6),way,3*away);
                if(next.hit && next.front && next.at<0.75){++folds;s.front=true;}
            }
            ++sights;
            if(s.hit && !s.front) {
                if(++backs<=4)std::printf("  a back seen first at %.3f %.3f %.3f\n",(from+way*s.at).x,(from+way*s.at).y,(from+way*s.at).z);
            }
        }
        if(heaped)std::printf("  %d lines through a wall in the heap\n",behind);
        std::printf("  %d of %d sights from outside show a back (%d folds)\n",backs,sights,folds);
        CHECK(backs*1000<=sights*2);
    }

    // The other way: no box face in the open without the surface near it.
    std::map<std::array<int,3>,std::vector<const Triangle*>> close;
    file(all,close,0.75);
    int bare=0;
    for(const auto& c:f.now) {
        if(!c.second.insideFaces)continue;
        const Int3 at=ChunkAt(g.Chunks(),c.first);
        for(int y=0;y<kChunk;++y)for(int z=0;z<kChunk;++z)for(int x=0;x<kChunk;++x) {
            const int p[3]={at.x*kChunk+x,at.y*kChunk+y,at.z*kChunk+z};
            if(!IsSolid(g.At(p[0],p[1],p[2])))continue;
            for(int dir=0;dir<6;++dir) {
                int q[3]={p[0],p[1],p[2]};q[dir/2]+=dir%2 ? 1 : -1;
                const Cell next=g.At(q[0],q[1],q[2]);
                if(IsSolid(next) || !(Torn(next) || MaterialOf(g.At(p[0],p[1],p[2]))==Material::rubble))continue;
                for(int s=0;s<4;++s) {
                    double o[3]={p[0]+unit(random),p[1]+unit(random),p[2]+unit(random)};
                    o[dir/2]=p[dir/2]+dir%2;
                    const double d=gapTo(close,{o[0],o[1],o[2]});
                    worst.boxToDrawn=(std::max)(worst.boxToDrawn,d);
                    if(d>kMostApart)++bare;
                }
            }
        }
    }
    CHECK(bare==0);
    std::printf("%s: %zu inside quads (%zu torn faces, %zu level in %zu, %d of bars), %u pieces, %zu triangles; drawn to box %.3f (the whole model's corners %.3f), box to drawn %.3f cells; rim %d edges, widest gap %.4f; %d of %d lines leak\n",
                name,inside.quads.size(),promised.torn.size(),covered.size(),level.size(),bars,pieces,all.size(),worst.drawnToBox,own,worst.boxToDrawn,rim,widest,leaks,lines);
    if(badNormal || badFrame || badTile || badScale || badSide || badWeight || badWall || farther || open || bare)
        std::printf("  normal %d frame %d tile %d scale %d side %d weight %d wall %d farther %d open %d bare %d\n",
                    badNormal,badFrame,badTile,badScale,badSide,badWeight,badWall,farther,open,bare);
    return worst;
}

// What is shown, whatever its order in the buffers.
std::multiset<std::string> Contents(const Followed& f,const SurfaceDraws* shown) {
    std::multiset<std::string> all;
    const auto add=[&](char kind,std::initializer_list<const Seen*> vs) {
        std::string s(1,kind);
        for(const Seen* v:vs) {
            const float n[8]={float(v->at.x),float(v->at.y),float(v->at.z),float(v->normal.x),float(v->normal.y),float(v->normal.z),float(v->u),float(v->v)};
            s.append(reinterpret_cast<const char*>(n),sizeof(n));
        }
        all.insert(std::move(s));
    };
    const Drawn d=Read(shown,kInsideMesh,f.inside);
    for(const Quad4& q:d.quads)add('i',{&q.v[0],&q.v[1],&q.v[2],&q.v[3]});
    for(const StockMesh& m:*f.meshes) {
        const Drawn w=Read(shown,m.mesh,m.layout,m.vertices.size());
        for(const Quad4& q:w.quads)add(static_cast<char>('0'+m.mesh),{&q.v[0],&q.v[1],&q.v[2],&q.v[3]});
        for(const auto& t:w.whole)add(static_cast<char>('A'+m.mesh),{&t[0],&t[1],&t[2]});
    }
    return all;
}
std::multiset<std::string> Contents(const Followed& f) { const auto s=f.surface->Shown();return Contents(f,s.get()); }
void Punch(Followed& f,const float (&at)[3],float radius,std::vector<ChunkId>* faces) {
    Dirty d;
    scene::Hole(f.grid,at,radius,&d);
    *faces=d.faces;
}

void TestLayouts() {
    CHECK(Writable(scene::Generated()) && Writable(scene::City()));
    VertexLayout l=scene::Generated();
    l.position=-1;CHECK(!Writable(l));
    l=scene::Generated();l.stride=132;CHECK(!Writable(l));
    l=scene::Generated();l.stride=62;CHECK(!Writable(l));
    l=scene::Generated();l.positionFormat=9;CHECK(!Writable(l));
    l=scene::Generated();l.uv=60;CHECK(!Writable(l));          // past the end
}

// A piece's area in the model's own frame, as the plan cut it (nothing moved).
double Area(const StockMesh& m,const ShellPiece& piece,double* hair=nullptr) {     // hair: 0.6 mm along its edges, added
    V3 p[3],q[4];
    for(int k=0;k<3;++k)p[k]=Vertex(m.vertices.data()+piece.triangle[k]*static_cast<std::size_t>(m.layout.stride),m.layout).at;
    for(int k=0;k<4;++k){const double u=piece.weights[k*2],v=piece.weights[k*2+1];q[k]=p[0]*u+p[1]*v+p[2]*(1-u-v);}
    if(hair)for(int k=0;k<4;++k)*hair+=Length(q[(k+1)%4]-q[k])*0.0006;
    return (Length(Cross(q[1]-q[0],q[2]-q[0]))+Length(Cross(q[2]-q[0],q[3]-q[0])))/2;
}
double Area(const std::vector<StockMesh>& meshes) {
    double sum=0;
    for(const StockMesh& m:meshes)for(std::size_t t=0;t<m.indices.size();t+=3) {
        V3 p[3];
        for(std::size_t k=0;k<3;++k)p[k]=Vertex(m.vertices.data()+m.indices[t+k]*static_cast<std::size_t>(m.layout.stride),m.layout).at;
        sum+=Length(Cross(p[1]-p[0],p[2]-p[0]))/2;
    }
    return sum;
}
// What `f` draws of the model: the pieces as cut, the triangles drawn whole.
double Shown(const Followed& f,std::size_t* pieces=nullptr,double* hair=nullptr) {
    double sum=0;
    const Shell& s=*f.shell;
    if(pieces)*pieces=0;
    if(hair)*hair=0;
    for(const auto& c:f.pieces)for(const ShellPiece& p:c.second) {
        for(const StockMesh& m:*f.meshes)if(m.mesh==p.face>>24){sum+=Area(m,p,hair);}
        if(pieces)++*pieces;
    }
    for(std::size_t t=0;t<s.triangles.size();++t) {
        if(f.memory.broken[t])continue;
        for(const StockMesh& m:*f.meshes)if(m.mesh==s.triangles[t]>>24) {
            V3 p[3];
            for(std::size_t k=0;k<3;++k)p[k]=Vertex(m.vertices.data()+m.indices[(s.triangles[t]&0xFFFFFFu)*std::size_t{3}+k]*static_cast<std::size_t>(m.layout.stride),m.layout).at;
            sum+=Length(Cross(p[1]-p[0],p[2]-p[0]))/2;
        }
    }
    return sum;
}

void TestShell() {
    // The pieces are the model, no less, and no more than the hair they lap each other by (half a millimetre along their
    // edges). Air carved out of the air before a wall takes nothing away, but cuts the wall.
    const scene::Building builds[]={scene::Make(40,28,4,0.3f,scene::Generated()),scene::Make(40,28,4,0.5f,scene::City()),
        scene::MakeOutline(scene::Turned(20,14,5,0.13f,0.21f),4,0,scene::Generated()),scene::MakeOutline(scene::Turned(20,14,30,0.07f,0.31f),4,0,scene::Generated()),
        scene::MakeOutline(scene::Turned(20,14,45,0.11f,0.05f),4,0,scene::Generated()),scene::MakeOutline(scene::Turned(20,14,0,0.13f,0.21f),2,4,scene::Generated())};
    for(const scene::Building& b:builds) {
        const double want=Area(b.meshes);
        std::size_t fewer=0;
        for(const bool all:{false,true}) {
            Followed f=Follow(b);
            Grid& g=f.grid;
            int left=1;
            for(int z=0;z<g.size.z && left;++z)for(int x=0;x<g.size.x && left;++x)for(int y=1;y<g.size.y && left;++y) {
                Cell& c=g.cells[g.Index(x,y,z)];
                if(IsSolid(c) || VoidOf(c)!=Void::outside)continue;
                if(!all && !IsSolid(g.At(x-1,y,z)) && !IsSolid(g.At(x+1,y,z)) && !IsSolid(g.At(x,y,z-1)) && !IsSolid(g.At(x,y,z+1)))continue;
                c=Empty(Void::carved);if(!all)--left;
            }
            CHECK(all || left==0);
            ++g.version;
            f.Plan(AllChunks(g));
            std::size_t pieces=0;double hair=0;
            const double got=Shown(f,&pieces,&hair);
            CHECK(pieces>0);
            const bool same=got>want*(1-1e-4) && got<want*(1+1e-4)+hair;
            CHECK(same);
            if(!same)std::printf("  %s: %.4f m2 of %.4f in %zu pieces\n",all ? "all cut" : "one cut",got,want,pieces);
            if(!all)fewer=pieces;else CHECK(fewer*4<pieces);
            bool good=true,ordered=true;
            for(const auto& c:f.pieces)for(std::size_t i=0;i<c.second.size();++i) {
                const ShellPiece& p=c.second[i];
                if(i)ordered=ordered && c.second[i-1].face>>24<=p.face>>24;
                const Int3 at=ChunkAt(g.Chunks(),c.first);
                if((p.face>>15)&1u)good=good && IsSolid(g.At(at.x*kChunk+int(p.face&15),at.y*kChunk+int((p.face>>8)&15),at.z*kChunk+int((p.face>>4)&15)));
            }
            CHECK(good);CHECK(ordered);
        }
    }
    // A sign on a pole, metres from any cell: cut never by the ragged edge, there while the wall it hangs on is, then gone.
    scene::Building b=builds[0];
    StockMesh sign;sign.mesh=7;sign.layout=scene::City();
    std::memcpy(sign.toBuilding,b.meshes[0].toBuilding,sizeof(sign.toBuilding));
    const float x=b.high[0]+4,p[4][3]={{x,5,0},{x+1,5,0},{x+1,6,0},{x,6,0}},n[3]={0,0,1},t[3]={1,0,0},uv[4][2]={{0,1},{1,1},{1,0},{0,0}};
    scene::Quad(sign,p,n,t,uv);
    b.meshes.insert(b.meshes.begin(),sign);
    Followed f=Follow(b);
    CHECK(std::is_sorted(f.shell->triangles.begin(),f.shell->triangles.end()));
    const auto signs=[&](double* area) {
        *area=0;bool still=true;
        for(const auto& c:f.pieces)for(const ShellPiece& q:c.second)if(q.face>>24==7){*area+=Area(b.meshes[0],q);still=still && !((q.face>>15)&1u);}
        for(std::size_t i=0;i<f.shell->triangles.size();++i)if(f.shell->triangles[i]>>24==7 && !f.memory.broken[i])*area+=0.5;
        return still;
    };
    std::vector<ChunkId> faces;double area=0;
    Punch(f,{b.low[0],6,0},2.5f,&faces);f.Plan(faces);
    CHECK(signs(&area) && std::fabs(area-1)<1e-3);
    Punch(f,{b.high[0],5.5f,0.5f},2.5f,&faces);f.Plan(faces);
    CHECK(signs(&area) && area<1e-6);
    Shell s;
    b.meshes.push_back(sign);
    CHECK(!CutShell(b.grid,b.meshes,&s));          // two meshes of one number
    CHECK(!CutShell(b.grid,{},&s));
}

// The faces a plan's records stand for, over the versions.
void Drawn2(const SurfacePlan& p,const Grid& g,std::map<ChunkId,std::set<FaceAt>>* all) {
    for(const ChunkDraw& c:p.chunks) {
        std::set<FaceAt>& to=(*all)[c.chunk];
        to.clear();
        const Int3 at=ChunkAt(g.Chunks(),c.chunk);
        for(std::uint32_t i=c.firstFace;i<c.firstFace+c.faces;++i) {
            const std::uint32_t w=p.faces[i].what;const int dir=int((w>>12)&7);
            for(int u=0;u<=int((w>>17)&15);++u)for(int v=0;v<=int((w>>21)&15);++v) {
                FaceAt f{at.x*kChunk+int(w&15),at.y*kChunk+int((w>>8)&15),at.z*kChunk+int((w>>4)&15),dir};
                f[dir/2==0 ? 2 : 0]+=u;f[dir/2==1 ? 2 : 1]+=v;
                CHECK(to.insert(f).second);
            }
        }
    }
}
// Where the `hit`-th round of a random bombardment strikes: the street's side, the side street's, high on the street's.
std::array<float,3> HitPlace(const scene::Building& b,int hit,std::mt19937& random) {
    std::uniform_real_distribution<double> unit(0,1);
    const float x=static_cast<float>((unit(random)-0.5)*0.9*(b.high[0]-b.low[0]));
    const float z=static_cast<float>((unit(random)-0.5)*0.9*(b.high[2]-b.low[2]));
    const float y=static_cast<float>(3+unit(random)*(b.high[1]-6));
    return {hit%3==1 ? b.high[0] : x,hit%3==2 ? y*0.5f+b.high[1]*0.5f : y,hit%3==1 ? z : b.high[2]};
}
void TestPlanReach() {
    // 46 m of building hit again and again, far past the 64 K quads that once made rooms wait: after every hit all that the holes
    // open to is planned, near or far, and nothing else.
    scene::Building b=scene::Make(92,92,16,0.3f,scene::Generated());
    Shell s;
    const auto ms=[](auto a,auto z) { return std::chrono::duration<double,std::milli>(z-a).count(); };
    const auto t0=std::chrono::steady_clock::now();
    CHECK(CutShell(b.grid,b.meshes,&s));
    const auto t1=std::chrono::steady_clock::now();
    std::printf("46 m building, %zu cells: cut %.1f ms (%zu faces, %zu loose, %.1f MB)\n",b.grid.cells.size(),ms(t0,t1),s.faces.size(),s.loose.size(),
                (s.faces.size()*sizeof(ShellFace)+s.refs.size()*4+s.loose.size()*sizeof(LoosePiece)+s.skin.size()*16+s.triangles.size()*100)/1048576.0);
    SurfaceMemory memory;SurfacePlan p;
    std::map<ChunkId,std::set<FaceAt>> drawn;
    std::mt19937 random(39);
    double longest=0;int late=0,extra=0;std::size_t many=0;
    for(int hit=0;hit<40;++hit) {
        const std::array<float,3> place=HitPlace(b,hit,random);
        const float at[3]={place[0],place[1],place[2]};
        Dirty d;
        scene::Hole(b.grid,at,4,&d);
        const auto t2=std::chrono::steady_clock::now();
        PlanSurface(b.grid,&s,d.faces,&memory,&p);
        longest=(std::max)(longest,ms(t2,std::chrono::steady_clock::now()));
        Drawn2(p,b.grid,&drawn);
        const Promised all=Promise(b.grid);
        int missing=0;std::size_t shown=0;
        for(const auto* set:{&all.level,&all.torn})for(const FaceAt& f:*set) {
            const auto c=drawn.find(ChunkOf(b.grid.Chunks(),{f[0]/kChunk,f[1]/kChunk,f[2]/kChunk}));
            missing+=c==drawn.end() || !c->second.count(f);
        }
        for(const auto& c:drawn)shown+=c.second.size();
        many=all.level.size()+all.torn.size();
        late=(std::max)(late,missing);extra+=shown+static_cast<std::size_t>(missing)!=many;
    }
    std::printf("  after 40 hits %zu faces in %u quads; at worst %d waited; longest plan %.1f ms\n",many,p.insideQuads,late,longest);
    CHECK(late==0);CHECK(extra==0);
    CHECK(p.insideQuads>64*1024);
    // Nothing changed: nothing planned.
    PlanSurface(b.grid,&s,{},&memory,&p);
    CHECK(p.chunks.empty() && p.broken.empty());
}

// Cells that are not full: the picture is of what is there to be met, and what a gap leads to is seen through it.
//   A box 12 x 6 x 6 cells, its walls one thick, a wall across it at x = 6: two rooms. In the second's outer wall one cell is but half
//   there (a gap from the street into the room), and on the roof stands a cell with nothing in it that a stock triangle passes through.
void TestFormed() {
    Grid g;
    g.size={12,8,6};g.cell={128,128,128};
    g.cells.assign(CellCount(g.size),Empty(Void::outside));
    const auto in=[](int x,int y,int z) { return x>0 && x<11 && x!=6 && y>0 && y<5 && z>0 && z<5; };
    for(int y=0;y<6;++y)for(int z=0;z<6;++z)for(int x=0;x<12;++x)g.cells[g.Index(x,y,z)]=in(x,y,z) ? Empty(Void::inside) : Solid(Material::masonry,y==0,true);
    const Int3 half{9,2,0},bare{3,6,3};
    g.cells[g.Index(bare.x,bare.y,bare.z)]=Solid(Material::masonry,false,true);
    g.health.assign(g.cells.size(),0);
    for(std::size_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i]))g.health[i]=kWhole;
    auto f=std::make_shared<Forms>();
    f->size=g.size;f->hash=g.formsHash=1;
    f->first={0,1,1};f->firstStand={0,0,0};
    f->parts={Part{{0,0,0},{64,128,128}}};
    for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z) {
        f->rows.push_back(static_cast<std::uint32_t>(f->x.size()));
        if(y==half.y && z==half.z){f->x.push_back(static_cast<std::uint16_t>(half.x));f->form.push_back(0);}
        if(y==bare.y && z==bare.z){f->x.push_back(static_cast<std::uint16_t>(bare.x));f->form.push_back(1);}
    }
    f->rows.push_back(static_cast<std::uint32_t>(f->x.size()));
    g.forms=f;
    // The model: the street's wall, and a mast's triangle in the bare cell.
    StockMesh m;
    m.layout=scene::Generated();m.toBuilding[0]=m.toBuilding[4]=m.toBuilding[8]=1;
    const auto corner=[&](float x,float y,float z) {
        std::vector<unsigned char> v(static_cast<std::size_t>(m.layout.stride));
        const float at[3]={x/2,y/2,z/2},one=1;
        std::memcpy(&v[static_cast<std::size_t>(m.layout.position)],at,12);std::memcpy(&v[static_cast<std::size_t>(m.layout.weight)],&one,4);
        m.vertices.insert(m.vertices.end(),v.begin(),v.end());m.indices.push_back(static_cast<std::uint32_t>(m.indices.size()));
    };
    corner(0,0,0);corner(0,6,0);corner(9.5f,6,0);corner(0,0,0);corner(9.5f,6,0);corner(9.5f,0,0);
    corner(3.2f,6.2f,3.5f);corner(3.8f,6.2f,3.5f);corner(3.5f,6.8f,3.5f);
    corner(9.5f,2,0);corner(9.5f,3,0);corner(9.5f,3,1);corner(9.5f,2,0);corner(9.5f,3,1);corner(9.5f,2,1);
    Shell shell;CHECK(CutShell(g,{m},&shell));
    int mast=0;
    for(const LoosePiece& l:shell.loose)if(l.triangle==2) {
        ++mast;
        CHECK(l.support!=g.Index(bare.x,bare.y,bare.z) && IsSolid(g.cells[l.support]));      // on what is there
    }
    CHECK(mast>0);
    // The first room's far wall is opened: nothing leads from there to the second.
    Dirty d;
    const Int3 hole{0,2,2};
    g.cells[g.Index(hole.x,hole.y,hole.z)]=Empty(Void::carved);g.health[g.Index(hole.x,hole.y,hole.z)]=0;++g.version;
    std::vector<ChunkId> all;
    for(ChunkId c=0;c<static_cast<ChunkId>(g.Chunks().x*g.Chunks().y*g.Chunks().z);++c)all.push_back(c);
    SurfaceMemory memory;SurfacePlan p;
    PlanSurface(g,&shell,all,&memory,&p);
    std::set<std::array<int,4>> whole;int cut=0;
    for(const ChunkDraw& c:p.chunks)for(std::uint32_t i=c.firstFace;i<c.firstFace+c.faces;++i) {
        const InsideFace& face=p.faces[i];const std::uint32_t w=face.what;
        if((w>>27)&1) {
            ++cut;
            const int dir=static_cast<int>((w>>12)&7);
            for(const auto& at:face.at)CHECK(at[0]>=half.x*128 && at[0]<=half.x*128+64 && at[2]>=0 && at[2]<=128);        // of the half that is there
            CHECK(dir==5);                       // to the room; the street's side and the gap's the model shows
            continue;
        }
        for(int u=0;u<=static_cast<int>((w>>17)&15);++u)for(int v=0;v<=static_cast<int>((w>>21)&15);++v) {
            std::array<int,4> at{static_cast<int>(w&15),static_cast<int>((w>>8)&15),static_cast<int>((w>>4)&15),static_cast<int>((w>>12)&7)};
            const int a=at[3]/2;at[a==0 ? 2 : 0]+=u;at[a==1 ? 2 : 1]+=v;
            whole.insert(at);
        }
    }
    std::printf("cells not full: %d faces of the half one, %zu whole\n",cut,whole.size());
    CHECK(cut==1);
    CHECK(whole.count({11,2,2,0}) && whole.count({6,2,2,1}) && whole.count({6,2,2,0}));       // the second room's walls, and the first's
}
// What the forms left out since nobody sees it from outside, and what stands behind: met once somebody comes there through a hole. Where the
// model has nothing the break draws it; where it has a wall (x = 4) that is what one sees, and nothing is drawn over it.
void TestUnshown() {
    Grid g;
    g.size={9,3,4};g.cell={128,128,128};
    g.cells.assign(CellCount(g.size),Solid(Material::masonry,false,true));
    g.health.assign(g.cells.size(),kWhole);
    auto f=std::make_shared<Forms>();
    f->size=g.size;f->hash=g.formsHash=1;
    f->first={0,0,1};f->firstStand={0,0,0};
    f->parts={Part{{0,0,0},{64,128,128}}};
    for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z) {
        f->rows.push_back(static_cast<std::uint32_t>(f->x.size()));
        if(y==1 && z==0)for(const auto& at:{std::pair<int,int>{1,0},{4,0},{7,1}}){f->x.push_back(static_cast<std::uint16_t>(at.first));f->form.push_back(static_cast<std::uint16_t>(at.second));}
    }
    f->rows.push_back(static_cast<std::uint32_t>(f->x.size()));
    g.forms=f;
    StockMesh m;
    m.layout=scene::Generated();m.toBuilding[0]=m.toBuilding[4]=m.toBuilding[8]=1;
    for(const auto& c:{std::array<float,2>{4,1},{4,2},{5,2},{4,1},{5,2},{5,1}}) {
        std::vector<unsigned char> v(static_cast<std::size_t>(m.layout.stride));
        const float at[3]={c[0]/2,c[1]/2,0.49f},one=1;
        std::memcpy(&v[static_cast<std::size_t>(m.layout.position)],at,12);std::memcpy(&v[static_cast<std::size_t>(m.layout.weight)],&one,4);
        m.vertices.insert(m.vertices.end(),v.begin(),v.end());m.indices.push_back(static_cast<std::uint32_t>(m.indices.size()));
    }
    Shell shell;CHECK(CutShell(g,{m},&shell));
    const std::size_t hole=g.Index(0,2,3);
    g.cells[hole]=Empty(Void::carved);g.health[hole]=0;++g.version;
    SurfaceMemory memory;SurfacePlan p;
    PlanSurface(g,&shell,{0},&memory,&p);
    bool behind[9]{};
    int own=0;                                               // of what the half cell has: its side to its own air
    for(const InsideFace& face:p.faces) {
        const std::uint32_t w=face.what;
        if((w>>27)&1){++own;CHECK(((w>>12)&7)==1 && face.at[0][0]==7*128+64);continue;}
        if( ((w>>12)&7)!=4 || ((w>>4)&15)!=1)continue;
        const auto y=(w>>8)&15,high=(w>>21)&15;
        if(y<=1 && y+high>=1)for(std::uint32_t x=w&15;x<=(w&15)+((w>>17)&15) && x<9;++x)behind[x]=true;
    }
    for(int x=0;x<9;++x)CHECK(behind[x]==(x==1 || x==7));
    CHECK(own==1);
}
// A rail in a cell with nothing in it, over a floor and beside a wall: it is seen as long as the one stands that what is met there
// was given to, whichever that is, a box or a plate. Were it the other, one saw a rail and went through it once that was gone.
void TestHeld() {
    for(const bool plate:{false,true})for(const bool wall:{false,true}) {
        Grid g;
        g.size={3,3,3};g.cell={128,128,128};
        g.cells.assign(CellCount(g.size),Empty(Void::outside));
        const Int3 floor{1,0,1},side{0,1,1},holds=wall ? side : floor;
        for(int z=0;z<3;++z)for(int x=0;x<3;++x)g.cells[g.Index(x,0,z)]=Solid(Material::masonry,true,true);
        g.cells[g.Index(side.x,side.y,side.z)]=Solid(Material::masonry,false,true);
        g.health.assign(g.cells.size(),0);
        for(std::size_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i]))g.health[i]=kWhole;
        auto f=std::make_shared<Forms>();
        f->size=g.size;f->hash=g.formsHash=1;
        f->parts={Part{{0,0,0},{128,128,128}}};
        const auto off=[&](int x,int y,int z,std::int16_t (&to)[3]) {       // of the rail's cell, from the holder's corner
            to[0]=static_cast<std::int16_t>((1-holds.x)*128+x);to[1]=static_cast<std::int16_t>((1-holds.y)*128+y);to[2]=static_cast<std::int16_t>(z);
        };
        if(plate) {
            Plate p;
            p.axis=2;p.corners=4;p.depth=12;
            const int at[4][2]={{0,0},{100,20},{100,34},{0,14}};
            for(int k=0;k<4;++k){p.at[k][0]=static_cast<std::int16_t>(at[k][0]);p.at[k][1]=static_cast<std::int16_t>(at[k][1]);}
            Stand s;off(14,50,64,s.at);
            f->plates={p};f->stands={s};f->first={0,1};f->firstStand={0,1};
        } else {
            Part p;off(14,50,58,p.low);off(114,84,70,p.high);
            f->parts.push_back(p);f->first={0,2};f->firstStand={0,0};
        }
        for(int y=0;y<3;++y)for(int z=0;z<3;++z) {
            f->rows.push_back(static_cast<std::uint32_t>(f->x.size()));
            if(y==holds.y && z==holds.z){f->x.push_back(static_cast<std::uint16_t>(holds.x));f->form.push_back(0);}
        }
        f->rows.push_back(static_cast<std::uint32_t>(f->x.size()));
        g.forms=f;
        StockMesh m;
        m.layout=scene::Generated();m.toBuilding[0]=m.toBuilding[4]=m.toBuilding[8]=1;
        const auto corner=[&](float x,float y) {
            std::vector<unsigned char> v(static_cast<std::size_t>(m.layout.stride));
            const float at[3]={(128+14+x)/256,(128+50+y)/256,(128+64)/256.0f},one=1;
            std::memcpy(&v[static_cast<std::size_t>(m.layout.position)],at,12);std::memcpy(&v[static_cast<std::size_t>(m.layout.weight)],&one,4);
            m.vertices.insert(m.vertices.end(),v.begin(),v.end());m.indices.push_back(static_cast<std::uint32_t>(m.indices.size()));
        };
        corner(0,0);corner(100,20);corner(100,34);corner(0,0);corner(100,34);corner(0,14);
        Shell shell;CHECK(CutShell(g,{m},&shell));
        CHECK(!shell.loose.empty());
        for(const LoosePiece& l:shell.loose)CHECK(l.support==g.Index(holds.x,holds.y,holds.z));
    }
}
// A panel along a cell with nothing in it whose matter two cells hold, half each: each half goes with its own. Whole, it hung in the air
// where the one was gone, or was missed where the other still stood.
void TestShared() {
    Grid g;
    g.size={3,3,3};g.cell={256,256,256};
    g.cells.assign(CellCount(g.size),Empty(Void::outside));
    const Int3 left{0,1,1},right{2,1,1};
    for(const Int3 c:{left,right})g.cells[g.Index(c.x,c.y,c.z)]=Solid(Material::masonry,true,true);
    g.health.assign(g.cells.size(),0);
    for(std::size_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i]))g.health[i]=kWhole;
    auto f=std::make_shared<Forms>();
    f->size=g.size;f->hash=g.formsHash=1;
    f->parts={Part{{0,0,0},{256,256,256}},Part{{256,0,122},{384,256,134}},Part{{0,0,0},{256,256,256}},Part{{-128,0,122},{0,256,134}}};
    f->first={0,2,4};f->firstStand={0,0,0};
    for(int y=0;y<3;++y)for(int z=0;z<3;++z) {
        f->rows.push_back(static_cast<std::uint32_t>(f->x.size()));
        if(y==1 && z==1){f->x.push_back(0);f->form.push_back(0);f->x.push_back(2);f->form.push_back(1);}
    }
    f->rows.push_back(static_cast<std::uint32_t>(f->x.size()));
    g.forms=f;
    StockMesh m;
    m.layout=scene::Generated();m.toBuilding[0]=m.toBuilding[4]=m.toBuilding[8]=1;
    for(const auto& c:{std::array<float,2>{1,1},{2,1},{2,2},{1,1},{2,2},{1,2}}) {
        std::vector<unsigned char> v(static_cast<std::size_t>(m.layout.stride));
        const float at[3]={c[0],c[1],1.5f},one=1;
        std::memcpy(&v[static_cast<std::size_t>(m.layout.position)],at,12);std::memcpy(&v[static_cast<std::size_t>(m.layout.weight)],&one,4);
        m.vertices.insert(m.vertices.end(),v.begin(),v.end());m.indices.push_back(static_cast<std::uint32_t>(m.indices.size()));
    }
    Shell shell;CHECK(CutShell(g,{m},&shell));
    int some[2]{};
    for(const LoosePiece& l:shell.loose) {
        const bool mine=l.support==g.Index(left.x,left.y,left.z);
        CHECK(mine || l.support==g.Index(right.x,right.y,right.z));
        ++some[mine ? 0 : 1];
        for(int k=0;k<3;++k) {                               // no further past the middle than a quarter of the cell
            const double a=double(l.piece.weights[k*2]),b=double(l.piece.weights[k*2+1]);
            const auto& at=shell.shape[l.triangle].at;
            const double x=at[0][0]*a+at[1][0]*b+at[2][0]*(1-a-b);
            CHECK(mine ? x<1.76 : x>1.24);
        }
    }
    CHECK(some[0]>0 && some[1]>0);
}
// A rail's panel 0.25 m before a wall, what is met of it held by the floor: it is not the wall's face, though that is the nearest there.
void TestApart() {
    Grid g;
    g.size={3,3,3};g.cell={128,128,128};
    g.cells.assign(CellCount(g.size),Empty(Void::outside));
    for(int z=0;z<3;++z)for(int x=0;x<3;++x)g.cells[g.Index(x,0,z)]=Solid(Material::masonry,true,true);
    g.cells[g.Index(1,1,0)]=Solid(Material::masonry,false,true);
    g.health.assign(g.cells.size(),0);
    for(std::size_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i]))g.health[i]=kWhole;
    auto f=std::make_shared<Forms>();
    f->size=g.size;f->hash=g.formsHash=1;
    f->parts={Part{{0,0,0},{128,128,128}},Part{{0,128,52},{128,256,64}}};
    f->first={0,2};f->firstStand={0,0};
    for(int y=0;y<3;++y)for(int z=0;z<3;++z) {
        f->rows.push_back(static_cast<std::uint32_t>(f->x.size()));
        if(y==0 && z==1){f->x.push_back(1);f->form.push_back(0);}
    }
    f->rows.push_back(static_cast<std::uint32_t>(f->x.size()));
    g.forms=f;
    StockMesh m;
    m.layout=scene::Generated();m.toBuilding[0]=m.toBuilding[4]=m.toBuilding[8]=1;
    for(const auto& c:{std::array<float,2>{0,0},{128,0},{128,128},{0,0},{128,128},{0,128}}) {
        std::vector<unsigned char> v(static_cast<std::size_t>(m.layout.stride));
        const float at[3]={(128+c[0])/256,(128+c[1])/256,(128+64)/256.0f},one=1;
        std::memcpy(&v[static_cast<std::size_t>(m.layout.position)],at,12);std::memcpy(&v[static_cast<std::size_t>(m.layout.weight)],&one,4);
        m.vertices.insert(m.vertices.end(),v.begin(),v.end());m.indices.push_back(static_cast<std::uint32_t>(m.indices.size()));
    }
    Shell shell;CHECK(CutShell(g,{m},&shell));
    CHECK(!shell.loose.empty());
    for(const LoosePiece& l:shell.loose)CHECK(l.support==g.Index(1,0,1));
    for(const ShellFace& face:shell.faces)CHECK(face.count==0 || face.cell==g.Index(1,0,1));
}
void TestSurface(const VertexLayout& layout,float inset,bool turned,const char* name) {
    scene::Building b=scene::Make(40,28,4,inset,layout);
    if(turned) {
        // The object a quarter turned and moved in its model: the same building after its transform.
        const float turn[12]={0,0,-1, 0,1,0, 1,0,0, 3,0,-2};
        for(StockMesh& m:b.meshes) {
            std::memcpy(m.toBuilding,turn,sizeof(turn));
            const std::size_t n=m.vertices.size()/static_cast<std::size_t>(m.layout.stride);
            for(std::size_t v=0;v<n;++v) {
                unsigned char* at=m.vertices.data()+v*static_cast<std::size_t>(m.layout.stride);
                const auto back=[&](std::int32_t o,int format,bool point) {
                    float f[4];Element(at,o,format,f);
                    const float x=f[0]-(point ? 3.0f : 0.0f),z=f[2]+(point ? 2.0f : 0.0f),r[3]={-z,f[1],x};
                    for(int k=0;k<3;++k) {
                        if(format==7){const std::uint16_t h=scene::Half(r[k]);std::memcpy(at+o+k*2,&h,2);}
                        else std::memcpy(at+o+k*4,&r[k],4);
                    }
                };
                back(m.layout.position,m.layout.positionFormat,true);back(m.layout.normal,m.layout.normalFormat,false);
                back(m.layout.tangent,m.layout.tangentFormat,false);back(m.layout.binormal,m.layout.binormalFormat,false);
            }
        }
    }
    Followed f=Follow(b);
    // Whole: the stock's triangles as they are, nothing of ours.
    SurfacePlan p=f.Plan(AllChunks(f.grid));
    CHECK(f.Quads()==0 && f.Pieces()==0 && p.broken.empty());
    CHECK(f.Build(p));
    CHECK(f.surface->BuiltVersion()==f.grid.version && f.surface->ShownVersion()==0);
    CHECK(!f.surface->Shown());
    f.surface->Flip();
    CHECK(f.surface->ShownVersion()==f.grid.version);
    Drawn w=Read(f.surface->Shown().get(),0,(*f.meshes)[0].layout,(*f.meshes)[0].vertices.size());
    CHECK(w.whole.size()==8 && w.quads.empty());
    for(const DrawRange& r:f.surface->Shown()->Ranges())CHECK(r.mesh!=kInsideMesh);

    // Holes, one after another: in a wall across chunks, at the building's edge, in the roof, at the foot.
    const float holes[5][4]={{-2,7,b.high[2],3.0f},{b.high[0],8,b.high[2],2.6f},{2,b.high[1],0,2.8f},{b.low[0],2,0,2.4f},{4,5,b.high[2],2.2f}};
    int at=0;
    for(const auto& h:holes) {
        std::vector<ChunkId> faces;
        Punch(f,{h[0],h[1],h[2]},h[3],&faces);
        p=f.Plan(faces);
        CHECK(!p.chunks.empty());
        CHECK(f.Build(p));
        CHECK(f.surface->BuiltVersion()==f.grid.version);
        f.surface->Flip();
        if(at==0 || at==4)Examine(f,name);
        ++at;
        // The same as one made at once of the grid as it is now.
        Followed fresh=Follow(b);
        fresh.grid=f.grid;
        const SurfacePlan all=fresh.Plan(AllChunks(fresh.grid));
        CHECK(fresh.Build(all));
        fresh.surface->Flip();
        CHECK(Contents(f)==Contents(fresh));
    }
}

void TestRefused() {
    // A version that could not be built: what is shown stays, and the next one brings its changes too.
    const scene::Building b=scene::Make(40,28,4,0.3f,scene::Generated());
    Followed f=Follow(b);
    std::vector<ChunkId> faces;
    Punch(f,{-6,7,b.high[2]},2.5f,&faces);
    CHECK(f.Build(f.Plan(faces)));f.surface->Flip();
    const auto before=Contents(f);
    Punch(f,{7,9,b.low[2]},2.5f,&faces);
    SurfacePlan p=f.Plan(faces);
    SurfacePlan wrong=p;
    for(ChunkDraw& c:wrong.chunks)if(c.shellPieces){++c.shellPieces;break;}      // no such surface: refused, nothing taken
    CHECK(!f.surface->Start(f.Job(wrong)) && !f.surface->Busy());
    // Lost half way (no context), at each of the first steps in turn: its pages half written.
    CHECK(f.surface->Start(f.Job(p)));
    CHECK(f.surface->Step(nullptr,1)==SurfaceStep::failed && !f.surface->Busy());
    CHECK(f.surface->BuiltVersion()<f.grid.version);
    f.surface->Flip();
    CHECK(Contents(f)==before);
    for(int after=1;after<12;++after) {
        SurfacePlan none;none.version=++f.grid.version;
        CHECK(f.surface->Start(f.Job(none)));
        SurfaceStep r=SurfaceStep::going;
        for(int i=0;i<after && r==SurfaceStep::going;++i)r=f.surface->Step(g_context.Get(),0);
        if(r==SurfaceStep::done){CHECK(after>4);break;}
        CHECK(f.surface->Step(nullptr,0)==SurfaceStep::failed);
        CHECK(f.surface->Step(g_context.Get(),0)==SurfaceStep::idle);
        f.surface->Flip();
        CHECK(Contents(f)==before);
    }
    Punch(f,{-9,3,b.low[2]},1.5f,&faces);
    CHECK(f.Build(f.Plan(faces)));f.surface->Flip();
    Followed fresh=Follow(b);
    fresh.grid=f.grid;
    CHECK(fresh.Build(fresh.Plan(AllChunks(fresh.grid))));fresh.surface->Flip();
    CHECK(Contents(f)==Contents(fresh));
    // Two versions built before the first was shown.
    Punch(f,{0,6,b.high[2]},2.0f,&faces);
    CHECK(f.Build(f.Plan(faces)));
    Punch(f,{9,6,b.high[2]},2.0f,&faces);
    CHECK(f.Build(f.Plan(faces)));
    f.surface->Flip();
    Punch(f,{0,10,b.low[2]},2.0f,&faces);
    CHECK(f.Build(f.Plan(faces)));
    f.surface->Flip();
    fresh=Follow(b);fresh.grid=f.grid;
    CHECK(fresh.Build(fresh.Plan(AllChunks(fresh.grid))));fresh.surface->Flip();
    CHECK(Contents(f)==Contents(fresh));
}

// Taken by small steps, with everything else a frame does going on: the same surface, and none of it seen before its time.
void TestSteps() {
    const scene::Building b=scene::Make(40,28,4,0.3f,scene::Generated());
    Followed f=Follow(b),whole=Follow(b);
    std::vector<ChunkId> faces;
    const float holes[3][4]={{-6,7,b.high[2],2.5f},{7,9,b.low[2],2.5f},{0,b.high[1],0,3.0f}};
    CHECK(f.surface->Step(g_context.Get(),1)==SurfaceStep::idle);
    for(const auto& h:holes) {
        const auto before=Contents(f);const std::uint32_t shown=f.surface->ShownVersion();
        Punch(f,{h[0],h[1],h[2]},h[3],&faces);
        const SurfacePlan p=f.Plan(faces);
        CHECK(f.surface->Start(f.Job(p)));
        int steps=0;
        SurfaceStep r=SurfaceStep::going;
        while(r==SurfaceStep::going) {
            CHECK(f.surface->Busy() && !f.surface->Start(f.Job(p)));
            f.surface->Flip();
            CHECK(f.surface->ShownVersion()==shown && f.surface->BuiltVersion()<f.grid.version);
            r=f.surface->Step(g_context.Get(),0);
            if(++steps%5==0)CHECK(Contents(f)==before);
            if(steps>500)break;
        }
        CHECK(r==SurfaceStep::done && steps>5);
        CHECK(f.surface->Stats().steps==static_cast<std::uint32_t>(steps));
        CHECK(Contents(f)==before && f.surface->BuiltVersion()==f.grid.version);
        f.surface->Flip();
        whole.grid=f.grid;
        CHECK(whole.Build(whole.Plan(faces)));whole.surface->Flip();
        CHECK(Contents(f)==Contents(whole));
        std::printf("%zu chunks in %d steps\n",p.chunks.size(),steps);
    }
    // One lacking a wall, a second job for a body of another shape: refused.
    const scene::Building other=scene::Make(20,20,2,0.3f,scene::Generated());
    Followed o=Follow(other);
    CHECK(!f.surface->Start(o.Job(o.Plan(AllChunks(o.grid)))));
}

// A version somebody still draws stays what it is: over later versions, their flips, the surface's end.
void TestSnapshots() {
    const scene::Building b=scene::Make(40,28,4,0.3f,scene::Generated());
    Followed f=Follow(b);
    std::vector<ChunkId> faces;
    std::vector<std::shared_ptr<const SurfaceDraws>> held;std::vector<std::multiset<std::string>> were;
    const float holes[5][4]={{-6,7,b.high[2],2.5f},{7,9,b.low[2],2.5f},{0,b.high[1],0,3.0f},{4,3,b.high[2],2.0f},{-8,3,b.low[2],2.0f}};
    std::uint64_t frame=100;
    const auto same=[&] { for(std::size_t i=0;i<held.size();++i)if(held[i])CHECK(Contents(f,held[i].get())==were[i]); };
    int waited=0;
    for(const auto& h:holes) {
        Punch(f,{h[0],h[1],h[2]},h[3],&faces);
        const SurfaceJob job=f.Job(f.Plan(faces));
        // By turns at once and in steps: neither waits for who holds the versions before.
        if(held.size()%2)CHECK(f.surface->Build(g_context.Get(),job));
        else {
            CHECK(f.surface->Start(job));
            int n=0;
            while(f.surface->Step(g_context.Get(),1000)==SurfaceStep::going && ++n<100)Surface::Retire(++frame);
            waited=(std::max)(waited,n);
            CHECK(!f.surface->Busy());
        }
        f.surface->Flip();
        for(int i=0;i<kRetireFrames+2;++i){Surface::Retire(++frame);Surface::Retire(frame);}
        held.push_back(f.surface->Shown());
        CHECK(held.back() && held.back()->Version()==f.grid.version);
        were.push_back(Contents(f));
        same();
        Followed fresh=Follow(b);fresh.grid=f.grid;
        CHECK(fresh.Build(fresh.Plan(AllChunks(fresh.grid))));fresh.surface->Flip();
        CHECK(were.back()==Contents(fresh));
    }
    CHECK(waited<10);
    f.surface.reset();
    for(int i=0;i<kRetireFrames+2;++i)Surface::Retire(++frame);
    same();
    // Let go of, the buffers are released that many frames later and no sooner: counted by one of our own.
    ComPtr<ID3D11Buffer> one=held[0]->Ranges().back().vertices;
    held.clear();
    const auto names=[&] { one->AddRef();return one->Release(); };
    CHECK(names()>1);
    for(int i=1;i<kRetireFrames;++i){Surface::Retire(++frame);Surface::Retire(frame);CHECK(names()>1);}
    Surface::Retire(++frame);
    CHECK(names()==1);
}

void TestBody() {
    // The building's upper corner broken off: its cells moved to a grid of its own, as Extract does.
    const scene::Building b=scene::Make(40,28,4,0.3f,scene::Generated());
    Followed f=Follow(b);
    const Grid whole=f.grid;
    const Int3 low{26,14,16},high{f.grid.size.x,f.grid.size.y,f.grid.size.z};
    Followed body;
    body.grid.cell=whole.cell;
    body.grid.size={high.x-low.x+2,high.y-low.y+2,high.z-low.z+2};
    body.grid.origin={whole.origin.x+(low.x-1)*whole.cell.x,whole.origin.y+(low.y-1)*whole.cell.y,whole.origin.z+(low.z-1)*whole.cell.z};
    body.grid.cells.assign(CellCount(body.grid.size),Empty(Void::carved));
    body.grid.health.assign(body.grid.cells.size(),0);body.grid.version=1;
    for(int y=low.y;y<high.y;++y)for(int z=low.z;z<high.z;++z)for(int x=low.x;x<high.x;++x) {
        const std::size_t i=whole.Index(x,y,z),j=body.grid.Index(x-low.x+1,y-low.y+1,z-low.z+1);
        body.grid.cells[j]=static_cast<Cell>(whole.cells[i]&~kAnchored);body.grid.health[j]=whole.health[i];
        if(IsSolid(whole.cells[i])){f.grid.cells[i]=Empty(Void::carved);f.grid.health[i]=0;}
    }
    ++f.grid.version;
    const auto share=std::make_shared<Shell>();
    CHECK(TakeShell(*f.shell,whole,body.grid,share.get()));
    body.shell=share;
    body.meshes=f.meshes;
    CHECK(f.Build(f.Plan(AllChunks(f.grid))) && body.Build(body.Plan(AllChunks(body.grid))));
    f.surface->Flip();body.surface->Flip();
    // The walls are shared out between the two, no more and no less.
    double hair=0,more=0;
    const double stands=Shown(f,nullptr,&hair),fell=Shown(body,nullptr,&more),want=Area(b.meshes);
    CHECK(fell>20 && stands>20 && stands+fell>want*(1-1e-4) && stands+fell<want*(1+1e-4)+hair+more);
    std::printf("%.3f m2 stand, %.3f fell, of %.3f\n",stands,fell,want);
    Examine(f,"what stands");
    // The body's cells round about: outside where the building's outside was.
    Examine(body,"what fell");
    // A body from the inside has no wall.
    Grid bare=body.grid;
    for(Cell& c:bare.cells)if(c&kShell)c=Empty(Void::carved);
    for(Cell& c:bare.cells)if(IsSolid(c))c=static_cast<Cell>(c&~kShell);
    Shell none;
    CHECK(!TakeShell(*f.shell,whole,bare,&none));
}

// Nothing is drawn away from the cells it is of, and if it were the shaders would say so.
void TestStray() {
    const auto known=[](Followed& f) { for(int i=0;i<1000 && !f.surface->Clocked(g_context.Get());++i)Sleep(1);return f.surface->Stats().stray; };
    const auto farthest=[](const Followed& f) {
        double most=0;
        for(const Quad4& q:Read(f.surface->Shown().get(),kInsideMesh,f.inside).quads)if(!IsBar(q))for(const Seen& v:q.v)most=(std::max)(most,FromSolid(f.grid,InCells(f.grid,v.at)));
        return most;
    };
    const auto holed=[](const scene::Building& b,const std::function<void(Followed&)>& change) {
        Followed f=Follow(b);
        change(f);
        CHECK(f.Build(f.Plan(AllChunks(f.grid))));
        std::vector<ChunkId> faces;
        Punch(f,{-2,7,b.high[2]},3.0f,&faces);
        CHECK(f.Build(f.Plan(faces)));
        f.surface->Flip();
        return f;
    };
    const scene::Building b=scene::Make(40,28,4,0.5f,scene::City());
    Surface::TakeStray();
    {   // A corner that rounds as a mesh does the shell has no triangle of: a block's, whose piece of that wall is gone.
        Followed f=holed(b,[](Followed& g) {
            auto meshes=*g.meshes;
            meshes.push_back(meshes[0]);meshes.back().mesh=7;
            g.meshes=std::make_shared<const std::vector<StockMesh>>(std::move(meshes));
            auto shell=std::make_shared<Shell>(*g.shell);
            int many=0;
            for(SkinCorner& c:shell->skin)if(c.corner!=~0u && (c.second>>18&1)!=0){c.second=(c.second&0x00ffffffu)|7u<<24;++many;}
            CHECK(many>100);
            g.shell=std::move(shell);
        });
        CHECK(farthest(f)<1.5);
        const float off=known(f);
        CHECK(off>0 && off<1);
        CHECK(Surface::TakeStray()==0);
    }
    {   // The model's wall 3.5 m beside the cells it is of.
        Followed f=holed(b,[](Followed& g) {
            auto shell=std::make_shared<Shell>(*g.shell);
            for(SkinCorner& c:shell->skin)if(c.corner!=~0u)c.xy=(c.xy&0xffff0000u)|(7u*4096u);
            g.shell=std::move(shell);
        });
        const float off=known(f);
        CHECK(off>kStrayMost);
        CHECK(std::fabs(Surface::TakeStray()-off)<0.01f && Surface::TakeStray()==0);
    }
    {   // What hangs in the air beside a block stays behind.
        Followed f=Follow(b);
        const Grid& g=f.grid;
        Shell from=*f.shell;
        const ShellTriangle& t=from.shape[0];
        const auto near_=[&](double away) {
            LoosePiece l;
            for(int k=0;k<4;++k)l.piece.weights[k*2]=1;
            std::uint32_t best=0;double least=1e9;
            for(std::uint32_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i])) {
                const Int3 c{static_cast<int>(i)%g.size.x,static_cast<int>(i)/(g.size.x*g.size.z),static_cast<int>(i)/g.size.x%g.size.z};
                const double d=std::fabs(Length({(c.x+0.5-t.at[0][0])*0.5,(c.y+0.5-t.at[0][1])*g.cell.y/256.0,(c.z+0.5-t.at[0][2])*0.5})-away);
                if(d<least){least=d;best=i;}
            }
            l.support=best;l.triangle=0;
            return l;
        };
        from.loose={near_(0.5),near_(4)};
        Shell out;
        CHECK(TakeShell(from,g,g,&out));
        CHECK(out.loose.size()==1 && out.parted[0]!=0 && out.stray<=kStrayMost);
    }
}

// The rubble's picture: how far it is drawn out at worst (laid on along the axis a facet turns to most, 1.7 times, a little
// more where one folds), and how many of its edges have the same picture on both sides, one the other's mirror image.
struct Picture { double out=0;int edges=0,mirrored=0; };
Picture RubblePicture(const Followed& f) {
    Picture r;
    struct Side { int axis;double uv[4]; };
    std::map<std::pair<Key,Key>,std::vector<Side>> sides;
    for(const Quad4& q:Read(f.surface->Shown().get(),kInsideMesh,f.inside).quads) {
        const int tile=static_cast<int>(q.v[0].u*kAtlasColumns)+static_cast<int>(q.v[0].v*kAtlasRows)*kAtlasColumns;
        if(tile!=static_cast<int>(Tile::rubble))continue;
        // Which way it was laid on: the axis its coordinates follow the places best without.
        int axis=0;double least=1e9;
        for(int a=0;a<3;++a) {
            double off=0;
            for(std::size_t k=1;k<4;++k) {
                const V3 d=q.v[k].at-q.v[0].at;
                const double u=(q.v[k].u-q.v[0].u)*kAtlasColumns*(kTilePeriod+2*kTileGutter),v=(q.v[k].v-q.v[0].v)*kAtlasRows*(kTilePeriod+2*kTileGutter);
                off+=std::fabs(u-(a==0 ? d.z : d.x))+std::fabs(v-(a==1 ? d.z : -d.y));
            }
            if(off<least){least=off;axis=a;}
        }
        for(std::size_t k=0;k<4;++k) {
            const Seen* e[2]={&q.v[k],&q.v[(k+1)%4]};
            if(KeyOf(e[1]->at)<KeyOf(e[0]->at))std::swap(e[0],e[1]);
            if(KeyOf(e[0]->at)!=KeyOf(e[1]->at))sides[{KeyOf(e[0]->at),KeyOf(e[1]->at)}].push_back({axis,{e[0]->u,e[0]->v,e[1]->u,e[1]->v}});
        }
        for(const std::size_t k:{std::size_t{1},std::size_t{2}}) {
            const V3 a=q.v[k].at-q.v[0].at,b=q.v[k+1].at-q.v[0].at;
            const double x1=Length(a),area=Length(Cross(a,b));
            if(area<1e-4)continue;
            const double x2=Dot(a,b)/x1,y2=area/x1,scale=kTilePeriod+2*kTileGutter;
            const double u1=(q.v[k].u-q.v[0].u)*kAtlasColumns*scale,v1=(q.v[k].v-q.v[0].v)*kAtlasRows*scale;
            const double u2=(q.v[k+1].u-q.v[0].u)*kAtlasColumns*scale,v2=(q.v[k+1].v-q.v[0].v)*kAtlasRows*scale;
            // The map from the facet to the pattern, its lesser singular value.
            const double m[4]={u1/x1,(u2-u1/x1*x2)/y2,v1/x1,(v2-v1/x1*x2)/y2};
            const double sum=m[0]*m[0]+m[1]*m[1]+m[2]*m[2]+m[3]*m[3],det=m[0]*m[3]-m[1]*m[2];
            const double low=std::sqrt((std::max)(0.0,(sum-std::sqrt((std::max)(0.0,sum*sum-4*det*det)))/2));
            r.out=(std::max)(r.out,1/(std::max)(low,1e-3));
        }
    }
    for(const auto& e:sides) {
        if(e.second.size()!=2 || e.second[0].axis==e.second[1].axis)continue;
        double run=0;
        for(std::size_t k=0;k<3;++k)run+=std::pow(double(e.first.first[k]-e.first.second[k])/2000,2);
        if(run<0.2*0.2)continue;                             // too short to say which way the picture runs
        ++r.edges;
        bool same=true;
        // Within 0.35 m of the pattern (the edge itself lies that far off the lattice's diagonal), and running the same way.
        double apart[4];
        for(int k=0;k<4;++k)apart[k]=(e.second[0].uv[k]-e.second[1].uv[k])*(k%2 ? kAtlasRows : kAtlasColumns)*(kTilePeriod+2*kTileGutter);
        for(int k=0;k<4;++k)same=same && std::fabs(apart[k])<0.35;
        for(int k=0;k<2;++k)same=same && std::fabs(apart[k]-apart[k+2])<0.15;
        r.mirrored+=same;
    }
    return r;
}
void TestRubble() {
    const scene::Building b=scene::Make(40,28,4,0.3f,scene::Generated());
    Followed f=Follow(b);
    std::vector<ChunkId> faces;
    Punch(f,{0,4,b.high[2]},3.0f,&faces);
    CHECK(f.Build(f.Plan(faces)));f.surface->Flip();
    const std::uint32_t pieces=f.Pieces();
    // Debris settles in the hole, up to the wall it came from: the wall does not come back.
    for(std::size_t i=0;i<f.grid.cells.size();++i) {
        const int y=static_cast<int>(i)/(f.grid.size.x*f.grid.size.z);
        if(y<7 && Torn(f.grid.cells[i])){f.grid.cells[i]=Solid(Material::rubble);f.grid.health[i]=kWhole;}
    }
    ++f.grid.version;
    CHECK(f.Build(f.Plan(faces)));f.surface->Flip();
    CHECK(f.Pieces()==pieces);
    const Drawn d=Read(f.surface->Shown().get(),kInsideMesh,f.inside);
    CHECK(d.quads.size()==f.Quads());
    Examine(f,"a heap in the hole");
    // A heap before the building, against its wall and past its corner, where the cells were outside: no model's wall shows it.
    const Int3 size=f.grid.size;
    std::vector<ChunkId> all=AllChunks(f.grid);
    const std::uint32_t before=f.Quads();
    for(int y=0;y<4;++y)for(int z=size.z-kMargin;z<size.z;++z)for(int x=size.x-9+y;x<size.x-y/2;++x) {
        const std::size_t i=f.grid.Index(x,y,z);
        f.grid.cells[i]=Solid(Material::rubble,y==0);f.grid.health[i]=kWhole;
    }
    ++f.grid.version;
    CHECK(f.Build(f.Plan(all)));f.surface->Flip();
    CHECK(f.Quads()>before+4*60);
    Examine(f,"a heap before the wall",true);
    const Picture r=RubblePicture(f);
    std::printf("  the rubble's picture: drawn out %.1f times at worst; %d of the %d edges it turns at are mirrors\n",r.out,r.mirrored,r.edges);
    CHECK(r.out<2.5);
    CHECK(r.edges>50 && r.mirrored*20<=r.edges);       // one here and there by chance, on a diagonal
}

// Walls and roofs that run across the lattice: a hole in the middle of one, at a corner, over the eaves.
// The line a hole draws on the model's walls: the edges of the inside that lie on a wall. Seen from outside it is a break
// through the wall, brick or concrete and never a room's paint, and it runs as a break does, not along the cells' steps.
void Rim(const Followed& f,const char* name) {
    std::vector<Triangle> walls;
    const StockMesh& m=(*f.meshes)[0];
    for(std::size_t t=0;t<m.indices.size();t+=3) {
        Triangle a;
        for(std::size_t k=0;k<3;++k)a.p[k]=Vertex(m.vertices.data()+m.indices[t+k]*static_cast<std::size_t>(m.layout.stride),m.layout).at;
        walls.push_back(a);
    }
    double all=0,square=0;int painted=0;
    for(const Quad4& q:Read(f.surface->Shown().get(),kInsideMesh,f.inside).quads) {
        if(IsBar(q))continue;
        const int tile=static_cast<int>(q.v[0].u*kAtlasColumns)+static_cast<int>(q.v[0].v*kAtlasRows)*kAtlasColumns;
        for(int k=0;k<4;++k) {
            const V3 a=q.v[k].at,e=q.v[(k+1)%4].at-a;
            const double l=Length(e);
            if(l<0.02)continue;
            bool on=false;
            for(const Triangle& w:walls)on=on || (ToTriangle(a,w)<1e-3 && ToTriangle(a+e,w)<1e-3);
            if(!on)continue;
            all+=l;
            const double up=std::fabs(e.y)/l;
            if(up>0.996 || up<0.087)square+=l;         // within 5 degrees of upright or level
            painted+=tile==static_cast<int>(Tile::plaster);
        }
    }
    std::printf("%s: %.1f m of rim, %.0f%% upright or level, %d edges of it painted\n",name,all,all>0 ? square/all*100 : 0.0,painted);
    CHECK(all>10);
    CHECK(painted==0);
    CHECK(square<all*0.3);
}
void TestSlanted(const std::vector<scene::Point2>& ring,int storeys,float rise,const VertexLayout& layout,const char* name) {
    const scene::Building b=scene::MakeOutline(ring,storeys,rise,layout);
    Followed f=Follow(b);
    CHECK(f.Build(f.Plan(AllChunks(f.grid))));f.surface->Flip();
    const auto between=[&](std::size_t i,float t) {
        const scene::Point2 p=ring[i],q=ring[(i+1)%ring.size()];
        return scene::Point2{p.x+(q.x-p.x)*t,p.z+(q.z-p.z)*t};
    };
    const float y=b.high[1]*0.45f;
    const scene::Point2 wall=between(0,0.5f),corner=between(1,0.0f),other=between(2,0.35f);
    const float holes[4][4]={{wall.x,y,wall.z,3.0f},{corner.x,y+1,corner.z,2.2f},{other.x,b.high[1]-rise,other.z,2.4f},{wall.x*0.4f,b.high[1],wall.z*0.4f,2.6f}};
    int at=0;
    for(const auto& h:holes) {
        std::vector<ChunkId> faces;
        Punch(f,{h[0],h[1],h[2]},h[3],&faces);
        CHECK(!faces.empty());
        CHECK(f.Build(f.Plan(faces)));f.surface->Flip();
        if(at==0 || at==3)Examine(f,name);
        ++at;
    }
    Rim(f,name);
}

// Outlines of any shape, at angles and places nobody chose, hit at random: an L with an inner corner, a wedge with sharp ones.
void TestOutlines(std::uint32_t seed,int many) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> unit(0,1);
    const std::vector<scene::Point2> shapes[]={{{-9,7},{9,7},{9,-1},{1,-1},{1,-8},{-9,-8}},{{-10,6},{10,2},{8,-6},{-6,-7}},{{-7,8},{3,8},{9,0},{3,-8},{-7,-8},{-11,0}}};
    for(int i=0;i<many;++i) {
        const float degrees=unit(random)*90,x=unit(random)*0.5f,z=unit(random)*0.5f;
        const auto ring=scene::Turned(shapes[static_cast<std::size_t>(i)%std::size(shapes)],degrees,x,z);
        const scene::Building b=scene::MakeOutline(ring,3,0,i%2 ? scene::City() : scene::Generated());
        Followed f=Follow(b);
        CHECK(f.Build(f.Plan(AllChunks(f.grid))));f.surface->Flip();
        for(int hole=0;hole<6;++hole) {
            const auto side=static_cast<std::size_t>(unit(random)*static_cast<float>(ring.size())*0.999f);
            const scene::Point2 p=ring[side],q=ring[(side+1)%ring.size()];
            const float t=unit(random);
            std::vector<ChunkId> faces;
            Punch(f,{p.x+(q.x-p.x)*t,unit(random)*(b.high[1]+0.5f),p.z+(q.z-p.z)*t},0.8f+2*unit(random),&faces);
            CHECK(f.Build(f.Plan(faces)));f.surface->Flip();
        }
        char name[96];
        std::snprintf(name,sizeof(name),"outline %zu at %.2f degrees, %.3f %.3f",static_cast<std::size_t>(i)%std::size(shapes),static_cast<double>(degrees),static_cast<double>(x),static_cast<double>(z));
        Examine(f,name);
    }
}

// Past 32 m a half float is 3 cm (1/16 of a cell) from the next: the walls' points and the broken faces' rims are rounded alike.
void TestTall() {
    const scene::Building b=scene::Make(24,20,14,0.3f,scene::City());
    CHECK(b.high[1]>44);
    Followed f=Follow(b);
    CHECK(f.Build(f.Plan(AllChunks(f.grid))));f.surface->Flip();
    std::vector<ChunkId> faces;
    Punch(f,{0,41,b.high[2]},2.6f,&faces);
    CHECK(f.Build(f.Plan(faces)));f.surface->Flip();
    Punch(f,{b.high[0],38,b.high[2]},2.0f,&faces);
    CHECK(f.Build(f.Plan(faces)));f.surface->Flip();
    Examine(f,"45 m high, half floats");
}

// The graphics memory of what is shown, by the buffers' own word.
double ShownMegabytes(const Followed& f) {
    std::set<ID3D11Buffer*> own;
    const auto shown=f.surface->Shown();
    for(const DrawRange& r:shown->Ranges()){own.insert(r.vertices);own.insert(r.indices);}
    double sum=0;
    for(ID3D11Buffer* b:own){D3D11_BUFFER_DESC d{};b->GetDesc(&d);sum+=d.ByteWidth;}
    return sum/1048576;
}
// What rays from the open reach first through the holes: the ray walks the cells, nothing of the plan's is asked. What was
// seen once is asked for as long as it is there.
class Sightings {
public:
    explicit Sightings(std::uint32_t seed) : random_(seed) {}
    // `rays` at the cells `aims`: a third each from the street, from the side street, and from anywhere round about.
    void Look(const Grid& g,const std::vector<V3>& aims,int rays) {
        const double away=Length({double(g.size.x),double(g.size.y),double(g.size.z)})+20;
        for(int i=0;i<rays && !aims.empty();++i) {
            const V3 aim=aims[static_cast<std::size_t>(One()*static_cast<double>(aims.size()-1))]+V3{One()-0.5,One()-0.5,One()-0.5};
            V3 from;
            if(i%3==0)from={g.size.x*(One()*2-0.5),2+One()*g.size.y,g.size.z+20+40*One()};
            else if(i%3==1)from={g.size.x+20+40*One(),2+One()*g.size.y,g.size.z*(One()*2-0.5)};
            else {
                V3 d{One()-0.5,One()-0.5,One()-0.5};
                const double l=Length(d);
                if(l<0.05)continue;
                from=aim+d*(away/l);
            }
            V3 way=aim-from;way=way*(1/Length(way));
            Walk(g,from,way,2*away+80);
        }
    }
    // Those not drawn: by the plan's records, face by face; by the vertices, nothing that faces their way within kMostApart.
    struct Missing { int asked=0,planned=0,drawn=0; };
    Missing Check(const Followed& f) {
        const Grid& g=f.grid;
        Missing m;
        const Drawn drawn=Read(f.surface->Shown().get(),kInsideMesh,f.inside);
        std::vector<int> head(g.cells.size(),-1);                  // by the cell its middle is in, the faces asked for
        struct Ask { V3 at,out;double least;int next; };
        std::vector<Ask> asks;
        for(auto it=known_.begin();it!=known_.end();) {
            const auto& k=it->first;
            const Int3 n{k[0]+(k[3]/2==0 ? k[3]%2*2-1 : 0),k[1]+(k[3]/2==1 ? k[3]%2*2-1 : 0),k[2]+(k[3]/2==2 ? k[3]%2*2-1 : 0)};
            if(!IsSolid(g.At(k[0],k[1],k[2])) || IsSolid(g.At(n.x,n.y,n.z))){it=known_.erase(it);continue;}
            ++m.asked;
            m.planned+=!((f.planned[g.Index(k[0],k[1],k[2])]>>k[3])&1);
            const V3 q=it->second;
            const std::size_t cell=g.Index(static_cast<int>(std::floor(q.x)),static_cast<int>(std::floor(q.y)),static_cast<int>(std::floor(q.z)));
            asks.push_back({q,{double(n.x-k[0]),double(n.y-k[1]),double(n.z-k[2])},9,head[cell]});
            head[cell]=static_cast<int>(asks.size())-1;
            ++it;
        }
        for(const Quad4& quad:drawn.quads)if(!IsBar(quad))for(const int k:{1,2}) {
            const Triangle t{{InCells(g,quad.v[0].at),InCells(g,quad.v[k].at),InCells(g,quad.v[k+1].at)}};
            const V3 n=Cross(t.p[1]-t.p[0],t.p[2]-t.p[0]);
            int l[3],h[3];
            for(int a=0;a<3;++a) {
                double v[3];for(int i=0;i<3;++i)v[i]=a==0 ? t.p[i].x : a==1 ? t.p[i].y : t.p[i].z;
                l[a]=static_cast<int>(std::floor((std::min)({v[0],v[1],v[2]})-0.7));h[a]=static_cast<int>(std::floor((std::max)({v[0],v[1],v[2]})+0.7));
            }
            for(int y=l[1];y<=h[1];++y)for(int z=l[2];z<=h[2];++z)for(int x=l[0];x<=h[0];++x) {
                if(!g.Inside(x,y,z))continue;
                for(int i=head[g.Index(x,y,z)];i>=0;i=asks[static_cast<std::size_t>(i)].next) {
                    Ask& a=asks[static_cast<std::size_t>(i)];
                    if(a.least>kMostApart && Dot(n,a.out)>0)a.least=(std::min)(a.least,ToTriangle(a.at,t));
                }
            }
        }
        for(const Ask& a:asks)m.drawn+=a.least>kMostApart;
        return m;
    }
private:
    double One() { return unit_(random_); }
    void Walk(const Grid& g,V3 from,V3 way,double reach) {
        int c[3]={static_cast<int>(std::floor(from.x)),static_cast<int>(std::floor(from.y)),static_cast<int>(std::floor(from.z))};
        const double o[3]={from.x,from.y,from.z},w[3]={way.x,way.y,way.z};
        int step[3];double next[3],by[3];
        for(int a=0;a<3;++a) {
            step[a]=w[a]>0 ? 1 : -1;by[a]=std::fabs(1/w[a]);
            next[a]=((w[a]>0 ? c[a]+1 : c[a])-o[a])/w[a];
        }
        bool through=false;
        for(;;) {
            const int a=next[0]<next[1] ? (next[0]<next[2] ? 0 : 2) : (next[1]<next[2] ? 1 : 2);
            const double t=next[a];
            if(t>reach)return;
            const Cell before=g.At(c[0],c[1],c[2]);
            c[a]+=step[a];next[a]+=by[a];
            const Cell now=g.At(c[0],c[1],c[2]);
            if(IsSolid(now)) {
                if(through && !IsSolid(before) && VoidOf(before)!=Void::outside) {
                    const V3 p=from+way*t;
                    V3 q{std::floor(p.x)+0.5,std::floor(p.y)+0.5,std::floor(p.z)+0.5};
                    (a==0 ? q.x : a==1 ? q.y : q.z)=c[a]+(step[a]>0 ? 0 : 1);
                    known_[{c[0],c[1],c[2],a*2+(step[a]<0)}]=q;
                }
                return;
            }
            through=through || VoidOf(now)==Void::carved;
            if(VoidOf(now)==Void::inside && !through)return;     // the ray came in through a wall's own thickness
        }
    }
    std::mt19937 random_;
    std::uniform_real_distribution<double> unit_{0,1};
    std::map<FaceAt,V3> known_;                                    // where the ray met it: its middle, cells
};
std::vector<V3> CarvedCells(const Grid& g,const Grid* before=nullptr) {       // those that went since `before`
    std::vector<V3> all;
    for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x)
        if(Torn(g.At(x,y,z)) && !(before && Torn(before->At(x,y,z))))all.push_back({x+0.5,y+0.5,z+0.5});
    return all;
}

// The largest building shot to pieces: 60 rockets of 4 m, each built in steps of a millisecond. The memory's ceiling is the
// plan's §9: 40 MB a building. And whatever shows through its holes is there after each.
void TestBattered() {
    const scene::Building b=scene::Make(92,92,16,0.3f,scene::Generated());
    Followed f=Follow(b);
    CHECK(f.Build(f.Plan(AllChunks(f.grid))));f.surface->Flip();
    std::mt19937 random(4);
    std::uniform_real_distribution<float> unit(0,1);
    Sightings sights(404);
    double longest=0,plans=0,peak=0;std::uint32_t most=0;int unplanned=0,undrawn=0,asked=0;
    for(int hit=1;hit<=60;++hit) {
        const int side=hit%3;
        const float x=(unit(random)-0.5f)*0.9f*(b.high[0]-b.low[0]),z=(unit(random)-0.5f)*0.9f*(b.high[2]-b.low[2]),y=3+unit(random)*(b.high[1]-6);
        std::vector<ChunkId> faces;
        const Grid before=f.grid;
        Punch(f,{side==1 ? b.high[0] : x,y,side==1 ? z : side==2 ? b.low[2] : b.high[2]},4,&faces);
        const auto t0=std::chrono::steady_clock::now();
        const SurfacePlan p=f.Plan(faces);
        plans=(std::max)(plans,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count());
        CHECK(f.surface->Start(f.Job(p)));
        SurfaceStep r=SurfaceStep::going;
        for(int i=0;i<10000 && r==SurfaceStep::going;++i) {
            const auto t1=std::chrono::steady_clock::now();
            r=f.surface->Step(g_context.Get(),1.0f);
            longest=(std::max)(longest,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t1).count());
        }
        CHECK(r==SurfaceStep::done);
        peak=(std::max)(peak,f.surface->Stats().bytes/1048576.0);           // the shown one and the next, before the change
        f.surface->Flip();
        const SurfaceStats s=f.surface->Stats();
        most=(std::max)(most,s.steps);
        const double held=s.bytes/1048576.0,shown=ShownMegabytes(f);
        CHECK(held>=shown-1.6 && held<shown+1);          // but the index buffer all buildings share, and the skin
        CHECK(shown<=40 && peak<=64);
        sights.Look(f.grid,CarvedCells(f.grid,&before),3000);
        const Sightings::Missing m=sights.Check(f);
        unplanned=(std::max)(unplanned,m.planned);undrawn=(std::max)(undrawn,m.drawn);asked=m.asked;
        if(hit==1 || hit%10==0)std::printf("after %d hits: %u quads, %u pieces, %.1f MB (shown %.1f)\n",hit,f.Quads(),f.Pieces(),held,shown);
    }
    std::printf("at most %.1f MB between a version's end and its Flip\n",peak);
    std::printf("the longest plan %.1f ms, the longest step of 1 ms %.2f ms of processor, at most %u steps\n",plans,longest,most);
    std::printf("%d faces seen through the holes; at worst %d not planned, %d not drawn\n",asked,unplanned,undrawn);
    CHECK(asked>5000);CHECK(unplanned==0);CHECK(undrawn==0);
}
// A big building hit again and again: whatever a ray from the open reaches first through a hole is drawn, after every hit, and
// what was drawn stays drawn. Most rays look into the hole just made. `most`: the inside's quads it must come to (64 K: where
// rooms far from a new hole used to wait, seen or not).
void TestHits(int wide,int deep,int storeys,int hits,float radius,std::uint32_t seed,std::uint32_t most=0) {
    const scene::Building b=scene::Make(wide,deep,storeys,0.3f,scene::Generated());
    Followed f=Follow(b);
    CHECK(f.Build(f.Plan(AllChunks(f.grid))));f.surface->Flip();
    std::mt19937 random(seed);
    Sightings sights(seed+1000);
    int unplanned=0,undrawn=0,red=0;double plans=0,megabytes=0;Sightings::Missing m;
    for(int hit=0;hit<hits;++hit) {
        const std::array<float,3> place=HitPlace(b,hit,random);
        const float at[3]={place[0],place[1],place[2]};
        const Grid before=f.grid;
        Dirty d;
        scene::Hole(f.grid,at,radius,&d);
        const auto t0=std::chrono::steady_clock::now();
        const SurfacePlan p=f.Plan(d.faces);
        plans=(std::max)(plans,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count());
        CHECK(f.Build(p));f.surface->Flip();
        sights.Look(f.grid,CarvedCells(f.grid,&before),3000);
        sights.Look(f.grid,CarvedCells(f.grid),1000);
        m=sights.Check(f);
        CHECK(m.asked>200);
        if((m.planned || m.drawn) && ++red<=8)std::printf("  hit %d: of %d faces seen %d not planned, %d not drawn (%u quads)\n",hit+1,m.asked,m.planned,m.drawn,f.Quads());
        unplanned=(std::max)(unplanned,m.planned);undrawn=(std::max)(undrawn,m.drawn);
        megabytes=(std::max)(megabytes,ShownMegabytes(f));
    }
    std::printf("%d x %d cells, %d storeys, %d hits of %.0f m: %d faces seen, %u quads drawn, %.1f MB shown, the longest plan %.1f ms\n",
                wide,deep,storeys,hits,radius,m.asked,f.Quads(),megabytes,plans);
    std::printf("  at worst %d faces seen but not planned, %d not drawn\n",unplanned,undrawn);
    CHECK(unplanned==0);CHECK(undrawn==0);
    CHECK(f.Quads()>most);
}

// What is drawn against what is met, line by line: the pixels of tests/autopilot/voxel_probe.cpp `picture`, without a game. Away from a
// break the two are one plane; a break's torn face stands up to a third of a metre before the boxes behind it, and nothing else may.
void TestPixels() {
    const auto broken=[](const Grid& g,V3 p) {
        const V3 c=InCells(g,p);
        for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)
            if(Torn(g.At(static_cast<int>(std::floor(c.x))+x,static_cast<int>(std::floor(c.y))+y,static_cast<int>(std::floor(c.z))+z)))return true;
        return false;
    };
    const scene::Building b=scene::Make(48,36,5,0.0f,scene::Generated());
    for(const bool corner:{false,true}) {
        Followed f=Follow(b);
        CHECK(f.Build(f.Plan(AllChunks(f.grid))));f.surface->Flip();
        const V3 hole{corner ? b.high[0] : 1.0,3,b.high[2]};
        std::vector<ChunkId> faces;
        Punch(f,{static_cast<float>(hole.x),3,static_cast<float>(hole.z)},3,&faces);
        CHECK(f.Build(f.Plan(faces)));f.surface->Flip();
        std::vector<Triangle> all;
        const auto add=[&](V3 p,V3 q,V3 r) { Triangle t;t.p[0]=InCells(f.grid,p);t.p[1]=InCells(f.grid,q);t.p[2]=InCells(f.grid,r);all.push_back(t); };
        const auto quads=[&](const Drawn& d) { for(const Quad4& q:d.quads)if(!IsBar(q)){add(q.v[0].at,q.v[1].at,q.v[2].at);add(q.v[0].at,q.v[2].at,q.v[3].at);} };
        const auto shown=f.surface->Shown();
        quads(Read(shown.get(),kInsideMesh,f.inside));
        for(const StockMesh& m:*f.meshes) {
            const Drawn d=Read(shown.get(),m.mesh,m.layout,m.vertices.size());
            quads(d);
            for(const auto& t:d.whole)add(t[0].at,t[1].at,t[2].at);
        }
        const Bins bins(all);
        Met met(std::make_shared<const Grid>(f.grid));
        std::mt19937 rnd(5);
        std::uniform_real_distribution<double> u(-1,1);
        const V3 off=corner ? V3{0.7071,0,0.7071} : V3{0,0,1};
        int whole=0,apart=0,torn=0,alone=0,loose=0;
        double worst=0,rough=0;
        for(int i=0;i<4000;++i) {
            const V3 eye=hole+off*14.0+V3{3,2,1},to=hole+V3{u(rnd)*4,u(rnd)*2.4,corner ? u(rnd)*4 : 0};
            const V3 way=(to-eye)*(1/Length(to-eye)),e=eye+way*4.0,t=to+way*6.0;
            const V3 ce=InCells(f.grid,e),ct=InCells(f.grid,t);
            Sight s=First(bins,ce,(ct-ce)*(1/Length(ct-ce)),Length(ct-ce));
            s.hit=s.hit && s.at<=Length(ct-ce);  // it may answer with one past the line's end
            const float a[3]={static_cast<float>(e.x),static_cast<float>(e.y),static_cast<float>(e.z)},c[3]={static_cast<float>(t.x),static_cast<float>(t.y),static_cast<float>(t.z)};
            float h=1;
            const bool hit=met.Ray(a,c,&h);
            if(!s.hit && !hit)continue;
            const V3 drawn=e+(t-e)*(s.at/Length(ct-ce)),at=e+(t-e)*static_cast<double>(h);
            if(!s.hit || !hit){++alone;loose+=!broken(f.grid,s.hit ? drawn : at);continue;}
            const double raw=Length(drawn-at);
            if(!broken(f.grid,drawn) && !broken(f.grid,at)){++whole;if(raw>0.02)++apart;else worst=(std::max)(worst,raw);continue;}
            ++torn;
            double least=raw;                    // as the probe has it: from where it is met to the nearest of what is drawn
            const V3 p=InCells(f.grid,at);
            for(const Triangle& x:all)if(least>0.02)least=(std::min)(least,ToTriangle(p,x)*f.grid.cell.x/256.0);
            rough=(std::max)(rough,least);
        }
        std::printf("  a hole in the %s: %d lines at what is whole, %.4f m apart at worst and %d at an edge; %d at the break, %.3f m; %d met or drawn alone, %d of them at none\n",
                    corner ? "corner" : "front",whole,worst,apart,torn,rough,alone,loose);
        CHECK(whole>800);CHECK(torn>300);
        CHECK(worst<=0.01);CHECK(apart*1000<=whole);CHECK(rough<=0.35);CHECK(loose*1000<=whole);
    }
}

void TestTime() {
    // 32 chunks in one Build: how long the compute takes (a number for the log; WARP's says nothing of a graphics card).
    const scene::Building b=scene::Make(92,60,10,0.3f,scene::Generated());
    Followed f=Follow(b);
    std::vector<ChunkId> faces;
    Punch(f,{0,14,b.high[2]},7.0f,&faces);
    SurfacePlan p=f.Plan(faces);
    const auto t0=std::chrono::steady_clock::now();
    CHECK(f.Build(p));
    const auto t1=std::chrono::steady_clock::now();
    f.surface->Flip();
    for(int i=0;i<200 && f.surface->Stats().gpuMs<0;++i) {
        g_context->Flush();
        Sleep(10);
        SurfacePlan none;none.version=f.grid.version;
        CHECK(f.Build(none));
    }
    const SurfaceStats s=f.surface->Stats();
    CHECK(s.gpuMs>=0);
    std::printf("%zu chunks, %u quads, %u pieces: Build %.2f ms of processor, compute %.2f ms on this device, %.1f MB\n",
                p.chunks.size(),f.Quads(),f.Pieces(),std::chrono::duration<double,std::milli>(t1-t0).count(),s.gpuMs,s.bytes/1048576.0);
}
}  // namespace

int main(int argc,char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    std::string part;bool hardware=false;
    for(int i=1;i<argc;++i)if(!std::strcmp(argv[i],"--hardware"))hardware=true;else part=argv[i];
    const auto slant=[](float degrees,float x,float z,const char* name) { TestSlanted(scene::Turned(20,14,degrees,x,z),4,0,scene::Generated(),name); };
    const std::pair<const char*,std::function<void()>> parts[]={
        {"plan",[] { TestLayouts();TestShell(); }},
        {"reach",[] { TestPlanReach(); }},
        {"formed",[] { TestFormed();TestUnshown();TestHeld();TestShared();TestApart(); }},
        {"level",[] { TestSurface(scene::Generated(),0.3f,false,"generated layout"); }},
        {"city",[] { TestSurface(scene::City(),0.5f,true,"city layout, turned"); }},
        {"planes",[] { TestSurface(scene::Generated(),0.0f,false,"on the cells' planes"); }},
        {"versions",[] { TestRefused();TestSteps();TestSnapshots(); }},
        {"bodies",[] { TestBody();TestRubble(); }},
        {"stray",[] { TestStray(); }},
        {"slant5",[&] { slant(5,0.13f,0.21f,"walls at 5 degrees"); }},
        {"slant10",[&] { slant(10,0.13f,0.21f,"walls at 10 degrees"); }},
        {"slant30",[&] { slant(30,0.07f,0.31f,"walls at 30 degrees"); }},
        {"slant45",[&] { slant(45,0.11f,0.05f,"walls at 45 degrees"); }},
        {"gable",[] { TestSlanted(scene::Turned(20,14,0,0.13f,0.21f),2,4,scene::Generated(),"a gable roof"); }},
        {"outlines1",[] { TestOutlines(1,9); }},
        {"outlines2",[] { TestOutlines(2,9); }},
        {"tall",[] { TestTall(); }},
        {"hits30",[] { TestHits(60,40,8,12,4,1); }},
        {"hits46",[] { TestHits(92,60,10,12,4,2); }},
        {"hits80",[] { TestHits(92,92,16,12,4,3); }},
        {"many2",[] { TestHits(92,92,16,60,4,2,64*1024); }},
        {"many26",[] { TestHits(92,92,16,60,4,26,64*1024); }},
        {"many39",[] { TestHits(92,92,16,60,4,39,64*1024); }},
        {"pixels",[] { TestPixels(); }},
        {"battered",[] { TestBattered(); }},
        {"blast",[] { TestHits(92,92,16,1,12,4);TestTime(); }}};
    D3D_FEATURE_LEVEL level{};
    if(FAILED(D3D11CreateDevice(nullptr,hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&g_device,&level,&g_context)) ||
       level<D3D_FEATURE_LEVEL_11_0){std::printf("voxel_surface: no device\n");return 1;}      // WARP is part of Windows: its lack is a failure
    const auto t0=std::chrono::steady_clock::now();
    if(!Surface::InitDevice(g_device.Get())){std::printf("voxel_surface: %s\n",Surface::Failure());return 1;}
    std::printf("shaders made in %.1f ms\n",std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count());
    int ran=0;
    for(const auto& p:parts)if(part.empty() || part==p.first){++ran;p.second();}
    // Any other seed of the outlines, by hand: outlines<seed>.
    if(!ran && part.rfind("outlines",0)==0 && part.size()>8){++ran;TestOutlines(static_cast<std::uint32_t>(std::atoi(part.c_str()+8)),9);}
    // And of the hits: hits:<seed>.
    if(!ran && part.rfind("hits:",0)==0){++ran;TestHits(92,92,16,60,4,static_cast<std::uint32_t>(std::atoi(part.c_str()+5)),64*1024);}
    if(!ran){std::printf("voxel_surface: no part %s\n",part.c_str());return 2;}
    for(std::uint64_t i=0;i<=static_cast<std::uint64_t>(kRetireFrames);++i)Surface::Retire(1000000+i);
    g_context->ClearState();
    std::printf("voxel_surface: %d parts, %d failed\n",ran,failures);
    return failures ? 1 : 0;
}
