// The sample guns' muzzle fire and blast bend (src/gpufx/gpufx_shot.h), the pure half: every size, count, life and bend
// grows with the calibre and without a jump; an autocannon's flame is out before its next shot; the pale smoke lives 3-5 s
// and only at the holdoff's rate; the shooter's own sight up: smaller and thinner; the rings age out, a burst's heat has a
// ceiling and cools, the tables never grow. The bend in pixels: tests/gpufx_compute_test.cpp section 5b (WARP).
#include "gpufx/gpufx_shot.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

using namespace crew::gpufx;

static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

static ShotEvent Gun(float calibre,float cycle) {
    ShotEvent e{{0.0f,2.2f,0.0f},{0.0f,0.0f,1.0f},2.0f,0.0f,true};
    e.calibre=calibre;e.cycle=cycle;
    return e;
}

static void Sizes() {
    float last[8]{};
    ShotEvent e=Gun(5.0f,0.0f);
    int counted=0;
    for(float c=5.0f;c<=200.0f;c+=0.5f) {
        const float now[8]{shot::Scale(c),shot::FlameLife(c,0.0f),shot::SparkLife(c),shot::Bend(c),shot::RingRadius(c),
                           shot::RingSeconds(c),shot::PuffSeconds(c),shot::LightRadius(c)};
        for(int i=0;i<8;++i) {
            CHECK(now[i]>=last[i] && (c<=5.0f || now[i]<last[i]*1.2f));   // no step
            last[i]=now[i];
        }
        e.calibre=c;
        const int n=shot::Count(e,1.0f).Total();
        CHECK(n>=counted && (c<=5.0f || n<=counted+4));
        counted=n;
    }
    CHECK(shot::Count(Gun(0.0f,0.0f),1.0f).Total()==0);
    CHECK(shot::Count(Gun(std::numeric_limits<float>::quiet_NaN(),0.0f),1.0f).Total()==0);
    CHECK(shot::Count(Gun(35.0f,0.0f),0.0f).Total()==0);
    CHECK(counted<200);
}

static void Fire() {
    static Pool<4096> pool;
    const LayerDescs l=RegisterLayers(pool);
    const shot::Descs d=shot::Register(pool);
    CHECK(d.Ready());
    Rng rng(7);
    const float calibres[3]{31.4f,35.2f,115.0f},cycles[3]{0.2f,0.1f,2.0f};
    for(int i=0;i<3;++i) {
        const ShotEvent e=Gun(calibres[i],cycles[i]);
        const shot::Counts c=shot::Count(e,1.0f);
        pool.Clear();
        CHECK(shot::Spawn(pool,d,l,rng,e,1.0f)==c.Total() && pool.Live()==c.Total());
        std::vector<Instance> out(4096);
        const float flame=shot::FlameLife(e.calibre,e.cycle),spark=shot::SparkLife(e.calibre);
        std::printf("%6.1f mm: core %d ball %d tongue %d spark %d smoke %d black %d dust %d | scale %.2f m flame %.3f s spark %.2f s | "
                    "ring %.2f m %.3f s bend %.2f m puff %.2f s | light %.1f m %.3f s\n",static_cast<double>(e.calibre),c.core,c.ball,c.tongue,
                    c.spark,c.smoke,c.black,c.dust,static_cast<double>(shot::Scale(e.calibre)),static_cast<double>(flame),static_cast<double>(spark),
                    static_cast<double>(shot::RingRadius(e.calibre)),static_cast<double>(shot::RingSeconds(e.calibre)),static_cast<double>(shot::Bend(e.calibre)),
                    static_cast<double>(shot::PuffSeconds(e.calibre)),static_cast<double>(shot::LightRadius(e.calibre)),
                    static_cast<double>(shot::LightLife(e.calibre,e.cycle)));
        // The flame is out before the next shot (dark at least a third of the cycle), the sparks soon after.
        pool.Step((std::max)(flame,0.05f)+0.001f);
        CHECK(flame<=e.cycle*0.6001f && pool.Live()==c.spark+c.smoke+c.black+c.dust+c.gas);
        pool.Step(2.0f);
        CHECK(pool.Live()<=c.smoke+c.dust && pool.Live()>=c.smoke);
        pool.Step(3.0f);
        CHECK(pool.Live()==0);   // no smoke past 5 s
    }
    // The sparks fall: below the muzzle's height within their life.
    pool.Clear();
    ShotEvent tank=Gun(115.0f,2.0f);
    tank.pos[1]=50.0f;
    CHECK(shot::Count(tank,1.0f).dust==0);   // off the ground: no dust
    const shot::Counts all=shot::Count(Gun(115.0f,2.0f),1.0f);
    CHECK(all.black>0 && all.dust>0 && all.smoke>=4 && all.smoke<=8);
    CHECK(shot::Count(Gun(35.2f,0.1f),1.0f).black==0 && shot::Count(Gun(35.2f,0.1f),1.0f).dust==0);
    // Within the holdoff: the flame and sparks only.
    ShotEvent again=Gun(35.2f,0.1f);again.repeat=true;
    const shot::Counts rc=shot::Count(again,1.0f);
    CHECK(rc.core>0 && rc.ball>0 && rc.spark>0 && rc.smoke+rc.black+rc.dust==0);
    // Ten seconds of a gun at ten shots a second (the holdoff's smoke every 0.35 s): a bounded handful alive.
    pool.Clear();
    int most=0;
    for(int k=0;k<100;++k) {
        again.repeat=k%4!=0;
        shot::Spawn(pool,d,l,rng,again,1.0f);
        most=(std::max)(most,pool.Live());
        pool.Step(0.1f);
    }
    std::printf("35 mm, 10 shots/s: %d particles alive at most\n",most);
    CHECK(most<80);
    // The shooter's own sight: the dim descriptions, smaller, same smoke; far: fewer, never none.
    ShotEvent aimed=Gun(115.0f,2.0f);aimed.aimed=true;
    const shot::Counts ac=shot::Count(aimed,1.0f);
    CHECK(ac.smoke==all.smoke && ac.black==all.black && ac.ball==all.ball && ac.gas==all.gas);
    CHECK(ac.gas==2 && shot::Count(Gun(35.2f,.1f),1.f).gas==1);
    // Check the actual world-space gas, residual smoke and sand, not just
    // counts. Sighting, even in a lateral wind, may not move or hide them.
    std::vector<Instance> first(4096),second(4096);
    for(int mode=0;mode<2;++mode) {
        pool.Clear();pool.SetWind(7.f,0.f,0.f);Rng seed(434);
        ShotEvent e=Gun(115.f,2.f);e.aimed=mode!=0;
        e.dustLife=DustLifetime(true,false,0.f);
        shot::Spawn(pool,d,l,seed,e,1.f);pool.Step(.12f);
        int n=pool.Build(mode ? second.data() : first.data(),4096,1);
        CHECK(n==ac.Total()-ac.core);
        if(mode)for(int i=0;i<n;++i) {
            const auto& a=first[i];const auto& b=second[i];
            if(a.emissive>0)continue;
            CHECK(a.size==b.size && a.color[3]==b.color[3]);
            for(int k=0;k<3;++k)CHECK(a.pos[k]==b.pos[k]);
        }
        pool.Step(6.f);
        CHECK(pool.Live()==ac.dust);pool.Step(7.f);CHECK(pool.Live()==0);
    }
    pool.SetWind(0.f,0.f,0.f);
    auto brightest=[&](const ShotEvent& e,float& size) {
        pool.Clear();shot::Spawn(pool,d,l,rng,e,1.0f);
        std::vector<Instance> out(4096);
        const int n=pool.Build(out.data(),4096,1);
        float top=0.0f;size=0.0f;
        for(int i=0;i<n;++i)if(out[static_cast<std::size_t>(i)].emissive==1.0f) {
            const Instance& p=out[static_cast<std::size_t>(i)];
            if(p.color[0]>15.0f || (e.aimed && p.color[0]>5.0f))size=(std::max)(size,p.size);
            if(p.size>0.3f)top=(std::max)(top,p.color[0]);
        }
        return top;
    };
    float open=0.0f,mine=0.0f;
    const float bright=brightest(Gun(115.0f,2.0f),open),dim=brightest(aimed,mine);
    CHECK(dim<bright*0.5f && dim>0.0f && mine<open);
    const shot::Counts thin=shot::Count(Gun(115.0f,2.0f),0.25f);
    CHECK(thin.Total()<all.Total()/2 && thin.core>0 && thin.ball>0 && thin.smoke>0 && thin.spark==0);
}

static void Bends() {
    static shot::Table table;
    shot::Prim out[shot::kMostPrims];
    const float eye[3]{0.0f,0.0f,-25.0f},at[3]{},dir[3]{0.0f,0.0f,1.0f};
    CHECK(!table.Fire(at,dir,0.0f,1.0f,1) && !table.Fire(at,dir,35.0f,0.0f,1));
    const float bad[3]{std::numeric_limits<float>::infinity(),0.0f,0.0f};
    CHECK(!table.Fire(bad,dir,35.0f,1.0f,1) && table.Rings()==0 && table.Puffs()==0);
    // One shot: the ring grows and fades, is gone after its time; the puff outlives it and cools away.
    CHECK(table.Fire(at,dir,35.0f,1.0f,1000));
    float radius=0.0f,bend=1e9f;
    for(std::uint64_t t=1000;t<=1110;t+=10) {
        const int n=table.Build(eye,t,out,shot::kMostPrims);
        CHECK(n==2);
        for(int i=0;i<n;++i)if(out[i].b[1]>0.0f) {
            CHECK(out[i].a[3]>radius && out[i].b[1]<=bend);
            radius=out[i].a[3];bend=out[i].b[1];
        }
    }
    CHECK(radius>1.5f && radius<=1.7001f && bend<0.25f*shot::Bend(35.0f));
    CHECK(table.Build(eye,1151,out,shot::kMostPrims)==1 && table.Rings()==0 && out[0].b[1]==0.0f && out[0].b[3]>0.0f);
    CHECK(table.Build(eye,4000,out,shot::kMostPrims)==0 && table.Puffs()==0);
    // A burst: a ring a shot, one puff, hotter to the ceiling and no further; it cools once the gun stops.
    float heat=0.0f;
    for(int k=0;k<40;++k) {
        const std::uint64_t t=10000+static_cast<std::uint64_t>(k)*50;
        table.Fire(at,dir,35.0f,1.0f,t);
        const int n=table.Build(eye,t,out,shot::kMostPrims);
        for(int i=0;i<n;++i)if(out[i].b[3]>0.0f){CHECK(out[i].b[3]>=heat-1e-5f);heat=out[i].b[3];}
        CHECK(table.Puffs()==1 && table.Rings()<=4);
    }
    CHECK(std::fabs(heat-shot::Bend(35.0f)*shot::kPuffBend*shot::kHeatMost)<1e-4f && heat<shot::Bend(35.0f));
    CHECK(table.Build(eye,12450,out,shot::kMostPrims)==1 && out[0].b[3]<heat*0.5f);
    // The origin's move, the view's order and reach, the full table.
    const float off[3]{100.0f,0.0f,0.0f};
    const float before=out[0].a[0];
    table.MoveOrigin(off);
    const float moved[3]{100.0f,0.0f,-25.0f};
    CHECK(table.Build(moved,12450,out,shot::kMostPrims)==1 && std::fabs(out[0].a[0]-before-100.0f)<1e-3f);
    table.Clear();
    for(int k=0;k<100;++k){const float p[3]{static_cast<float>(k)*10.0f,0.0f,0.0f};table.Fire(p,dir,115.0f,1.0f,20000+static_cast<std::uint64_t>(k)/10);}
    CHECK(table.Rings()==shot::kMostRings && table.Puffs()==shot::kMostPuffs);
    const float end[3]{990.0f,0.0f,-25.0f};
    const int n=table.Build(end,20020,out,shot::kMostPrims);
    CHECK(n>2 && n<=shot::kMostPrims && std::fabs(out[0].a[0]-990.0f)<1.0f);
    CHECK(table.Build(end,20020,out,5)==5);
    const float away[3]{990.0f,5000.0f,0.0f};
    CHECK(table.Build(away,20020,out,shot::kMostPrims)==0);
}

int main() {
    Sizes();Fire();Bends();
    if(failures){std::printf("%d failures\n",failures);return 1;}
    std::printf("gpufx_shot ok\n");
    return 0;
}
