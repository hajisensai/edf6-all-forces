// A building made by hand, for the voxel surface's test and its picture tool (tests/voxel_surface_test.cpp,
// tools/voxel_surface_shot.cpp): the cells, a stock model round them as building_gen.py makes one (a quad a wall, a tile
// a bay and a storey), and holes. Not the game's rules (voxel_carve.cpp, voxel_source.cpp): only shapes to draw.
#pragma once
#include "voxel_shaders.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace crew::voxel::scene {

constexpr int kStoreyCells=6;

struct Building {
    Grid grid;
    std::vector<StockMesh> meshes;      // 0 the walls, 1 the roof (and the underside)
    float low[3]{},high[3]{};           // the model's box, m
};

inline std::uint16_t Half(float v) {
    std::uint32_t b;std::memcpy(&b,&v,4);
    const std::uint32_t sign=(b>>16)&0x8000u;
    const int e=static_cast<int>((b>>23)&255u)-127+15;
    if(e<=0)return static_cast<std::uint16_t>(sign);
    const std::uint32_t m=(b&0x7FFFFFu)+0x1000u;
    return static_cast<std::uint16_t>(sign|((static_cast<std::uint32_t>(e)<<10)+(m>>13)));
}

// The generated buildings' layout (map_build.VERTEX): 64 bytes.
inline VertexLayout Generated() {
    VertexLayout l;
    l.stride=64;l.binormal=0;l.tangent=8;l.normal=16;l.position=24;l.uv=36;l.weight=44;
    l.binormalFormat=l.tangentFormat=l.normalFormat=7;l.positionFormat=4;l.uvFormat=12;l.weightFormat=1;
    return l;
}
// A stock city building's: half positions, three sets of coordinates, 76 bytes.
inline VertexLayout City() {
    VertexLayout l;
    l.stride=76;l.binormal=0;l.uv1=8;l.tangent=16;l.normal=24;l.position=32;l.uv=40;l.uv2=48;l.weight=56;
    l.binormalFormat=l.tangentFormat=l.normalFormat=l.positionFormat=7;l.uvFormat=l.uv1Format=l.uv2Format=12;l.weightFormat=1;
    return l;
}

inline void Quad(StockMesh& m,const float (&p)[4][3],const float (&n)[3],const float (&t)[3],const float (&uv)[4][2]) {
    const auto base=static_cast<std::uint32_t>(m.vertices.size()/static_cast<std::size_t>(m.layout.stride));
    const VertexLayout& l=m.layout;
    const float b[3]={n[1]*t[2]-n[2]*t[1],n[2]*t[0]-n[0]*t[2],n[0]*t[1]-n[1]*t[0]};
    for(int i=0;i<4;++i) {
        std::vector<unsigned char> v(static_cast<std::size_t>(l.stride));
        const auto put=[&](std::int32_t at,int format,const float* f,int count) {
            if(at<0)return;
            for(int k=0;k<4;++k) {
                const float x=k<count ? f[k] : 1.0f;
                if(format==7){const std::uint16_t h=Half(x);std::memcpy(&v[static_cast<std::size_t>(at+k*2)],&h,2);}
                else if((format==4 && k<3) || (format==12 && k<2) || format==1)std::memcpy(&v[static_cast<std::size_t>(at+k*4)],&x,4);
            }
        };
        put(l.position,l.positionFormat,p[i],3);put(l.normal,l.normalFormat,n,3);put(l.tangent,l.tangentFormat,t,3);
        put(l.binormal,l.binormalFormat,b,3);put(l.uv,l.uvFormat,uv[i],2);
        const float second[2]={uv[i][0]*0.25f,uv[i][1]*0.5f},third[2]={uv[i][1],uv[i][0]},one[4]={1,0,0,0};
        put(l.uv1,l.uv1Format,second,2);put(l.uv2,l.uv2Format,third,2);put(l.weight,l.weightFormat,one,4);
        m.vertices.insert(m.vertices.end(),v.begin(),v.end());
    }
    for(const std::uint32_t i:{0u,1u,2u,0u,2u,3u})m.indices.push_back(base+i);
}

// `wide` x `deep` cells of building (the margin comes on top), `storeys` high. `inset`: how far the model's walls lie inside
// the cells' outer faces, in cells (a wall is seldom on the cells' planes).
inline Building Make(int wide,int deep,int storeys,float inset,const VertexLayout& layout) {
    Building b;
    Grid& g=b.grid;
    const int high=storeys*kStoreyCells+1;
    g.size={wide+2*kMargin,high+1,deep+2*kMargin};
    g.cell={kUnit/2,137,kUnit/2};
    g.origin={-g.size.x*g.cell.x/2,0,-g.size.z*g.cell.z/2};
    g.cells.assign(CellCount(g.size),Empty(Void::outside));
    g.health.assign(g.cells.size(),0);
    g.version=1;
    for(int y=0;y<high;++y)for(int z=0;z<deep;++z)for(int x=0;x<wide;++x) {
        const bool edgeX=x==0 || x==wide-1,edgeZ=z==0 || z==deep-1,edge=edgeX || edgeZ,floor=y%kStoreyCells==0;
        // Columns every 12 cells, along the walls and inside.
        const auto onColumn=[](int v,int n) { return v%12<2 || v>=n-2; };
        const bool column=onColumn(x,wide) && onColumn(z,deep);
        const int core=wide/2;
        const bool wall=!edge && ((x==core && z>deep/3) || (z==deep/3 && x>core-10 && x<core+10));
        Cell c;
        if(column)c=Solid(Material::column,y==0,edge);
        else if(floor)c=Solid(Material::slab,y==0,edge);
        else if(edge)c=Solid(Material::masonry,false,true);
        else if(wall && !(y%kStoreyCells<5 && (z+x)%14<2))c=Solid(z==deep/3 ? Material::concrete : Material::masonry);
        else c=Empty(Void::inside);
        const std::size_t i=g.Index(x+kMargin,y,z+kMargin);
        if(y==high-1 && IsSolid(c))c=static_cast<Cell>(c|kShell);
        g.cells[i]=c;g.health[i]=IsSolid(c) ? kWhole : std::uint8_t{0};
    }
    const auto metres=[&](float cells,int axis) {
        const std::int32_t o=axis==0 ? g.origin.x : axis==1 ? g.origin.y : g.origin.z,s=axis==0 ? g.cell.x : axis==1 ? g.cell.y : g.cell.z;
        return (static_cast<float>(o)+cells*static_cast<float>(s))/static_cast<float>(kUnit);
    };
    b.low[0]=metres(kMargin+inset,0);b.high[0]=metres(static_cast<float>(kMargin+wide)-inset,0);
    b.low[1]=metres(0,1);b.high[1]=metres(static_cast<float>(high)-inset*0.5f,1);
    b.low[2]=metres(kMargin+inset,2);b.high[2]=metres(static_cast<float>(kMargin+deep)-inset,2);
    b.meshes.resize(2);
    for(int i=0;i<2;++i) {
        b.meshes[static_cast<std::size_t>(i)].mesh=static_cast<std::uint32_t>(i);
        b.meshes[static_cast<std::size_t>(i)].layout=layout;
        const float same[12]={1,0,0,0,1,0,0,0,1,0,0,0};
        std::memcpy(b.meshes[static_cast<std::size_t>(i)].toBuilding,same,sizeof(same));
    }
    const float* l=b.low;const float* h=b.high;
    const float storey=static_cast<float>(kStoreyCells*g.cell.y)/static_cast<float>(kUnit),rows=(h[1]-l[1])/storey;
    const auto side=[&](float x0,float z0,float x1,float z1) {
        const float run=std::sqrt((x1-x0)*(x1-x0)+(z1-z0)*(z1-z0)),t[3]={(x1-x0)/run,0,(z1-z0)/run},n[3]={-t[2],0,t[0]};
        const float bays=std::round(run/4);
        const float p[4][3]={{x0,l[1],z0},{x1,l[1],z1},{x1,h[1],z1},{x0,h[1],z0}},uv[4][2]={{0,rows},{bays,rows},{bays,0},{0,0}};
        Quad(b.meshes[0],p,n,t,uv);
    };
    side(l[0],h[2],h[0],h[2]);side(h[0],h[2],h[0],l[2]);side(h[0],l[2],l[0],l[2]);side(l[0],l[2],l[0],h[2]);
    const float up[3]={0,1,0},down[3]={0,-1,0},t[3]={1,0,0};
    const float u=(h[0]-l[0])/8,v=(h[2]-l[2])/8;
    const float top[4][3]={{l[0],h[1],h[2]},{h[0],h[1],h[2]},{h[0],h[1],l[2]},{l[0],h[1],l[2]}},uv[4][2]={{0,v},{u,v},{u,0},{0,0}};
    const float under[4][3]={{l[0],l[1],l[2]},{h[0],l[1],l[2]},{h[0],l[1],h[2]},{l[0],l[1],h[2]}};
    Quad(b.meshes[1],top,up,t,uv);
    Quad(b.meshes[1],under,down,t,uv);
    return b;
}

// A building of any outline and roof, its cells made as voxel_source.cpp makes them: solid where the cell's centre is within
// the outline and under the roof, a wall where one of the four sides is open. So a wall that runs across the lattice is a
// flight of steps in the cells and one plane in the model. `ring`: m, the first side's outside towards +z when it runs
// towards +x; convex or not. `rise`: a gable roof's, its ridge along x over z = 0 (the ring then a rectangle on the axes).
struct Point2 { float x,z; };
inline Building MakeOutline(const std::vector<Point2>& ring,int storeys,float rise,const VertexLayout& layout) {
    Building b;
    Grid& g=b.grid;
    float low[2]={ring[0].x,ring[0].z},high[2]={ring[0].x,ring[0].z};
    for(const Point2& p:ring){low[0]=(std::min)(low[0],p.x);high[0]=(std::max)(high[0],p.x);low[1]=(std::min)(low[1],p.z);high[1]=(std::max)(high[1],p.z);}
    g.cell={kUnit/2,137,kUnit/2};
    const float sy=static_cast<float>(g.cell.y)/kUnit,eaves=static_cast<float>(storeys*kStoreyCells+1)*sy,half=(high[1]-low[1])/2,middle=(high[1]+low[1])/2;
    const auto top=[&](float z) { return eaves+rise*(1-std::fabs(z-middle)/half); };
    const auto cells=[](float v) { return static_cast<int>(std::ceil(v*2))+1; };
    const int rows=static_cast<int>(std::ceil((eaves+rise)/sy))+1;
    g.size={cells(high[0]-low[0])+2*kMargin,rows,cells(high[1]-low[1])+2*kMargin};
    g.origin={static_cast<std::int32_t>(std::floor(low[0]*2))*kUnit/2-kMargin*g.cell.x,0,static_cast<std::int32_t>(std::floor(low[1]*2))*kUnit/2-kMargin*g.cell.z};
    g.cells.assign(CellCount(g.size),Empty(Void::outside));g.health.assign(g.cells.size(),0);g.version=1;
    const auto in=[&](int x,int y,int z) {
        if(y<0)return false;
        const float px=static_cast<float>(g.origin.x)/kUnit+(static_cast<float>(x)+0.5f)*0.5f,pz=static_cast<float>(g.origin.z)/kUnit+(static_cast<float>(z)+0.5f)*0.5f;
        bool inside=false;
        for(std::size_t i=0;i<ring.size();++i) {
            const Point2 p=ring[i],q=ring[(i+1)%ring.size()];
            if((p.z>pz)!=(q.z>pz) && px<p.x+(q.x-p.x)*(pz-p.z)/(q.z-p.z))inside=!inside;
        }
        if(!inside)return false;
        return (static_cast<float>(y)+0.5f)*sy<top(pz);
    };
    for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x) {
        if(!in(x,y,z))continue;
        const bool wall=!in(x-1,y,z) || !in(x+1,y,z) || !in(x,y,z-1) || !in(x,y,z+1),roof=!in(x,y+1,z);
        const bool column=x%12<2 && z%12<2 && y<storeys*kStoreyCells;
        Cell c=Empty(Void::inside);
        if(column)c=Solid(Material::column,y==0,wall || roof);
        else if(roof || (y%kStoreyCells==0 && y<=storeys*kStoreyCells))c=Solid(Material::slab,y==0,wall || roof);
        else if(wall)c=Solid(Material::masonry,false,true);
        const std::size_t i=g.Index(x,y,z);
        g.cells[i]=c;g.health[i]=IsSolid(c) ? kWhole : std::uint8_t{0};
    }
    b.low[0]=low[0];b.high[0]=high[0];b.low[1]=0;b.high[1]=eaves+rise;b.low[2]=low[1];b.high[2]=high[1];
    b.meshes.resize(2);
    for(std::uint32_t i=0;i<2;++i) {
        b.meshes[i].mesh=i;b.meshes[i].layout=layout;
        const float same[12]={1,0,0,0,1,0,0,0,1,0,0,0};
        std::memcpy(b.meshes[i].toBuilding,same,sizeof(same));
    }
    for(std::size_t i=0;i<ring.size();++i) {
        const Point2 p=ring[i],q=ring[(i+1)%ring.size()];
        const float run=std::sqrt((q.x-p.x)*(q.x-p.x)+(q.z-p.z)*(q.z-p.z)),t[3]={(q.x-p.x)/run,0,(q.z-p.z)/run},n[3]={-t[2],0,t[0]};
        const float at[4][3]={{p.x,0,p.z},{q.x,0,q.z},{q.x,eaves,q.z},{p.x,eaves,p.z}},uv[4][2]={{0,eaves/3},{run/4,eaves/3},{run/4,0},{0,0}};
        Quad(b.meshes[0],at,n,t,uv);
        if(rise>0 && std::fabs(t[0])<0.5f) {
            const float gable[4][3]={{p.x,eaves,p.z},{q.x,eaves,q.z},{p.x,eaves+rise,middle},{p.x,eaves+rise,middle}};
            const float w[4][2]={{0,0},{run/4,0},{run/8,-rise/3},{run/8,-rise/3}};
            Quad(b.meshes[0],gable,n,t,w);
        }
    }
    const float up[3]={0,1,0},down[3]={0,-1,0},t[3]={1,0,0};
    // The flat roof and the underside: ears cut off the ring one by one.
    std::vector<Point2> rest=ring;
    while(rest.size()>=3) {
        const std::size_t n=rest.size();
        const auto turn=[](Point2 p,Point2 q,Point2 r) { return (q.x-p.x)*(r.z-p.z)-(q.z-p.z)*(r.x-p.x); };
        std::size_t ear=0;
        for(std::size_t i=0;i<n;++i) {
            const Point2 p=rest[(i+n-1)%n],q=rest[i],r=rest[(i+1)%n];
            if(turn(p,q,r)>=0)continue;
            bool clear=true;
            for(std::size_t k=0;k<n;++k)if(k!=i && k!=(i+1)%n && k!=(i+n-1)%n)clear=clear && (turn(p,q,rest[k])>0 || turn(q,r,rest[k])>0 || turn(r,p,rest[k])>0);
            if(clear){ear=i;break;}
        }
        const Point2 c[4]={rest[(ear+n-1)%n],rest[ear],rest[(ear+1)%n],rest[(ear+1)%n]};
        float under[4][3],over[4][3],uv[4][2],uv2[4][2];
        for(int k=0;k<4;++k) {
            const Point2 r=c[k],f=c[k==0 ? 0 : k==1 ? 2 : 1];
            const float o[3]={r.x,eaves,r.z},u[3]={f.x,0,f.z};
            std::memcpy(over[k],o,12);std::memcpy(under[k],u,12);
            uv[k][0]=r.x/8;uv[k][1]=r.z/8;uv2[k][0]=f.x/8;uv2[k][1]=f.z/8;
        }
        if(rise<=0)Quad(b.meshes[1],over,up,t,uv);
        Quad(b.meshes[1],under,down,t,uv2);
        rest.erase(rest.begin()+static_cast<std::ptrdiff_t>(ear));
    }
    if(rise>0)for(const float side:{1.0f,-1.0f}) {
        const float z=side>0 ? high[1] : low[1],x0=side>0 ? low[0] : high[0],x1=side>0 ? high[0] : low[0],l=std::sqrt(half*half+rise*rise);
        const float at[4][3]={{x0,eaves,z},{x1,eaves,z},{x1,eaves+rise,middle},{x0,eaves+rise,middle}},n[3]={0,half/l,side*rise/l},way[3]={side,0,0};
        const float u=(high[0]-low[0])/8,v=l/8,uv[4][2]={{0,v},{u,v},{u,0},{0,0}};
        Quad(b.meshes[1],at,n,way,uv);
    }
    return b;
}
inline std::vector<Point2> Turned(std::vector<Point2> ring,float degrees,float x,float z) {
    const float a=degrees*3.14159265f/180,c=std::cos(a),s=std::sin(a);
    for(Point2& p:ring)p={p.x*c-p.z*s+x,p.x*s+p.z*c+z};
    return ring;
}
// A rectangle of `wide` x `deep` m turned by `degrees` about its middle, moved by (x, z) m: the lattice meets it anywhere.
inline std::vector<Point2> Turned(float wide,float deep,float degrees,float x=0,float z=0) {
    return Turned({{-wide/2,deep/2},{wide/2,deep/2},{wide/2,-deep/2},{-wide/2,-deep/2}},degrees,x,z);
}

// The chunks a change of `cells` (building cells low..high, high exclusive) shows in: itself and the six neighbours'.
inline void Touch(const Grid& g,Int3 low,Int3 high,Dirty* out) {
    const Int3 chunks=g.Chunks();
    const auto add=[&](std::vector<ChunkId>& to,int by) {
        for(ChunkId c=0;c<static_cast<ChunkId>(chunks.x*chunks.y*chunks.z);++c) {
            const Int3 at=ChunkAt(chunks,c);
            const int over[3][2]={{at.x*kChunk,low.x},{at.y*kChunk,low.y},{at.z*kChunk,low.z}};
            const int end[3]={high.x,high.y,high.z};
            int apart=0;bool in=true;
            for(int a=0;a<3;++a) {
                const int from=over[a][0],to2=from+kChunk;
                if(end[a]<=from){apart+=1;in=in && end[a]==from;}
                else if(over[a][1]>=to2){apart+=1;in=in && over[a][1]==to2;}
            }
            if((apart==0 || (by && apart==1 && in)) && std::find(to.begin(),to.end(),c)==to.end())to.push_back(c);
        }
        std::sort(to.begin(),to.end());
    };
    add(out->cells,0);add(out->faces,1);
}

// A hole: the cells within `radius` m of `centre` (m, the building's frame), its edge uneven, then what no longer reaches the
// ground.
inline void Hole(Grid& g,const float (&centre)[3],float radius,Dirty* dirty) {
    Int3 low=g.size,high{0,0,0};
    const auto gone=[&](int x,int y,int z) {
        const std::size_t i=g.Index(x,y,z);
        g.cells[i]=Empty(Void::carved);g.health[i]=0;
        low={(std::min)(low.x,x),(std::min)(low.y,y),(std::min)(low.z,z)};
        high={(std::max)(high.x,x+1),(std::max)(high.y,y+1),(std::max)(high.z,z+1)};
    };
    const float s[3]={g.cell.x/256.0f,g.cell.y/256.0f,g.cell.z/256.0f},o[3]={g.origin.x/256.0f,g.origin.y/256.0f,g.origin.z/256.0f};
    for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x) {
        if(!IsSolid(g.At(x,y,z)))continue;
        const float d[3]={o[0]+(x+0.5f)*s[0]-centre[0],o[1]+(y+0.5f)*s[1]-centre[1],o[2]+(z+0.5f)*s[2]-centre[2]};
        const std::uint32_t h=LatticeHash({x,y,z},7);
        // Slabs reach further into a hole than the infill does.
        const float tough=MaterialOf(g.At(x,y,z))==Material::slab ? 0.88f : MaterialOf(g.At(x,y,z))==Material::column ? 0.75f : 1.0f;
        if(std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2])<radius*tough+(static_cast<float>(h&255u)/255.0f-0.5f)*0.25f)gone(x,y,z);
    }
    std::vector<std::uint8_t> held(g.cells.size(),0);
    std::vector<Int3> queue;
    const auto reach=[&](int x,int y,int z) {
        if(!g.Inside(x,y,z) || !IsSolid(g.At(x,y,z)) || held[g.Index(x,y,z)])return;
        held[g.Index(x,y,z)]=1;queue.push_back({x,y,z});
    };
    for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x)reach(x,0,z);
    for(std::size_t i=0;i<queue.size();++i) {
        const Int3 c=queue[i];
        reach(c.x-1,c.y,c.z);reach(c.x+1,c.y,c.z);reach(c.x,c.y-1,c.z);reach(c.x,c.y+1,c.z);reach(c.x,c.y,c.z-1);reach(c.x,c.y,c.z+1);
    }
    for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x)
        if(IsSolid(g.At(x,y,z)) && !held[g.Index(x,y,z)])gone(x,y,z);
    ++g.version;
    if(high.x)Touch(g,low,high,dirty);
}

}  // namespace crew::voxel::scene
