// Offline check of the GPU particle effects' pure half (src/gpufx/gpufx_sim.h): curves, the pool's budget and
// replacement, the step's physics, back-to-front ordering, the depth formulas against standard and reversed
// projections, the procedural smoke flipbook (clear tile borders, determinism, time), and the taken-over draws
// coalesced (gpufx_batch.h), the fill budget (ThinToBudget), the efs trails' quads (gpufx_trail.h) against the
// stock strips.
#include "gpufx/gpufx_batch.h"
#include "gpufx/gpufx_efs.h"
#include "gpufx/gpufx_efs_pool.h"
#include "gpufx/gpufx_layers.h"
#include "gpufx/gpufx_contacts.h"
#include "gpufx/gpufx_sim.h"
#include "gpufx/gpufx_trail.h"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

using namespace crew::gpufx;

static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)
static bool Near(float a,float b,float e=1e-4f) { return std::fabs(a-b)<=e; }

// A D3D-style row-vector perspective looking down -Z (as the engine's Commander view+0x60), standard or reversed depth.
static void Perspective(float p[16],float yScale,float aspect,float zn,float zf,bool reversed) {
    for(int i=0;i<16;++i)p[i]=0.0f;
    p[0]=yScale/aspect;p[5]=yScale;p[11]=-1.0f;
    if(!reversed){p[10]=zf/(zn-zf);p[14]=zn*zf/(zn-zf);}
    else {p[10]=zn/(zf-zn);p[14]=zn*zf/(zf-zn);}
}

static void Curves() {
    Curve c;c.Add(0.0f,0.0f).Add(0.1f,0.8f).Add(1.0f,0.0f);
    CHECK(Near(c.Eval(-1.0f),0.0f));CHECK(Near(c.Eval(0.05f),0.4f));CHECK(Near(c.Eval(0.1f),0.8f));
    CHECK(Near(c.Eval(0.55f),0.4f));CHECK(Near(c.Eval(2.0f),0.0f));
    CHECK(Near(Curve::Constant(3.0f).Eval(0.7f),3.0f));
    CHECK(Near(Curve{}.Eval(0.5f),0.0f));
    Curve full;for(int i=0;i<kKeys+3;++i)full.Add(static_cast<float>(i),1.0f);
    CHECK(full.n==kKeys);
}

static void Budget() {
    static Pool<8> pool;
    Desc d{};d.lifeMin=d.lifeMax=10.0f;
    const int id=pool.Register(d);
    CHECK(id==0);
    Rng rng(7);
    const float at[3]{},v[3]{};
    CHECK(pool.Spawn(5,at,v,rng)==-1);   // unknown desc
    for(int i=0;i<8;++i)CHECK(pool.Spawn(id,at,v,rng)>=0);
    CHECK(pool.Live()==8 && pool.Dropped()==0);
    pool.Step(5.0f);   // all half through
    int slot=pool.Spawn(id,at,v,rng);   // full: replaces the one nearest its end
    CHECK(slot>=0 && pool.Live()==8 && pool.Dropped()==1);
    // The new particle is the youngest: the next replacement must not take it.
    const int again=pool.Spawn(id,at,v,rng);
    CHECK(again>=0 && again!=slot && pool.Dropped()==2);
    pool.Step(5.5f);   // the 6 left from the first wave die (age 10.5 > 10)
    CHECK(pool.Live()==2);
    pool.Clear();
    CHECK(pool.Live()==0 && pool.Dropped()==0);
    for(int i=0;i<kDescs+2;++i)pool.Register(d);
    CHECK(pool.Register(d)==-1);
}

static void Physics() {
    static Pool<4> pool;
    Desc d{};d.lifeMin=d.lifeMax=100.0f;d.drag=0.5f;d.buoyancy=0.0f;d.windFollow=1.0f;d.spin=0.0f;
    const int id=pool.Register(d);
    Rng rng(1);
    const float at[3]{0,0,0},v[3]{10,0,0};
    pool.Spawn(id,at,v,rng);
    pool.SetWind(0.0f,0.0f,2.0f);
    // 1 s in 60 steps: the velocity relaxes towards the wind by (1-drag)^1 = 0.5 whatever the step count.
    for(int i=0;i<60;++i)pool.Step(1.0f/60.0f);
    Instance out[4];
    const int n=pool.Build(out,4,kFlipFrames);
    CHECK(n==1);
    // x: integral of 10*0.5^t over [0,1] = 10*(1-0.5)/ln2 = 7.213 (Euler: within 0.1)
    CHECK(Near(out[0].pos[0],7.213f,0.1f));
    // z: integral of 2*(1-0.5^t) = 2*(1-0.7213) = 0.557
    CHECK(Near(out[0].pos[2],0.557f,0.05f));
    // buoyancy: v_y += b*dt
    static Pool<2> rise;
    Desc b{};b.lifeMin=b.lifeMax=100.0f;b.drag=0.0f;b.buoyancy=2.0f;b.windFollow=0.0f;
    const int bid=rise.Register(b);
    const float zero[3]{};
    rise.Spawn(bid,zero,zero,rng);
    for(int i=0;i<100;++i)rise.Step(0.01f);
    rise.Build(out,2,1);
    CHECK(Near(out[0].pos[1],1.0f,0.03f));   // 0.5*2*1^2
    CHECK(Near(out[0].frame,0.0f));            // one frame: always 0
    // Life curves: size and alpha along the life fraction; the whole flipbook over the life when frameRate is 0.
    static Pool<2> life;
    Desc l{};l.lifeMin=l.lifeMax=2.0f;l.sizeMin=l.sizeMax=1.0f;l.size=Curve{};l.size.Add(0,1).Add(1,3);
    l.alpha=Curve{};l.alpha.Add(0,1).Add(1,0);l.frameRate=0.0f;
    const int lid=life.Register(l);
    life.Spawn(lid,zero,zero,rng);
    life.Step(1.0f);
    life.Build(out,2,kFlipFrames);
    CHECK(Near(out[0].size,2.0f));CHECK(Near(out[0].color[3],0.5f));CHECK(Near(out[0].frame,0.5f*(kFlipFrames-1)));
    life.Step(1.5f);
    CHECK(life.Live()==0);
}

static void Ordering() {
    // Identity view (looking down -Z): farther = more negative z, drawn first.
    float view[16]{};view[0]=view[5]=view[10]=view[15]=1.0f;
    Instance in[4]{};
    in[0].pos[2]=-5.0f;in[1].pos[2]=-50.0f;in[2].pos[2]=-5.0f;in[3].pos[2]=-20.0f;
    std::uint32_t order[4];float keys[4];
    SortBackToFront(in,4,view,true,order,keys);
    CHECK(order[0]==1 && order[1]==3 && order[2]==0 && order[3]==2);   // stable for the equal pair
    SortBackToFront(in,4,view,false,order,keys);
    CHECK(order[0]==0 && order[1]==2 && order[2]==3 && order[3]==1);
    // A translated view: the camera at z=+10 (view = translate -10): depths shift, order holds.
    view[14]=-10.0f;
    CHECK(Near(ViewZ(view,in[0].pos),-15.0f));
}

static void Depth() {
    for(int r=0;r<2;++r) {
        float p[16];Perspective(p,1.7f,16.0f/9.0f,0.5f,20000.0f,r==1);
        CHECK(ReversedDepth(p,true)==(r==1));
        for(float z:{-0.6f,-3.0f,-75.0f,-1500.0f,-15000.0f}) {
            const float d=DepthFromViewZ(p,z);
            CHECK(d>=0.0f && d<=1.0f);
            const float back=ViewZFromDepth(p,d);
            CHECK(Near(back,z,std::fabs(z)*5e-3f+1e-3f));
        }
        CHECK(Near(DepthFromViewZ(p,-0.5f),r==1 ? 1.0f : 0.0f,1e-5f));
        CHECK(Near(DepthFromViewZ(p,-20000.0f),r==1 ? 0.0f : 1.0f,1e-5f));
    }
}

static void Flipbook() {
    std::vector<std::uint8_t> a(static_cast<std::size_t>(kFlipSide)*kFlipSide*4),b(a.size());
    const auto t0=std::chrono::steady_clock::now();
    GenerateSmokeFlipbook(a.data());
    const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
    GenerateSmokeFlipbook(b.data());
    CHECK(a==b);
    const std::uint32_t h=Fnv(a.data(),a.size());
    std::printf("flipbook %dx%d, %d frames, %.0f ms, fnv %08X\n",kFlipSide,kFlipSide,kFlipFrames,ms,h);
    CHECK(h==0x9811A600u);   // the same bytes on every machine (a change to the generator changes this on purpose)
    CHECK(ms<2000.0);   // made once at plugin load on a worker thread
    // Every tile: a clear border of 2 px (no bleed between frames down to mip 4: 16 px tiles at mip 2 keep 0.5 px),
    // something drawn inside, and density not saturated everywhere.
    int empty=0;
    for(int f=0;f<kFlipFrames;++f) {
        const int ox=(f%kFlipGrid)*kFlipTile,oy=(f/kFlipGrid)*kFlipTile;
        unsigned border=0,sum=0,full=0;
        for(int y=0;y<kFlipTile;++y)for(int x=0;x<kFlipTile;++x) {
            const std::uint8_t alpha=a[(static_cast<std::size_t>(oy+y)*kFlipSide+static_cast<std::size_t>(ox+x))*4+3];
            const bool edge=x<2 || y<2 || x>=kFlipTile-2 || y>=kFlipTile-2;
            if(edge)border+=alpha;
            sum+=alpha;full+=alpha>=250;
        }
        CHECK(border==0);
        if(sum<kFlipTile*kFlipTile*8)++empty;   // mean alpha under 8/255
        CHECK(full<static_cast<unsigned>(kFlipTile*kFlipTile/2));
    }
    CHECK(empty==0);
    // Neighbouring frames are near each other (billowing, not flicker): mean absolute alpha change under 12/255.
    double change=0.0;
    for(int y=0;y<kFlipTile;++y)for(int x=0;x<kFlipTile;++x) {
        const auto at=[&](int f){const int ox=(f%kFlipGrid)*kFlipTile,oy=(f/kFlipGrid)*kFlipTile;
            return static_cast<int>(a[(static_cast<std::size_t>(oy+y)*kFlipSide+static_cast<std::size_t>(ox+x))*4+3]);};
        change+=std::abs(at(10)-at(11));
    }
    CHECK(change/(kFlipTile*kFlipTile)<12.0);
}

static void Determinism() {
    static Pool<64> p1,p2;
    Desc d{};
    const int i1=p1.Register(d),i2=p2.Register(d);
    Rng r1(42),r2(42);
    const float at[3]{1,2,3},v[3]{0,5,0};
    for(int i=0;i<64;++i){p1.Spawn(i1,at,v,r1);p2.Spawn(i2,at,v,r2);p1.Step(0.016f);p2.Step(0.016f);}
    Instance a[64],b[64];
    const int n1=p1.Build(a,64,kFlipFrames),n2=p2.Build(b,64,kFlipFrames);
    CHECK(n1==n2 && std::memcmp(a,b,sizeof(Instance)*static_cast<std::size_t>(n1))==0);
}

// The stock card: our corners land where the stock VS puts the same uv, for any turn; the stock grid table.
static void StockCard() {
    const float phi[4]={0.0f,1.5707963f,4.712389f,3.1415927f};          // stock corner k: uv (0,0) (1,0) (0,1) (1,1)
    const float cx[4]={-1.0f,1.0f,-1.0f,1.0f},cy[4]={1.0f,1.0f,-1.0f,-1.0f};   // ours, the same uv order
    for(float rot=-3.0f;rot<=3.0f;rot+=0.37f) {
        const float ours=StockRotToOurs(rot),s=std::sin(ours),c=std::cos(ours);
        for(int k=0;k<4;++k) {
            const float sx=std::sin(rot+phi[k]),sy=std::cos(rot+phi[k]);
            const float ox=(cx[k]*c-cy[k]*s)*0.70710678f,oy=(cx[k]*s+cy[k]*c)*0.70710678f;
            CHECK(Near(sx,ox,1e-4f) && Near(sy,oy,1e-4f));
        }
    }
    // Upright at stock rot -pi/4: uv (0,0) top left.
    CHECK(Near(StockRotToOurs(-0.78539816f),0.0f));
    CHECK(StockGrid(1)==1 && StockGrid(2)==1 && StockGrid(4)==2 && StockGrid(9)==3 && StockGrid(16)==4);
    CHECK(StockGrid(0)==0 && StockGrid(3)==0 && StockGrid(8)==0 && StockGrid(25)==0);
}

// The War Thunder style layers: which events make which layers, the counts' lod, the lifetimes, the budget.
static void Layers() {
    static Pool<4096> pool;
    const LayerDescs l=RegisterLayers(pool);
    CHECK(l.gunDust>=0 && l.gunDust!=l.groundDust);
    const Desc* gunDust=pool.DescAt(l.gunDust);
    if(gunDust) {
        const auto opacity=[&](float t) {
            return PuffOpacity(gunDust->alpha.Eval(t),gunDust->size.Eval(t),1.f,gunDust->opticalMass);
        };
        const auto opticalMass=[&](float t) {
            const float radius=gunDust->size.Eval(t);
            return -radius*radius*std::log1p(-opacity(t));
        };
        CHECK(opticalMass(.30f)<1.1f*opticalMass(.05f));
        CHECK(opticalMass(.60f)<opticalMass(.30f));
        CHECK(opacity(.30f)<pool.DescAt(l.groundDust)->alpha.Eval(.30f)*.3f);
        CHECK(opacity(.05f)>.59f && opacity(.05f)<.64f && opacity(.3f)>.12f && opacity(.3f)<.14f);
        CHECK(l.gas>=0 && l.gas!=l.muzzleSmoke && l.gas!=l.gunDust);
        const auto* gas=pool.DescAt(l.gas);
        CHECK(gas && gas->lifeMin>=.2f && gas->lifeMax*2.f<=.6f && gas->opticalMass>0.f);
        const auto* smoke=pool.DescAt(l.muzzleSmoke);
        CHECK(smoke && smoke->lifeMin>=2.f && smoke->lifeMax<=5.f);
        if(smoke) {
            const auto visible=[&](float age,float spread) {
                return PuffOpacity(smoke->alpha.Eval(age),smoke->size.Eval(age),spread,smoke->opticalMass);
            };
            CHECK(visible(.025f,1.f)>.37f && visible(.025f,1.f)<.43f);
            CHECK(visible(.18f,1.f)<.12f && visible(.5f,1.f)>.01f && visible(1.f,1.f)==0.f);
            // Scattering over twice the radius keeps the same optical mass.
            const float tau=-std::log1p(-visible(.18f,1.f));
            CHECK(Near(-4.f*std::log1p(-visible(.18f,2.f)),tau));
            CHECK(Near(PuffOpacity(.8f,1.8f,2.f,0.f),.2f)); // unaffected legacy emitter
        }
        CHECK(DustLifetime(true,false,0.f)>DustLifetime(false,false,0.f));
        CHECK(DustLifetime(true,false,.8f)<DustLifetime(true,false,.2f));
        CHECK(DustLifetime(false,true,0.f)<DustLifetime(false,false,0.f));
        CHECK(DustLifetime(true,false,0.f)*gunDust->lifeMax<=15.f);
    }
    CHECK(l.Ready() && l.flash==0 && l.bigDust==9 && l.collapseDust==10);
    Rng rng(11);
    ShotEvent rifle{{0.0f,1.5f,0.0f},{0.0f,0.0f,1.0f},0.0f,0.0f,false};
    CHECK(SpawnShot(pool,l,rng,rifle,1.0f)==0 && pool.Live()==0);   // a small arm makes nothing
    ShotEvent tank{{0.0f,2.5f,0.0f},{0.0f,0.0f,1.0f},10.0f,0.0f,true};
    ShotEvent malformed=tank;
    malformed.dir[2]=0.f;CHECK(!PrepareShot(malformed));
    malformed.dir[2]=std::numeric_limits<float>::infinity();CHECK(!PrepareShot(malformed));
    malformed.dir[2]=3.f;malformed.pos[1]=std::numeric_limits<float>::quiet_NaN();CHECK(!PrepareShot(malformed));
    malformed.pos[1]=2.f;CHECK(PrepareShot(malformed) && Near(malformed.dir[2],1.f));
    const ShotCounts tc=CountShot(tank,1.0f);
    CHECK(tc.flash==8 && tc.ring==14 && tc.dust==18 && tc.smoke==5);
    ShotEvent rapid=tank;rapid.rapid=true;rapid.blast=2.f;
    CHECK(ShotScale(rapid)<ShotScale(tank) && CountShot(rapid,1.f).flash>0);
    CHECK(CountShot(rapid,1.f).smoke<tc.smoke && CountShot(rapid,1.f).ring==0);
    rapid.repeat=true;
    const ShotCounts repeat=CountShot(rapid,1.f);
    CHECK(repeat.flash>0 && repeat.smoke+repeat.ring+repeat.dust==0);
    ShotEvent electric=tank;electric.rail=true;
    CHECK(CountShot(electric,1.f).smoke==0 && CountShot(electric,1.f).flash>tc.flash);
    CHECK(CountShot(electric,0.f).flash==0);
    ShotEvent buried=tank;buried.ground=3.f;
    CHECK(CountShot(buried,1.f).dust==0);
    CHECK(SpawnShot(pool,l,rng,rapid,1.f)==repeat.flash);
    pool.Step(0.2f);
    CHECK(pool.Live()==0);
    pool.Clear();
    ShotEvent high=tank;high.pos[1]=30.0f;
    CHECK(CountShot(high,1.0f).dust==0);   // no dust ring off the ground
    ShotEvent launcher=tank;launcher.vehicle=false;
    const ShotCounts lc=CountShot(launcher,1.0f);
    CHECK(lc.flash==0 && lc.ring==0 && lc.dust==0 && lc.smoke==6);
    // A rail or tube launch (a missile, a rocket): its tube's backblast on the ground only, no flash, no ring.
    ShotEvent tube=tank;tube.launch=true;
    const ShotCounts uc=CountShot(tube,1.0f);
    CHECK(uc.flash==0 && uc.ring==0 && uc.dust==10 && uc.smoke==6);
    ShotEvent rail=tube;rail.pos[1]=300.0f;
    const ShotCounts rc=CountShot(rail,1.0f);
    CHECK(rc.flash+rc.ring+rc.dust+rc.smoke==0);
    // The shot's size: a tank's APFSDS (no burst, 350) as its HE; an autocannon's AP too small; a launch by its burst.
    bool launch=true;
    CHECK(Near(ShotPower(0.0f,350.0f,18.0f,true,launch),8.75f) && !launch);
    CHECK(ShotPower(0.0f,40.0f,4.0f,true,launch)<kCannonBlast && !launch);
    CHECK(Near(ShotPower(0.0f,1000.0f,18.0f,false,launch),0.0f));   // a hand-held rifle: never by its damage
    CHECK(Near(ShotPower(10.0f,500.0f,0.3f,true,launch),10.0f) && launch);
    const ShotCounts far=CountShot(tank,0.25f);
    CHECK(far.ring<tc.ring && far.smoke<tc.smoke && far.smoke>=3);
    CHECK(Near(LodGrow(1.0f),1.0f) && Near(LodGrow(0.25f),2.0f) && Near(LodGrow(0.01f),LodGrow(0.2f)));
    // the long-lived blast layers' size unit: linear to 6 m, then a square root (a 15 m rocket 9.5, a 40 m shell 15.5),
    // never under 1; the short-lived layers' is linear, 1-40 m
    CHECK(Near(BlastScale(0.5f),1.0f) && Near(BlastScale(6.0f),6.0f) && Near(BlastScale(24.0f),12.0f) && BlastScale(40.0f)<16.0f);
    CHECK(Near(BlastNearScale(0.5f),1.0f) && Near(BlastNearScale(24.0f),24.0f) && Near(BlastNearScale(100.0f),40.0f));
    // the stock size units: Explosion radius / 5, Explosion_Big radius / 70
    CHECK(Near(ExplosionRadius(1.0f),5.0f) && Near(ExplosionBigRadius(1.0f),70.0f));
    // One spawn's own life: a scale over the desc's, never under 0.05 s; the default leaves it.
    {
        static Pool<4> lives;
        Desc d{};d.lifeMin=d.lifeMax=1.0f;
        const int id=lives.Register(d);
        const float at[3]{};
        lives.Spawn(id,at,at,rng);lives.Spawn(id,at,at,rng,1.0f,0.5f);lives.Spawn(id,at,at,rng,1.0f,0.001f);
        CHECK(lives.Live()==3);
        lives.Step(0.06f);CHECK(lives.Live()==2);
        lives.Step(0.5f);CHECK(lives.Live()==1);
        lives.Step(0.5f);CHECK(lives.Live()==0);
    }
    const int made=SpawnShot(pool,l,rng,tank,1.0f);
    CHECK(tc.gas==2 && uc.gas==0 && CountShot(electric,1.f).gas==0 && lc.gas==0);
    CHECK(made==tc.flash+tc.ring+tc.dust+tc.smoke+tc.gas && pool.Live()==made);
    // The flash and the ring are gone within a second; separate ground dust from smoke before testing its 3-5 s lifetime.
    pool.Step(1.0f);
    CHECK(pool.Live()==tc.dust+tc.smoke);
    pool.Step(5.1f);
    CHECK(pool.Live()==0);
    pool.Clear();
    ShotEvent sand=tank;sand.dustLife=DustLifetime(true,false,0.f);
    SpawnShot(pool,l,rng,sand,1.f);
    pool.Step(6.f);
    CHECK(pool.Live()==tc.dust);   // long-lived sand, smoke already gone
    pool.Step(7.f);CHECK(pool.Live()==0);
    pool.Clear();
    ShotEvent raised=tank;raised.ground=-100.f;
    SpawnShot(pool,l,rng,raised,1.f);
    pool.Step(2.9f);
    CHECK(pool.Live()==tc.smoke);
    std::vector<Instance> out(4096);
    int n=pool.Build(out.data(),4096,1);
    float low=1e9f;
    for(int i=0;i<n;++i)low=(std::min)(low,out[static_cast<std::size_t>(i)].pos[1]);
    CHECK(n==tc.smoke && low>2.5f);   // risen
    pool.Step(2.2f);
    CHECK(pool.Live()==0);
    pool.Clear();

    // A deck above the sea stays dry, suspended blasts never eject soil. An
    // armour hit keeps its own normal. Pellet clusters count just once per face.
    {
        CHECK(!contact::Wet(0.3f,1.0f,true,0.3f,true,0.0f));
        CHECK(contact::Wet(0.3f,1.0f,true,-0.2f,true,0.0f));
        CHECK(!contact::Wet(10.0f,1.0f,false,0.0f,true,0.0f));
        const float point[3]{0,0,0},normal[3]{0,-2,0},velocity[3]{4,-1,0};
        contact::Strike hit{};
        CHECK(!contact::Capture(hit,point,point,velocity,true,false));
        CHECK(contact::Capture(hit,point,normal,velocity,true,false));
        CHECK(Near(hit.normal[1],1.0f) && contact::Dot(hit.normal,hit.incoming)<0.0f);
        contact::Queue queue;
        CHECK(queue.Add(hit));
        hit.heavy=true;
        CHECK(queue.Add(hit) && queue.count==1 && queue.hits[0].heavy);
        hit.ricochet=true;
        CHECK(queue.Add(hit) && queue.count==1 && queue.hits[0].ricochet);
        hit.ricochet=false;
        CHECK(queue.Add(hit) && queue.hits[0].ricochet);
        for(int i=1;i<contact::kMaxStrikes;++i){hit.pos[0]=static_cast<float>(i);CHECK(queue.Add(hit));}
        hit.pos[0]=99.0f;
        CHECK(!queue.Add(hit));
        static Pool<512> contacts;
        const auto desc=RegisterLayers(contacts);
        const auto wash=RegisterJetWash(contacts);
        Rng seeded(123);
        const BlastEvent test{{0.0f,0.0f,0.0f},10.0f};
        const auto full=CountBlast(test,1.0f);
        const auto air=contact::Smoke(full,contact::kAir),wet=contact::Smoke(full,kSurfWater);
        CHECK(!air.debris && !air.dirt && !air.bigDust && !wet.debris && !wet.dirt && !wet.bigDust);
        const int plume=contact::Blast(contacts,desc,wash,seeded,test,1.0f,kSurfWater,0.0f);
        CHECK(plume>wet.black && contacts.Live()==plume);
        CHECK(contact::Emit(contacts,desc,wash,seeded,hit,1.0f,kSurfMetal)>0);
        CHECK(contact::Emit(contacts,desc,wash,seeded,hit,0.0f,kSurfMetal)==0);
        const auto dry=contact::Smoke(full,kSurfDirt),damp=contact::Smoke(full,kSurfDirt,1.f);
        CHECK(damp.dirt<dry.dirt && damp.residual==0 && dry.black==damp.black);
        JetWashEvent impact{};impact.tempK=800.f;
        const auto dust=jetwash::RatesOf(impact),film=jetwash::RatesOf(impact,1.f);
        CHECK(dust.dust>0 && dust.spray==0 && film.dust==0 && film.spray>0 && film.steam>0);
        impact.surface=kSurfWater;
        const auto waterWash=jetwash::RatesOf(impact,1.f);
        CHECK(waterWash.spray>film.spray && waterWash.dust==0);
        CHECK(contact::MuzzleSpray(contacts,wash,seeded,tank,0,1,1)>0);
        CHECK(contact::MuzzleSpray(contacts,wash,seeded,tank,0,0,1)==0);
        ShotEvent held=tank;held.repeat=true;
        CHECK(contact::MuzzleSpray(contacts,wash,seeded,held,0,1,1)==0);
    }

    // Blasts: the heavy one adds the wide dust; the lod cuts counts, never to nothing.
    BlastEvent grenade{{0.0f,0.0f,0.0f},5.0f},shell{{0.0f,0.0f,0.0f},20.0f};
    const BlastCounts gc=CountBlast(grenade,1.0f),sc=CountBlast(shell,1.0f),sf=CountBlast(shell,0.2f);
    CHECK(gc.bigDust==0 && sc.bigDust>=3 && sc.black>gc.black);
    CHECK(sf.black>=2 && sf.black<sc.black && sf.bigDust>=3 && sf.fireball==0);
    CHECK(CountBlast(BlastEvent{{0.0f,0.0f,0.0f},0.0f},1.0f).black==0);   // radius 0
    const int blast=SpawnBlast(pool,l,rng,shell,1.0f);
    CHECK(blast==sc.fireball+sc.dirt+sc.black+sc.debris+sc.residual+sc.bigDust && pool.Live()==blast);
    pool.Step(3.0f);   // fireball, dirt, debris gone
    CHECK(pool.Live()==sc.black+sc.residual+sc.bigDust);
    n=pool.Build(out.data(),4096,1);
    float top=-1e9f;
    for(int i=0;i<n;++i)top=(std::max)(top,out[static_cast<std::size_t>(i)].pos[1]);
    CHECK(top>10.0f);   // the black column rises
    pool.Step(4.5f);   // at 7.5 s: all 8-9.5 s smoke layers still alive
    CHECK(pool.Live()==sc.black+sc.residual+sc.bigDust);
    pool.Step(3.0f);   // past 10.5 s: all 8-9.5 s smoke layers gone
    CHECK(pool.Live()==0);
    pool.Clear();

    // The same 30 m blast through Explosion_Big (size 30/70) and Explosion (size 30/5): the same counts, the same puffs.
    {
        const BlastEvent viaBig{{0.0f,0.0f,0.0f},ExplosionBigRadius(30.0f/70.0f)},viaStock{{0.0f,0.0f,0.0f},ExplosionRadius(30.0f/5.0f)};
        CHECK(Near(viaBig.radius,30.0f,1e-3f) && Near(viaStock.radius,30.0f,1e-3f));
        const BlastCounts bc=CountBlast(viaBig,1.0f),xc=CountBlast(viaStock,1.0f);
        CHECK(bc.fireball==xc.fireball && bc.dirt==xc.dirt && bc.black==xc.black && bc.debris==xc.debris &&
              bc.residual==xc.residual && bc.bigDust==xc.bigDust && bc.bigDust>=3);
        std::vector<Instance> a(4096),b(4096);
        Rng ra(23),rb(23);
        const int ma=SpawnBlast(pool,l,ra,viaBig,1.0f);
        const int na=pool.Build(a.data(),4096,1);
        pool.Clear();
        const int mb=SpawnBlast(pool,l,rb,viaStock,1.0f);
        const int nb=pool.Build(b.data(),4096,1);
        pool.Clear();
        CHECK(ma==mb && na==nb && na==ma);
        bool same=na==nb;
        for(int i=0;same && i<na;++i)same=Near(a[static_cast<std::size_t>(i)].size,b[static_cast<std::size_t>(i)].size,1e-3f);
        CHECK(same);
    }
    // The short-lived layers' sizes (fireball, dirt) grow linearly with the radius; the long-lived smoke (black column,
    // residual, bigDust) by BlastScale; debris not at all. 24 m and 40 m
    // make the same counts (the count factor is clamped at 2), so the same seed spawns the same puffs, only scaled.
    {
        const BlastEvent r24{{0.0f,0.0f,0.0f},24.0f},r40{{0.0f,0.0f,0.0f},40.0f};
        const BlastCounts c24=CountBlast(r24,1.0f);
        const BlastCounts c40=CountBlast(r40,1.0f);
        CHECK(c24.fireball==c40.fireball && c24.dirt==c40.dirt && c24.black==c40.black && c24.debris==c40.debris &&
              c24.residual==c40.residual && c24.bigDust==c40.bigDust);
        std::vector<Instance> a(4096),b(4096);
        Rng ra(29),rb(29);
        SpawnBlast(pool,l,ra,r24,1.0f);
        const int na=pool.Build(a.data(),4096,1);
        pool.Clear();
        SpawnBlast(pool,l,rb,r40,1.0f);
        const int nb=pool.Build(b.data(),4096,1);
        pool.Clear();
        CHECK(na==nb);
        // Build's order is the spawn order (fresh pool): fireball, dirt, black, debris (size not scaled), residual, bigDust.
        const int nearEnd=c24.fireball+c24.dirt,blackEnd=nearEnd+c24.black,debrisEnd=blackEnd+c24.debris;
        const float lin=40.0f/24.0f,slow=BlastScale(40.0f)/BlastScale(24.0f);
        bool ok=na==nb && na==debrisEnd+c24.residual+c24.bigDust;
        for(int i=0;ok && i<na;++i) {
            const float ratio=b[static_cast<std::size_t>(i)].size/a[static_cast<std::size_t>(i)].size;
            const float want=i<nearEnd ? lin : i<blackEnd ? slow : i<debrisEnd ? 1.0f : slow;
            ok=Near(ratio,want,1e-3f);
        }
        CHECK(ok && slow<lin);
    }

    // A heavy barrage stays in the budget: the pool replaces, never grows.
    for(int i=0;i<400;++i){BlastEvent b{{static_cast<float>(i),0.0f,0.0f},30.0f};SpawnBlast(pool,l,rng,b,LayerLod(80.0f,pool.Live(),4096));}
    CHECK(pool.Live()<=4096 && pool.Dropped()>0);
    CHECK(Near(LayerLod(30.0f,0,4096),1.0f) && Near(LayerLod(120.0f,0,4096),0.5f) && Near(LayerLod(1000.0f,0,4096),0.2f));
    CHECK(Near(LayerLod(30.0f,4000,4096),0.5f));
}

// A building's collapse: counts rise with mass and speed and fall with lod (never to nothing), each stage makes its
// own layers, a far event's puffs are bigger, the bounded queue never writes past its end.
static void Collapse() {
    static Pool<8192> pool;
    const LayerDescs l=RegisterLayers(pool);
    CHECK(l.Ready() && l.collapseDust>=0 && l.collapsePlume>=0 && l.chips>=0 && l.crackPuff>=0);
    auto ev=[](CollapseKind k,float mass,float speed){
        CollapseEvent e{};e.pos[0]=e.pos[1]=e.pos[2]=0.0f;e.kind=k;e.mass=mass;e.speed=speed;e.footprint[0]=e.footprint[1]=12.0f;return e;
    };
    auto total=[](const CollapseCounts& c){return c.dust+c.plume+c.chips+c.crack;};
    const CollapseKind kinds[]{CollapseKind::crack,CollapseKind::release,CollapseKind::impact,CollapseKind::settle};
    for(CollapseKind k:kinds) {
        int prev=0;
        for(float m:{500.0f,2000.0f,8000.0f,32000.0f,200000.0f}) {   // monotone in mass
            const int t=total(CountCollapse(ev(k,m,10.0f),1.0f));
            CHECK(t>=prev);prev=t;
        }
        prev=0;
        for(float v:{1.0f,4.0f,9.0f,25.0f}) {
            const int t=total(CountCollapse(ev(k,8000.0f,v),1.0f));
            CHECK(t>=prev);prev=t;
        }
        prev=1<<30;
        for(float lod:{1.0f,0.6f,0.3f,0.2f}) {   // monotone down in lod, but never nothing
            const int t=total(CountCollapse(ev(k,8000.0f,10.0f),lod));
            CHECK(t<=prev && t>=1);prev=t;
        }
        CHECK(total(CountCollapse(ev(k,8000.0f,10.0f),0.0f))==0);
    }
    CHECK(total(CountCollapse(ev(CollapseKind::impact,0.0f,10.0f),1.0f))==0);   // no mass
    CHECK(total(CountCollapse(ev(CollapseKind::impact,8000.0f,10.0f),1.0f))>total(CountCollapse(ev(CollapseKind::impact,500.0f,10.0f),1.0f)));
    CHECK(total(CountCollapse(ev(CollapseKind::impact,8000.0f,10.0f),0.2f))<total(CountCollapse(ev(CollapseKind::impact,8000.0f,10.0f),1.0f)));
    // a huge slab is capped, not a flood
    // Saturates at the clamp edge (mass 16000 -> m 4, speed 9 -> v 3, k 12: dust 96 + plume 60 + chips 96 = 252), never grows past it.
    const int capped=total(CountCollapse(ev(CollapseKind::impact,16000.0f,9.0f),1.0f));
    CHECK(total(CountCollapse(ev(CollapseKind::impact,1e9f,100.0f),1.0f))==capped);
    CHECK(capped<=260);
    // each stage's own layers
    const CollapseCounts cc=CountCollapse(ev(CollapseKind::crack,8000.0f,5.0f),1.0f);
    CHECK(cc.crack>0 && cc.dust==0 && cc.plume==0);
    const CollapseCounts rc=CountCollapse(ev(CollapseKind::release,8000.0f,5.0f),1.0f);
    CHECK(rc.dust>0 && rc.plume>0 && rc.chips>0);
    const CollapseCounts ic=CountCollapse(ev(CollapseKind::impact,8000.0f,15.0f),1.0f);
    CHECK(ic.dust>0 && ic.plume>0 && ic.chips>0 && ic.crack==0);
    const CollapseCounts sc=CountCollapse(ev(CollapseKind::settle,8000.0f,0.0f),1.0f);
    CHECK(sc.dust>0 && sc.plume==0 && sc.chips==0 && sc.crack==0);

    Rng rng(41);
    const CollapseEvent crack=ev(CollapseKind::crack,8000.0f,5.0f);
    int made=SpawnCollapse(pool,l,rng,crack,1.0f);
    CHECK(made==cc.crack+cc.chips && pool.Live()==made);
    pool.Step(1.5f);   // the puffs live 0.6-1.2 s, the chips 1.2-2.6
    CHECK(pool.Live()<=cc.chips);
    pool.Step(3.0f);
    CHECK(pool.Live()==0);
    pool.Clear();
    made=SpawnCollapse(pool,l,rng,ev(CollapseKind::impact,8000.0f,15.0f),1.0f);
    CHECK(made==ic.dust+ic.plume+ic.chips && pool.Live()==made);
    pool.Step(3.0f);   // chips gone
    CHECK(pool.Live()==ic.dust+ic.plume);
    pool.Step(12.0f);   // plume (8-14 s) gone, dust lives 12-20 s: at 15 s some dust remains
    CHECK(pool.Live()<=ic.dust && pool.Live()>0);
    pool.Step(6.0f);
    CHECK(pool.Live()==0);
    pool.Clear();
    // a far event: fewer, bigger puffs
    {
        std::vector<Instance> a(256),b(256);
        Rng ra(7),rb(7);
        const CollapseEvent e=ev(CollapseKind::settle,8000.0f,5.0f);
        SpawnCollapse(pool,l,ra,e,1.0f);
        const int na=pool.Build(a.data(),256,1);pool.Clear();
        SpawnCollapse(pool,l,rb,e,0.2f);
        const int nb=pool.Build(b.data(),256,1);pool.Clear();
        CHECK(na>0 && nb>=1 && nb<=na);
        CHECK(b[0].size>a[0].size);
    }
    // the dust is a low curtain spreading along the ground, not a column or a mushroom: its highest puff stays within the
    // footprint's height scale, its mean height never climbs, and its horizontal spread keeps growing
    {
        static Pool<4096> cloud;
        const LayerDescs cl=RegisterLayers(cloud);
        Rng rcl(99);
        CollapseEvent e=ev(CollapseKind::impact,40000.0f,12.0f);
        e.footprint[0]=e.footprint[1]=24.0f;
        const float cap=0.5f*std::sqrt(e.footprint[0]*e.footprint[1]);   // 12 m
        SpawnCollapse(cloud,cl,rcl,e,1.0f);
        static Instance inst[4096];
        float maxY[4]{},meanY[4]{},radius[4]{};
        const float at[4]{3.0f,5.0f,8.0f,11.0f};   // chips (under 2.6 s) are gone by the first
        float t=0.0f;
        for(int k=0;k<4;++k) {
            while(t<at[k]-1e-4f){cloud.Step(0.05f);t+=0.05f;}
            const int n=cloud.Build(inst,4096,1);
            int cnt=0;
            for(int i=0;i<n;++i) {
                if(inst[i].size<0.4f)continue;
                ++cnt;
                maxY[k]=(std::max)(maxY[k],inst[i].pos[1]);
                meanY[k]+=inst[i].pos[1];
                radius[k]+=std::sqrt(inst[i].pos[0]*inst[i].pos[0]+inst[i].pos[2]*inst[i].pos[2]);
            }
            CHECK(cnt>0);
            if(cnt>0){meanY[k]/=static_cast<float>(cnt);radius[k]/=static_cast<float>(cnt);}
            CHECK(maxY[k]<=cap);
        }
        for(int k=1;k<4;++k) {
            CHECK(meanY[k]<=meanY[k-1]+0.02f);
            CHECK(radius[k]>radius[k-1]);
        }
        CHECK(meanY[0]<cap*0.25f);
    }
    // A group that comes loose high up (run5: a white band hung ~20 m over the rubble): its dust and plume spread on the
    // ground under it, only the crack puffs and the chips start at the break.
    {
        static Pool<4096> high;
        const LayerDescs hl=RegisterLayers(high);
        Rng rh(5);
        CollapseEvent e=ev(CollapseKind::release,8000.0f,5.0f);
        e.pos[1]=20.0f;e.ground=0.0f;
        const CollapseCounts hc=CountCollapse(e,1.0f);
        const int spawned=SpawnCollapse(high,hl,rh,e,1.0f);
        static Instance inst[4096];
        const int n=high.Build(inst,4096,1);
        int low=0,up=0;
        for(int i=0;i<n;++i)(inst[i].pos[1]<10.0f ? low : up)++;
        CHECK(spawned==n && low==hc.dust+hc.plume && up==hc.crack+hc.chips);
        high.Clear();
        // Without a ground (or one above the event) the event's own height is the ground, as before.
        e.ground=std::numeric_limits<float>::quiet_NaN();
        SpawnCollapse(high,hl,rh,e,1.0f);
        const int m=high.Build(inst,4096,1);
        int below=0;
        for(int i=0;i<m;++i)below+=inst[i].pos[1]<10.0f;
        CHECK(m>0 && below==0);
        high.Clear();
    }
    // a full pool drops, never overruns
    {
        static Pool<16> small;
        const LayerDescs sl=RegisterLayers(small);
        Rng rs(3);
        SpawnCollapse(small,sl,rs,ev(CollapseKind::impact,1e6f,30.0f),1.0f);
        CHECK(small.Live()<=16);
    }
    // the bounded queue
    {
        CollapseQueue<4> q;
        for(int i=0;i<4;++i)CHECK(q.Push(ev(CollapseKind::release,1000.0f*static_cast<float>(i+1),1.0f)));
        CHECK(!q.Push(ev(CollapseKind::release,1.0f,1.0f)) && q.count==4);
        CollapseEvent out[4];
        CHECK(q.Take(out)==4 && q.count==0 && Near(out[3].mass,4000.0f) && Near(out[0].mass,1000.0f));
        CHECK(q.Push(ev(CollapseKind::settle,5.0f,1.0f)) && q.Take(out)==1);
    }
}

// The efs quad (gpufx_efs.h) against the stock VS 0x2130 transcribed step by step from its asm (corner rotation by
// sincos / dp2, the quaternion product, the basis, the world centre), the fetch into strip order, the basis.
static void EfsRefCorner(const EfsRecord& r,const EfsComposite& c,const float world[16],const float basis[9],float fx,float fy,
                         float out[3]) {
    const float s=std::sin(c.xrot),co=std::cos(c.xrot);
    const float r4x=-s,r4y=co,r4z=s;
    const float r3x=fy*r4x+fx*r4y,r3y=fy*r4y+fx*r4z;                 // dp2 r2.yx with r4.xy / r4.yz
    const float px=r3x*c.position[2]+c.position[0],py=r3y*c.position[3]+c.position[1];
    const float vx=r.scale[0]*px,vy=r.scale[1]*py;
    const float qx=r.quat[0],qy=r.quat[1],qz=r.quat[2],qw=r.quat[3];
    const float r0x=-qy*vx+vy*qx,r0z=qz*vx+qw*vy,r2y=-qx*vx-vy*qy,r0y=qw*vx-vy*qz;
    const float t[3]{r0y*qw+(-r2y*qx+(r0z*-qz+qy*r0x)),r0z*qw+(-r2y*qy+(r0x*-qx+qz*r0y)),r0x*qw+(-r2y*qz+(r0y*-qy+qx*r0z))};
    for(int k=0;k<3;++k)
        out[k]=t[0]*basis[k]+t[1]*basis[3+k]+t[2]*basis[6+k]+
               r.translate[0]*world[k]+r.translate[1]*world[4+k]+r.translate[2]*world[8+k]+world[12+k];
}

static void Efs() {
    // EfsBasis: the world's rows; a billboard the camera's rows times the world rows' lengths.
    float world[16]{2.0f,0.0f,0.0f,0.0f, 0.0f,0.0f,3.0f,0.0f, 0.0f,-4.0f,0.0f,0.0f, 5.0f,6.0f,7.0f,1.0f};
    float camera[16]{0.0f,1.0f,0.0f,0.0f, -1.0f,0.0f,0.0f,0.0f, 0.0f,0.0f,1.0f,0.0f, 9.0f,9.0f,9.0f,1.0f};
    float basis[9];
    EfsBasis(world,nullptr,basis);
    CHECK(basis[0]==2.0f && basis[5]==3.0f && basis[7]==-4.0f && basis[1]==0.0f);
    EfsBasis(world,camera,basis);
    CHECK(Near(basis[1],2.0f) && Near(basis[3],-3.0f) && Near(basis[8],4.0f) && Near(basis[0],0.0f));
    // EfsQuad: every corner of a turned, scaled, offset, rotated quad as the asm computes it.
    std::uint32_t seed=12345u;
    auto rnd=[&]{seed=seed*1664525u+1013904223u;return static_cast<float>(seed>>8)/16777216.0f*2.0f-1.0f;};
    for(int it=0;it<200;++it) {
        for(int i=0;i<12;++i)if(i%4!=3 || i>=12)world[i]=rnd()*2.0f;
        world[12]=rnd()*50.0f;world[13]=rnd()*50.0f;world[14]=rnd()*50.0f;
        EfsRecord r{};EfsComposite c{};
        for(int k=0;k<3;++k)r.translate[k]=rnd()*4.0f;
        r.scale[0]=rnd()*3.0f;r.scale[1]=rnd()*3.0f;r.scale[2]=1.0f;
        float q[4]{rnd(),rnd(),rnd(),rnd()};const float ql=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
        for(int k=0;k<4;++k)r.quat[k]=q[k]/ql;
        c.xrot=rnd()*3.14159f;c.position[0]=rnd();c.position[1]=rnd();c.position[2]=rnd()*2.0f;c.position[3]=rnd()*2.0f;
        for(int k=0;k<4;++k){c.texcoord[k]=rnd();c.color[k]=rnd();}
        EfsBasis(world,(it&1) ? camera : nullptr,basis);
        Instance o[2];
        EfsQuad(r,c,world,basis,0.25f,1.5f,(it&2)!=0 ? 1 : 0,o);
        CHECK(o[0].size==0.25f && o[0].emissive==1.5f && o[1].size==((it&2) ? 1.0f : 0.0f));
        CHECK(std::memcmp(o[0].color,c.color,sizeof(c.color))==0 && std::memcmp(o[1].color,c.texcoord,sizeof(c.texcoord))==0);
        const float corners[5][2]{{-1.0f,1.0f},{1.0f,1.0f},{-1.0f,-1.0f},{1.0f,-1.0f},{0.3f,-0.7f}};
        for(const auto& f:corners) {
            float ref[3];EfsRefCorner(r,c,world,basis,f[0],f[1],ref);
            const float ax[3]{o[0].rot,o[0].frame,o[0].soft};
            for(int k=0;k<3;++k)CHECK(Near(o[0].pos[k]+f[0]*ax[k]+f[1]*o[1].pos[k],ref[k],1e-3f));
        }
    }
    // EfsStripFetch: the stock corner order (uv (0,0) (1,0) (0,1) (1,1)) and a reordered one give the same strip.
    const float fetch[4][4]{{-0.5f,0.5f,0.0f,0.0f},{0.5f,0.5f,1.0f,0.0f},{-0.5f,-0.5f,0.0f,1.0f},{0.5f,-0.5f,1.0f,1.0f}};
    const std::uint32_t idx[6]{0,1,2,2,1,3};
    float strip[16];
    CHECK(EfsStripFetch(fetch,4,idx,strip));
    for(int v=0;v<4;++v)CHECK(std::memcmp(strip+4*v,fetch[v],sizeof(float)*4)==0);
    const float shuffled[5][4]{{9.0f,9.0f,9.0f,9.0f},{0.5f,-0.5f,1.0f,1.0f},{-0.5f,0.5f,0.0f,0.0f},{0.5f,0.5f,1.0f,0.0f},{-0.5f,-0.5f,0.0f,1.0f}};
    const std::uint32_t sidx[6]{2,3,4,4,3,1};
    float strip2[16];
    CHECK(EfsStripFetch(shuffled,5,sidx,strip2) && std::memcmp(strip,strip2,sizeof(strip))==0);
    // Refused: triangles sharing an edge that is not a diagonal, an index out of range, a degenerate triangle, an
    // off-centre rectangle, three corners.
    const std::uint32_t side[6]{0,1,2,0,2,3};CHECK(!EfsStripFetch(fetch,4,side,strip));
    const std::uint32_t past[6]{0,1,2,2,1,4};CHECK(!EfsStripFetch(fetch,4,past,strip));
    const std::uint32_t flat[6]{0,1,1,2,1,3};CHECK(!EfsStripFetch(fetch,4,flat,strip));
    const std::uint32_t three[6]{0,1,2,2,1,0};CHECK(!EfsStripFetch(fetch,4,three,strip));
    float off[4][4];std::memcpy(off,fetch,sizeof(off));off[1][0]=0.7f;off[3][0]=0.7f;
    CHECK(!EfsStripFetch(off,4,idx,strip));
}

// The taken-over records coalesced: additive runs grouped by key (first-seen order, stock order inside a group),
// alpha records never moved across; the count while collecting equals the draws made at the end.
struct Rec { int key; bool add; int start,count; };
static void CoalesceRuns() {
    auto same=[](const Rec& a,const Rec& b){return a.key==b.key && a.add==b.add;};
    auto orderFree=[](const Rec& r){return r.add;};
    // Stock order: A1 B1 A2 | alpha C | A3 B2 C(add) B3, then alpha C twice (consecutive: one record).
    const struct { int key; bool add; } order[]{{1,true},{2,true},{1,true},{3,false},{1,true},{2,true},{3,true},{2,true},{3,false},{3,false}};
    std::vector<Rec> records;std::vector<int> inst;
    crew::gpufx::Coalescing<Rec> c;
    int opened=0;
    for(int i=0;i<10;++i) {
        Rec r{order[i].key,order[i].add,static_cast<int>(inst.size()),2};
        inst.push_back(i*10);inst.push_back(i*10+1);
        if(c.OpensDraw(records,r,same,orderFree))++opened;
        if(!records.empty() && same(records.back(),r) && records.back().start+records.back().count==r.start){records.back().count+=r.count;continue;}
        records.push_back(r);c.Added(records,same,orderFree);
    }
    CHECK(records.size()==9u);
    std::vector<Rec> out;std::vector<int> outInst;
    Coalesce(records,inst,out,outInst,same,orderFree);
    // Draws: [A1 A2] [B1] | C | [A3] [B2 B3] [C add] | C C
    CHECK(out.size()==7u);CHECK(c.draws==7);CHECK(opened==7);
    CHECK(outInst.size()==inst.size());
    const int want[]{0,1,20,21, 10,11, 30,31, 40,41, 50,51,70,71, 60,61, 80,81,90,91};
    CHECK(std::memcmp(outInst.data(),want,sizeof(want))==0);
    if(out.size()==7u) {
        CHECK(out[0].key==1 && out[0].start==0 && out[0].count==4);
        CHECK(out[1].key==2 && out[1].count==2);
        CHECK(out[2].key==3 && !out[2].add && out[2].start==6);
        CHECK(out[3].key==1 && out[3].add);
        CHECK(out[4].key==2 && out[4].start==10 && out[4].count==4);
        CHECK(out[5].key==3 && out[5].add);
        CHECK(out[6].key==3 && !out[6].add && out[6].count==4);
    }
}

static void FillBudget() {
    float view[16]{};view[0]=view[5]=view[10]=view[15]=1.0f;   // the camera at the origin looking down -Z
    float proj[16];Perspective(proj,1.0f,1.0f,0.1f,1000.0f,false);
    Instance far{};far.pos[2]=-100.0f;far.size=1.0f;far.color[3]=0.5f;
    CHECK(Near(Coverage(far,view,proj,true),1.0e-4f,1e-6f));           // 1 / 100^2 of the screen
    Instance shelf=far;shelf.size=150.0f;shelf.pos[2]=-300.0f;shelf.emissive=-1.0f;
    CHECK(Near(Coverage(shelf,view,proj,true),0.25f*0.42f,1e-6f));
    Instance inside=far;inside.pos[2]=-0.8f;
    CHECK(Near(Coverage(inside,view,proj,true),1.0f));                // the camera within its size: all of it
    Instance faded=far;faded.pos[2]=-0.2f;
    CHECK(Coverage(faded,view,proj,true)==0.0f);                      // the VS fades it out: nothing drawn
    Instance behind=far;behind.pos[2]=10.0f;
    CHECK(Coverage(behind,view,proj,true)==0.0f);
    // 1000 puffs each a whole screen against a budget of 100: a stable tenth...
    std::vector<float> scratch;
    std::vector<Instance> in(1000,inside);std::vector<std::uint32_t> ids(1000);
    for(int i=0;i<1000;++i)ids[i]=static_cast<std::uint32_t>(i+1);
    in[7]=faded;
    std::vector<Instance> again=in;
    const Thinned t=ThinToBudget(in.data(),ids.data(),1000,view,proj,true,100.0f,scratch);
    CHECK(Near(t.covered,999.0f));CHECK(Near(t.keep,100.0f/999.0f));
    CHECK(t.count>70 && t.count<130);
    const Thinned u=ThinToBudget(again.data(),ids.data(),1000,view,proj,true,100.0f,scratch);
    CHECK(u.count==t.count);
    for(int i=0;i<t.count;++i)CHECK(in[i].pos[2]==again[i].pos[2]);
    // ...each as opaque as the ten it stands for: 1 - 0.5^(1 / keep).
    CHECK(Near(in[0].color[3],1.0f-std::pow(0.5f,999.0f/100.0f),1e-4f));
    // Under the budget only the faded one goes, alpha untouched.
    std::vector<Instance> few(10,inside);few[3]=faded;
    const Thinned w=ThinToBudget(few.data(),ids.data(),10,view,proj,true,100.0f,scratch);
    CHECK(w.count==9 && w.keep==1.0f && few[0].color[3]==0.5f);
    // The small ones all stay: 500 whole screens and 500 far puffs (1e-4 each) against 10 screens; the cap is
    // (10 - 0.05) / 500, the far ones kept with their alpha, about 2% of the near ones kept.
    std::vector<Instance> mixed(1000,inside);
    for(int i=0;i<500;++i)mixed[static_cast<std::size_t>(i)*2u]=far;
    const Thinned m=ThinToBudget(mixed.data(),ids.data(),1000,view,proj,true,10.0f,scratch);
    CHECK(Near(m.keep,(10.0f-0.05f)/500.0f,1e-4f));
    int farKept=0,nearKept=0;
    for(int i=0;i<m.count;++i) {
        if(mixed[i].pos[2]==-100.0f){++farKept;CHECK(mixed[i].color[3]==0.5f);}
        else ++nearKept;
    }
    CHECK(farKept==500 && nearKept>2 && nearKept<25);
    // The pool hands out the serials with the drawables.
    Pool<4> pool;Desc d{};d.lifeMin=d.lifeMax=1.0f;d.size.Add(0.0f,1.0f);d.alpha.Add(0.0f,1.0f);
    const int k=pool.Register(d);Rng rng(3);const float o[3]{},v[3]{};
    pool.Spawn(k,o,v,rng);pool.Spawn(k,o,v,rng);
    Instance b[4];std::uint32_t bi[4]{};
    CHECK(pool.Build(b,4,1,bi)==2 && bi[0]==1u && bi[1]==2u);
}

// Two payloads (cards and trail quads) through CoalesceWith: each record's emit goes to its own kind's output.
static void CoalescePayloads() {
    auto same=[](const Rec& a,const Rec& b){return a.key==b.key && a.add==b.add;};
    auto orderFree=[](const Rec& r){return r.add;};
    // key 1 cards (payload A), key 2 trails (payload B), both additive, interleaved: A0 B0 A1 B1.
    const std::vector<int> a{100,101,102,103},b{200,201,202,203,204,205};
    std::vector<Rec> records{{1,true,0,2},{2,true,0,3},{1,true,2,2},{2,true,3,3}};
    std::vector<Rec> out;std::vector<int> outA,outB;
    CoalesceWith(records,out,same,orderFree,[&](const Rec& r) {
        const std::vector<int>& from=r.key==1 ? a : b;std::vector<int>& to=r.key==1 ? outA : outB;
        const std::size_t at=to.size();
        to.insert(to.end(),from.begin()+r.start,from.begin()+r.start+r.count);
        return at;
    });
    CHECK(out.size()==2u);
    if(out.size()==2u){CHECK(out[0].key==1 && out[0].start==0 && out[0].count==4);CHECK(out[1].key==2 && out[1].start==0 && out[1].count==6);}
    CHECK(outA==a);CHECK(outB==b);
    CHECK(SnapshotCount(1,65536)==1 && SnapshotCount(0,65536)==0);
    CHECK(SnapshotCount(UINT64_MAX,123)==123 && SnapshotCount(17,0)==0);
    // Worker submission uses indices and does not copy GPU ownership.
    Submission submission;
    auto pack=[&](const std::vector<Rec>& input) {
        outA.clear();outB.clear();
        submission.Pack(input,same,orderFree,[&](const Rec& r) {
            const auto& from=r.key==1 ? a : b;auto& to=r.key==1 ? outA : outB;
            const auto at=to.size();
            to.insert(to.end(),from.begin()+r.start,from.begin()+r.start+r.count);
            return at;
        });
    };
    pack(records);
    CHECK(outA==a && outB==b && submission.draws.size()==2);
    CHECK(submission.draws[0].key==0 && submission.draws[0].count==4);
    CHECK(submission.draws[1].key==1 && submission.draws[1].count==6);
    records[1].add=false;
    pack(records);
    CHECK(submission.draws.size()==4);
    CHECK(submission.draws[2].start==2 && submission.draws[3].start==3);
    pack({});
    CHECK(submission.draws.empty() && outA.empty() && outB.empty());
}

// The stock strips (0x10C2240 / 0x10C1E20 as decompiled): the untransformed vertices and the strip's triangles.
struct StockStrip { std::vector<TrailVertex> v;std::vector<std::uint32_t> tri; };   // tri: three vertex indices each
static void StripTriangles(StockStrip& s,const std::vector<std::uint32_t>& strip,std::uint32_t base) {
    for(std::size_t i=0;i+2<strip.size();++i) {
        std::uint32_t t[3]{strip[i],strip[i+1],strip[i+2]};
        if(i&1u)std::swap(t[0],t[1]);   // a strip's odd triangle: (i+1, i, i+2)
        if(t[0]==t[1] || t[1]==t[2] || t[0]==t[2])continue;   // degenerate: no pixels
        for(const auto k:t)s.tri.push_back(base+k);
    }
}
static TrailVertex StockVertex(const TrailPoint& p,float u,float sign,const float f[3]) {
    TrailVertex v{};
    for(int k=0;k<3;++k){v.pos[k]=p.pos[k];v.front[k]=f[k];}
    for(int k=0;k<4;++k)v.color[k]=p.color[k];
    v.uvSize[0]=u;v.uvSize[1]=p.v;v.uvSize[2]=sign*p.halfWidth;
    return v;
}
static StockStrip StockExtLine(const std::vector<TrailPoint>& p) {
    StockStrip s;
    const unsigned n=static_cast<unsigned>(p.size())&~1u;
    std::vector<std::uint32_t> idx;
    for(unsigned i=0;i<n;i+=2) {
        const float f[3]{p[i+1].pos[0]-p[i].pos[0],p[i+1].pos[1]-p[i].pos[1],p[i+1].pos[2]-p[i].pos[2]};
        const std::uint32_t at=static_cast<std::uint32_t>(s.v.size());
        s.v.push_back(StockVertex(p[i],0.0f,1.0f,f));s.v.push_back(StockVertex(p[i],1.0f,-1.0f,f));
        s.v.push_back(StockVertex(p[i+1],0.0f,1.0f,f));s.v.push_back(StockVertex(p[i+1],1.0f,-1.0f,f));
        if(i){idx.push_back(at-1);idx.push_back(at);}   // the stitch: 4k+3, 4k+4
        for(std::uint32_t k=0;k<4;++k)idx.push_back(at+k);
    }
    if(n)CHECK(idx.size()==3u*n-2u);
    StripTriangles(s,idx,0);
    return s;
}
static StockStrip StockLocus(const std::vector<TrailPoint>& p) {
    StockStrip s;
    const std::size_t total=p.size();
    std::size_t at=0,left=total;
    while(left) {
        const std::size_t batch=left>512 ? 512 : left,rest=left>512 ? left-512 : 0;
        const std::uint32_t base=static_cast<std::uint32_t>(s.v.size());
        std::vector<std::uint32_t> strip;
        for(std::size_t j=0;j<batch;++j) {
            const std::size_t i=at+j;
            float f[3];
            for(int k=0;k<3;++k) {
                if(i==0)f[k]=p[i+1].pos[k]-p[i].pos[k];
                else f[k]=(i==total-1 ? p[i].pos[k] : p[i+1].pos[k])-p[i-1].pos[k];
            }
            s.v.push_back(StockVertex(p[i],0.0f,1.0f,f));s.v.push_back(StockVertex(p[i],1.0f,-1.0f,f));
            strip.push_back(static_cast<std::uint32_t>(2*j));strip.push_back(static_cast<std::uint32_t>(2*j+1));
        }
        StripTriangles(s,strip,base);
        if(!rest)break;
        at+=batch-1;left=rest+1;   // the next draw restarts at the last point
    }
    return s;
}
static bool SameVertex(const TrailVertex& ours,const TrailVertex& stock,const float m[16]) {
    float pos[3],f[3];TrailTransform(stock.pos,m,pos);TrailTurn(stock.front,m,f);
    for(int k=0;k<3;++k)if(!Near(ours.pos[k],pos[k],1e-3f) || !Near(ours.front[k],f[k],1e-3f) || !Near(ours.uvSize[k],stock.uvSize[k]))return false;
    for(int k=0;k<4;++k)if(!Near(ours.color[k],stock.color[k]))return false;
    return true;
}
// Ours (quads drawn as the TrailIndex list) against the stock strip: the same non-degenerate triangles, in order,
// each corner the same vertex (transformed as the stock VS would).
static void CheckTrail(const StockStrip& stock,const std::vector<TrailQuad>& quads,int n,const float m[16]) {
    CHECK(stock.tri.size()==static_cast<std::size_t>(n)*6u);
    if(stock.tri.size()!=static_cast<std::size_t>(n)*6u)return;
    int bad=0;
    for(int i=0;i<n*kTrailIndices;++i) {
        const TrailVertex& ours=quads[static_cast<std::size_t>(i/kTrailIndices)].v[TrailIndex(i)%4];
        if(!SameVertex(ours,stock.v[stock.tri[static_cast<std::size_t>(i)]],m))++bad;
    }
    CHECK(bad==0);
}
static std::vector<TrailPoint> TrailPoints(int n) {
    std::vector<TrailPoint> p(static_cast<std::size_t>(n));
    for(int i=0;i<n;++i) {
        TrailPoint& t=p[static_cast<std::size_t>(i)];
        const float a=0.07f*static_cast<float>(i);
        t.pos[0]=std::cos(a)*5.0f;t.pos[1]=0.3f*static_cast<float>(i);t.pos[2]=std::sin(a*1.3f)*2.0f;
        t.color[0]=0.1f*static_cast<float>(i%7);t.color[1]=0.5f;t.color[2]=1.0f-0.01f*static_cast<float>(i%50);
        t.color[3]=0.02f*static_cast<float>(i%40);
        t.v=0.013f*static_cast<float>(i);t.halfWidth=0.5f+0.01f*static_cast<float>(i%9);
    }
    return p;
}
static void Trails() {
    for(int i=0;i<12;++i) {
        const int want[]{0,1,2,2,1,3,4,5,6,6,5,7};
        CHECK(TrailIndex(i)==want[i]);
    }
    // A rotated, scaled, moved transform (the engine's layout: rows 0..2 the axes, 12..14 the translation).
    const float m[16]{0.0f,2.0f,0.0f,0.0f, -2.0f,0.0f,0.0f,0.0f, 0.0f,0.0f,1.5f,0.0f, 10.0f,-4.0f,3.0f,1.0f};
    for(const int n:{0,1,2,3,7,12,1000,1001}) {
        const auto p=TrailPoints(n);
        std::vector<TrailQuad> q(static_cast<std::size_t>(n/2+1));
        const int got=ExtLineQuads(p.data(),static_cast<unsigned>(n),m,q.data());
        CHECK(got==n/2);
        CheckTrail(StockExtLine(p),q,got,m);
    }
    for(const int n:{2,3,9,511,512,513,1024,1100}) {
        const auto p=TrailPoints(n);
        std::vector<TrailQuad> q(static_cast<std::size_t>(n));
        const int got=LocusQuads(p.data(),static_cast<unsigned>(n),m,q.data());
        CHECK(got==n-1);
        CheckTrail(StockLocus(p),q,got,m);
    }
    {
        const auto p=TrailPoints(1);
        TrailQuad q[1];
        CHECK(LocusQuads(p.data(),1u,m,q)==0);CHECK(LocusQuads(p.data(),0u,m,q)==0);
    }
    // A quad's four corners share the segment's front; A is u 0 / +half width, B u 1 / -half width.
    {
        const auto p=TrailPoints(2);
        TrailQuad q[1];
        const float id[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        ExtLineQuads(p.data(),2u,id,q);
        for(int k=0;k<4;++k)for(int c=0;c<3;++c)CHECK(Near(q[0].v[k].front[c],p[1].pos[c]-p[0].pos[c]));
        CHECK(Near(q[0].v[0].uvSize[0],0.0f) && Near(q[0].v[1].uvSize[0],1.0f) && Near(q[0].v[0].uvSize[2],-q[0].v[1].uvSize[2]));
        CHECK(Near(q[0].v[2].pos[0],p[1].pos[0]) && Near(q[0].v[2].uvSize[1],p[1].v));
    }
}

static void NativeEfsPool() {
    using namespace crew::gpufx::efspool;
    unsigned char data[64]{};
    for(unsigned i=0;i<kInputs;++i) {
        CHECK(Eligible(i,kStride[i],1,data));
        CHECK(Eligible(i,kStride[i],kMaxCount,data));
        CHECK(!Eligible(i,kStride[(i+1)%kInputs],1,data));
        CHECK(!Eligible(i,kStride[i],0,data));
        CHECK(!Eligible(i,kStride[i],kMaxCount+1,data));
        CHECK(!Eligible(i,kStride[i],1,nullptr));
    }
    CHECK(Eligible(3,32,1,data));
    CHECK(!Eligible(3,80,1,data)); // persistent output
    CHECK(!Eligible(kInputs,32,1,data));
    Contents contents{};
    unsigned char bytes[kSmall*32]{};
    for(unsigned count:{1u,5u,kSmall}) {
        contents.Clear();
        for(unsigned i=0;i<kVariants;++i) {
            bytes[count*32-1]=static_cast<unsigned char>(i);
            CHECK(contents.Find(count,bytes)==-1 && contents.next==i);
            contents.Store(count,bytes);
            CHECK(contents.Find(count,bytes)==static_cast<int>(i));
        }
        bytes[count*32-1]=0;
        CHECK(contents.Find(count,bytes)==0);
        bytes[0]=1;
        CHECK(contents.Find(count,bytes)==-1);
        contents.Store(count,bytes);
        CHECK(contents.Find(count,bytes)==0 && contents.next==1);
        bytes[0]=0;
        CHECK(contents.Find(count,bytes)==-1);
        bytes[count*32-1]=1;
        CHECK(contents.Find(count,bytes)==1);
        contents.Clear();
        CHECK(contents.Find(count,bytes)==-1);
    }
    efspool::Key row[kSlots]{};
    for(unsigned i=1;i<=kSlots;++i) {
        const auto cold=Pick(row,i);
        CHECK(!cold.hit && cold.slot<kSlots);
        row[cold.slot]={i,i};
        CHECK(Pick(row,i).hit && Pick(row,i).slot==cold.slot);
    }
    row[Pick(row,kSmall+1).slot].last=100;
    const auto next=Pick(row,256);
    CHECK(!next.hit && row[next.slot].count==kSmall+2);
    row[next.slot]={256,101};
    CHECK(!Pick(row,kSmall+2).hit && Pick(row,kSmall+1).hit);
    for(unsigned i=1;i<=kSmall;++i)CHECK(Pick(row,i).hit);
}

static void DecorationDistance() {
    decor::Views views{};
    const float origin[3]{};
    CHECK(views.At(origin,0,&decor::Stats::grit).keep==65536);
    static int gathers=0;
    views.gather=[](decor::Cameras& out) noexcept {
        ++gathers;
        const float body[]{0,0,0},camera[]{500,0,0};
        out.Add(body);out.Add(camera);
    };
    const float farCamera[3]{520,0,0};
    CHECK(views.At(farCamera,0,&decor::Stats::grit).keep==65536);
    CHECK(views.At(origin,0,&decor::Stats::grit).keep==65536 && gathers==1);
    const float invalid[]{std::numeric_limits<float>::quiet_NaN(),0,0};
    CHECK(views.At(invalid,0,&decor::Stats::grit).keep==65536);
    decor::Views shifted{};
    const float offset[3]{-2048.f,384.f,256.f},camera2[3]{offset[0]+500,offset[1],offset[2]};
    shifted.cameras.Add(offset);shifted.cameras.Add(camera2);
    unsigned previous=65536;
    for(int m=0;m<=600;++m) {
        const float position[]{0.f,0.f,-float(m)},moved[]{offset[0],offset[1],offset[2]-float(m)};
        const auto f=views.At(position,4.f,&decor::Stats::grit);
        CHECK(f.keep<=previous && f.keep==shifted.At(moved,4.f,&decor::Stats::grit).keep);
        CHECK(!f.Omit(0));   // every burst keeps at least one visible component
        if(m<=114)CHECK(f.keep==65536);
        if(m>=364)CHECK(f.keep==16384);
        if(m==200)CHECK(views.At(position,105.f,&decor::Stats::grit).keep==65536);
        previous=f.keep;
    }
    // Serial and the RNG consumed by a skipped birth match an actual
    // birth, including on the original CPU reference path.
    static Pool<32> a,b;
    const int aid=a.Register(Desc{}),bid=b.Register(Desc{});
    Rng ar(817),br(817);
    a.Spawn(aid,origin,origin,ar);a.Spawn(aid,origin,origin,ar);
    decor::Skip(b,br);b.Spawn(bid,origin,origin,br);
    Instance ai[2]{},bi[1]{};std::uint32_t as[2]{},bs[1]{};
    CHECK(a.Build(ai,2,1,as)==2 && b.Build(bi,1,1,bs)==1);
    CHECK(ar.s==br.s && as[1]==bs[0] && std::memcmp(&ai[1],&bi[0],sizeof(Instance))==0);
}

static void SnapshotTransforms() {
    for(unsigned i=0;i<4096;++i) {
        alignas(16) float storage[17]{};
        auto* m=storage+(i&1u);
        for(unsigned j=0;j<16;++j)m[j]=(float((i*31+j*337u)%997)-510.f)*.0071f;
        m[12]=i%3==0 ? 65536.f : -131072.f;
        m[14]=float(i)*.437f;
        const SnapshotTransform transform(m);
        for(const float sign:{-1.f,1.f}) {
            const float p[3]={sign*float(i)*.317f,float(i%47)*.41f,sign*.001f};
            float actual[4],normal[4],expected[4],direction[4];
            transform.Position(p,actual);transform.Direction(p,normal);
            for(unsigned c=0;c<4;++c) {
                direction[c]=p[0]*m[c]+p[1]*m[4+c]+p[2]*m[8+c];
                expected[c]=direction[c]+m[12+c];
            }
            CHECK(!std::memcmp(expected,actual,sizeof(expected)));
            CHECK(!std::memcmp(direction,normal,sizeof(direction)));
        }
    }
}

int main() {
    SnapshotTransforms();
    DecorationDistance();
    NativeEfsPool();
    Curves();Budget();Physics();Ordering();Depth();Flipbook();Determinism();StockCard();Layers();Collapse();Efs();CoalesceRuns();CoalescePayloads();Trails();FillBudget();
    if(failures){std::printf("gpufx_sim: %d failure(s)\n",failures);return 1;}
    std::printf("gpufx_sim: ok\n");
    return 0;
}
