// Offline checks of src/terrain_destruct_logic.h: the DESTRUCT parser, no-dig / hardness, the crater (falloff, the
// 1 m cap, determinism, order), height field quantisation, the leaf rebuild (subdivision, sinking, normals).
#include "terrain_destruct_logic.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace terraindig;

static int g_fail=0;
#define CHECK(c) do{ if(!(c)){ std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++g_fail; } }while(0)

static bool Near(float a,float b,float e=1e-4f){ return std::fabs(a-b)<=e; }

// A DESTRUCT file as tools/make_destruct_data.py writes it: one piece "p" with two hardness rows, one instance,
// one leaf, one footprint box, dig rectangle [-100, 100]^2, ground gap lists for compounds of 2 and 3 instances.
// The header's hash written over the rest (every byte but its own: FileHash).
static void Rehash(std::vector<unsigned char>& f) { const std::uint64_t h=FileHash(f.data(),f.size());std::memcpy(&f[kHashAt],&h,8); }
static std::vector<unsigned char> MakeFile() {
    std::vector<unsigned char> f(kHeader,0);
    auto put=[&](const void* p,std::size_t n){ const auto* b=static_cast<const unsigned char*>(p); f.insert(f.end(),b,b+n); };
    auto pair=[&](std::size_t at,std::uint32_t count,std::uint32_t off){ std::memcpy(&f[at],&count,4); std::memcpy(&f[at+4],&off,4); };
    Piece c{};c.nameOff=0;c.firstLeaf=0;c.leafCount=1;c.hardFirst=0;c.hardCount=2;c.firstGap=0;
    Instance in{};in.piece=0;in.record=7;in.pos[0]=10.0f;
    Leaf l{};l.chunk=0;l.verts=3;
    Box b{};b.cx=50;b.cz=50;b.hx=5;b.hz=5;b.c=1;b.s=0;b.record=7;
    Hard h0{0,0,1},h1{1,2,1};
    const char names[]="p\0";
    const std::uint32_t oPiece=static_cast<std::uint32_t>(f.size());put(&c,sizeof c);
    const std::uint32_t oInst=static_cast<std::uint32_t>(f.size());put(&in,sizeof in);
    const std::uint32_t oLeaf=static_cast<std::uint32_t>(f.size());put(&l,sizeof l);
    const std::uint32_t oBox=static_cast<std::uint32_t>(f.size());put(&b,sizeof b);
    const std::uint32_t oHard=static_cast<std::uint32_t>(f.size());put(&h0,sizeof h0);put(&h1,sizeof h1);
    const std::uint32_t oStr=static_cast<std::uint32_t>(f.size());put(names,sizeof names);
    while(f.size()%4)f.push_back(0);
    const float g2[2]={0.05f,0.4f},g3[3]={0.0f,0.1f,INFINITY};
    std::vector<std::uint32_t> gw{2u,2u};
    for(float g:g2){std::uint32_t w;std::memcpy(&w,&g,4);gw.push_back(w);}
    gw.push_back(3u);
    for(float g:g3){std::uint32_t w;std::memcpy(&w,&g,4);gw.push_back(w);}
    const std::uint32_t oGap=static_cast<std::uint32_t>(f.size());put(gw.data(),gw.size()*4);
    std::memcpy(&f[0],kMagic,4);
    std::uint32_t v=kVersion;std::memcpy(&f[4],&v,4);
    const float dig[4]={-100,-100,100,100};std::memcpy(&f[0x18],dig,16);
    pair(0x28,1,oPiece);pair(0x30,1,oInst);pair(0x38,1,oLeaf);pair(0x40,1,oBox);pair(0x48,2,oHard);
    pair(0x50,static_cast<std::uint32_t>(sizeof names),oStr);pair(0x58,static_cast<std::uint32_t>(gw.size()),oGap);
    Rehash(f);
    return f;
}

static void TestParse() {
    std::vector<unsigned char> f=MakeFile();
    Destruct d;
    CHECK(Parse(f.data(),f.size(),d)==Load::ok);
    CHECK(d.pieces.size()==1 && d.instances.size()==1 && d.leaves.size()==1 && d.boxes.size()==1 && d.hard.size()==2);
    CHECK(std::strcmp(PieceName(d,d.pieces[0]),"p")==0);
    CHECK(d.instances[0].record==7 && d.instances[0].pos[0]==10.0f);
    // no-dig: only outside the rectangle (the boundary ring); a footprint digs, as hardness 3
    CHECK(!NoDig(d,0,0));
    CHECK(NoDig(d,150,0));
    CHECK(!NoDig(d,52,48));
    CHECK(HardFootprint(d,52,48));
    CHECK(!HardFootprint(d,56,50));
    CHECK(!NoDig(d,56,50));
    // ground gaps: by the compound's instance count; no list of that count / no such index / no such piece: +inf
    CHECK(Near(GroundGap(d,0,2,0),0.05f));CHECK(Near(GroundGap(d,0,2,1),0.4f));
    CHECK(Near(GroundGap(d,0,3,1),0.1f));CHECK(std::isinf(GroundGap(d,0,3,2)));
    CHECK(std::isinf(GroundGap(d,0,4,0)));CHECK(std::isinf(GroundGap(d,0,2,2)));CHECK(std::isinf(GroundGap(d,1,2,0)));
    CHECK(GroundGap(d,0,2,0)<=kGapMost && !(GroundGap(d,0,2,1)<=kGapMost));
    // hardness: rows, out of range = 3
    CHECK(Hardness(d,0,0)==0);CHECK(Hardness(d,0,1)==2);CHECK(Hardness(d,0,2)==3);CHECK(Hardness(d,5,0)==3);
    // damaged files
    {std::vector<unsigned char> g=f;g[kHeader+0x18]^=1;   /* a float of the piece box: only the hash sees it */CHECK(Parse(g.data(),g.size(),d)==Load::hash);}
    {std::vector<unsigned char> g=f;g[0]='X';CHECK(Parse(g.data(),g.size(),d)==Load::magic);}
    {std::vector<unsigned char> g=f;g[4]=1;CHECK(Parse(g.data(),g.size(),d)==Load::version);}
    // the header is covered too (v3): kind, flags, the dig rectangle, the strings' size (still in the file)
    for(const std::size_t at:{std::size_t{0x08},std::size_t{0x0C},std::size_t{0x18},std::size_t{0x24},std::size_t{0x50}})
        {std::vector<unsigned char> g=f;g[at]^=1;CHECK(Parse(g.data(),g.size(),d)==Load::hash);}
    CHECK(FileHash(f.data(),f.size())==d.hash);
    // a v2 file (the hash over [0x60, end) alone) is refused, not read the old way
    {std::vector<unsigned char> g=f;const std::uint32_t two=2;std::memcpy(&g[4],&two,4);
     const std::uint64_t old=Fnv1a64(g.data()+kHeader,g.size()-kHeader);std::memcpy(&g[kHashAt],&old,8);CHECK(Parse(g.data(),g.size(),d)==Load::version);}
    {std::vector<unsigned char> g=f;std::uint32_t big=1000;std::memcpy(&g[0x48],&big,4);CHECK(Parse(g.data(),g.size(),d)==Load::range);}
    {std::vector<unsigned char> g=f;std::uint32_t one=1;std::memcpy(&g[0x58],&one,4);CHECK(Parse(g.data(),g.size(),d)==Load::range);}   // a gap list cut short
    CHECK(Parse(f.data(),0x20,d)==Load::size);
    // an all-zero dig rectangle keeps everything
    {std::vector<unsigned char> g=f;std::memset(&g[0x18],0,16);Rehash(g);Destruct e;CHECK(Parse(g.data(),g.size(),e)==Load::ok);CHECK(NoDig(e,0,0));}
    // a rotated box: 90 degrees swaps the half extents
    Box r{0,0,10,1,0,1,0,0,0};
    CHECK(InBox(r,0.5f,9.0f));CHECK(!InBox(r,9.0f,0.5f));
}

static void TestDominantLayer() {
    unsigned char rec[0x50]={};
    unsigned char map[16];std::memset(map,0xFF,16);map[0]=4;map[1]=9;
    CHECK(DominantLayer(rec,map,2)==0xFF);
    for(int corner=0;corner<4;++corner){rec[0x10+corner*16+0]=100;rec[0x10+corner*16+1]=(corner==0)?255:120;}
    CHECK(DominantLayer(rec,map,2)==9);   // 255+3*120 > 400
    map[1]=0xFF;
    CHECK(DominantLayer(rec,map,2)==4);   // an unused slot never wins
}

static void TestCrater() {
    Params p;
    Blast b{{0,0,0},10.0f,1000.0f};
    CHECK(Near(CentreDepth(b,p,0),0.8f));
    CHECK(Near(CentreDepth(b,p,3),0.2f));
    CHECK(CentreDepth(b,p,1)<CentreDepth(b,p,0));
    Blast weak=b;weak.damage=500;CHECK(Near(CentreDepth(weak,p,0),0.4f));
    Blast huge=b;huge.radius=100;CHECK(CentreDepth(huge,p,0)==kMaxDepth);
    Blast tiny=b;tiny.radius=0.1f;CHECK(CentreDepth(tiny,p,0)==0.0f);
    CHECK(Falloff(0)==1.0f);CHECK(Falloff(1)==0.0f);CHECK(Falloff(2)==0.0f);CHECK(Falloff(0.5f)>0.5f && Falloff(0.5f)<0.6f);

    Grid g{-20,-20,1,1,41,41};
    auto flat=[](float,float,float* y){*y=0;return true;};
    auto none=[](float,float){return false;};
    Depths d;
    Changed c=Dig(d,g,b,CentreDepth(b,p,0),flat,none);
    CHECK(c.points>0);
    CHECK(Near(DepthOf(d,20,20),0.8f));
    CHECK(DepthOf(d,20,20)>DepthOf(d,25,20) && DepthOf(d,25,20)>0.0f);
    CHECK(DepthOf(d,30,20)==0.0f && DepthOf(d,31,20)==0.0f);   // radius 10: the rim and beyond stay
    CHECK(Near(DepthOf(d,25,20),DepthOf(d,20,25)) && Near(DepthOf(d,15,20),DepthOf(d,25,20)));   // symmetric
    // the cap: many blasts, never deeper than 1 m
    for(int k=0;k<10;++k)Dig(d,g,b,CentreDepth(b,p,0),flat,none);
    float deepest=0;for(auto& e:d)deepest=std::max(deepest,e.second);
    CHECK(deepest<=kMaxDepth && Near(deepest,kMaxDepth));
    // no-dig points never move
    Depths n;
    auto left=[](float x,float){return x<0.0f;};
    Dig(n,g,b,CentreDepth(b,p,0),flat,left);
    CHECK(DepthOf(n,19,20)==0.0f && DepthOf(n,21,20)>0.0f);
    // no ground: nothing
    Depths o;
    Dig(o,g,b,0.8f,[](float,float,float*){return false;},none);
    CHECK(o.empty());
    // a blast high over the ground digs less (3D distance)
    Depths hi;Blast up=b;up.centre[1]=5;
    Dig(hi,g,up,CentreDepth(up,p,0),flat,none);
    CHECK(DepthOf(hi,20,20)<0.8f*Falloff(0.49f) && DepthOf(hi,20,20)>0.0f);
}

static void TestDeterminism() {
    Params p;
    Grid g{0,0,1,1,64,64};
    auto ground=[](float x,float z,float* y){*y=0.1f*x-0.05f*z;return true;};
    auto none=[](float,float){return false;};
    const Blast list[]={{{20,2,20},8,900},{{25,1,22},6,1500},{{40,0,40},12,300},{{22,2,18},5,2000}};
    Depths a,b;
    for(const Blast& x:list)Dig(a,g,x,CentreDepth(x,p,1),ground,none);
    for(const Blast& x:list)Dig(b,g,x,CentreDepth(x,p,1),ground,none);
    CHECK(DepthsHash(a)==DepthsHash(b) && a.size()==b.size());
    // the order is part of the input: the room applies the host's order
    Depths r;
    for(int k=3;k>=0;--k)Dig(r,g,list[k],CentreDepth(list[k],p,1),ground,none);
    CHECK(a.size()==r.size());
    // the event wire (the ledger and its order: terrain_destruct_net_test.cpp)
    Event e{5,3,{1,2,3},4,5,0.5f};
    unsigned char buf[kEventBytes];PutEvent(e,buf);
    Event back{};CHECK(GetEvent(buf,sizeof buf,back) && back.seq==5 && back.instance==3 && back.centre[2]==3 && back.damage==5 && back.depth==0.5f);
    CHECK(!GetEvent(buf,sizeof buf-1,back));
}

static void TestQuantize() {
    CHECK(Quantize(1.0f,0.01f,0.0f)<=100);
    CHECK(Quantize(1.0f,0.01f,0.0f)>=99);
    CHECK(Quantize(-5.0f,0.01f,0.0f)==0);
    CHECK(Quantize(1e9f,0.01f,0.0f)==65535);
    for(float h=-3.0f;h<10.0f;h+=0.0137f) {
        const std::uint16_t s=Quantize(h,0.003f,-20.0f);
        CHECK(static_cast<float>(s)*0.003f-20.0f<=h);
        CHECK(static_cast<float>(s+1)*0.003f-20.0f>h-0.0001f);
    }
}

static float TriArea(const std::vector<Vertex>& v,std::uint16_t a,std::uint16_t b,std::uint16_t c) {
    const float* p=v[a].p;const float* q=v[b].p;const float* r=v[c].p;
    return 0.5f*((q[0]-p[0])*(r[2]-p[2])-(r[0]-p[0])*(q[2]-p[2]));
}

static void TestRebuild() {
    // a 20 x 20 m square of two triangles (clockwise seen from +y, as the FMB leaves), a slope y = 0.1 x
    std::vector<Vertex> v={{{0,0,0},{0,1,0}},{{0,0,20},{0,1,0}},{{20,2,20},{0,1,0}},{{20,2,0},{0,1,0}}};
    std::vector<std::vector<std::uint16_t>> m={{0,1,2,0,2,3}};
    Grid g{0,0,1,1,21,21};
    std::vector<Vertex> ov;std::vector<std::vector<std::uint16_t>> om;
    // nothing dug: identical
    Depths none;
    CHECK(Rebuild(v,m,g,none,ov,om));
    CHECK(ov.size()==4 && om[0]==m[0]);
    // one 5 m blast at the centre
    Depths d;Params p;Blast b{{10,1,10},5,1000};
    auto ground=[](float x,float,float* y){*y=0.1f*x;return true;};
    Dig(d,g,b,CentreDepth(b,p,0),ground,[](float,float){return false;});
    CHECK(Rebuild(v,m,g,d,ov,om));
    CHECK(ov.size()>4);
    CHECK(om[0].size()%3==0 && om[0].size()>6);
    // the area and the winding are kept
    float area=0;bool cw=true;
    for(std::size_t t=0;t<om[0].size();t+=3){const float a=TriArea(ov,om[0][t],om[0][t+1],om[0][t+2]);area+=a;if(a>0)cw=false;}
    CHECK(Near(std::fabs(area),400.0f,0.05f));
    CHECK(cw);
    // grid points sit at the slope minus their depth; untouched grid points at the slope
    float y=0;
    CHECK(SurfaceOn(ov,om[0],10,10,&y) && Near(y,1.0f-DepthOf(d,10,10),1e-3f));
    CHECK(SurfaceOn(ov,om[0],12,9,&y) && Near(y,1.2f-DepthOf(d,12,9),1e-3f));
    CHECK(SurfaceOn(ov,om[0],2,2,&y) && Near(y,0.2f,1e-4f));
    CHECK(SurfaceOn(ov,om[0],10.5f,10.25f,&y) && y<1.05f-0.3f);
    // normals: unit, upward, tilted toward the centre on the crater's side
    for(std::size_t k=4;k<ov.size();++k){const float* n=ov[k].n;CHECK(Near(n[0]*n[0]+n[1]*n[1]+n[2]*n[2],1.0f,1e-3f));CHECK(n[1]>0.0f);}
    for(std::size_t k=4;k<ov.size();++k)
        if(Near(ov[k].p[0],13.0f,1e-3f) && Near(ov[k].p[2],10.0f,1e-3f))CHECK(ov[k].n[0]<-0.1f);
    // the original vertices are kept as they were
    for(std::size_t k=0;k<4;++k)CHECK(ov[k].p[1]==v[k].p[1]);
    // rebuilding again from the original with the same depths gives the same mesh
    std::vector<Vertex> ov2;std::vector<std::vector<std::uint16_t>> om2;
    CHECK(Rebuild(v,m,g,d,ov2,om2) && ov2.size()==ov.size() && om2==om);
    // too many vertices: refused
    Grid fine{0,0,0.05f,0.05f,401,401};
    Depths all;for(std::int32_t j=0;j<401;++j)for(std::int32_t i=0;i<401;++i)all[Key(i,j)]=0.1f;
    CHECK(!Rebuild(v,m,fine,all,ov,om));
}

int main() {
    TestParse();
    TestDominantLayer();
    TestCrater();
    TestDeterminism();
    TestQuantize();
    TestRebuild();
    if(g_fail){std::printf("%d failed\n",g_fail);return 1;}
    std::printf("terrain_destruct: all passed\n");
    return 0;
}
