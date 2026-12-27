// Offline checks of src/terrain_destruct_logic.h: the DESTRUCT parser, no-dig / hardness, the crater (falloff, the
// local collision floor, determinism, order), height field quantisation, the leaf rebuild (subdivision, sinking, normals).
#include "terrain_destruct_logic.h"
#include "terrain_placement.h"
#include "ant_surface.h"
#include "building_ground_index.h"
#include "building_voxel_motion.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_set>
#include <vector>

using namespace terraindig;

static int g_fail=0;
#define CHECK(c) do{ if(!(c)){ std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++g_fail; } }while(0)

static bool Near(float a,float b,float e=1e-4f){ return std::fabs(a-b)<=e; }

// A DESTRUCT file as tools/make_destruct_data.py writes it: one piece "p" with two hardness rows, one instance,
// one leaf, one footprint box, dig rectangle [-100, 100]^2, ground gap lists for compounds of 2 and 3 instances,
// the piece's underlay field 4 x 3 samples 1 m apart from (-1.5, -1), the instance's cover the words `cover` (none when
// empty).
// The header's hash written over the rest (every byte but its own: FileHash).
static void Rehash(std::vector<unsigned char>& f) { const std::uint64_t h=FileHash(f.data(),f.size());std::memcpy(&f[kHashAt],&h,8); }
static std::vector<unsigned char> MakeFile(const std::vector<std::uint32_t>& cover={}) {
    std::vector<unsigned char> f(kHeader,0);
    auto put=[&](const void* p,std::size_t n){ const auto* b=static_cast<const unsigned char*>(p); f.insert(f.end(),b,b+n); };
    auto pair=[&](std::size_t at,std::uint32_t count,std::uint32_t off){ std::memcpy(&f[at],&count,4); std::memcpy(&f[at+4],&off,4); };
    Piece c{};c.nameOff=0;c.firstLeaf=0;c.leafCount=1;c.hardFirst=0;c.hardCount=2;c.firstGap=0;
    c.field={-1.5f,-1.0f,1.0f,1.0f,4u,3u};
    Instance in{};in.piece=0;in.record=7;in.pos[0]=10.0f;in.cover=cover.empty() ? kNoCover : 0;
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
    const float g2[2]={0.05f,2.5f},g3[3]={0.0f,0.1f,INFINITY};
    const float b2[8]={0,0,1,1, 2,2,3,3},b3[12]={0,0,1,1, -1,-1,4,4, INFINITY,INFINITY,-INFINITY,-INFINITY};
    std::vector<std::uint32_t> gw{2u,2u};
    auto word=[&](float g){std::uint32_t w;std::memcpy(&w,&g,4);gw.push_back(w);};
    for(float g:g2)word(g);
    for(float g:b2)word(g);
    gw.push_back(3u);
    for(float g:g3)word(g);
    for(float g:b3)word(g);
    const std::uint32_t oGap=static_cast<std::uint32_t>(f.size());put(gw.data(),gw.size()*4);
    const std::uint32_t oCover=static_cast<std::uint32_t>(f.size());if(!cover.empty())put(cover.data(),cover.size()*4);
    std::memcpy(&f[0],kMagic,4);
    std::uint32_t v=kVersion;std::memcpy(&f[4],&v,4);
    const float dig[4]={-100,-100,100,100};std::memcpy(&f[0x18],dig,16);
    pair(0x28,1,oPiece);pair(0x30,1,oInst);pair(0x38,1,oLeaf);pair(0x40,1,oBox);pair(0x48,2,oHard);
    pair(0x50,static_cast<std::uint32_t>(sizeof names),oStr);pair(0x58,static_cast<std::uint32_t>(gw.size()),oGap);
    pair(0x68,static_cast<std::uint32_t>(cover.size()),oCover);
    Rehash(f);
    return f;
}

// v12 props: a grown model standing on samples (1, 1) and (2, 1) of instance 0's field goes once one of them is dug.
static void TestProps() {
    std::vector<unsigned char> f=MakeFile();
    auto pair=[&](std::size_t at,std::uint32_t count,std::uint32_t off){ std::memcpy(&f[at],&count,4); std::memcpy(&f[at+4],&off,4); };
    auto build=[&](Prop q,std::uint32_t keys){
        std::vector<unsigned char> g=f;
        const std::uint32_t oProp=static_cast<std::uint32_t>(g.size());
        g.insert(g.end(),reinterpret_cast<const unsigned char*>(&q),reinterpret_cast<const unsigned char*>(&q)+sizeof q);
        const std::uint32_t oKeys=static_cast<std::uint32_t>(g.size());
        const std::uint32_t k[2]={Key(1,1),Key(2,1)};
        g.insert(g.end(),reinterpret_cast<const unsigned char*>(k),reinterpret_cast<const unsigned char*>(k)+sizeof k);
        std::swap(f,g);pair(0x70,1,oProp);pair(0x78,keys,oKeys);Rehash(f);std::swap(f,g);
        return g;
    };
    const Prop grown{0,kPropGrown,7,3,{1,2,3},0,2,0};
    Destruct d;
    std::vector<unsigned char> g=build(grown,2);
    CHECK(Parse(g.data(),g.size(),d)==Load::ok);
    CHECK(d.props.size()==1 && d.props[0].record==7 && d.props[0].ordinal==3 && d.propKeys.size()==2);
    Depths depths;
    CHECK(!Taken(d,d.props[0],depths));
    depths[Key(1,2)]=VoxelColumn{1,0};
    CHECK(!Taken(d,d.props[0],depths));   // a sample it does not stand on
    depths[Key(2,1)]=VoxelColumn{0,128};
    CHECK(!Taken(d,d.props[0],depths));   // cracked, nothing removed yet
    depths[Key(2,1)]=VoxelColumn{1,0};
    CHECK(Taken(d,d.props[0],depths));
    // refused: no such instance, a kind the run time does not know, keys past the list, a prop on no sample
    {Prop q=grown;q.instance=1;g=build(q,2);CHECK(Parse(g.data(),g.size(),d)==Load::range);}
    {Prop q=grown;q.kind=2;g=build(q,2);CHECK(Parse(g.data(),g.size(),d)==Load::range);}
    {g=build(grown,1);CHECK(Parse(g.data(),g.size(),d)==Load::range);}
    {Prop q=grown;q.keyCount=0;g=build(q,2);CHECK(Parse(g.data(),g.size(),d)==Load::range);}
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
    // ground gaps: by the compound's instance count; no list of that count / no such index / no such piece: not measured
    {
        float g=-1.0f;
        CHECK(GroundGap(d,0,2,0,&g) && Near(g,0.05f) && g<=kGapMost);
        CHECK(GroundGap(d,0,2,1,&g) && Near(g,2.5f) && !(g<=kGapMost));
        float box[4]={};
        CHECK(GroundBox(d,0,2,1,box) && box[0]==2.0f && box[1]==2.0f && box[2]==3.0f && box[3]==3.0f);
        CHECK(GroundBox(d,0,3,1,box) && box[0]==-1.0f && box[3]==4.0f);
        CHECK(GroundBox(d,0,3,2,box) && box[0]>box[2]);   // an empty instance
        CHECK(!GroundBox(d,0,3,3,box) && !GroundBox(d,0,4,0,box) && !GroundBox(d,1,2,0,box));
        CHECK(GroundGap(d,0,3,1,&g) && Near(g,0.1f));
        CHECK(GroundGap(d,0,3,2,&g) && std::isinf(g));   // measured: partly off the field (map_underlay.instance_gap)
        g=-1.0f;
        CHECK(!GroundGap(d,0,3,3,&g) && !GroundGap(d,0,4,0,&g) && !GroundGap(d,0,2,2,&g) && !GroundGap(d,1,2,0,&g) && g==-1.0f);
    }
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

// v5 covers: what other ground lies over a placement's field (pylib/dig_cover.py). IG_CRATER601's FMB lies 5.7 m under
// the street blocks: a blast whose sphere top reaches over a sample's ceiling meets the street first, the FMB under it
// is not dug there; a bridge high over the sphere does not stop it.
static std::uint32_t Bits(float v){ std::uint32_t w;std::memcpy(&w,&v,4);return w; }
static void TestCover() {
    // a 4 x 3 field; row 1 samples 1..2 under a street at 5.7 m, row 2 sample 0 under a bridge at 30 m
    const std::vector<std::uint32_t> w{4u,3u,2u, 5u,2u,Bits(5.7f),Bits(5.7f), 8u,1u,Bits(30.0f)};
    std::vector<unsigned char> f=MakeFile(w);
    Destruct d;
    CHECK(Parse(f.data(),f.size(),d)==Load::ok);
    CHECK(d.covers.size()==1 && d.covers[0].resX==4 && d.covers[0].resZ==3 && d.covers[0].runs.size()==2);
    // a blast on the FMB (centre 0, radius 8: top 8 over the street's 5.7) is refused under the street, nowhere else
    CHECK(Covered(d,0,1,1,8.0f) && Covered(d,0,2,1,8.0f));
    CHECK(!Covered(d,0,0,1,8.0f) && !Covered(d,0,3,1,8.0f) && !Covered(d,0,1,0,8.0f));
    // a small blast whose sphere stays under the street (top 5) digs the FMB: the ray from over it meets the FMB first
    CHECK(!Covered(d,0,1,1,5.0f));
    // under the bridge: dug unless the sphere reaches over it
    CHECK(!Covered(d,0,0,2,8.0f) && Covered(d,0,0,2,31.0f));
    // outside the field, another instance, an instance with no cover: open
    CHECK(!Covered(d,0,-1,1,8.0f) && !Covered(d,0,4,1,8.0f) && !Covered(d,0,1,3,8.0f) && !Covered(d,1,1,1,8.0f));
    {Destruct e;std::vector<unsigned char> g=MakeFile();CHECK(Parse(g.data(),g.size(),e)==Load::ok && !Covered(e,0,1,1,1e9f));}
    // damaged covers: refused whole
    const auto bad=[&](std::vector<std::uint32_t> v){ std::vector<unsigned char> g=MakeFile(v);Destruct e;return Parse(g.data(),g.size(),e)==Load::range; };
    CHECK(bad({4u,3u,1u, 2u,3u,0,0,0}));              // a run across the row's end
    CHECK(bad({4u,3u,2u, 5u,1u,0, 4u,1u,0}));         // runs not ascending
    CHECK(bad({4u,3u,2u, 5u,2u,0,0, 6u,1u,0}));       // runs overlapping
    CHECK(bad({4u,3u,1u, 12u,1u,0}));                 // past the field
    CHECK(bad({4u,3u,1u, 5u,0u}));                    // an empty run
    CHECK(bad({4u,3u,0u}));                           // no runs
    CHECK(bad({1u,3u,1u, 0u,1u,0}));                  // a field of one column
    CHECK(bad({4u,3u,1u, 5u,2u,0}));                  // the words cut short
    // measured on another field than the piece's (IG_CRATER601 live round 4: a 697 x 697 cover on a 19 x 19 field)
    CHECK(bad({5u,3u,1u, 0u,1u,0}));
    CHECK(bad({4u,4u,1u, 0u,1u,0}));
    {std::vector<unsigned char> g=MakeFile();const std::uint32_t at=3;std::memcpy(&g[kHeader+sizeof(Piece)+0x3C],&at,4);Rehash(g);
     Destruct e;CHECK(Parse(g.data(),g.size(),e)==Load::range);}   // a cover word past the section
}

// v6: the piece's own field is told among the world's by its first sample, steps and samples (Piece::field), never the
// first one met (IG_CRATER601 / KOUSOU live round 4: the first field met was another model's).
static void TestFieldIs() {
    const Field w{-363.75f,-405.95f,2.0f,2.0f,307u,344u};
    CHECK(FieldIs(w,-363.75f,-405.95f,2.0f,2.0f,307,344));
    CHECK(FieldIs(w,-363.75f+0.04f,-405.95f-0.04f,2.0f+5e-5f,2.0f,307,344));   // float noise of the body / instance transforms
    CHECK(!FieldIs(w,0.0f,0.0f,2.0f,2.0f,307,344));             // the same field at the model's origin (its place dropped)
    CHECK(!FieldIs(w,-363.75f+0.1f,-405.95f,2.0f,2.0f,307,344));
    CHECK(!FieldIs(w,-363.75f,-405.95f,2.001f,2.0f,307,344));
    CHECK(!FieldIs(w,-363.75f,-405.95f,2.0f,2.0f,306,344) && !FieldIs(w,-363.75f,-405.95f,2.0f,2.0f,307,345));
    CHECK(!FieldIs(Field{0,0,1,1,0u,0u},0,0,1,1,0,0));           // a piece with no field matches none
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

static void TestDemolitionStrength() {
    Params p;
    Blast blast{{0,0,0},5.0f,400.0f,0x22};  // explosive and ignores teams, but no building damage
    CHECK(CentreDepth(blast,p,1)==0.0f);
    blast.demolitionFlags|=kBreakBuilding;
    const float ordinary=CentreDepth(blast,p,1);
    CHECK(ordinary>0.0f);
    blast.demolitionFlags=0x22|kForceBreakBuilding;
    CHECK(Near(CentreDepth(blast,p,1),2.0f*ordinary));
    blast.demolitionFlags|=kBreakBuilding;
    CHECK(Near(CentreDepth(blast,p,1),2.0f*ordinary)); // the ordinary flag adds no third tier
}

static void TestCrater() {
    Params p;
    Blast b{{0,0,0},10.0f,1000.0f};
    CHECK(Near(CentreDepth(b,p,0),0.8f));
    CHECK(Near(CentreDepth(b,p,3),0.2f));
    CHECK(CentreDepth(b,p,1)<CentreDepth(b,p,0));
    Blast weak=b;weak.damage=500;CHECK(Near(CentreDepth(weak,p,0),0.4f));
    Blast huge=b;huge.radius=200;CHECK(Near(CentreDepth(huge,p,0),16.0f));
    Blast tiny=b;tiny.radius=0.1f;CHECK(CentreDepth(tiny,p,0)==0.0f);
    CHECK(Falloff(0)==1.0f);CHECK(Falloff(1)==0.0f);CHECK(Falloff(2)==0.0f);CHECK(Falloff(0.5f)>0.5f && Falloff(0.5f)<0.6f);

    Grid g{-20,-20,1,1,41,41};
    auto flat=[](float,float,float* y){*y=0;return true;};
    auto none=[](float,float){return false;};
    Depths d;
    Changed c=Dig(d,g,b,CentreDepth(b,p,0),flat,none);
    CHECK(c.points>0);
    CHECK(DepthOf(d,20,20)>=0.5f && DepthOf(d,20,20)<=0.75f);
    CHECK(DepthOf(d,20,20)>DepthOf(d,25,20) && DepthOf(d,25,20)>0.0f);
    CHECK(DepthOf(d,30,20)==0.0f && DepthOf(d,31,20)==0.0f);   // radius 10: the rim and beyond stay
    CHECK(c.beyond>0 && c.full==0 && c.points==static_cast<int>(c.keys.size()));
    CHECK(c.keys.size()==d.size() && !c.surfaceKeys.empty() && c.surfaceKeys.size()<c.keys.size());
    for(const auto key:c.surfaceKeys)CHECK(d.at(key).removed>0);
    // a blast 18 m over the ground (IG_CRATER601 live 2026-12-02: an 8 m blast at y 19 over ground at 0.75): every
    // sample past its radius, none dug
    {
        Depths high;
        Blast up{{0,18,0},8.0f,1000.0f};
        const Changed h=Dig(high,g,up,CentreDepth(up,p,0),flat,none);
        CHECK(h.points==0 && h.beyond==17*17 && h.full==0 && high.empty());
    }
    // Overlapping blasts at the bottom produce a deep crater with a continuous exit, including after an offset hit.
    Blast deep=b;
    deep.radius=18.0f;
    for(int k=0;k<90;++k) {
        const int i=20+k%3,j=20+(k/3)%2;
        deep.centre[0]=g.x0+i*g.sx;deep.centre[2]=g.z0+j*g.sz;deep.centre[1]=-DepthOf(d,i,j);
        Dig(d,g,deep,CentreDepth(deep,p,0),flat,none);
    }
    CHECK(DepthOf(d,20,20)>8.0f);
    CHECK(Dig(d,g,deep,CentreDepth(deep,p,0),flat,none).full>0);
    for(int j=0;j<g.nz;++j)for(int i=0;i+1<g.nx;++i) {
        const float current=DepthOf(d,i,j),east=DepthOf(d,i+1,j);
        CHECK(current-east<=g.sx*kExitGrade+1e-5f);
    }
    // An existing depression survives opening, reuse and collapse. Heat
    // and blasts are distinct, including after a room snapshot.
    Depths mouths;
    Blast hole{{0,0,0},5.f,0.f,kBreakBuilding,true};
    Dig(mouths,g,hole,2.f,flat,none);
    CHECK(DepthOf(mouths,25,20)<0);
    Depths track;
    Blast raised{{0,0,0},3.f,0.f,kBreakBuilding,false,true};
    Dig(track,g,raised,.75f,flat,none);
    const auto once=DepthsHash(track);
    CHECK(DepthOf(track,20,20)==-.75f && DepthOf(track,22,20)<0.f);
    Dig(track,g,raised,.75f,flat,none);
    CHECK(DepthsHash(track)==once);
    raised.ridge=false;raised.damage=100.f;
    Dig(track,g,raised,.2f,flat,none);
    CHECK(DepthOf(track,20,20)>=0.f);
    const auto original=mouths.at(Key(20,20));
    CHECK(original.loose>0 && original.loose==original.removed);
    hole.centre[1]=-original.Depth();
    Dig(mouths,g,hole,2.f,flat,none);
    CHECK(mouths.at(Key(20,20))==original);
    hole.opening=false;hole.damage=50.f;
    const auto digest=DepthsHash(mouths);
    auto collapsed=Dig(mouths,g,hole,.05f,flat,none);
    CHECK(DepthOf(mouths,20,20)==0 && !mouths.count(Key(20,20)));
    CHECK((digest^collapsed.digestDelta)==DepthsHash(mouths));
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

static void TestVoxelWork() {
    const auto key=Key(20,20);
    VoxelColumn top{};
    auto partial=Excavate(top,key,0.05f,kColumnCapacity);
    CHECK(partial.removed==0 && partial.fracture>0 && partial.Depth()==0.0f);
    CHECK(DepthsHash(Depths{{key,partial}})!=DepthsHash(Depths{}));
    int shallowHits=0;
    while(!top.removed && shallowHits<100){top=Excavate(top,key,0.05f,kColumnCapacity);++shallowHits;}
    VoxelColumn deep{20,0};
    int deepHits=0;
    while(deep.removed==20 && deepHits<100){deep=Excavate(deep,key,0.05f,kColumnCapacity);++deepHits;}
    CHECK(shallowHits>1 && deepHits>shallowHits && deep.removed==21 && top.removed==1);
    CHECK(VoxelCost(Key(0,0),0)!=VoxelCost(Key(20,20),0));  // patch resistance breaks radial symmetry
    // Different ground heights must participate in the exit grade: the forward neighbour starts uphill.
    Grid g{-12,-12,1,1,25,25};
    Depths d;
    auto incline=[](float x,float,float* y){*y=0.18f*x;return true;};
    auto wall=[](float x,float){return x>=6.0f;};
    Blast b{{0,0,0},10,1000};
    for(int k=0;k<35;++k) {
        b.centre[1]=-DepthOf(d,12,12);Dig(d,g,b,3.0f,incline,wall);
    }
    CHECK(DepthOf(d,12,12)>1 && DepthOf(d,18,12)==0);
    for(int i=12;i<18;++i)
        CHECK(0.18f*g.sx+DepthOf(d,i,12)-DepthOf(d,i+1,12)<=kExitGrade*g.sx+1e-5f);
    // #121: an interior seam between a diggable area and an opening, basement or rigid road.
    // Repeated damage and slump must leave the shared corners fixed, including diagonal contacts.
    Depths interrupted;
    Blast seam{{0,0,0},10,1000};
    for(int k=0;k<12;++k) {
        Dig(interrupted,g,seam,3.0f,[](float x,float z,float* y){
            *y=0.0f;
            return x<1.0f && !(x==-2.0f && z==3.0f);
        },[](float,float){return false;});
    }
    CHECK(DepthOf(interrupted,8,12)>0.0f && DepthOf(interrupted,11,12)>0.0f);
    for(int j=0;j<g.nz;++j)CHECK(!interrupted.count(Key(12,j)));
    CHECK(!interrupted.count(Key(9,14)) && !interrupted.count(Key(11,16)));
    // Adjacent pieces may have different grid origins/orientations or receive only one side of a blast.
    // Their boundary (including the high end's partly covered quad) stays at the common original height.
    Depths edge;
    b.radius=40.0f;
    Dig(edge,g,b,4.0f,incline,[](float,float){return false;});
    CHECK(!edge.empty());
    for(int j=0;j<g.nz;++j)for(int i=0;i<g.nx;++i)
        if(!i || !j || i>=g.nx-2 || j>=g.nz-2)CHECK(edge.find(Key(i,j))==edge.end());
}

// Live 2026-12-10 (IG_HEIGEN507, the underlay's 2.25 m grid): a crater stopped near 3 m. The old grade clipped each
// column to its +X neighbour, whose rim got almost no work. A crater now deepens by widening, and is walkable on every
// side (the 4 sides and both diagonals), a cliff the ground had kept as it was.
static void TestDeepCrater() {
    Params p;
    // One pinned row at the low edge and two at the high edge.
    Grid g{-45,-45,2.25f,2.25f,42,42};
    auto flat=[](float,float,float* y){*y=0;return true;};
    auto none=[](float,float){return false;};
    Depths d;
    Blast b{{0,0,0},10.0f,1000.0f};
    for(int k=0;k<200;++k) {
        b.centre[1]=-DepthOf(d,20,20);
        Dig(d,g,b,CentreDepth(b,p,0),flat,none);
    }
    CHECK(DepthOf(d,20,20)>8.0f);
    CHECK(DepthOf(d,20,20)>20.0f);
    Depths limited;
    for(int k=0;k<60;++k) {
        b.centre[1]=-DepthOf(limited,20,20);
        DigGrid(limited,g,b,3.0f,[](int,int,float,float,float* y){*y=0;return true;},none,-12.1f);
    }
    CHECK(DepthOf(limited,20,20)==12.0f);
    const auto graded=[&](const Depths& dd,auto height) {
        bool ok=true;
        for(int j=0;j<g.nz;++j)for(int i=0;i<g.nx;++i)
            for(const auto& o:{std::pair<int,int>{1,0},{0,1},{1,1},{1,-1}}) {
                const int ni=i+o.first,nj=j+o.second;
                if(ni<0 || nj<0 || ni>=g.nx || nj>=g.nz)continue;
                const float run=o.first && o.second ? std::sqrt(g.sx*g.sx+g.sz*g.sz) : o.first ? g.sx : g.sz;
                const float y0=height(g.x0+i*g.sx,g.z0+j*g.sz),y1=height(g.x0+ni*g.sx,g.z0+nj*g.sz);
                const float s0=y0-DepthOf(dd,i,j),s1=y1-DepthOf(dd,ni,nj);
                ok&=std::fabs(s0-s1)<=std::max(kExitGrade*run,std::fabs(y0-y1))+1e-4f;
            }
        return ok;
    };
    CHECK(graded(d,[](float,float){return 0.0f;}));
    // the -X wall is graded as the +X one (the old exit grade looked at +X alone)
    CHECK(DepthOf(d,19,20)==DepthOf(d,21,20) || std::fabs(DepthOf(d,19,20)-DepthOf(d,21,20))<=0.5f);
    CHECK(DepthOf(d,20,20)-DepthOf(d,17,20)<=3*kExitGrade*g.sx+1e-4f);
    // a column that cannot move (outside the dig rectangle) bounds its neighbours instead of being undercut
    Depths w;
    auto wall=[](float x,float){return x<=-4.0f;};
    b.centre[0]=0;
    for(int k=0;k<200;++k){b.centre[1]=-DepthOf(w,20,20);Dig(w,g,b,CentreDepth(b,p,0),flat,wall);}
    CHECK(DepthOf(w,18,20)==0.0f && DepthOf(w,19,20)>0.0f && DepthOf(w,19,20)<=kExitGrade*g.sx+1e-4f);
    CHECK(graded(w,[](float,float){return 0.0f;}));
    // a slope steeper than the grade the ground already had stays; only the dug part is graded
    Depths s;
    auto cliff=[](float x,float,float* y){*y=x>2.0f ? 6.0f : 0.0f;return true;};
    b.centre[0]=-6.75f;
    for(int k=0;k<60;++k){b.centre[1]=-DepthOf(s,17,20);Dig(s,g,b,CentreDepth(b,p,0),cliff,none);}
    CHECK(DepthOf(s,17,20)>3.0f);
    CHECK(graded(s,[](float x,float){return x>2.0f ? 6.0f : 0.0f;}));
    // the same events in the same order: the same columns
    Depths again;
    b.centre[0]=-6.75f;
    for(int k=0;k<60;++k){b.centre[1]=-DepthOf(again,17,20);Dig(again,g,b,CentreDepth(b,p,0),cliff,none);}
    CHECK(DepthsHash(again)==DepthsHash(s));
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
    CHECK(a!=r);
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
    CHECK(SurfaceOn(ov,om[0],10.5f,10.25f,&y) && y<1.05f);
    // normals: unit, upward, tilted toward the centre on the crater's side
    for(std::size_t k=4;k<ov.size();++k){const float* n=ov[k].n;CHECK(Near(n[0]*n[0]+n[1]*n[1]+n[2]*n[2],1.0f,1e-3f));CHECK(n[1]>0.0f);}
    for(std::size_t k=4;k<ov.size();++k)
        if(Near(ov[k].p[0],13.0f,1e-3f) && Near(ov[k].p[2],10.0f,1e-3f))CHECK(ov[k].n[0]<0.0f);
    // the original vertices are kept as they were
    for(std::size_t k=0;k<4;++k)CHECK(ov[k].p[1]==v[k].p[1]);
    // rebuilding again from the original with the same depths gives the same mesh
    std::vector<Vertex> ov2;std::vector<std::vector<std::uint16_t>> om2;
    CHECK(Rebuild(v,m,g,d,ov2,om2) && ov2.size()==ov.size() && om2==om);
    // A densely excavated leaf exceeds the stock 16-bit index range.
    Grid fine{0,0,0.05f,0.05f,401,401};
    Depths all;for(std::int32_t j=0;j<401;++j)for(std::int32_t i=0;i<401;++i)all[Key(i,j)]={1,0};
    CHECK(!Rebuild(v,m,fine,all,ov,om));
    std::vector<std::vector<std::uint32_t>> wide;
    CHECK(Rebuild(v,m,fine,all,ov,wide));
    CHECK(ov.size()>kMaxVertices && *std::max_element(wide[0].begin(),wide[0].end())==ov.size()-1);
}


// SurfaceIndex::At gives SurfaceOn's answer over every mesh, bit for bit: on a jittered grid, on long thin slivers and
// overlapping triangles in a second mesh, on a dug mesh (Rebuild's output), at random points, on vertices and on
// edges (where OnTriangle's tolerance decides).
static std::uint32_t g_rng=12345u;
static float Rnd(float lo,float hi){ g_rng=g_rng*1664525u+1013904223u; return lo+(hi-lo)*static_cast<float>(g_rng>>8)/16777216.0f; }
static bool AllOn(const std::vector<Vertex>& v,const std::vector<std::vector<std::uint16_t>>& m,float x,float z,float* y) {
    bool any=false;
    for(const auto& idx:m){float h=0;if(SurfaceOn(v,idx,x,z,&h) && (!any || h<*y)){*y=h;any=true;}}
    return any;
}
static void CheckIndex(const std::vector<Vertex>& v,const std::vector<std::vector<std::uint16_t>>& m,float lo,float hi) {
    SurfaceIndex si;si.Build(v,m);
    CHECK(si.nx>0 && si.nz>0);
    int bad=0,on=0;
    auto probe=[&](float x,float z) {
        float a=0,b=0;
        const bool ha=si.At(v,m,x,z,&a),hb=AllOn(v,m,x,z,&b);
        if(ha!=hb || (ha && std::memcmp(&a,&b,4)!=0))++bad;
        on+=hb;
    };
    for(int k=0;k<20000;++k)probe(Rnd(lo,hi),Rnd(lo,hi));
    for(const Vertex& p:v)probe(p.p[0],p.p[2]);
    for(const auto& idx:m)
        for(std::size_t t=0;t+2<idx.size();t+=3)
            for(int e=0;e<3;++e) {
                const float* a=v[idx[t+e]].p;const float* b=v[idx[t+(e+1)%3]].p;const float f=Rnd(0,1);
                probe(a[0]+f*(b[0]-a[0]),a[2]+f*(b[2]-a[2]));
                // just past the corner, inside OnTriangle's tolerance (1e-5 of the triangle) or just outside it
                const float size=std::fabs(b[0]-a[0])+std::fabs(b[2]-a[2]);
                for(const float o:{2e-6f,6e-6f,2e-5f})
                    for(int q=0;q<4;++q)probe(a[0]+((q&1) ? o : -o)*size,a[2]+((q&2) ? o : -o)*size);
            }
    CHECK(bad==0);
    CHECK(on>0);
    if(bad)std::printf("  SurfaceIndex: %d points differ from SurfaceOn\n",bad);
}
static void TestSurfaceIndex() {
    std::vector<Vertex> v;std::vector<std::vector<std::uint16_t>> m(2);
    const int n=40;
    for(int j=0;j<=n;++j)for(int i=0;i<=n;++i)
        v.push_back({{i*2.5f+(i%n ? Rnd(-0.6f,0.6f) : 0.0f),Rnd(-3,3),j*2.5f+(j%n ? Rnd(-0.6f,0.6f) : 0.0f)},{0,1,0}});
    for(int j=0;j<n;++j)for(int i=0;i<n;++i) {
        const auto at=[&](int a,int b){ return static_cast<std::uint16_t>(b*(n+1)+a); };
        m[0].insert(m[0].end(),{at(i,j),at(i,j+1),at(i+1,j+1),at(i,j),at(i+1,j+1),at(i+1,j)});
    }
    // slivers across the whole grid and overlapping big triangles, higher and lower
    for(int k=0;k<30;++k) {
        const std::uint16_t b=static_cast<std::uint16_t>(v.size());
        const float x=Rnd(0,100),z=Rnd(0,100);
        if(k%2){v.push_back({{0,Rnd(-5,5),z},{0,1,0}});v.push_back({{100,Rnd(-5,5),z+Rnd(-1e-2f,1e-2f)},{0,1,0}});v.push_back({{50,Rnd(-5,5),z+0.05f},{0,1,0}});}
        else {v.push_back({{x,Rnd(-5,5),z},{0,1,0}});v.push_back({{x+Rnd(5,40),Rnd(-5,5),z+Rnd(-5,5)},{0,1,0}});v.push_back({{x+Rnd(-5,5),Rnd(-5,5),z+Rnd(5,40)},{0,1,0}});}
        m[1].insert(m[1].end(),{b,static_cast<std::uint16_t>(b+1),static_cast<std::uint16_t>(b+2)});
    }
    // a vertical triangle and an index past the vertices: never on
    v.push_back({{10,0,10},{0,1,0}});v.push_back({{10,5,10},{0,1,0}});v.push_back({{20,0,20},{0,1,0}});
    const std::uint16_t e=static_cast<std::uint16_t>(v.size());
    m[1].insert(m[1].end(),{static_cast<std::uint16_t>(e-3),static_cast<std::uint16_t>(e-2),static_cast<std::uint16_t>(e-1),0,1,e});
    CheckIndex(v,m,-5.0f,105.0f);
    // a dug mesh
    Depths d;Params p;Blast b{{50,0,50},8,1000};
    Grid g{0,0,0.5f,0.5f,201,201};
    Dig(d,g,b,CentreDepth(b,p,0),[&](float x,float z,float* y){return AllOn(v,m,x,z,y);},
        [](float,float){return false;});
    std::vector<Vertex> ov;std::vector<std::vector<std::uint16_t>> om;
    CHECK(!d.empty() && Rebuild(v,m,g,d,ov,om));
    CheckIndex(ov,om,-5.0f,105.0f);
    // nothing to index: never on
    SurfaceIndex none;none.Build({},{});
    float y=0;
    CHECK(!none.At(v,m,1,1,&y));
}

static void TestLeafQueries() {
    std::vector<LeafBounds> boxes{{-20,-20,180,180},{5,0,5,200}};
    for(int z=0;z<12;++z)for(int x=0;x<12;++x) {
        const float a=x*10.f,b=z*10.f;
        boxes.push_back({a-0.001f,b-0.001f,a+10.001f,b+10.001f});
    }
    LeafBoundsIndex index(boxes);
    for(int z=-25;z<205;z+=5)for(int x=-25;x<205;x+=5) {
        std::vector<std::size_t> actual,expected;
        float px=static_cast<float>(x),pz=static_cast<float>(z);
        index.At(px,pz,[&](std::size_t k){actual.push_back(k);});
        for(std::size_t k=0;k<boxes.size();++k)if(boxes[k].Contains(px,pz))expected.push_back(k);
        std::sort(actual.begin(),actual.end());
        CHECK(actual==expected);
    }
    // Tiles contain only original model heights. Repeated misses stay misses too, and an evicted tile or a new
    // field never hands the next query an old height.
    GridSurfaceCache cache;cache.Reset({0,0,1,1,1024,128});
    int calls=0;
    const auto one=[&]{++calls;return 1.0f;};
    const auto two=[&]{++calls;return 2.0f;};
    CHECK(cache.At(0,0,one)==1 && cache.At(0,0,two)==1 && calls==1);
    CHECK(cache.At(1,0,[&]{++calls;return INFINITY;})==INFINITY && cache.At(1,0,two)==INFINITY && calls==2);
    CHECK(cache.At(512,0,two)==2 && cache.At(0,0,one)==1 && calls==4);
    cache.Reset({0,0,1,1,9,9});
    CHECK(cache.At(0,0,two)==2 && cache.At(8,8,one)==1 && calls==6);
}

// A cave: a floor (y 0) and a ceiling (y 10) over the same 20 x 20 m, the field under the floor. The ground is the
// lowest layer (SurfaceIndex::At, IsGround): a blast on the floor sinks the floor, never the ceiling over it (IG_CAVE01
// 2026-12-02: the highest layer was taken for the ground, 15 m and more over the field: nothing dug).
static void TestLayers() {
    std::vector<Vertex> v={{{0,0,0},{0,1,0}},{{0,0,20},{0,1,0}},{{20,0,20},{0,1,0}},{{20,0,0},{0,1,0}},
                           {{0,10,0},{0,-1,0}},{{20,10,0},{0,-1,0}},{{20,10,20},{0,-1,0}},{{0,10,20},{0,-1,0}}};
    std::vector<std::vector<std::uint16_t>> m={{0,1,2,0,2,3},{4,5,6,4,6,7}};
    SurfaceIndex si;si.Build(v,m);
    float y=-1;
    CHECK(si.At(v,m,7,13,&y) && y==0.0f);
    CHECK(SurfaceOn(v,m[1],7,13,&y) && y==10.0f && SurfaceOn(v,m[0],7,13,&y) && y==0.0f);
    const auto lowest=[&](float x,float z,float* h){ return si.At(v,m,x,z,h); };
    CHECK(IsGround(v[0].p,v[1].p,v[2].p,lowest) && IsGround(v[0].p,v[2].p,v[3].p,lowest));
    CHECK(!IsGround(v[4].p,v[5].p,v[6].p,lowest) && !IsGround(v[4].p,v[6].p,v[7].p,lowest));
    const auto ground=[&](const float* a,const float* b,const float* c){ return IsGround(a,b,c,lowest); };
    Grid g{0,0,1,1,21,21};
    Depths d;Params p;Blast b{{10,0.5f,10},5,1000};
    const Changed c=Dig(d,g,b,CentreDepth(b,p,0),lowest,[](float,float){return false;});
    CHECK(c.points>0 && DepthOf(d,10,10)>0.0f);
    std::vector<Vertex> ov;std::vector<std::vector<std::uint16_t>> om;
    CHECK(Rebuild(v,m,g,d,ov,om,ground));
    CHECK(om[1]==m[1]);                                                    // the ceiling as it was
    CHECK(om[0]!=m[0] && SurfaceOn(ov,om[0],10,10,&y) && Near(y,-DepthOf(d,10,10),1e-3f));   // the floor sunk
    CHECK(SurfaceOn(ov,om[1],10,10,&y) && y==10.0f);
    // every triangle sunk (no ground told): the ceiling too, 10 m over the dug floor
    CHECK(Rebuild(v,m,g,d,ov,om) && om[1]!=m[1]);
    // a model block's mesh: a ceiling is kept, a floor cut
    mdb::Mesh src;
    src.stride=12;
    src.elems={{mdb::kFloat3,0,mdb::RoleOf("POSITION")}};
    for(const Vertex& q:v)src.bytes.insert(src.bytes.end(),reinterpret_cast<const unsigned char*>(q.p),reinterpret_cast<const unsigned char*>(q.p)+12);
    src.tris={4,5,6,4,6,7};
    const float t[12]={1,0,0, 0,1,0, 0,0,1, 0,0,0};
    const std::vector<Vertex> model=mdb::ModelVertices(src,t);
    mdb::Mesh out;
    CHECK(mdb::Cuttable(src) && RebuildMdb(src,model,t,g,d,out,ground) && out.tris==src.tris && out.bytes==src.bytes);
    src.tris={0,1,2,0,2,3};
    CHECK(RebuildMdb(src,model,t,g,d,out,ground) && out.tris!=src.tris);
}

// The Fmex's piece is told by its chunks, not its position: two FMBs at 0 0 0 (IG_HEIGEN507: the ground and four
// horizon tiles, 2026-12-02), each Fmex's copied chunks are one piece's leaves only.
static void TestFmbIsPiece() {
    Destruct d;
    Piece a{};a.kind=kPieceFmb;a.firstLeaf=0;a.leafCount=2;
    Piece b{};b.kind=kPieceFmb;b.firstLeaf=2;b.leafCount=1;
    d.pieces={a,b};
    d.leaves={{0,30,{0,0,0},{10,1,10}},{1,40,{10,0,0},{20,1,10}},{0,30,{500,0,0},{510,1,10}}};
    struct Chunk { std::uint32_t verts; float lo[3],hi[3]; bool copied; };
    std::vector<Chunk> fmbA={{30,{0,0,0},{10,1,10},true},{40,{10,0,0},{20,1,10},true}};
    std::vector<Chunk> fmbB={{30,{500,0,0},{510,1,10},true}};
    const auto of=[](const std::vector<Chunk>& f) {
        return [&f](std::uint32_t k,std::uint32_t* verts,float* lo,float* hi) {
            if(k>=f.size() || !f[k].copied)return false;
            *verts=f[k].verts;std::memcpy(lo,f[k].lo,12);std::memcpy(hi,f[k].hi,12);
            return true;
        };
    };
    CHECK(FmbIsPiece(d,d.pieces[0],of(fmbA)) && !FmbIsPiece(d,d.pieces[1],of(fmbA)));
    CHECK(!FmbIsPiece(d,d.pieces[0],of(fmbB)) && FmbIsPiece(d,d.pieces[1],of(fmbB)));
    fmbA[1].copied=false;CHECK(!FmbIsPiece(d,d.pieces[0],of(fmbA)));            // a leaf without its copy
    fmbA[1].copied=true;fmbA[1].verts=41;CHECK(!FmbIsPiece(d,d.pieces[0],of(fmbA)));   // another vertex count
    fmbA[1].verts=40;fmbA[1].hi[1]=1.02f;CHECK(!FmbIsPiece(d,d.pieces[0],of(fmbA)));  // another box
    fmbA[1].hi[1]=1.005f;CHECK(FmbIsPiece(d,d.pieces[0],of(fmbA)));                   // within 1 cm
    Piece blk=a;blk.kind=kPieceBlock;CHECK(!FmbIsPiece(d,blk,of(fmbA)));
    Piece past=a;past.leafCount=4;CHECK(!FmbIsPiece(d,past,of(fmbA)));
}

// ------------------------------------------------------------------------------------------- Havok shape trees
// One arena of fake game memory: a model's merged compound (what the game builds of a terrain piece's two MAD bodies,
// docs/re/map-redesign-re-underlay-crash.md §2.4) of instance 0 the ground compound (3 mesh instances) and instance 1 the
// underlay field at (-1000, 0, -1000). The runtime used to look for the field only as a body's top shape, so a field
// inside the compound was never found ("no height field underlay found", IG_CRATER601 2026-11-30).
struct Arena {
    std::vector<unsigned char> m=std::vector<unsigned char>(0x4000,0);
    std::size_t used=0;
    unsigned char* Take(std::size_t n){ used=(used+15)&~std::size_t{15}; unsigned char* p=m.data()+used; used+=n; return p; }
};
static unsigned char* MakeShape(Arena& a,std::uint8_t type,std::uint8_t dispatch) {
    unsigned char* s=a.Take(0xC0);
    s[hk::kShapeType]=type;s[hk::kShapeDispatch]=dispatch;
    return s;
}
static unsigned char* MakeCompound(Arena& a,std::int32_t n,std::uint8_t bits) {
    unsigned char* s=MakeShape(a,hk::kTypeCompound,hk::kDispatchComposite);
    unsigned char* inst=a.Take(static_cast<std::size_t>(n)*hk::kInstanceSize);
    const std::int64_t rel=inst-(s+hk::kCompoundRel);
    std::memcpy(s+hk::kCompoundRel,&rel,8);std::memcpy(s+hk::kCompoundCount,&n,4);s[hk::kShapeKeyBits]=bits;
    return s;
}
static unsigned char* Inst(unsigned char* compound,std::int32_t k) {
    std::int64_t rel;std::memcpy(&rel,compound+hk::kCompoundRel,8);
    return compound+hk::kCompoundRel+rel+static_cast<std::size_t>(k)*hk::kInstanceSize;
}
static void SetInst(unsigned char* inst,const unsigned char* child,float tx,float ty,float tz,const float q[4],std::uint16_t flags) {
    std::memcpy(inst+hk::kInstanceQuat,q,16);
    const float t[4]={tx,ty,tz,0.0f};std::memcpy(inst+hk::kInstancePos,t,12);
    const float one[4]={1,1,1,0};std::memcpy(inst+hk::kInstanceScale,one,16);
    std::memcpy(inst+hk::kInstanceFlags,&flags,2);
    const std::int64_t rel=child ? child-(inst+hk::kInstanceShape) : 0;
    std::memcpy(inst+hk::kInstanceShape,&rel,8);
}
static std::uint16_t Flags(const unsigned char* inst){ std::uint16_t f;std::memcpy(&f,inst+hk::kInstanceFlags,2);return f; }

static void TestShapeTree() {
    Arena a;
    const float qi[4]={0,0,0,1};
    const std::uint8_t kMesh=9,kField=13;
    unsigned char* mesh[3];
    for(auto& m:mesh)m=MakeShape(a,kMesh,hk::kDispatchComposite);
    unsigned char* field=MakeShape(a,kField,hk::kDispatchComposite);
    unsigned char* ground=MakeCompound(a,3,2);
    for(int k=0;k<3;++k)SetInst(Inst(ground,k),mesh[k],0,0,0,qi,hk::kInstanceEnabled);
    unsigned char* merged=MakeCompound(a,2,2);
    SetInst(Inst(merged,0),ground,0,0,0,qi,hk::kInstanceEnabled);
    SetInst(Inst(merged,1),field,-1000.0f,0.0f,-1000.0f,qi,hk::kInstanceEnabled|hk::kInstanceTranslated);
    const auto inArena=[&](const void* p,std::size_t n) {
        const auto* b=static_cast<const unsigned char*>(p);
        return b>=a.m.data() && b+n<=a.m.data()+a.m.size();
    };
    hk::Pose body;body.t[1]=-0.2f;

    // The field is found inside the merged compound, at the body's pose after its instance's.
    int fields=0,meshes=0;
    hk::Pose at;
    hk::FindLeaves(merged,body,inArena,[&](const unsigned char* s,const hk::Pose& p) {
        if(s==field){++fields;at=p;}
        else if(s[hk::kShapeType]==kMesh)++meshes;
    });
    CHECK(fields==1 && meshes==3);
    CHECK(Near(at.t[0],-1000.0f) && Near(at.t[1],-0.2f) && Near(at.t[2],-1000.0f) && !at.scaled);
    CHECK(Near(at.r[0],1.0f) && Near(at.r[5],1.0f) && Near(at.r[10],1.0f));
    // The old underlay had translation bytes but no translated bit. Its solver triangles stay
    // at the body origin. Do not hand the original terrain over to a field at the wrong site.
    SetInst(Inst(merged,1),field,-1000,0,-1000,qi,hk::kInstanceEnabled);
    const auto stale=hk::Compose(body,Inst(merged,1));
    CHECK(Near(stale.t[0],0) && Near(stale.t[1],-0.2f) && Near(stale.t[2],0));
    SetInst(Inst(merged,1),field,-1000,0,-1000,qi,hk::kInstanceEnabled|hk::kInstanceTranslated);
    // A field that is a body's own shape: the top itself.
    fields=0;
    hk::FindLeaves(field,body,inArena,[&](const unsigned char* s,const hk::Pose&){ fields+=s==field; });
    CHECK(fields==1);
    // A body turned 90 degrees about y (x -> -z, z -> x): the instance's offset turns with it.
    hk::Pose yaw;
    const float r[12]={0,0,-1,0, 0,1,0,0, 1,0,0,0};
    std::memcpy(yaw.r,r,sizeof r);
    hk::FindLeaves(merged,yaw,inArena,[&](const unsigned char* s,const hk::Pose& p){ if(s==field)at=p; });
    CHECK(Near(at.t[0],-1000.0f) && Near(at.t[2],1000.0f));
    CHECK(Near(at.r[2],-1.0f) && Near(at.r[8],1.0f));
    // The instance's own rotation (90 degrees about y as xyzw) composes with the body's.
    const float qy[4]={0.0f,std::sqrt(0.5f),0.0f,std::sqrt(0.5f)};
    SetInst(Inst(merged,1),field,-1000.0f,0.0f,-1000.0f,qy,hk::kInstanceEnabled|0x04);
    hk::FindLeaves(merged,body,inArena,[&](const unsigned char* s,const hk::Pose& p){ if(s==field)at=p; });
    CHECK(Near(at.r[0],0.0f) && Near(at.r[2],-1.0f) && Near(at.r[8],1.0f) && Near(at.r[10],0.0f));
    // A scaled instance is marked; a turned-off or free one is not walked.
    SetInst(Inst(merged,1),field,-1000.0f,0.0f,-1000.0f,qi,hk::kInstanceEnabled|hk::kInstanceScaled);
    hk::FindLeaves(merged,body,inArena,[&](const unsigned char* s,const hk::Pose& p){ if(s==field)at=p; });
    CHECK(at.scaled);
    SetInst(Inst(merged,1),field,-1000.0f,0.0f,-1000.0f,qi,0);
    fields=0;
    hk::FindLeaves(merged,body,inArena,[&](const unsigned char* s,const hk::Pose&){ fields+=s==field; });
    CHECK(fields==0);
    SetInst(Inst(merged,1),field,-1000.0f,0.0f,-1000.0f,qi,hk::kInstanceEnabled|hk::kInstanceTranslated);
    // Not a compound unless type 11 and dispatch 3 (a field of the old dispatch 4 is a leaf, not walked as a compound).
    unsigned char* odd=MakeCompound(a,1,1);
    odd[hk::kShapeDispatch]=4;
    const unsigned char* f0=nullptr;std::int32_t n0=0;unsigned b0=0;
    CHECK(!hk::Instances(odd,inArena,&f0,&n0,&b0));
    CHECK(hk::Instances(merged,inArena,&f0,&n0,&b0) && n0==2 && b0==2);

    // A ray's key through the merged compound: outer instance 0 (the ground compound), its instance 2.
    const std::uint32_t key=(0u<<30)|(2u<<28)|0x0FFFFFFFu;
    hk::KeyHit h;
    CHECK(hk::KeyToInstance(merged,key,field,inArena,&h) && h.inst==Inst(ground,2) && h.count==3 && h.index==2);
    // The outer instance is never what is turned off (the whole ground), nor the field.
    CHECK(!hk::KeyToInstance(merged,(1u<<30)|0x3FFFFFFFu,field,inArena,&h));
    CHECK(!hk::KeyToInstance(field,key,field,inArena,&h));
    // The MAD's own layout (the ground compound a body's top shape): its instance from the top bits.
    CHECK(hk::KeyToInstance(ground,(1u<<30)|0x3FFFFFFFu,field,inArena,&h) && h.inst==Inst(ground,1) && h.count==3 &&
          h.index==1);
    // An index past the count, a free slot, a turned-off ground compound: nothing.
    CHECK(!hk::KeyToInstance(ground,(3u<<30),field,inArena,&h));
    SetInst(Inst(ground,1),mesh[1],0,0,0,qi,hk::kInstanceEnabled|hk::kInstanceFree);
    CHECK(!hk::KeyToInstance(ground,(1u<<30),field,inArena,&h));
    SetInst(Inst(merged,0),ground,0,0,0,qi,0);
    CHECK(!hk::KeyToInstance(merged,key,field,inArena,&h));
    // A turned-off mesh instance is still named (the runtime skips what it turned off itself).
    SetInst(Inst(merged,0),ground,0,0,0,qi,hk::kInstanceEnabled);
    SetInst(Inst(ground,2),mesh[2],0,0,0,qi,0);
    CHECK(hk::KeyToInstance(merged,key,field,inArena,&h) && Flags(h.inst)==0);
}

// The real layout, from the game's own memory (EDF6.exe.188732.plugin.dmp, a hknpCompoundShape of 3 instances at
// 0x171a0ab95c0 and the IG_CRATER601 underlay hknpHeightFieldShape at 0x171a1c98540), byte for byte and at literal
// offsets, not through hk::: a wrong hk:: offset must fail here. Live round 3 (2026-12-01) found no field on any map:
// numShapeKeyBits was read at +0x14, which hknpShape's ctor zeroes (0xDFBDF1 writes the qword 1 at +0x10); the real one
// is the byte at +0x1C (the collector 0xDC5877 `movzx byte [r13+0x1c]`, the compound ctor 0xDC3DC7), 2 in this dump.
static void TestRealLayout() {
    std::vector<unsigned char> m(0x600,0);
    unsigned char* const cmp=m.data();
    static const unsigned char kRealHeader[0x60]={
        0x60,0x98,0x14,0x21,0xfd,0x7f,0x00,0x00, 0x60,0x03,0x00,0x00,0x00,0x00,0x00,0x00,
        0x03,0x00,0x00,0x00,0x00,0x00,0x00,0x00, 0x0b,0x03,0x04,0x00,0x02,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
        0xe0,0x00,0x00,0x00,0x00,0x00,0x00,0x00, 0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
        0xff,0xff,0xff,0xff,0x00,0x00,0x00,0x00, 0xd8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
        0x03,0x00,0x00,0x00,0x00,0x00,0x00,0x00, 0xff,0xff,0xff,0xff,0x03,0x00,0x00,0x00};
    static const unsigned char kRealInstance[0x40]={   // every instance of the dump: identity, flags 0xFFFF0040 at +0x1C
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x3f,
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,0xff,0xff,0x40,0x00,
        0x00,0x00,0x80,0x3f,0x00,0x00,0x80,0x3f, 0x00,0x00,0x80,0x3f,0xff,0xff,0xff,0xff,
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
    static const unsigned char kRealField[0x20]={    // the height field's head: type 13 at +0x18, dispatch 4, bits 19 at +0x1C
        0xe8,0xe6,0x14,0x21,0xfd,0x7f,0x00,0x00, 0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
        0x03,0x00,0x00,0x00,0x00,0x00,0x00,0x00, 0x0d,0x04,0x0c,0x00,0x13,0x00,0x00,0x00};
    std::memcpy(cmp,kRealHeader,sizeof kRealHeader);
    CHECK(cmp[0x14]==0 && cmp[0x1C]==2);         // the trap: +0x14 is always 0 in the game
    unsigned char* const inst=cmp+0x48+0xd8;     // the hkRelArray at +0x48: 0xd8 from itself
    unsigned char* const leaf[3]={cmp+0x200,cmp+0x300,cmp+0x400};
    std::memcpy(leaf[0],kRealField,sizeof kRealField);leaf[0][0x18]=9;leaf[0][0x19]=3;   // two ground meshes, then the field
    std::memcpy(leaf[1],kRealField,sizeof kRealField);leaf[1][0x18]=9;leaf[1][0x19]=3;
    std::memcpy(leaf[2],kRealField,sizeof kRealField);
    for(int k=0;k<3;++k) {
        unsigned char* i=inst+k*0x40;
        std::memcpy(i,kRealInstance,sizeof kRealInstance);
        const std::int64_t rel=leaf[k]-(i+0x30);  // the child: i64 from +0x30
        std::memcpy(i+0x30,&rel,8);
    }
    const auto readable=[&](const void* p,std::size_t n) {
        const auto* b=static_cast<const unsigned char*>(p);
        return b>=m.data() && b+n<=m.data()+m.size();
    };
    const unsigned char* f0=nullptr;std::int32_t n0=0;unsigned b0=0;
    CHECK(hk::Instances(cmp,readable,&f0,&n0,&b0) && f0==inst && n0==3 && b0==2);
    int fields=0,meshes=0;
    hk::FindLeaves(cmp,hk::Pose{},readable,[&](const unsigned char* s,const hk::Pose&) {
        if(s==leaf[2])++fields;
        else if(s[0x18]==9)++meshes;
    });
    CHECK(fields==1 && meshes==2);
    hk::KeyHit h;                                // the top 2 bits: instance 1
    CHECK(hk::KeyToInstance(cmp,(1u<<30)|0x3FFFFFFFu,leaf[2],readable,&h) && h.inst==inst+0x40 && h.count==3 &&
          h.index==1);
    CHECK(!hk::KeyToInstance(cmp,(2u<<30)|0x3FFFFFFFu,leaf[2],readable,&h));   // the field is never turned off
}

// v4: a model block piece indexes the meshes section, not the FMB leaves; an unknown kind is refused.
static void TestBlockPiece() {
    std::vector<unsigned char> f=MakeFile();
    MeshLeaf ml{};ml.object=1;ml.mesh=2;ml.verts=4;ml.indices=6;ml.stride=32;ml.topology=kTopologyList;ml.m[0]=ml.m[4]=ml.m[8]=1.0f;
    const std::uint32_t oMesh=static_cast<std::uint32_t>(f.size());
    const auto* b=reinterpret_cast<const unsigned char*>(&ml);f.insert(f.end(),b,b+sizeof ml);
    const std::uint32_t one=1,zero=0,block=kPieceBlock,two=2;
    std::memcpy(&f[0x60],&one,4);std::memcpy(&f[0x64],&oMesh,4);
    std::memcpy(&f[kHeader+0x30],&block,4);   // Piece::kind
    std::memcpy(&f[kHeader+0x10],&one,4);     // v13: one mesh, one hardness record
    Rehash(f);
    Destruct d;
    {auto g=f;std::memcpy(&g[kHeader+0x10],&two,4);Rehash(g);CHECK(Parse(g.data(),g.size(),d)==Load::range);}
    CHECK(Parse(f.data(),f.size(),d)==Load::ok);
    CHECK(d.meshes.size()==1 && d.pieces[0].kind==kPieceBlock && d.meshes[0].stride==32 && d.meshes[0].m[8]==1.0f);
    {std::vector<unsigned char> g=f;std::memcpy(&g[0x60],&zero,4);Rehash(g);CHECK(Parse(g.data(),g.size(),d)==Load::range);}
    {std::vector<unsigned char> g=f;std::memcpy(&g[kHeader+0x30],&two,4);Rehash(g);CHECK(Parse(g.data(),g.size(),d)==Load::range);}
    {std::vector<unsigned char> g=f;const std::uint32_t low=0x40;std::memcpy(&g[0x64],&low,4);Rehash(g);CHECK(Parse(g.data(),g.size(),d)==Load::range);}
}

// A block placed several times is one model per placement (pylib/map_clone.py): a copied mesh is a piece's only when
// its holder names the piece's model, the clone's own name and not its block's, nor another clone's.
static void TestBlockNames() {
    CHECK(ModelName(L"Fld_NW_Unit50_2000CV_edf6dig2.mdb")=="fld_nw_unit50_2000cv_edf6dig2");
    CHECK(ModelName(L"fld_a.mdb")=="fld_a");
    CHECK(ModelName(L"a.b.MDB")=="a.b");   // only the last dot
    CHECK(ModelName(L"noext")=="noext");
    CHECK(ModelName(L"")=="");
    MeshLeaf ml{};ml.verts=4;ml.indices=6;ml.stride=32;
    for(int a=0;a<3;++a){ml.lo[a]=-1.0f;ml.hi[a]=1.0f;}
    const float lo[3]={-1.0f,-1.0f,-1.005f},hi[3]={1.0f,1.008f,1.0f};
    CHECK(BlockMeshMatches("fld_a",ModelName(L"Fld_A.mdb"),4,6,32,lo,hi,ml));
    CHECK(BlockMeshMatches("fld_a_edf6dig1",ModelName(L"fld_a_edf6dig1.mdb"),4,6,32,lo,hi,ml));
    // the same mesh under another model: the block's own copy is not its clone's, nor one clone another's
    CHECK(!BlockMeshMatches("fld_a_edf6dig1",ModelName(L"fld_a.mdb"),4,6,32,lo,hi,ml));
    CHECK(!BlockMeshMatches("fld_a",ModelName(L"fld_a_edf6dig1.mdb"),4,6,32,lo,hi,ml));
    CHECK(!BlockMeshMatches("fld_a_edf6dig1",ModelName(L"fld_a_edf6dig2.mdb"),4,6,32,lo,hi,ml));
    CHECK(!BlockMeshMatches("",ModelName(L"fld_a.mdb"),4,6,32,lo,hi,ml));   // a piece name off the strings
    // the same model, another mesh of it: counts, stride, box (1 cm)
    CHECK(!BlockMeshMatches("fld_a","fld_a",5,6,32,lo,hi,ml));
    CHECK(!BlockMeshMatches("fld_a","fld_a",4,9,32,lo,hi,ml));
    CHECK(!BlockMeshMatches("fld_a","fld_a",4,6,28,lo,hi,ml));
    const float off_lo[3]={-1.0f,-1.02f,-1.0f};
    CHECK(!BlockMeshMatches("fld_a","fld_a",4,6,32,off_lo,hi,ml));
    const float nan_hi[3]={1.0f,NAN,1.0f};
    CHECK(!BlockMeshMatches("fld_a","fld_a",4,6,32,lo,nan_hi,ml));
}

// half <-> float: every finite half survives the round trip; rounding to nearest, ties to even; overflow to infinity.
static void TestHalf() {
    int bad=0;
    for(std::uint32_t h=0;h<0x10000u;++h) {
        if((h&0x7C00u)==0x7C00u && (h&0x3FFu))continue;   // NaN
        if(mdb::FloatToHalf(mdb::HalfToFloat(static_cast<std::uint16_t>(h)))!=h)++bad;
    }
    CHECK(bad==0);
    CHECK(mdb::FloatToHalf(1.0f)==0x3C00u);CHECK(mdb::FloatToHalf(-2.0f)==0xC000u);
    CHECK(mdb::FloatToHalf(65504.0f)==0x7BFFu);CHECK(mdb::FloatToHalf(65520.0f)==0x7C00u);
    CHECK(mdb::FloatToHalf(std::ldexp(1.0f,-24))==1u);CHECK(mdb::FloatToHalf(std::ldexp(1.0f,-25))==0u);
    CHECK(mdb::FloatToHalf(std::ldexp(3.0f,-25))==2u);                  // 1.5 units: ties to even
    CHECK(mdb::FloatToHalf(1.0f+std::ldexp(1.0f,-11))==0x3C00u);        // halfway 1 .. 1+2^-10: even
    CHECK(mdb::FloatToHalf(1.0f+std::ldexp(3.0f,-11))==0x3C02u);
    CHECK(mdb::FloatToHalf(std::ldexp(2047.0f,-25))==0x0400u);          // a subnormal that rounds up to the smallest normal
}

// A city block mesh: position float3 @0, normal half4 @12, texcoord float2 @20, BLENDINDICES ubyte4 @28 (stride 32), a
// 4 x 4 m square in its own space, the model turned 90 degrees about y and lifted 1 m (MeshLeaf::m).
static void TestRebuildMdb() {
    mdb::Mesh src;
    src.stride=32;
    src.elems={{mdb::kFloat3,0,mdb::RoleOf("POSITION")},{mdb::kHalf4,12,mdb::RoleOf("normal")},{mdb::kFloat2,20,mdb::RoleOf("texcoord")},
               {mdb::kUbyte4,28,mdb::RoleOf("BLENDINDICES")}};
    CHECK(src.elems[0].role==mdb::kPosition && src.elems[1].role==mdb::kNormal && src.elems[2].role==mdb::kOther);
    const float corners[4][2]={{0,0},{4,0},{4,4},{0,4}};
    for(const auto& c:corners) {
        unsigned char v[32]={};
        const float p[4]={c[0],0.0f,c[1],0.0f},n[4]={0,1,0,0},tc[4]={c[0]/4.0f,c[1]/4.0f,0,0};
        mdb::Write(v,src.elems[0],p);mdb::Write(v,src.elems[1],n);mdb::Write(v,src.elems[2],tc);
        v[28]=1;v[29]=2;v[30]=3;v[31]=4;
        src.bytes.insert(src.bytes.end(),v,v+32);
    }
    src.tris={0,1,2,0,2,3};
    CHECK(mdb::Cuttable(src));
    // local x -> model -z, local z -> model x; origin at model (10, 1, 20): the square covers x 10..14, z 16..20
    const float t[12]={0,0,-1, 0,1,0, 1,0,0, 10,1,20};
    const std::vector<Vertex> model=mdb::ModelVertices(src,t);
    CHECK(model.size()==4 && Near(model[1].p[2],16.0f) && Near(model[2].p[0],14.0f) && Near(model[0].p[1],1.0f));
    CHECK(Near(model[0].n[1],1.0f));
    Grid g{0,0,1,1,100,100};
    mdb::Mesh out;
    Depths none;
    CHECK(RebuildMdb(src,model,t,g,none,out));
    CHECK(out.tris==src.tris && out.bytes==src.bytes);
    Depths d;
    d[Key(12,18)]={2,0};
    CHECK(RebuildMdb(src,model,t,g,d,out));
    CHECK(out.tris.size()>=src.tris.size() && out.tris.size()%3==0 && out.Verts()>4);
    CHECK(std::memcmp(out.bytes.data(),src.bytes.data(),src.bytes.size())==0);   // the source's vertices first, as they were
    const std::vector<Vertex> om=mdb::ModelVertices(out,t);
    bool deepest=false,attrs=true,bounded=true;
    for(std::size_t v=0;v<om.size();++v) {
        const unsigned char* b=out.bytes.data()+v*32;
        float p[4],tc[4],n[4];
        mdb::Read(b,out.elems[0],p);mdb::Read(b,out.elems[2],tc);mdb::Read(b,out.elems[1],n);
        if(!Near(tc[0],p[0]/4.0f,1e-4f) || !Near(tc[1],p[2]/4.0f,1e-4f) || b[28]!=1 || b[31]!=4)attrs=false;
        if(om[v].p[1]<0.5f-1e-4f || om[v].p[1]>1.0f+1e-4f)bounded=false;
        if(Near(om[v].p[0],12.0f) && Near(om[v].p[2],18.0f)) {
            deepest=Near(om[v].p[1],0.5f);
            CHECK(n[1]>0.99f);                                // a symmetric pit: up at its bottom
        }
    }
    CHECK(deepest && attrs && bounded);
    // the xz area and the winding are kept; nothing outside the dug cells moved
    float area=0.0f,areaSrc=0.0f;
    auto signedArea=[](const std::vector<Vertex>& vs,const std::vector<std::uint16_t>& tr) {
        float a=0.0f;
        for(std::size_t k=0;k+2<tr.size();k+=3) {
            const float* A=vs[tr[k]].p;const float* B=vs[tr[k+1]].p;const float* C=vs[tr[k+2]].p;
            a+=(B[0]-A[0])*(C[2]-A[2])-(C[0]-A[0])*(B[2]-A[2]);
        }
        return a;
    };
    area=signedArea(om,out.tris);areaSrc=signedArea(model,src.tris);
    CHECK(Near(area,areaSrc,1e-3f) && std::fabs(areaSrc)>1.0f);
    for(std::size_t v=0;v<om.size();++v)
        if(std::fabs(om[v].p[0]-12.0f)>=1.0f-1e-4f || std::fabs(om[v].p[2]-18.0f)>=1.0f-1e-4f)CHECK(Near(om[v].p[1],1.0f));
    // a layout it cannot cut, a singular matrix: refused
    {mdb::Mesh bad=src;bad.elems[2].format=99;CHECK(!RebuildMdb(bad,model,t,g,d,out));}
    {const float s[12]={};CHECK(!RebuildMdb(src,model,s,g,d,out));}
    // New grid vertices are appended after the stock MDB vertices. A full stock buffer must still deform.
    mdb::Mesh full=src;
    full.bytes.resize(kMaxVertices*full.stride);
    auto fullModel=model;
    fullModel.resize(kMaxVertices);
    mdb::RenderMesh wide;
    CHECK(RebuildMdb(full,fullModel,t,g,d,wide));
    CHECK(wide.Verts()>kMaxVertices && *std::max_element(wide.tris.begin(),wide.tris.end())==wide.Verts()-1);
    // over an installed field 0.3 m under the mesh: the dug point on the field minus its depth, its neighbours on
    // the field, two points off the mesh where it was
    FieldHeights f;f.nx=g.nx;f.nz=g.nz;f.h.assign(static_cast<std::size_t>(g.nx)*static_cast<std::size_t>(g.nz),0.7f);
    const Carve mc{&f,nullptr};
    CHECK(RebuildMdb(src,model,t,g,d,out,EveryTriangle{},&mc));
    const std::vector<Vertex> carved=mdb::ModelVertices(out,t);
    bool pit=false,rim=false,away=true;
    for(const Vertex& v:carved) {
        if(Near(v.p[0],12.0f) && Near(v.p[2],18.0f))pit=Near(v.p[1],0.2f);
        if(Near(v.p[0],13.0f) && Near(v.p[2],18.0f))rim=Near(v.p[1],0.7f);
        if((Near(v.p[0],10.0f) || Near(v.p[0],14.0f)) && !Near(v.p[1],1.0f))away=false;
    }
    CHECK(pit && rim && away);
}

// The render over a crater is the collision's surface there: the field the installer laid (FieldHeights) minus the
// depths, on the collision's own triangles (FoldLerp); it fades back to the mesh within one quad of the dug points.
// Ground standing more than kGapMost off the field keeps its shape (its instance stays on); a layer over the ground
// near a dug point goes (its instance is turned off).
static void TestCarve() {
    // a 20 x 20 m slope y = 0.1 x, the field 0.4 m under it with a 0.3 m wave (rocks, kerbs: closable relief)
    std::vector<Vertex> v={{{0,0,0},{0,1,0}},{{0,0,20},{0,1,0}},{{20,2,20},{0,1,0}},{{20,2,0},{0,1,0}}};
    std::vector<std::vector<std::uint16_t>> m={{0,1,2,0,2,3}};
    Grid g{0,0,1,1,21,21};
    FieldHeights f;f.nx=21;f.nz=21;
    for(std::int32_t j=0;j<21;++j)for(std::int32_t i=0;i<21;++i)
        f.h.push_back(0.1f*static_cast<float>(i)-0.4f-0.3f*static_cast<float>((i+j)%2));
    Depths d;Params p;Blast b{{10,1,10},5,1000};
    DigGrid(d,g,b,CentreDepth(b,p,0),[&](std::int32_t i,std::int32_t j,float,float,float* y){return f.At(i,j,y);},
        [](float,float){return false;});
    CHECK(DepthOf(d,10,10)>0.0f && DepthOf(d,2,2)==0.0f);
    std::vector<Vertex> ov;std::vector<std::vector<std::uint16_t>> om;
    const Carve c{&f,nullptr};
    CHECK(Rebuild(v,m,g,d,ov,om,EveryTriangle{},&c));
    std::uint32_t rng=12345u;
    auto rnd=[&]{rng=rng*1664525u+1013904223u;return static_cast<float>(rng>>8)/16777216.0f;};
    int checked=0;
    for(int k=0;k<400;++k) {
        const float x=1.0f+18.0f*rnd(),z=1.0f+18.0f*rnd();
        const std::int32_t i=static_cast<std::int32_t>(std::floor(x)),j=static_cast<std::int32_t>(std::floor(z));
        float y=0.0f;
        CHECK(SurfaceOn(ov,om[0],x,z,&y));
        bool near=true,far=true;
        for(std::int32_t b2=j;b2<=j+1;++b2)for(std::int32_t a=i;a<=i+1;++a){near=near && NearDug(d,a,b2);far=far && !NearDug(d,a,b2);}
        const float u=x-static_cast<float>(i),w=z-static_cast<float>(j);
        if(near) {   // every corner near a dug point: exactly the collision
            float fy=0.0f;
            CHECK(FieldSurface(f,g,x,z,&fy));
            const float dy=FoldLerp(u,w,DepthOf(d,i,j),DepthOf(d,i+1,j),DepthOf(d,i,j+1),DepthOf(d,i+1,j+1));
            CHECK(Near(y,fy-dy,2e-3f));
            ++checked;
        } else if(far) {
            CHECK(Near(y,0.1f*x,2e-3f));   // the mesh as it was
        } else {
            float fy=0.0f;
            CHECK(FieldSurface(f,g,x,z,&fy) && y<=0.1f*x+2e-3f && y>=fy-2e-3f);   // between the two
        }
    }
    CHECK(checked>20);
    // standing 3 m off the field: the instance stays on, the mesh keeps its shape
    FieldHeights low=f;
    for(float& h:low.h)h-=3.0f;
    const Carve cl{&low,nullptr};
    CHECK(Rebuild(v,m,g,d,ov,om,EveryTriangle{},&cl) && ov.size()==v.size() && om[0]==m[0]);
    // Two ground triangles meet on a diagonal that reaches a basement on one side. A high corner must
    // not make that triangle reject the entire shared edge. The protected end stays on the original plane.
    FieldHeights mixed=f;
    std::unordered_set<std::uint32_t> seam;
    for(int j=0;j<=20;++j)for(int i=0;i<=20;++i) {
        if(i<4 && j>14)mixed.h[j*21+i]-=3.0f;
        if(i<=4 && j>=14)seam.insert(Key(i,j));
    }
    const Carve guarded{&mixed,nullptr,&seam};
    CHECK(Rebuild(v,m,g,d,ov,om,EveryTriangle{},&guarded));
    float leftY=0.0f,rightY=0.0f;
    CHECK(SurfaceOn(ov,om[0],9.999f,10.001f,&leftY) && SurfaceOn(ov,om[0],10.001f,9.999f,&rightY));
    CHECK(Near(leftY,rightY,0.01f) && leftY<0.7f);
    // a ledge over the ground (not IsGround) near the crater goes with its instance; with no field it is kept as before
    std::vector<Vertex> v2=v;
    for(const Vertex& q:v){Vertex r=q;r.p[1]+=1.0f;v2.push_back(r);}
    const std::vector<std::vector<std::uint16_t>> m2={{0,1,2,0,2,3},{4,5,6,4,6,7}};
    auto ground=[&](const float* a,const float*,const float*){ return a[1]<0.1f*a[0]+0.5f; };
    CHECK(Rebuild(v2,m2,g,d,ov,om,ground,&c) && om[1].empty() && !om[0].empty());
    CHECK(Rebuild(v2,m2,g,d,ov,om,ground) && om[1]==m2[1]);
    // a turned-off instance's box far from the crater (MarkBox): the render on the field there too, the depth 0
    std::unordered_set<std::uint32_t> closed;
    const float box[4]={1.5f,14.0f,4.0f,18.5f};   // grid points x 2..4, z 14..18
    MarkBox(g,box,closed);
    CHECK(closed.size()==15 && closed.count(Key(2,14)) && closed.count(Key(4,18)) && !closed.count(Key(1,14)) && !closed.count(Key(2,19)));
    const std::unordered_set<std::uint32_t> rim{Key(4,16),Key(10,8)};
    const Carve pinned{&f,&closed,&rim};
    CHECK(!pinned.Flat(d,4,16) && !pinned.Gone(d,4,16) && pinned.Flat(d,3,16));
    const Carve cb{&f,&closed};
    CHECK(Rebuild(v,m,g,d,ov,om,EveryTriangle{},&cb));
    float y=0.0f,fy=0.0f;
    CHECK(SurfaceOn(ov,om[0],3.3f,16.6f,&y) && FieldSurface(f,g,3.3f,16.6f,&fy) && Near(y,fy,2e-3f));
    CHECK(SurfaceOn(ov,om[0],0.5f,16.6f,&y) && Near(y,0.05f,2e-3f));   // past the box's fade
}

// The debug keys: every press read once, taken or said why not; the blast point: the crosshair's ground, else under the eye.
void TestDebugKeys() {
    using terraindig::KeyRead;
    bool was=false;
    CHECK(terraindig::ReadKey(false,true,false,was)==KeyRead::Up);
    CHECK(terraindig::ReadKey(true,true,false,was)==KeyRead::Pressed);
    CHECK(terraindig::ReadKey(true,true,false,was)==KeyRead::Held);   // held: one press, not one a frame
    CHECK(terraindig::ReadKey(false,true,false,was)==KeyRead::Up);
    CHECK(terraindig::ReadKey(true,false,false,was)==KeyRead::NotFront);
    CHECK(terraindig::ReadKey(true,true,false,was)==KeyRead::Held);    // brought to front still held: no second press
    CHECK(terraindig::ReadKey(false,true,true,was)==KeyRead::Up);
    CHECK(terraindig::ReadKey(true,true,true,was)==KeyRead::MapHolds);
    // ground: the plane y = 0 for |x| < 1000 (beyond: the void)
    int casts=0;
    auto ray=[&casts](const float* a,const float* b,float* hit) {
        ++casts;
        const float ground=0.0f;
        if(!(a[1]>ground && b[1]<ground))return -1.0f;
        const float t=(a[1]-ground)/(a[1]-b[1]);
        for(int k=0;k<3;++k)hit[k]=a[k]+(b[k]-a[k])*t;
        return std::fabs(hit[0])<1000.0f ? t : -1.0f;
    };
    float hit[3];
    {const float eye[3]={0.0f,10.0f,0.0f},dir[3]={0.6f,-0.8f,0.0f};   // down at 53 degrees: the crosshair's ground
     CHECK(terraindig::DebugAim(eye,dir,ray,hit)==terraindig::AimFrom::Crosshair && Near(hit[0],7.5f) && Near(hit[1],0.0f));}
    {const float eye[3]={423.1f,1.8f,66.7f},dir[3]={-0.36f,0.04f,0.93f};   // IG_CRATER601's live aim (VIEWDIAG): a hair up
     casts=0;
     CHECK(terraindig::DebugAim(eye,dir,ray,hit)==terraindig::AimFrom::UnderEye && casts==2);
     CHECK(Near(hit[0],423.1f) && Near(hit[1],0.0f) && Near(hit[2],66.7f));}
    {const float eye[3]={0.0f,10.0f,0.0f},dir[3]={1.0f,0.0f,0.0f};   // level: never meets the plane
     CHECK(terraindig::DebugAim(eye,dir,ray,hit)==terraindig::AimFrom::UnderEye && Near(hit[0],0.0f));}
    {const float eye[3]={1500.0f,10.0f,0.0f},dir[3]={1.0f,0.0f,0.0f};   // out over the void: none, said so
     CHECK(terraindig::DebugAim(eye,dir,ray,hit)==terraindig::AimFrom::None);}
}

static void TestBuildings() {
    using namespace buildingdata;
    Model model;
    // Two piers holding a wide roof; a small independent balcony sits over the right pier.
    model.parts={{{-3,0,-1},{-1,4,1},{-2,2,0},8,1},
                 {{1,0,-1},{3,4,1},{2,2,0},8,1},
                 {{-3,4,-1},{3,5,1},{0,4.5f,0},12,0},
                 {{1,4,1},{3,5,2},{2,4.5f,1.5f},2,0}};
    // Each pier carries the roof (or the balcony) on its own top face: bearing contacts, carrier first.
    model.links={{0,2,{-2,4,0},0,4,kACarriesB,4},{1,2,{2,4,0},4,4,kACarriesB,4},{1,3,{2,4,1.5f},8,4,kACarriesB,2}};
    model.supports={{-3,-1},{-1,-1},{-1,1},{-3,1},{1,-1},{3,-1},{3,1},{1,1},{1,1},{3,1},{3,2},{1,2}};
    const SupportRules rules;
    std::vector<std::uint8_t> active(4,1);
    CHECK(Unsupported(model,active,rules).empty());
    // The left pier gone: the roof still bears on the right one, but its mass centre is off that pier: it tips
    // over the pier's inner edge. The balcony stays on its pier.
    active[0]=0;
    auto falls=Unsupported(model,active,rules);
    CHECK(falls.size()==1 && falls[0].parts==std::vector<std::uint32_t>{2} && falls[0].tips && Near(falls[0].pivot[0],1) &&
          Near(falls[0].pivot[1],4));
    // A railing touches both the remaining pier and roof, but cannot brace the roof or change its mass centre.
    Model railing=model;
    railing.visualOnly={0,0,0,1};
    railing.parts[3].mass=0;
    railing.links.push_back({2,3,{0,4,0},0,0,kAttached,0});
    auto loose=Unsupported(railing,active,rules);
    CHECK(loose.size()==1 && loose[0].parts==std::vector<std::uint32_t>{2} && loose[0].tips &&
          Near(loose[0].centre[0],falls[0].centre[0]) && Near(loose[0].pivot[0],falls[0].pivot[0]));
    // The right pier gone instead: the roof tips the other way, and the balcony, carried by nothing, drops.
    active={1,0,1,1};
    falls=Unsupported(model,active,rules);
    CHECK(falls.size()==2 && falls[0].parts==std::vector<std::uint32_t>{3} && !falls[0].tips &&
          falls[1].parts==std::vector<std::uint32_t>{2} && falls[1].tips && Near(falls[1].pivot[0],-1));
    // A part already moving (or waiting in the collapse queue) is not active: it carries nothing.
    CHECK(Unsupported(model,{1,1,0,1},rules).empty());
    // Losing the off-diagonal pier leaves two diagonal pads. The corner (0,3) is inside their enclosing
    // rectangle but outside the load-bearing polygon. The pivot lies on its sloping edge.
    Model diagonal=model;
    diagonal.parts.push_back(model.parts[2]);
    diagonal.parts[4].centre[0]=0;diagonal.parts[4].centre[2]=3;
    diagonal.parts[2].anchored=1;
    diagonal.parts[2].centre[1]=1;
    diagonal.links={{0,4,{0,4,3},0,4,kACarriesB,1},{1,4,{0,4,0},4,4,kACarriesB,1},{2,4,{3,4,3},8,4,kACarriesB,1}};
    diagonal.supports={{-1,2.5f},{.5f,2.5f},{.5f,4},{-1,4},{0,0},{1,0},{1,1},{0,1},{3,3},{4,3},{4,4},{3,4}};
    CHECK(Unsupported(diagonal,{1,1,1,0,1},rules).empty());
    falls=Unsupported(diagonal,{0,1,1,0,1},rules);
    CHECK(falls.size()==1 && falls[0].tips && Near(falls[0].pivot[0],1) && Near(falls[0].pivot[2],2));

    model.anchors={{0,{-3,0,-1}},{0,{-3,0,1}},{1,{3,0,-1}},{1,{3,0,1}}};
    std::vector<std::uint8_t> all(4,1), east{0,0,1,1}, unsupported(4,0);
    CHECK(AnchorFractures(model,all,all,all).empty());
    auto groundFall=AnchorFractures(model,all,all,east);
    CHECK(groundFall.size()==1 && groundFall[0].tips && groundFall[0].parts.size()==4 && Near(groundFall[0].pivot[0],3));
    groundFall=AnchorFractures(model,all,east,unsupported);
    CHECK(groundFall.size()==1 && !groundFall[0].tips && groundFall[0].parts.size()==4);
    CHECK(AnchorFractures(model,all,unsupported,unsupported).empty());

    std::vector<unsigned char> bytes;
    auto word=[&](std::uint32_t n){const auto at=bytes.size();bytes.resize(at+4);std::memcpy(bytes.data()+at,&n,4);};
    auto records=[&](const auto& v){const auto at=bytes.size();const auto size=v.size()*sizeof(v[0]);
        bytes.resize(at+size);std::memcpy(bytes.data()+at,v.data(),size);};
    word(2);word(1);
    records(std::vector<Placement>{{13,0,{1,2,3},{0,90,0}},{51,0,{4,5,6},{0,45,0}}});
    word(4);word(3);word(12);word(4);
    auto wireParts=model.parts;
    wireParts[1].anchored|=2u<<8;       // stock 2/0 decorative piece, originally in the shared body
    wireParts[2].anchored|=0x102u<<8;   // already independently breakable in the source
    wireParts[3].anchored=2;wireParts[3].mass=0;  // an actual mesh with no native collision body
    records(wireParts);records(model.links);records(model.supports);records(model.anchors);
    Catalog catalog;
    CHECK(buildingdata::Parse(bytes.data(),bytes.size(),catalog));
    CHECK(catalog.Find(13) && catalog.Find(13)==catalog.Find(51) && !catalog.Find(12));
    const auto& decoded=*catalog.Find(13);
    CHECK(decoded.parts[1].anchored==model.parts[1].anchored && decoded.sourceModes[1]==2);
    CHECK(BodyMode(decoded.sourceModes[1],true)==0x102 && BodyMode(decoded.sourceModes[1],false)==2);
    CHECK(Independent(decoded.sourceModes[2]) && BodyMode(decoded.sourceModes[2],false)==0x102);
    CHECK(decoded.VisualOnly(3) && !decoded.VisualOnly(2) && decoded.parts[3].mass==0);
    // Preload phases (#114-#116): the descriptor after the ctor must name the draw group the records were filed in,
    // and show the authored mode only to the collision layers. The old order (authored from 0x15797A on) parts them
    // for an authored type 1 body: filed in +0xC0 (0x0102), looked up in +0x240.
    {
        using buildingdata::DrawGroup;using buildingdata::DrawGroupOf;using buildingdata::PreloadMode;
        using buildingdata::PreloadPhase;
        CHECK(DrawGroupOf(1)==DrawGroup::kType1 && DrawGroupOf(0x0103)==DrawGroup::kType3);
        CHECK(DrawGroupOf(0x0102)==DrawGroup::kRest && DrawGroupOf(0)==DrawGroup::kRest);
        CHECK(DrawGroupOf(BodyMode(1,true))!=DrawGroupOf(1));
        for(const std::uint16_t authored:{std::uint16_t{0},std::uint16_t{1},std::uint16_t{2},std::uint16_t{3},
                                          std::uint16_t{0x0101},std::uint16_t{0x0102},std::uint16_t{0x0103},
                                          std::uint16_t{0x0201}})
            for(const bool separate:{false,true}) {
                const auto filed=PreloadMode(authored,separate,PreloadPhase::kRecords);
                CHECK(PreloadMode(authored,separate,PreloadPhase::kBuilt)==filed);
                CHECK(DrawGroupOf(PreloadMode(authored,separate,PreloadPhase::kBuilt))==DrawGroupOf(filed));
                CHECK(PreloadMode(authored,separate,PreloadPhase::kLayers)==authored);
                CHECK(filed==BodyMode(authored,separate));
            }
    }
    CHECK(!buildingdata::Parse(bytes.data(),bytes.size()-1,catalog));
    bytes[40]=12;
    CHECK(!buildingdata::Parse(bytes.data(),bytes.size(),catalog));
    // v10 contact kinds: an attachment hangs a visual part on a solid one, without a support polygon or an area.
    const auto encoded=[&](const std::vector<buildingdata::Contact>& links){
        bytes.clear();word(1);word(1);
        records(std::vector<Placement>{{13,0,{1,2,3},{0,90,0}}});
        word(4);word(static_cast<std::uint32_t>(links.size()));word(12);word(4);
        records(wireParts);records(links);records(model.supports);records(model.anchors);
        return buildingdata::Parse(bytes.data(),bytes.size(),catalog);
    };
    auto links=model.links;
    links[0].kind=buildingdata::kACarriesB;links[0].area=4;links[1].kind=buildingdata::kBCarriesA;
    CHECK(encoded(links) && catalog.models[0].links[1].kind==buildingdata::kBCarriesA &&
          catalog.models[0].links[0].area==4);
    auto hung=links;hung.push_back({2,3,{0,4,0},0,0,buildingdata::kAttached,0});
    CHECK(encoded(hung));
    hung.back().count=4;CHECK(!encoded(hung));                                        // no support polygon
    hung.back()={0,2,{0,4,0},0,0,buildingdata::kAttached,0};CHECK(!encoded(hung));   // only a visual part hangs
    links[0].kind=4;CHECK(!encoded(links));
    links[0].kind=buildingdata::kSideContact;links[0].area=-1;CHECK(!encoded(links));
}

// A five storey tower: one column a storey, each carrying the next. Breaking the ground floor column leaves the four
// above it with nothing reaching the ground; they go as one group, which shatter mode releases storey by storey.
static void TestBuildingTower() {
    using namespace buildingdata;
    Model tower;
    for(int k=0;k<5;++k) {
        const float y=4.f*static_cast<float>(k);
        tower.parts.push_back({{0,y,0},{2,y+4,2},{1,y+2,1},8,k==0 ? 1u : 0u});
        if(k) {
            const auto first=static_cast<std::uint32_t>(tower.supports.size());
            tower.supports.insert(tower.supports.end(),{{0,0},{2,0},{2,2},{0,2}});
            tower.links.push_back({static_cast<std::uint32_t>(k-1),static_cast<std::uint32_t>(k),{1,y,1},first,4,kACarriesB,4});
        }
    }
    const SupportRules rules;
    std::vector<std::uint8_t> active(5,1);
    CHECK(Unsupported(tower,active,rules).empty());
    active[0]=0;
    const auto falls=Unsupported(tower,active,rules);
    CHECK(falls.size()==1 && falls[0].parts==(std::vector<std::uint32_t>{1,2,3,4}) && !falls[0].tips &&
          Near(falls[0].centre[1],12));
    const auto storeys=SplitByHeight(tower,falls[0],4.f);
    CHECK(storeys.size()==4);
    for(std::size_t k=0;k<storeys.size() && k<4;++k)
        CHECK(storeys[k].parts==std::vector<std::uint32_t>{static_cast<std::uint32_t>(k+1)} &&
              Near(storeys[k].centre[1],6.f+4.f*static_cast<float>(k)));
    // Storeys lower than the band (a generated building's: 2.8 m and more, most 3.0-3.4) still go one by one, lowest first,
    // no two at the same moment, all within 600 ms (up to 36 bands); low parts side by side or on each other go together.
    for(const float high:{2.8f,3.2f,3.99f,6.f})for(const int n:{3,6,12}) {
        Model low;
        Fragment above;
        for(int k=0;k<n;++k) {
            const float y=high*static_cast<float>(k);
            low.parts.push_back({{0,y,0},{9,y+high,9},{4.5f,y+high*0.5f,4.5f},8,k==0 ? 1u : 0u});
            if(k)above.parts.push_back(static_cast<std::uint32_t>(k));
        }
        const auto bands=SplitByHeight(low,above,4.f);
        CHECK(bands.size()==static_cast<std::size_t>(n-1));
        for(std::size_t b=0;b<bands.size();++b) {
            CHECK(bands[b].parts==std::vector<std::uint32_t>{static_cast<std::uint32_t>(b+1)});
            CHECK(BandDelayMs(b,bands.size())<=600 && (b==0 ? BandDelayMs(b,bands.size())==0 : BandDelayMs(b,bands.size())>BandDelayMs(b-1,bands.size())));
        }
    }
    // Tall ones, down to a slow frame: one storey a frame, the lowest first, the last within about a second at 60 fps; one
    // without room for its debris keeps those above it, not another building's.
    for(const std::size_t n:{std::size_t{36},std::size_t{37},std::size_t{40},std::size_t{64}})for(const double frame:{1000.0/60,33.3,100.0}) {
        std::vector<QueuedBand> queued;
        for(std::size_t b=0;b<n;++b)queued.push_back({1,BandDelayMs(n-1-b,n),n-1-b});   // as queued: not in order
        queued.push_back({2,0,0});
        std::vector<std::size_t> out;
        std::size_t next=0;
        double at=0;
        for(int k=0;k<500 && next<n;++k,at+=frame) {
            ReleaseBands(queued,static_cast<std::uint64_t>(at),out);
            const bool stuck=next==3 && at<700;
            std::size_t mine=0;
            for(auto i=out.rbegin();i!=out.rend();++i) {
                if(queued[*i].fall==2){CHECK(k==0);queued.erase(queued.begin()+static_cast<std::ptrdiff_t>(*i));continue;}
                ++mine;
                CHECK(queued[*i].band==next);
                if(!stuck)queued.erase(queued.begin()+static_cast<std::ptrdiff_t>(*i));
            }
            CHECK(mine<=1);
            if(mine && !stuck)++next;
        }
        CHECK(next==n);
        for(std::size_t b=1;b<n;++b)CHECK(static_cast<double>(BandDelayMs(b,n)-BandDelayMs(b-1,n))>=(n>36 ? 1000.0/60 : 17.0) && BandDelayMs(n-1,n)<=1100);
    }
    {
        Model bricks;
        Fragment all;
        for(std::uint32_t k=0;k<16;++k) {   // 1 m bricks, two a course
            const float x=static_cast<float>(k%2),y=static_cast<float>(k/2);
            bricks.parts.push_back({{x,y,0},{x+1,y+1,1},{x+0.5f,y+0.5f,0.5f},1,0});
            all.parts.push_back(k);
        }
        const auto bands=SplitByHeight(bricks,all,4.f);
        CHECK(bands.size()==2 && bands[0].parts.size()==8 && bands[1].parts.size()==8);
    }
    // The middle storey taken by the native alone (no support check then), then a part far from it: the check after
    // the second removal still releases everything above the first, the whole building being checked every time.
    active.assign(5,1);
    active[2]=0;
    active[4]=0;
    CHECK(Unsupported(tower,active,rules).size()==1 && Unsupported(tower,active,rules)[0].parts==std::vector<std::uint32_t>{3});
    // The anchored column itself falls once its ground is dug out from under it (`ground`, per anchor).
    tower.anchors={{0,{0,0,0}},{0,{2,0,2}}};
    active.assign(5,1);
    CHECK(Unsupported(tower,active,rules,{},{1,0}).empty());
    const auto dug=Unsupported(tower,active,rules,{},{0,0});
    CHECK(dug.size()==1 && dug[0].parts.size()==5);

    // Load: every column carries the storeys above it; an impact on a storey's column crushes the contact under it
    // (pancake) once it exceeds what that contact bears, and the column itself only far beyond that.
    active.assign(5,1);
    const auto carried=CarriedWeight(tower,active);
    CHECK(carried.size()==5 && Near(static_cast<float>(carried[0]),40) && Near(static_cast<float>(carried[2]),24) &&
          Near(static_cast<float>(carried[4]),8));
    // Strength 10 per m^2 on a 4 m^2 contact: 40. Storey 2 carries 24.
    auto load=ImpactLoad(tower,active,{},{},2,10,10.f,4.f);
    CHECK(load.broken.empty() && !load.crush);
    load=ImpactLoad(tower,active,{},{},2,30,10.f,4.f);
    CHECK(load.broken==std::vector<std::uint32_t>{1} && !load.crush);
    std::vector<std::uint8_t> broken(tower.links.size());
    broken[1]=1;
    const auto pancake=Unsupported(tower,active,rules,broken);
    CHECK(pancake.size()==1 && pancake[0].parts==(std::vector<std::uint32_t>{2,3,4}));
    load=ImpactLoad(tower,active,{},{},2,200,10.f,4.f);
    CHECK(load.broken==std::vector<std::uint32_t>{1} && load.crush);
    // The ground column is held by the ground: never its contacts, only a crushing impact (footprint 4 m^2 x 10 x 4).
    CHECK(ImpactLoad(tower,active,{},{},0,150,10.f,4.f).broken.empty() && !ImpactLoad(tower,active,{},{},0,150,10.f,4.f).crush);
    CHECK(ImpactLoad(tower,active,{},{},0,170,10.f,4.f).crush);
    // A part already gone, or a visual one, takes no load.
    active[2]=0;
    CHECK(ImpactLoad(tower,active,{},{},2,1000,10.f,4.f).broken.empty() && !ImpactLoad(tower,active,{},{},2,1000,10.f,4.f).crush);
}

// Side contacts hold a limited bending moment; an authored cantilever stands; a facade hung over the full height goes
// with the storeys it hangs on.
static void TestBuildingSideContacts() {
    using namespace buildingdata;
    Model m;
    m.parts={{{0,0,0},{2,4,2},{1,2,1},8,1},                 // 0: a column on the ground
             {{0,4,0},{6,5,2},{3,4.5f,1},6,0},              // 1: a slab on it, reaching 4 m past its edge
             {{2,1,0},{3,3,2},{2.5f,2,1},2,0}};             // 2: a sign hung on the column's side
    m.supports={{0,0},{2,0},{2,2},{0,2}};
    m.links={{0,1,{1,4,1},0,4,kACarriesB,4},{0,2,{2,2,1},0,0,kSideContact,1}};
    SupportRules rules;
    const std::vector<std::uint8_t> all(3,1);
    // The slab's mass centre was off its column in the intact building: an authored overhang, not a lost support.
    // The sign: 2 x (0.5 m lever + 1) = 3 <= 8 x 1 m^2.
    CHECK(Unsupported(m,all,rules).empty());
    rules.sideStrength=2.f;
    auto falls=Unsupported(m,all,rules);
    CHECK(falls.size()==1 && falls[0].parts==std::vector<std::uint32_t>{2} && !falls[0].tips);
    rules.sideStrength=0.f;
    CHECK(Unsupported(m,all,rules).size()==1);
    rules=SupportRules{};
    m.parts[2].mass=10;     // 10 x 1.5 > 8
    CHECK(Unsupported(m,all,rules).size()==1);
    m.parts[2].mass=2;
    // The column gone: the slab and the sign go, each on its own (they do not touch).
    falls=Unsupported(m,{0,1,1},rules);
    CHECK(falls.size()==2 && falls[0].parts==std::vector<std::uint32_t>{1} && falls[1].parts==std::vector<std::uint32_t>{2});

    // A facade over the full height: on the ground but not anchored, hung on two storeys by side contacts. It stands
    // with them and goes with them as one group when their column goes.
    Model f;
    f.parts={{{0,0,0},{2,4,2},{1,2,1},8,1},
             {{0,4,0},{2,8,2},{1,6,1},8,0},
             {{0,8,0},{2,12,2},{1,10,1},8,0},
             {{2,0,0},{2.3f,12,2},{2.15f,6,1},6,0}};
    f.supports={{0,0},{2,0},{2,2},{0,2}};
    f.links={{0,1,{1,4,1},0,4,kACarriesB,4},{1,2,{1,8,1},0,4,kACarriesB,4},
             {1,3,{2,6,1},0,0,kSideContact,3},{2,3,{2,10,1},0,0,kSideContact,3}};
    CHECK(Unsupported(f,{1,1,1,1},rules).empty());
    falls=Unsupported(f,{0,1,1,1},rules);
    CHECK(falls.size()==1 && falls[0].parts==(std::vector<std::uint32_t>{1,2,3}));
    CHECK(Unsupported(f,{1,0,0,1},rules).size()==1);   // the facade alone, nothing standing next to it
    // One storey left to hang on: 6 x (0.15 m + 1) = 6.9 <= 8 x 3 m^2 still holds it.
    CHECK(Unsupported(f,{1,1,0,1},rules).empty());
}

// The CrashModel request matrix of a moving part: the building's world matrix moved rigidly with the part's island.
// The input (the object's own matrix) is never written.
static void TestBuildingMoveMatrix() {
    using namespace buildingmotion;
    const float yaw=0.6f;
    float placed[16]={std::cos(yaw),0,-std::sin(yaw),0, 0,1,0,0, std::sin(yaw),0,std::cos(yaw),0, 10,2,-4,1};
    float copy[16];
    std::memcpy(copy,placed,sizeof copy);
    RigidMove move;
    move.from={11,3,-4};move.to={12,1,-3};move.rotation=Attitude({0.3f,0.2f,-0.4f});
    float moved[16];
    MoveMatrix(placed,move,moved);
    CHECK(std::memcmp(copy,placed,sizeof copy)==0);
    // Any local point: placed into the world by the moved matrix == moved after being placed (row vectors, w last).
    const auto apply=[](const float (&m)[16],Vec3 p) {
        return Vec3{p.x*m[0]+p.y*m[4]+p.z*m[8]+m[12],p.x*m[1]+p.y*m[5]+p.z*m[9]+m[13],p.x*m[2]+p.y*m[6]+p.z*m[10]+m[14]};
    };
    for(const Vec3 p:{Vec3{0,0,0},Vec3{1,2,3},Vec3{-4,0.5f,2}}) {
        const auto a=apply(moved,p),b=move.Point(apply(placed,p));
        CHECK(Near(a.x,b.x,1e-3f) && Near(a.y,b.y,1e-3f) && Near(a.z,b.z,1e-3f));
    }
    CHECK(moved[3]==0 && moved[7]==0 && moved[11]==0 && moved[15]==1);
    // No move (an island at rest where it was placed): the matrix itself.
    RigidMove still;still.from=still.to={10,2,-4};
    MoveMatrix(placed,still,moved);
    for(int k=0;k<16;++k)CHECK(Near(moved[k],placed[k]));
}

static void TestBuildingGroundIndex() {
    // The root of a stock building may extend several metres below its placement's grade.
    using buildingground::Support;
    CHECK(Support(-4.f,0.f,{-3.f,-3.75f},0.5f)==1);
    CHECK(Support(-4.f,0.f,{-3.f,-4.10f},0.5f)==1);
    CHECK(Support(-4.f,0.f,{-3.f,-4.25f},0.5f)==0);
    CHECK(Support(-4.f,0.f,{-7.f,-8.f},0.5f)==-1);  // another floor below the building
    CHECK(Support(-4.f,-3.f,{0.f,-5.f},0.5f)==-1);  // digging above an underground placement
    CHECK(Support(2.f,0.f,{0.f,-5.f},0.5f)==-1);    // an overhang with no original contact
    // NW_DANTI01 record 2948: actual seat at world Y=5, grade=6, rendered ground=6.
    // The MAD field is slightly lower. Four voxel layers leave contact, five remove it.
    constexpr float stockHeight=5.949646f;
    CHECK(Support(5.f,6.f,{stockHeight,stockHeight-1.f},0.5f)==1);
    CHECK(Support(5.f,6.f,{stockHeight,stockHeight-1.25f},0.5f)==0);
    const Grid grid{0,0,1,1,2,2};
    const auto sample=[](int i,int j) {
        constexpr float h[2][2]={{0,4},{2,8}};
        return buildingground::Heights{h[j][i],h[j][i]-(i==1 && !j ? 4.f : 0.f)};
    };
    buildingground::Heights heights{};
    CHECK(buildingground::FieldHeights(grid,.75f,.25f,sample,heights) && Near(heights.original,4.f) && Near(heights.current,2.f));
    CHECK(buildingground::FieldHeights(grid,.25f,.75f,sample,heights) && Near(heights.original,3.f) && Near(heights.current,3.f));
    CHECK(!buildingground::FieldHeights(grid,-.1f,0.f,sample,heights));
    Destruct d;
    buildingdata::Model m;
    m.anchors={{0,{1,0,0}},{0,{2,0,0}}};
    d.buildings.models.push_back(m);
    d.buildings.placements={{13,0,{2,3,4},{0,90,0}},{15,0,{1000,0,0},{0,0,0}}};
    Instance terrain{};terrain.wlo[0]=terrain.wlo[2]=-5;terrain.whi[0]=terrain.whi[2]=8;
    d.instances.push_back(terrain);
    buildingground::Index index(d);
    index.Mark(0,1,5,5);
    int points=0,delivered=0;
    auto probe=[&](buildingmotion::Vec3 a,float grade,const auto& surfaces) {
        ++points;CHECK(Near(a.x,2) && Near(a.y,3) && Near(grade,3));CHECK(surfaces==std::vector<unsigned>{0});
        return a.z>2.5f ? 0 : 1;
    };
    CHECK(index.Sample(probe));index.Mark(1,1,4,4); // another change while the first pass is in flight
    while(index.Sample(probe)){}
    CHECK(points==4);
    auto check=[&](unsigned record,const auto& was,const auto& now) {
        ++delivered;CHECK(record==13 && was==std::vector<std::uint8_t>({1,1}) && now==std::vector<std::uint8_t>({0,1}));
        return delivered>=2; // building loaded a frame later
    };
    index.Deliver(4,check);index.Deliver(4,check);index.Deliver(4,check);
    CHECK(delivered==2);
    index.Mark(1000,0,1002,1);
    while(index.Sample([](auto,float,const auto& list){CHECK(list.empty());return -1;})){}
    index.Deliver(4,check);CHECK(delivered==2); // unknown ground leaves the other building alone
    index.Reset();index.Mark(1,1,4,4);
    while(index.Sample(probe)){}
    index.Deliver(4,check);CHECK(delivered==3);
}
static void TestExtendedMap() {
    for(unsigned flags=0;flags<32;++flags) {
        const bool live=flags&1,keeps=flags&2,on=flags&4,host=flags&8,refused=flags&16;
        const auto route=Targets(live,keeps,on,host,refused);
        if(!on || !host || refused)CHECK(!route.placed && !route.streamed);
        else if(!live)CHECK(route.placed && !route.streamed);
        else if(!keeps)CHECK(!route.placed && route.streamed);
        else CHECK(route.placed && route.streamed);
    }
    PlacementFrame basis;
    CHECK(basis.AtHome());
    const float away[]={-2048.f,0.f,4096.f},back[]={2048.f,0.f,-4096.f};
    basis.MoveOrigin(away);
    float centre[]={4.5f,20.f,-9.75f};
    basis.ToLocal(centre);
    CHECK(centre[0]==-2043.5f && centre[1]==20.f && centre[2]==4086.25f);
    basis.ToRoom(centre,centre);
    CHECK(centre[0]==4.5f && centre[1]==20.f && centre[2]==-9.75f);
    // Frustum culling and uploaded positions must use the same shift, even
    // if the immutable redraw was produced under an older origin.
    using namespace crew::scars;
    const float identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    const Frustum view(identity,identity);
    auto patch=std::make_shared<Patch>();
    patch->Add({{2048.f,0.f,-4095.5f},2.f});
    patch->Add({{2048.5f,0.f,-4095.5f},2.f});
    patch->Add({{2048.f,.5f,-4095.5f},3.f});
    patch->indices={0,1,2};
    PlacedScar scar{patch,{}};
    CHECK(!view.Contains(*patch) && RoomFrustum(view,basis).Contains(*patch));
    const auto translated=scar.ForView(basis);
    CHECK(view.Contains(*translated) && translated==scar.ForView(basis));
    CHECK(translated->vertices[2].depth==3.f && translated->indices==patch->indices);
    CHECK(translated->lo[0]==0.f && translated->hi[0]==.5f && translated->lo[2]==.5f);
    CHECK(!translated->gpu && patch->lo[0]==2048.f);
    basis.MoveOrigin(back);
    scar.local.reset();
    CHECK(basis.AtHome() && scar.ForView(basis)==patch && !view.Contains(*scar.ForView(basis)));
    CHECK(translated->lo[0]==0.f && translated->lo[2]==.5f); // still in the draw queue
    basis.MoveOrigin(away);
    basis={}; // retry on the same map
    CHECK(basis.AtHome() && basis.Local(0,12.f)==12.f && basis.Room(2,23.f)==23.f);
    float original=77.f;
    CHECK(StreamMaterial(4.f,4.f,9.f,3,true,nullptr,.5f)==3);
    CHECK(StreamMaterial(10.f,4.f,9.f,3,true,nullptr,.5f)==-1);
    CHECK(StreamMaterial(4.f,4.f,9.f,3,true,&original,.5f)==-1 && original==77.f);
    CHECK(StreamMaterial(9.2f,4.f,9.f,3,true,&original,.5f)==3 && original==9.f);
    CHECK(StreamMaterial(235.f,4.f,9.f,3,false,nullptr,.5f)==3);
    CHECK(StreamMaterial(NAN,4.f,9.f,3,true,nullptr,.5f)==-1);
    CHECK(StreamMaterial(1.f,NAN,4.f,3,false,nullptr,.5f)==-1);
}
static void TestBodyGenerations() {
    unsigned char b[0xB0]{},shape[8]{},other[8]{};
    const auto set=[&](std::uint32_t id,std::uint32_t flags,const void* top){
        std::memcpy(b+0x50,&id,4);std::memcpy(b+0x54,&flags,4);std::memcpy(b+0x78,&top,sizeof top);
    };
    const auto live=[&](std::uint32_t id){return hk::SameBody(b,id);};
    constexpr std::uint32_t old=0xAB000007u,next=0xAC000007u;
    set(old,1,shape);
    const auto saved=hk::BodyIdAtSlot(b,7);
    CHECK(saved==old && hk::SameBody(b,saved,shape));
    CHECK(hk::BodyIdAtSlot(b,8)==hk::kInvalidBody && hk::BodyIdAtSlot(b,old)==hk::kInvalidBody);
    CHECK(!hk::SameBody(b,7) && !hk::SameBody(b,saved,other));
    CHECK(hk::TreeSlot(saved,live)==7 && hk::TreeSlot(7,live)==hk::kInvalidBody);
    set(next,1,shape); // allocator reused the shape address and the body slot
    CHECK(!hk::SameBody(b,saved,shape) && !hk::SameBody(b,saved) && hk::SameBody(b,next,shape));
    CHECK(hk::TreeSlot(saved,live)==hk::kInvalidBody && hk::TreeSlot(next,live)==7);
    set(next,0,shape);
    CHECK(!hk::SameBody(b,next) && hk::BodyIdAtSlot(b,7)==hk::kInvalidBody);
    set(0xABFFFFFFu,3,shape);
    CHECK(!hk::SameBody(b,0xABFFFFFFu) && !hk::SameBody(b,0xFFFFFFFFu));
    set(0,1,shape);
    CHECK(hk::SameBody(b,0,shape) && hk::TreeSlot(0,live)==0);
}

int main() {
    TestBodyGenerations();
    TestExtendedMap();
    TestBuildingGroundIndex();
    TestBuildings();
    TestBuildingTower();
    TestBuildingSideContacts();
    TestBuildingMoveMatrix();
    TestParse();
    TestProps();
    TestCover();
    TestFieldIs();
    TestDebugKeys();
    TestDominantLayer();
    TestDemolitionStrength();
    TestCrater();
    TestVoxelWork();
    TestDeepCrater();
    {
        using namespace crew::burrow;
        using namespace crew::plume;
        Route path{};
        CHECK(!Start(path,{0,0,0},{40,0,0},1,-1,true));
        CHECK(!Allows(kMetal,true) && !Allows(kWater,true) && !Allows(kRock,true));
        CHECK(!Allows(kConcrete,false) && Allows(kConcrete,true));
        for(bool hard:{false,true}) {
            CHECK(Start(path,{0,0,0},{40,0,0},1,kGrass,hard));
            int warning=0;
            bool pitchedDown=false,pitchedUp=false;
            for(int tick=0;tick<400 && path.phase!=Phase::done;++tick) {
                const auto prev=path.at;
                Step(path,[](float x,float,float&){return x<10 ? kSoil : x<16 ? kConcrete : kRock;});
                CHECK(std::fabs(prev.y-path.at.y)<.21f && std::fabs(prev.x-path.at.x)<.31f);
                const auto pose=Digging(path,1.f);
                pitchedDown|=pose.pitch<-.3f;pitchedUp|=pose.pitch>.8f;
                float mat[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
                PoseBody(mat,pose,1.f);
                for(int i=0;i<3;++i)for(int j=i;j<3;++j) {
                    float dot=0;
                    for(int k=0;k<3;++k)dot+=mat[4*i+k]*mat[4*j+k];
                    CHECK(std::fabs(dot-(i==j ? 1.f : 0.f))<1e-5f);
                }
                if(prev.x!=path.at.x)CHECK(path.at.y<=-3.f);
                if(path.phase==Phase::warning)++warning;
            }
            CHECK(pitchedDown && pitchedUp);
            CHECK(warning==60 && path.phase==Phase::done && path.at.y==0);
            const float edge=hard ? 16.f : 10.f;
            CHECK(path.at.x<edge && path.at.x>=edge-.31f);
        }
    }
    {
        crew::burrow::Debris burst{};
        crew::scars::Patch mesh;
        burst.Spray({0,0,0},3.f,false,17,true);
        burst.Spray({0,0,0},3.f,true,19,true);
        burst.Step(mesh);
        CHECK(mesh.vertices.size()==64*36);
        CHECK(mesh.vertices.front().depth<crew::scars::kSlab && mesh.vertices.back().depth>crew::scars::kSlab);
        for(int i=0;i<190;++i){mesh.vertices.clear();burst.Step(mesh);}
        CHECK(!burst.live && mesh.vertices.empty());
    }
    TestDeterminism();
    TestQuantize();
    TestRebuild();
    TestCarve();
    TestSurfaceIndex();
    TestLeafQueries();
    TestLayers();
    TestFmbIsPiece();
    TestShapeTree();
    TestRealLayout();
    TestBlockPiece();
    TestBlockNames();
    TestHalf();
    TestRebuildMdb();
    if(g_fail){std::printf("%d failed\n",g_fail);return 1;}
    std::printf("terrain_destruct: all passed\n");
    return 0;
}
