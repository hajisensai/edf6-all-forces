// Voxel buildings: the compute shaders of the surface and what they share with the plan (voxel_surface_plan.cpp). The plan says
// which faces and pieces there are and how many quads each is; the shaders say where their points lie. Compiled when the
// plugin is built (tools/voxel_shader_compile.cpp), not when it runs: voxel_surface.cpp takes the bytecode.
//
// The surface near a hole. Points lie on the half lattice (the cells' corners, their edges' and faces' middles). One that
// touches a carved or a rubble cell moves:
//  - towards the mean of the break round it: a flight of cell-sized steps becomes a slope, a lone corner is worn down;
//  - by a hash of its place in the building's lattice: chunks, and the body and what it broke off from, agree on it;
//  - hardly at all across an intact face (a floor's edge is ragged, its top stays level);
//  - along the wall only, where it lies on the model's outside (SkinCorner): the shell's ragged edge and the broken
//    face's rim are the same points, worked out by the same function (Corner), down to the rounding of a mesh with half
//    positions (Rounded);
//  - never past the point next to it (a wall across the lattice brings some close together), nor off the ground.
// Corners move by at most kMostCorner of a cell (of half a metre, where that is larger), the middles between them by kMostMiddle more.
#pragma once
#include "voxel_surface.h"

namespace crew::voxel {

constexpr float kMostCorner=0.45f,kMiddleNoise=0.03f;    // cells; a middle's noise is per axis: 0.05 at most (concrete breaks in straight lengths)
constexpr float kMostOff=0.62f;                          // cells a moved point may lie from its place in the lattice
constexpr float kBarOut=0.62f;                           // cells a steel bar stands out of its cell, at most
constexpr std::uint32_t kFaceQuads=1,kTornFaceQuads=4,kBarQuads=6;
constexpr std::uint32_t kSurfaceSeed=0x5EED0C3Bu;

// The fracture material's atlas (pylib/voxel_fracture.py makes it; tests/test_voxel_fracture.py compares the numbers):
// kAtlasColumns x kAtlasRows tiles, each kTilePeriod m of a pattern that repeats, with kTileGutter m of it again all round.
constexpr int kAtlasColumns=4,kAtlasRows=2;
constexpr float kTilePeriod=2.0f,kTileGutter=1.0f/3.0f;
enum class Tile : int { concrete=0,slab=1,brick=2,steel=3,plaster=4,floor=5,panel=6,rubble=7 };

// A break in the sense above.
constexpr bool Torn(Cell c) noexcept {
    return IsSolid(c) ? MaterialOf(c)==Material::rubble : VoidOf(c)==Void::carved;
}
constexpr std::uint32_t LatticeHash(Int3 at,std::uint32_t salt) noexcept {
    std::uint32_t h=kSurfaceSeed^(static_cast<std::uint32_t>(at.x)*0x8DA6B343u)^(static_cast<std::uint32_t>(at.y)*0xD8163841u)^
                    (static_cast<std::uint32_t>(at.z)*0xCB1AB31Fu)^(salt*0x9E3779B9u);
    h^=h>>16;h*=0x7FEB352Du;h^=h>>15;h*=0x846CA68Bu;h^=h>>16;
    return h;
}
// Bars out of the broken face `dir` (axis << 1 | towards plus) of a cell; `at` its place in the building's lattice.
constexpr std::uint32_t Bars(Material m,int dir,Int3 at) noexcept {
    const bool upright=(dir>>1)==1;
    if(m!=Material::slab && m!=Material::column && m!=Material::concrete)return 0;
    const std::uint32_t h=LatticeHash(at,16u+static_cast<std::uint32_t>(dir));
    if(m==Material::slab)return upright ? 0u : h%3u;
    if(m==Material::column)return upright ? 1u+h%3u : (h%4u==0 ? 1u : 0u);
    return h%3u==0 ? 1u+((h>>8)&1u) : 0u;
}

// Macros from tools/voxel_shader_compile.cpp: SEED, APRON, CHUNK, MOSTCORNER, MIDDLENOISE, MOSTOFF, BAROUT, BARQUADS, COLUMNS, ROWS, PERIOD, GUTTER.
inline constexpr char kSurfaceShaders[]=R"HLSL(
struct Chunk {
    int3 chunk;uint first;
    int3 cell;uint count;
    int3 origin;uint vertex;
    uint fieldAt;uint3 unused;
};
// A stock mesh's object to the building and back; `half_`: its positions are half floats.
struct Mesh { float3 rows[4];float3 back[3];uint half_;uint2 unused; };
// at[i]: a vertex element's byte offset (-1: none) and format. 0 position, 1 normal, 2 tangent, 3 binormal, 4-6 uv 0-2, 7 colour, 8 weight.
cbuffer LayoutCb : register(b0) {
    int4 g_at[9];
    uint g_stride,g_groupFirst,g_skinMask,g_mesh;       // groupFirst: a Dispatch goes to 65535 groups
    int3 g_corners;uint g_unused;                       // the grid's size + 1
};
struct Piece { uint3 tri;uint face;float2 w[4];uint4 at; };
struct Skin { uint corner,xy,zn,second; };
StructuredBuffer<uint> Field : register(t0);
StructuredBuffer<Skin> Skins : register(t1);
StructuredBuffer<Piece> Pieces : register(t2);
ByteAddressBuffer Stock : register(t3);
StructuredBuffer<Chunk> Chunks : register(t4);
StructuredBuffer<uint2> Groups : register(t5);      // chunk, its first record
struct Face { uint what,quad;uint at[6]; };         // at: four points, a half word a number
StructuredBuffer<Face> Faces : register(t6);
StructuredBuffer<Mesh> Meshes : register(t7);
RWByteAddressBuffer Out : register(u0);
RWByteAddressBuffer Stray : register(u1);           // the farthest a vertex came from the cells it is of, mm

static Chunk g;
static const uint kRubble=6;

float3 CellMetres() { return float3(g.cell)/256.0; }
int3 FloorDiv(int3 a,int3 b) { return a>=0 ? int3(uint3(abs(a))/uint3(b)) : -int3((uint3(abs(a))+uint3(b)-1u)/uint3(b)); }
// The first cell of the chunk in the building's lattice: a body that broke off keeps it.
int3 Lattice() { return FloorDiv(g.origin,g.cell)+g.chunk*CHUNK; }
// A corner's place in the building, the same float whichever chunk asks.
float3 Place(int3 corner) { return float3(g.origin+(corner+g.chunk*CHUNK)*g.cell)/256.0; }
uint Mix(int3 at,uint salt) {
    uint h=SEED^(uint(at.x)*0x8DA6B343u)^(uint(at.y)*0xD8163841u)^(uint(at.z)*0xCB1AB31Fu)^(salt*0x9E3779B9u);
    h^=h>>16;h*=0x7FEB352Du;h^=h>>15;h*=0x846CA68Bu;h^=h>>16;
    return h;
}
float Signed(uint h) { return float(h&0xffffu)/32767.5-1.0; }
float3 Noise(int3 at,uint salt) {
    uint a=Mix(at,salt),b=Mix(at,salt+1);
    return float3(Signed(a),Signed(a>>16),Signed(b));
}
// c: -1 .. CHUNK, from the chunk's corner.
uint CellAt(int3 c) {
    int3 a=c+1;
    uint i=uint((a.y*APRON+a.z)*APRON+a.x);
    return (Field[g.fieldAt+(i>>2)]>>((i&3u)*8u))&0xffu;
}
bool IsSolid(uint c) { return (c&15u)!=0; }
bool IsTorn(uint c) { return IsSolid(c) ? (c&15u)==kRubble : ((c>>4)&3u)==2u; }

// A vertex at `at` is of the cells from `low` on, `many` of them: how far off it is (no number: as far as can be told).
void Hold(float3 at,int3 low,int3 many) {
    float3 a=Place(low),b=Place(low+many);
    float off=length(max(max(a-at,at-b),0));
    uint o;
    Stray.InterlockedMax(0,off<1e6 ? uint(off*1000) : 1000000000u,o);
}
float3 Unpack(uint v) {
    int2 e=int2(int(v<<24)>>24,int(v<<16)>>24);
    float2 f=float2(e)/127.0;
    float3 n=float3(f,1.0-abs(f.x)-abs(f.y));
    if(n.z<0)n.xy=(1.0-abs(n.yx))*float2(n.x>=0 ? 1.0 : -1.0,n.y>=0 ? 1.0 : -1.0);
    return normalize(n);
}
int3 Step(uint dir) { return ((dir&1u) ? 1 : -1)*int3((dir>>1)==0 ? 1 : 0,(dir>>1)==1 ? 1 : 0,(dir>>1)==2 ? 1 : 0); }
int3 AxisU(uint dir) { return (dir>>1)==0 ? int3(0,0,1) : int3(1,0,0); }
int3 AxisV(uint dir) { return (dir>>1)==1 ? int3(0,0,1) : int3(0,1,0); }
int3 CellOf(uint what) { return int3(what&15u,(what>>8)&15u,(what>>4)&15u); }

struct SkinAt { bool found;float3 to;float3 n1,n2;uint walls;uint mesh; };      // to: m; mesh: number + 1 of one with half positions
SkinAt FindSkin(int3 corner) {
    SkinAt s;s.found=false;s.to=0;s.n1=0;s.n2=0;s.walls=0;s.mesh=0;
    int3 c=corner+g.chunk*CHUNK;
    if(g_skinMask==0 || any(c<0) || any(c>=g_corners))return s;
    uint key=uint(c.x+g_corners.x*(c.z+g_corners.z*c.y));
    uint i=(key*0x9E3779B1u)>>7;
    [loop] for(uint k=0;k<64;++k,++i) {
        Skin e=Skins[i&g_skinMask];
        if(e.corner==key) {
            s.found=true;
            s.to=float3(int(e.xy<<16)>>16,int(e.xy)>>16,int(e.zn<<16)>>16)/4096.0*CellMetres();
            s.walls=(e.second>>16)&3u;
            s.n1=Unpack(e.zn>>16);
            if(s.walls>1)s.n2=Unpack(e.second);
            if((e.second>>18)&1u)s.mesh=(e.second>>24)+1;
            break;
        }
        if(e.corner==0xffffffffu)break;
    }
    return s;
}
float3 AlongWalls(float3 v,SkinAt s) {
    if(s.walls>2)return 0;
    v-=s.n1*dot(v,s.n1);
    if(s.walls>1) {
        float3 edge=cross(s.n1,s.n2);
        v=edge*(dot(v,edge)/max(dot(edge,edge),1e-8));
    }
    return v;
}
// What lies round a point of the half lattice (h: from the chunk's corner, 0 .. 2 CHUNK).
// solid: which of the eight cells are; onWall: `level` for a point the model's walls hold already.
struct Round { float3 way;float share;float3 level,onWall;bool torn;uint solid; };
// By axis: a whole cell with an open one next to it. A break near a level face hardly moves it off its plane. Not by what is
// outside for a point on the model: a wall across the lattice has outside cells on two axes, and its break would keep the
// cells' steps; its plane is kept by AlongWalls.
uint3 Pairs(uint whole,uint open) {
    return uint3((((whole>>1)&open)|((open>>1)&whole))&0x55u,(((whole>>2)&open)|((open>>2)&whole))&0x33u,
                 (((whole>>4)&open)|((open>>4)&whole))&0x0fu);
}
Round Survey(int3 h) {
    Round r;
    float3 way=0,bare=0,ground=0;float n=0,m=0,clear=0;
    bool heap=false;
    uint whole=0,open=0,room=0;     // of the eight cells round it, those no break has touched; room: of the open ones the inside's
    r.torn=false;r.solid=0;
    int3 odd=h&1,low=(h>>1)-1+odd;
    [unroll] for(uint i=0;i<8;++i) {
        int3 off=int3(i&1u,(i>>1)&1u,i>>2);
        int3 c=low+off*(1-odd);
        uint v=CellAt(c);
        float3 dir=float3((off*2-1)*(1-odd));
        bool solid=IsSolid(v),torn=IsTorn(v);
        if(solid){way+=dir;n+=1;r.solid|=1u<<i;}
        else if(torn){way-=dir;m+=1;}
        else if(c.y+g.chunk.y*CHUNK<0)ground+=dir;
        else {bare+=dir;clear+=1;}
        if(solid && torn)heap=true;
        if(torn)r.torn=true;
        else if(solid)whole|=1u<<i;
        else {open|=1u<<i;if(((v>>4)&3u)!=0)room|=1u<<i;}
    }
    // A heap is worn down towards any open cell, not only where something broke; the ground it lies on is no open cell.
    if(heap){way+=ground-bare;m+=clear;}
    r.level=Pairs(whole,open)!=0 ? 0.15 : 1.0;
    r.onWall=Pairs(whole,room)!=0 ? 0.15 : 1.0;
    float l=length(way);
    r.way=way/max(l,1.0);
    r.share=n+m>0 ? (m-n)/(n+m) : 0;
    return r;
}
// Cells from a point `off` its place in the lattice to the nearest of the solid cells round that place.
float Gap(int3 h,uint solid,float3 off) {
    float least=length(off);
    float3 odd=float3(h&1);
    [unroll] for(uint i=0;i<8;++i)if((solid>>i)&1u) {
        float3 middle=(float3(int3(i&1u,(i>>1)&1u,i>>2)*2-1)*0.5)*(1-odd);
        least=min(least,length(max(abs(off-middle)-0.5,0)));
    }
    return least;
}
// A break is as rough in a building of large cells as in one of half metres: its matter is met by whole cells.
float Rough() { float3 size=CellMetres();return min(1,0.5/max(size.x,max(size.y,size.z))); }
// How much of a point's `move` stays: none past MOSTOFF cells (of half a metre, where they are larger) from what it belongs to.
float Kept(int3 h,uint solid,float3 off,float3 move) {
    float3 o=off/CellMetres(),d=move/CellMetres();
    float most=max(Gap(h,solid,o),MOSTOFF*Rough())+1e-4,kept=0;
    [unroll] for(int k=1;k<=4;++k)if(kept==(k-1)*0.25 && Gap(h,solid,o+d*(k*0.25))<=most)kept=k*0.25;
    return kept;
}
// at: metres in the building's frame, `move` in it. room: the least way to a point beside it, cells, at most one.
struct Node { precise float3 at;float3 move,out_;SkinAt skin;float room;bool torn; };
// `wall`: as the wall has it, on the model whether broken near or not. An inside face no break is near stays on the lattice.
Node Corner(int3 c,bool wall) {
    Node p;
    float3 size=CellMetres();
    p.skin=FindSkin(c);
    Round r=Survey(c*2);
    p.torn=r.torn;p.out_=-r.way;p.room=1;
    float3 d=0;
    [branch] if(r.torn) {
        float most=MOSTCORNER*Rough();
        // Wall projection removes one noise component. Preserve the chipped
        // edge in the tangent plane, still bounded by MOSTCORNER and Kept.
        float amplitude=p.skin.found ? 0.28 : 0.24;
        d=(r.way*(0.7*r.share)+Noise(c+Lattice(),1)*amplitude)*(p.skin.found ? r.onWall : r.level);
        float l=length(d);
        d*=most/max(l,most);
        if(c.y+g.chunk.y*CHUNK==0)d.y=0;            // it stands on the ground
        d*=size;
        if(p.skin.found)d=AlongWalls(d,p.skin);
        [loop] for(uint a=0;a<6;++a) {
            int3 to=Step(a);
            SkinAt beside=FindSkin(c+to);
            if(!beside.found)continue;
            if(p.skin.found) {
                // Half the way to the next point on the model: neither gets past the other.
                float3 e=float3(to)*size+beside.to-p.skin.to;
                float way=length(e);
                p.room=min(p.room,length(e/size));
                if(way<1e-4)d=0;
                else {e/=way;d-=e*max(dot(d,e)-most*way,0);}
            } else {
                // Never through the wall it backs: the model may run deep inside the outermost cells.
                float3 e=float3(to);
                float way=max(1+dot(beside.to/size,e),0);
                p.room=min(p.room,way);
                d-=e*max(dot(d,e)-most*way*dot(size,abs(e)),0);
            }
        }
        if(p.skin.found) {
            // A sharp corner of the model, further out than that from the cells left behind it: broken, it is drawn in.
            float3 in_=p.skin.to*(MOSTOFF*Rough()/max(Gap(c*2,r.solid,p.skin.to/size),MOSTOFF*Rough())-1);
            d=in_+d*Kept(c*2,r.solid,p.skin.to+in_,d);
        }
    }
    float3 on=p.skin.found && (wall || r.torn) ? p.skin.to : float3(0,0,0);
    p.move=d;
    p.at=Place(c)+on+d;
    if(!wall && !r.torn)p.skin.mesh=0;
    return p;
}
// The middle of an edge or a face, h, between corners whose mean is `mean`.
Node Middle(int3 h,Node mean) {
    Round r=Survey(h);
    if(r.torn) {
        float3 d=Noise(h+Lattice()*2,3)*MIDDLENOISE*(mean.skin.found ? r.onWall : r.level)*CellMetres()*mean.room;
        if(h.y+2*g.chunk.y*CHUNK==0)d.y=0;
        if(mean.skin.found)d=AlongWalls(d,mean.skin);
        d*=Kept(h,r.solid,mean.at-(Place(h>>1)+float3(h&1)*0.5*CellMetres()),d);
        mean.move+=d;mean.at=mean.at+d;
    }
    mean.torn=r.torn;
    mean.out_=-r.way;
    return mean;
}
Node Mean(Node a,Node b) {
    Node m=a;
    m.at=(a.at+b.at)*0.5;m.move=(a.move+b.move)*0.5;m.out_=a.out_+b.out_;
    if(b.skin.walls<a.skin.walls)m.skin=b.skin;
    m.skin.found=a.skin.found && b.skin.found;
    m.skin.mesh=min(a.skin.mesh,b.skin.mesh);
    float3 e=(a.at-a.move-b.at+b.move)/CellMetres();
    m.room=min(min(a.room,b.room),max(length(e),all(a.at==b.at) ? 1 : 0));
    m.torn=a.torn || b.torn;
    return m;
}
// The nine points of a face, u fastest. The corners first; an edge's middle between its two, the face's between all.
static Node g_nine[9];
void Nine(int3 c,uint dir,bool wall) {
    int3 base=c+max(Step(dir),0),u=AxisU(dir),v=AxisV(dir);
    static const uint kOrder[9]={0,2,6,8,1,3,4,5,7};
    static const uint4 kBetween[9]={uint4(0,0,0,0),uint4(0,0,0,0),uint4(0,0,0,0),uint4(0,0,0,0),
                                    uint4(0,2,0,2),uint4(0,6,0,6),uint4(0,2,6,8),uint4(2,8,2,8),uint4(6,8,6,8)};
    [loop] for(uint i=0;i<9;++i) {
        uint k=kOrder[i];
        Node q;
        if(i<4)q=Corner(base+u*int(i&1u)+v*int(i>>1),wall);
        else {
            uint4 b=kBetween[i];
            q=Middle(base*2+u*int(k%3)+v*int(k/3),Mean(Mean(g_nine[b.x],g_nine[b.y]),Mean(g_nine[b.z],g_nine[b.w])));
        }
        g_nine[k]=q;
    }
}

bool OnRim(Node p) { return p.torn && p.skin.found; }

// ---- Writing a vertex ----
uint Halves(float2 v) { uint2 h=f32tof16(v);return h.x|(h.y<<16); }
void Put(uint at,uint format,float4 v) {
    if(format==7)Out.Store2(at,uint2(Halves(v.xy),Halves(v.zw)));
    else if(format==4)Out.Store3(at,asuint(v.xyz));
    else if(format==12)Out.Store2(at,asuint(v.xy));
    else if(format==1)Out.Store4(at,asuint(v));
    else if(format==21) {
        uint4 b=uint4(saturate(v)*255.0+0.5);
        Out.Store(at,b.x|(b.y<<8)|(b.z<<16)|(b.w<<24));
    }
}
void Element(uint vertex,uint element,float4 v) {
    int4 e=g_at[element];
    if(e.x>=0)Put(vertex*g_stride+uint(e.x),uint(e.y),v);
}
float3 Along(Mesh m,float3 v) { return v.x*m.back[0]+v.y*m.back[1]+v.z*m.back[2]; }
float3 ToObject(Mesh m,precise float3 at) { precise float3 p=Along(m,at-m.rows[3]);return p; }
float3 ToBuilding(Mesh m,float3 p) { return p.x*m.rows[0]+p.y*m.rows[1]+p.z*m.rows[2]+m.rows[3]; }
// A point shared with a mesh of half positions, where that mesh has it.
float3 Rounded(Node p) {
    if(p.skin.mesh==0 || !p.skin.found)return p.at;
    Mesh m=Meshes[p.skin.mesh-1];
    return ToBuilding(m,f16tof32(f32tof16(ToObject(m,p.at))));
}
)HLSL"
R"HLSL(
// ---- The shell: pieces of the stock's own triangles ----
float4 Fetch(uint vertex,uint element) {
    int4 e=g_at[element];
    uint at=vertex*g_stride+uint(max(e.x,0)),f=uint(e.y);
    if(f==1)return asfloat(Stock.Load4(at));
    if(f==4)return float4(asfloat(Stock.Load3(at)),1);
    if(f==12)return float4(asfloat(Stock.Load2(at)),0,0);
    if(f==7) {
        uint2 w=Stock.Load2(at);
        return float4(f16tof32(w.x),f16tof32(w.x>>16),f16tof32(w.y),f16tof32(w.y>>16));
    }
    uint b=Stock.Load(at);
    return float4(b&255u,(b>>8)&255u,(b>>16)&255u,b>>24)/255.0;
}
[numthreads(16,1,1)] void CsShell(uint3 group : SV_GroupID,uint thread : SV_GroupIndex) {
    uint2 part=Groups[g_groupFirst+group.x];
    uint number=part.y+thread,i,e;
    g=Chunks[part.x];
    if(number>=g.count)return;
    Piece piece=Pieces[g.first+number];
    Mesh mesh=Meshes[g_mesh];
    float3 local[3],p[3];
    [unroll] for(i=0;i<3;++i){local[i]=Fetch(piece.tri[i],0).xyz;p[i]=ToBuilding(mesh,local[i]);}
    bool moves=((piece.face>>15)&1u)!=0;
    if(moves)Nine(CellOf(piece.face),(piece.face>>12)&7u,true);
    float3 e1=p[1]-p[0],e2=p[2]-p[0];
    float d11=dot(e1,e1),d12=dot(e1,e2),d22=dot(e2,e2),area=d11*d22-d12*d12;
    [loop] for(uint v=0;v<4;++v) {
        uint vertex=g.vertex+number*4+v;
        float3 at=float3(piece.w[v],1-piece.w[v].x-piece.w[v].y),on=at;
        float3 place=local[0]*at.x+local[1]*at.y+local[2]*at.z;
        if(moves) {
            // Between the points of its quarter, folded along u = v: at a point it is the point.
            float2 f=float2(piece.at[v]&0xffffu,piece.at[v]>>16)/65535.0*2;
            uint2 sub=min(uint2(f),1);
            f-=float2(sub);
            uint k=sub.x+sub.y*3,side=f.x>=f.y ? k+1 : k+3;
            Node a=g_nine[k],b=g_nine[side],c=g_nine[k+4];
            float far_=min(f.x,f.y),one=max(f.x,f.y)-far_;
            precise float3 to=a.at;
            if(far_>0.9999)to=c.at;
            else if(one>0.9999)to=b.at;
            else if(max(far_,one)>1e-4)to=a.at+(b.at-a.at)*one+(c.at-a.at)*far_;
            place=ToObject(mesh,to);
            Hold(ToBuilding(mesh,place),CellOf(piece.face),int3(1,1,1));
            // The picture stays where it was: the coordinates of the place moved to, read off the triangle's plane.
            float3 move=a.move+(b.move-a.move)*one+(c.move-a.move)*far_;
            if(area>1e-10) {
                float m1=dot(move,e1),m2=dot(move,e2);
                float b1=(d22*m1-d12*m2)/area,b2=(d11*m2-d12*m1)/area;
                on=at+float3(-b1-b2,b1,b2);
            }
        }
        for(e=0;e<g_stride;e+=4)Out.Store(vertex*g_stride+e,Stock.Load(piece.tri.x*g_stride+e));
        Element(vertex,0,float4(place,1));
        [loop] for(e=1;e<8;++e) {
            if(g_at[e].x<0)continue;
            float3 by=e>=4 && e<7 ? on : at;
            float4 value=Fetch(piece.tri.x,e)*by.x+Fetch(piece.tri.y,e)*by.y+Fetch(piece.tri.z,e)*by.z;
            if(e<4)value=float4(value.xyz/max(length(value.xyz),1e-6),Fetch(piece.tri.x,e).w);
            Element(vertex,e,value);
        }
    }
}

// ---- The inside: the faces the plan lists ----
static const uint kGirder=7,kConcrete=4,kColumn=5,kSlab=3,kMasonry=2,kCurtain=1;
uint TileOf(uint material,bool broken,uint dir) {
    if(material==kRubble)return 7;
    if(!broken)return dir==3 ? 5 : 4;
    return material==kMasonry ? 2 : material==kSlab && (dir>>1)!=1 ? 1 : material==kCurtain ? 6 : material==kGirder ? 3 : 0;
}
// `local`: cells, from the corner of the cell at `lattice`. A whole number of cells to the pattern.
float2 TileUv(uint tile,uint dir,int3 lattice,float3 local) {
    int3 u=AxisU(dir),v=AxisV(dir);
    float2 cell=float2(dot(CellMetres(),float3(u)),dot(CellMetres(),float3(v)));
    int2 n=max(int2(round(PERIOD/cell)),1);
    int2 at=int2(dot(lattice,u),dot(lattice,v));
    at-=FloorDiv(int3(at,0),int3(n,1)).xy*n;
    float2 p=(float2(at)+float2(dot(local,float3(u)),dot(local,float3(v))))*PERIOD/float2(n);
    if((dir>>1)!=1)p.y=PERIOD-p.y;
    p=clamp(p,0.01-GUTTER,PERIOD+GUTTER-0.01);
    return ((p+GUTTER)/(PERIOD+2*GUTTER)+float2(tile%COLUMNS,tile/COLUMNS))/float2(COLUMNS,ROWS);
}
// The tangent runs along the picture (dP/du), the binormal down it (dP/dv), as the stock models' do.
void Vertex(uint vertex,float3 at,float3 n,float3 along,float3 down,float2 uv) {
    along-=n*dot(along,n);down-=n*dot(down,n);
    for(uint b=0;b<g_stride;b+=4)Out.Store(vertex*g_stride+b,0u);       // a page may have been another's
    [loop] for(uint e=0;e<9;++e) {
        float4 value=float4(1,1,1,1);
        if(e==0)value.xyz=at;
        else if(e==1)value.xyz=n;
        else if(e==2)value.xyz=along/max(length(along),1e-5);
        else if(e==3)value.xyz=down/max(length(down),1e-5);
        else if(e<7)value=float4(uv,0,0);
        else if(e==8)value=float4(1,0,0,0);
        Element(vertex,e,value);
    }
}
float3 Facet(float3 a,float3 b,float3 c,float3 none) {
    float3 n=cross(b-a,c-a);
    float l=length(n);
    return l>1e-7 ? n/l : none;
}

// A form's point, 1/256 m from the chunk's corner. It goes where the corners of its cell go, by how near it is to each as they lie before they
// move: on the model's wall it is the wall's rim.
static float3 g_rest[8],g_move[8],g_soft[8];
void Frame(int3 c) {
    [loop] for(uint i=0;i<8;++i) {
        Node n=Corner(c+int3(i&1u,(i>>1)&1u,i>>2),false);
        g_rest[i]=n.at-n.move;g_move[i]=n.move;g_soft[i]=n.out_;
    }
}
int3 PointOf(Face f,uint i) {
    int v[3];
    [unroll] for(uint k=0;k<3;++k){uint n=i*3+k,w=f.at[n>>1];v[k]=(n&1u) ? int(w)>>16 : int(w<<16)>>16;}
    return int3(v[0],v[1],v[2]);
}
float3 PlaceOf(int3 at) { return float3(g.origin+g.chunk*CHUNK*g.cell+at)/256.0; }
float3 Moved(float3 at,out float3 soft) {
    float3 low=float3((g_rest[0].x+g_rest[2].x+g_rest[4].x+g_rest[6].x)/4,(g_rest[0].y+g_rest[1].y+g_rest[4].y+g_rest[5].y)/4,(g_rest[0].z+g_rest[1].z+g_rest[2].z+g_rest[3].z)/4);
    float3 high=float3((g_rest[1].x+g_rest[3].x+g_rest[5].x+g_rest[7].x)/4,(g_rest[2].y+g_rest[3].y+g_rest[6].y+g_rest[7].y)/4,(g_rest[4].z+g_rest[5].z+g_rest[6].z+g_rest[7].z)/4);
    float3 t=saturate((at-low)/max(high-low,0.01)),move=0;
    soft=0;
    [unroll] for(uint i=0;i<8;++i) {
        float w=((i&1u) ? t.x : 1-t.x)*(((i>>1)&1u) ? t.y : 1-t.y)*((i>>2) ? t.z : 1-t.z);
        move+=g_move[i]*w;soft+=g_soft[i]*w;
    }
    return at+move;
}

[numthreads(8,1,1)] void CsInside(uint3 group : SV_GroupID,uint thread : SV_GroupIndex) {
    uint2 part=Groups[g_groupFirst+group.x];
    uint number=part.y+thread,i;
    g=Chunks[part.x];
    if(number>=g.count)return;
    Face record=Faces[g.first+number];
    uint what=record.what,dir=(what>>12)&7u,bars=(what>>25)&3u;
    bool broken=((what>>15)&1u)!=0,torn=((what>>16)&1u)!=0,formed=((what>>27)&1u)!=0;
    int3 c=CellOf(what),step=Step(dir),u=AxisU(dir),v=AxisV(dir),lattice=c+Lattice(),base=c+max(step,0);
    int2 many=int2((what>>17)&15u,(what>>21)&15u)+1;
    float3 size=CellMetres(),out_=float3(step),corner=Place(c);
    // (u, v, out) right-handed or not: the side a triangle is seen from.
    bool turned=((dir&1u)==1u)!=((dir>>1)==2u);
    float3 place9[9];               // the face's 3 x 3 points
    [unroll] for(i=0;i<9;++i)place9[i]=0;
    float3 four[4],soft4[4];        // a form's points
    [unroll] for(i=0;i<4;++i){four[i]=0;soft4[i]=0;}
    if(formed) {
        if(torn)Frame(c);
        [loop] for(i=0;i<4;++i) {
            four[i]=PlaceOf(PointOf(record,i));
            if(torn)four[i]=Moved(four[i],soft4[i]);
        }
        place9[0]=four[0];place9[2]=four[1];place9[8]=four[2];place9[6]=four[3];
    } else if(torn) {
        Nine(c,dir,false);
        [loop] for(i=0;i<9;++i)place9[i]=Rounded(g_nine[i]);
        // An edge of it is the hole's rim on the model's wall: it is a break through that wall, whatever cell it looks into
        // (where a wall runs across the lattice, the next step's room side).
        bool4 rim=bool4(OnRim(g_nine[0]),OnRim(g_nine[2]),OnRim(g_nine[6]),OnRim(g_nine[8]));
        if((rim.x && rim.y) || (rim.x && rim.z) || (rim.w && rim.y) || (rim.w && rim.z))broken=true;
    }
    uint tile=TileOf(CellAt(c)&15u,broken,dir);
    bool rough=broken || tile==7;       // a heap's faces slope every way, whatever they look into
    uint face=torn && !formed ? 4 : 1,all_=face+bars*BARQUADS;
    float3 handed=turned ? float3(v) : float3(u),other=turned ? float3(u) : float3(v);
    // Else and else, no `continue`: past an inner loop fxc drops the branch after one.
    [loop] for(uint s=0;s<all_;++s) {
        uint first=g.vertex+(record.quad+s)*4;
        if(s<face && formed) {
            uint4 at=uint4(0,1,2,3);
            if(dot(Facet(four[0],four[1],four[3],out_),Facet(four[1],four[2],four[3],out_))>dot(Facet(four[0],four[1],four[2],out_),Facet(four[0],four[2],four[3],out_)))at=at.yzwx;
            float3 t2=Facet(four[at.x],four[at.z],four[at.w],out_),t1=Facet(four[at.x],four[at.y],four[at.z],t2);
            t2=Facet(four[at.x],four[at.z],four[at.w],t1);
            float3 facet=t1+t2;
            float l=length(facet);
            facet=l>1e-4 ? facet/l : t1;
            uint look=dir;
            float3 to=abs(facet)*(1+0.3*abs(out_));
            uint axis=to.x>=to.y && to.x>=to.z ? 0 : to.y>=to.z ? 1 : 2;
            if(axis!=(dir>>1))look=axis<<1;
            [loop] for(i=0;i<4;++i) {
                float3 place=four[at[i]],n=facet;
                float r=length(soft4[at[i]]);
                if(rough && r>1e-4) {
                    float3 bent=normalize(facet+soft4[at[i]]/r*0.12);
                    if(min(dot(bent,t1),dot(bent,t2))>0.15)n=bent;
                }
                Hold(place,c,int3(1,1,1)+u*(many.x-1)+v*(many.y-1));
                Vertex(first+i,place,n,float3(AxisU(look)),float3(AxisV(look))*((look>>1)==1 ? 1.0 : -1.0),TileUv(tile,look,lattice,(place-corner)/size));
            }
        } else if(s<face && !torn) {
            // Level: a rectangle, half a millimetre over its neighbours' edges (they need not share its corners).
            [loop] for(i=0;i<4;++i) {
                uint k=turned ? (4-i)&3u : i;                    // (0,0) (1,0) (1,1) (0,1), or the other way round
                float2 f=float2(k==1 || k==2 ? 1 : 0,k>=2 ? 1 : 0);
                float2 at=f*float2(many)+(f*2-1)*0.001;
                float3 place=Place(base)+(float3(u)*at.x+float3(v)*at.y)*size;
                Hold(place,c,int3(1,1,1)+u*(many.x-1)+v*(many.y-1));
                Vertex(first+i,place,out_,float3(u),float3(v)*((dir>>1)==1 ? 1.0 : -1.0),TileUv(tile,dir,lattice,(place-corner)/size));
            }
        } else if(s<face) {
            uint k=(s&1u)+(s>>1)*3;
            uint4 at=turned ? uint4(k,k+3,k+4,k+1) : uint4(k,k+1,k+4,k+3);
            // The diagonal that folds it less.
            float3 a=place9[at.x],b=place9[at.y],d=place9[at.z],e=place9[at.w];
            if(dot(Facet(a,b,e,out_),Facet(b,d,e,out_))>dot(Facet(a,b,d,out_),Facet(a,d,e,out_)))at=at.yzwx;
            a=place9[at.x];b=place9[at.y];d=place9[at.z];e=place9[at.w];
            // Between its two triangles' normals: on the right side of both.
            float3 t2=Facet(a,d,e,out_),t1=Facet(a,b,d,t2);
            t2=Facet(a,d,e,t1);
            float3 facet=t1+t2;
            float l=length(facet);
            facet=l>1e-4 ? facet/l : t1;
            // The picture laid on from the side the face has turned to: along its own it would be drawn out long.
            uint look=dir;
            if(rough) {
                float3 to=abs(facet)*(1+0.3*abs(out_));
                uint axis=to.x>=to.y && to.x>=to.z ? 0 : to.y>=to.z ? 1 : 2;
                if(axis!=(dir>>1))look=axis<<1;
            }
            // By axis another part of the rubble's pattern: two sides that meet at an edge with the same would be mirror images.
            int3 from=lattice;
            if(tile==7)from+=(look>>1)==1 ? int3(1,0,1) : (look>>1)==2 ? int3(2,1,0) : int3(0,0,0);
            [loop] for(i=0;i<4;++i) {
                float3 n=facet,soft=g_nine[at[i]].out_;
                float r=length(soft);
                if(rough && r>1e-4) {
                    float3 bent=normalize(facet+soft/r*0.12);
                    if(min(dot(bent,t1),dot(bent,t2))>0.15)n=bent;
                }
                float3 place=place9[at[i]];
                Hold(place,c,int3(1,1,1));
                Vertex(first+i,place,n,float3(AxisU(look)),float3(AxisV(look))*((look>>1)==1 ? 1.0 : -1.0),TileUv(tile,look,from,(place-corner)/size));
            }
        } else {
            // Steel: a thin bent bar of two lengths, three sides each, from inside the cell out through the break.
            uint b=(s-face)/BARQUADS,which=(s-face)%BARQUADS,h=Mix(lattice,64+dir*4+b),side=which%3,seg=which/3;
            float across=0.2+0.6*(float(b)+float(h&255u)/255.0)/float(bars),up=((b^(h>>8))&1u) ? 0.3 : 0.7;
            // On the face as it is drawn, wherever that went; the end no further out than BAROUT from the box.
            float3 foot=(lerp(lerp(place9[0],place9[2],across),lerp(place9[6],place9[8],across),up)-corner)/size;
            float len=min(BAROUT*(0.45+0.55*float((h>>9)&255u)/255.0),max(BAROUT-dot(foot-float3(base-c),out_),0.1));
            float3 bend=float3(u)*(float((h>>17)&127u)/127.0-0.5)*0.08+float3(v)*(float(h>>24)/255.0-0.5)*0.08;
            float3 line_[3]={(foot-out_*0.3)*size,(foot+out_*len*0.45+bend*0.25)*size,(foot+out_*len+bend)*size};
            uint h2=Mix(lattice,96+dir);
            [loop] for(i=0;i<4;++i) {
                uint turn=side+((i==1 || i==2) ? 1 : 0),end=seg+(i>=2 ? 1 : 0);
                float angle=float(turn%3)*2.0943951;
                float3 n=handed*cos(angle)+other*sin(angle);
                // Anywhere in the steel's tile, the bar's length along it.
                float2 uv=float2(0.15+0.6*float(h2&255u)/255.0+float(turn)*0.02,0.15+0.4*float((h2>>8)&255u)/255.0+float(end)*0.12);
                uv=(uv+float2(3%COLUMNS,3/COLUMNS))/float2(COLUMNS,ROWS);
                Hold(corner+line_[end],c,int3(1,1,1));
                Vertex(first+i,corner+line_[end]+n*0.009,n,other*cos(angle)-handed*sin(angle),out_,uv);
            }
        }
    }
}
)HLSL";

}  // namespace crew::voxel
