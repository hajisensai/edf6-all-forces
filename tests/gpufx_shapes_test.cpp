// Offline check of the GPU shapes' pure half (src/gpufx/gpufx_shapes.h): the envelope, a shape's lifetime in the set
// (drawn at age 0 on its first step, a life of 0 drawn exactly once, Release fading from where it is), the plane bases,
// what each description becomes (axes, the dark core's draw order, the arc's head, polyline and ribbon segments), the
// 4x4 inverse the crack decal uses, and that the same parameters give the same primitives.
#include "gpufx/gpufx_shapes.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace crew::gpufx;
using namespace crew::gpufx::shapes;

static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)
static bool Near(float a,float b,float e=1e-4f) { return std::fabs(a-b)<=e; }
static float Len(const float a[3]) { return std::sqrt(Dot(a,a)); }

static void Envelopes() {
    Envelope e{2.0f,0.5f,0.5f};
    CHECK(Near(e.At(0.0f),0.0f) && Near(e.At(0.25f),0.5f) && Near(e.At(1.0f),1.0f) && Near(e.At(1.75f),0.5f) && Near(e.At(2.0f),0.0f));
    CHECK(Near(e.At(3.0f),0.0f));
    Envelope forever{kForever,0.2f,0.3f};
    CHECK(Near(forever.At(100.0f),1.0f) && Near(forever.At(0.1f),0.5f));
    Envelope instant{0.0f,0.0f,0.0f};
    CHECK(Near(instant.At(0.0f),1.0f));
}

static int Prims(const ShapeSet& s) { std::vector<ShapePrim> v;s.Build(v);return static_cast<int>(v.size()); }

static void Lifetimes() {
    ShapeSet set;
    GlowSphere g{};g.env=Envelope{0.0f,0.0f,0.0f};   // one frame
    const Handle h=set.Add(g);
    CHECK(h!=0 && set.Alive(h) && set.Count()==1);
    set.Step(0.016f);   // its first step: kept at age 0, drawn
    CHECK(set.Alive(h) && Prims(set)==1);
    set.Step(0.016f);   // past its life
    CHECK(!set.Alive(h) && set.Count()==0 && Prims(set)==0);

    // A one-second shape: ages only after its first step; dropped once past its life.
    GlowSphere s{};s.env=Envelope{1.0f,0.0f,0.0f};
    const Handle k=set.Add(s);
    set.Step(0.5f);   // fresh: still 0
    for(int i=0;i<9;++i)set.Step(0.1f);
    CHECK(set.Alive(k));
    set.Step(0.2f);
    CHECK(!set.Alive(k));

    // Release keeps the envelope continuous and ends after fadeOut; a forever shape otherwise never ends.
    GlowSphere f{};f.env=Envelope{kForever,1.0f,0.5f};
    const Handle r=set.Add(f);
    set.Step(0.0f);
    set.Step(0.5f);   // fading in: 0.5
    std::vector<ShapePrim> v;set.Build(v);
    CHECK(v.size()==1 && Near(v[0].fade,0.5f));
    CHECK(set.Release(r));
    v.clear();set.Build(v);
    CHECK(v.size()==1 && Near(v[0].fade,0.5f));   // no jump at the release
    set.Step(0.25f);
    v.clear();set.Build(v);
    CHECK(v.size()==1 && Near(v[0].fade,0.25f));
    set.Step(0.3f);
    CHECK(!set.Alive(r));
    CHECK(!set.Release(r) && !set.Kill(r));

    // Kill, Clear, a bad dt.
    const Handle a=set.Add(f),b=set.Add(f);
    CHECK(a!=b && set.Kill(a) && !set.Alive(a) && set.Alive(b));
    set.Step(-1.0f);set.Step(std::nanf(""));
    CHECK(set.Alive(b));
    set.Clear();
    CHECK(set.Count()==0);
    // A polyline needs two points.
    Polyline p{};p.points={0.0f,0.0f,0.0f};
    CHECK(set.Add(p)==0);
}

static void Bases() {
    const float normals[][3]={{0.0f,1.0f,0.0f},{1.0f,0.0f,0.0f},{0.0f,0.0f,1.0f},{0.577f,0.577f,0.577f},{0.0f,-1.0f,0.0f}};
    for(const auto& raw:normals) {
        float n[3];const float up[3]{0.0f,1.0f,0.0f};Normalize(raw,n,up);
        float u[3],v[3];PlaneBasis(n,nullptr,u,v);
        CHECK(Near(Len(u),1.0f) && Near(Len(v),1.0f) && Near(Dot(u,v),0.0f) && Near(Dot(u,n),0.0f) && Near(Dot(v,n),0.0f));
        float c[3];Cross(u,v,c);
        CHECK(Near(c[0],n[0]) && Near(c[1],n[1]) && Near(c[2],n[2]));
    }
    // A hint along the plane sets u; a hint along the normal falls back.
    const float n[3]{0.0f,1.0f,0.0f},hint[3]{0.0f,0.3f,2.0f};
    float u[3],v[3];PlaneBasis(n,hint,u,v);
    CHECK(Near(u[0],0.0f) && Near(u[1],0.0f) && Near(u[2],1.0f));
    PlaneBasis(n,n,u,v);
    CHECK(Near(Len(u),1.0f) && Near(Dot(u,n),0.0f));
}

static void Runes() {
    RuneDisc d{};d.normal[0]=0.0f;d.normal[1]=0.0f;d.normal[2]=2.0f;d.radius=4.0f;d.revealTime=0.5f;d.spin=1.0f;d.rotation=0.7f;
    std::vector<ShapePrim> v;
    EmitRune(d,0.25f,1.0f,v);
    CHECK(v.size()==1 && v[0].type==static_cast<std::uint32_t>(ShapeType::rune));
    const ShapePrim& s=v[0];
    CHECK(Near(Len(s.u),4.0f) && Near(Len(s.v),4.0f) && Near(Dot(s.u,s.v),0.0f,1e-3f));
    CHECK(Near(s.u[2],0.0f) && Near(s.v[2],0.0f));   // in the plane z = const
    CHECK(Near(s.core[3],0.5f));   // half revealed
    CHECK(Near(s.p[1],0.25f) && Near(s.p[2],-0.15f));
    CHECK(Near(s.color[0],d.color[0]*d.intensity));
    // The turns stay wrapped (no precision loss over a long life).
    v.clear();EmitRune(d,10000.0f,1.0f,v);
    CHECK(v[0].p[1]>=-kPi-1e-3f && v[0].p[1]<=kPi+1e-3f && Near(v[0].core[3],1.0f));
    // A live disc turned (SetNormal: unit, its plane follows); a zero normal keeps it; not a disc: false.
    ShapeSet set;
    RuneDisc r{};r.env=Envelope{kForever,0.0f,0.0f};
    const Handle h=set.Add(r);
    const float side[3]={2.0f,0.0f,0.0f},zero[3]={0.0f,0.0f,0.0f};
    CHECK(set.SetNormal(h,side) && set.SetNormal(h,zero));
    set.Step(0.0f);
    v.clear();set.Build(v);
    CHECK(v.size()==1 && Near(v[0].u[0],0.0f) && Near(v[0].v[0],0.0f));   // in the plane x = const
    const Handle g=set.Add(GlowSphere{});
    CHECK(!set.SetNormal(g,side) && !set.SetNormal(0,side));
}

static void Beams() {
    Beam b{};b.from[1]=2.0f;b.to[1]=52.0f;b.flicker=0.0f;
    std::vector<ShapePrim> v;EmitBeam(b,0.3f,0.5f,v);
    CHECK(v.size()==1 && v[0].type==static_cast<std::uint32_t>(ShapeType::beam));
    CHECK(Near(v[0].pos[1],2.0f) && Near(v[0].u[1],50.0f) && Near(v[0].p[0],b.radius) && Near(v[0].color[2],b.color[2]*b.intensity*0.5f));
    // The flicker stays within [1 - depth, 1] and repeats for the same seed and age.
    for(int i=0;i<200;++i) {
        const float a=static_cast<float>(i)*0.013f;
        const float f=Flicker(7u,0.3f,20.0f,a);
        CHECK(f>=0.7f-1e-5f && f<=1.0f+1e-5f && f==Flicker(7u,0.3f,20.0f,a));
    }
    CHECK(Flicker(7u,0.0f,20.0f,1.0f)==1.0f);
}

static void DarkCores() {
    DarkCore d{};
    std::vector<ShapePrim> v;EmitDarkCore(d,0.0f,1.0f,v);
    // The lens, the halo, the disc's far half, the black sphere, the near half; all at the centre.
    CHECK(v.size()==5);
    if(v.size()==5) {
        CHECK(v[0].type==static_cast<std::uint32_t>(ShapeType::darkLens) && v[1].type==static_cast<std::uint32_t>(ShapeType::glow) &&
              v[2].type==static_cast<std::uint32_t>(ShapeType::accretion) && v[3].type==static_cast<std::uint32_t>(ShapeType::darkCore) &&
              v[4].type==static_cast<std::uint32_t>(ShapeType::accretion));
        CHECK(Near(v[2].p[2],0.0f) && Near(v[4].p[2],1.0f));
        CHECK(Near(Len(v[2].u),d.radius*d.diskOuter) && Near(v[2].p[0],d.diskInner/d.diskOuter));
        float n[3];Cross(v[2].u,v[2].v,n);
        const float up[3]{0.0f,1.0f,0.0f};float want[3];Normalize(d.diskNormal,want,up);
        CHECK(Near(Dot(n,want)/(Len(n)),1.0f,1e-3f));   // the disc tilted as asked
        CHECK(Near(v[0].p[2],d.lensRadius) && Near(v[3].p[0],d.radius) && Near(v[1].p[0],d.radius*d.glowRadius));
    }
    // No lens, no disc, no halo: the sphere alone.
    DarkCore bare{};bare.lensRadius=0.0f;bare.diskOuter=0.0f;bare.glowRadius=0.0f;
    v.clear();EmitDarkCore(bare,0.0f,1.0f,v);
    CHECK(v.size()==1 && v[0].type==static_cast<std::uint32_t>(ShapeType::darkCore));
}

static void Arcs() {
    Arc a{};a.sweepTime=0.1f;a.normal[0]=0.0f;a.normal[1]=0.0f;a.normal[2]=1.0f;a.startDir[0]=0.0f;a.startDir[1]=1.0f;a.startDir[2]=0.0f;
    CHECK(Near(ArcHead(a,0.0f),0.0f) && Near(ArcHead(a,0.05f),0.5f) && Near(ArcHead(a,1.0f),1.0f));
    a.sweepTime=0.0f;
    CHECK(Near(ArcHead(a,0.0f),1.0f));
    std::vector<ShapePrim> v;EmitArc(a,0.0f,1.0f,v);
    CHECK(v.size()==1 && Near(v[0].u[1],a.radius) && Near(v[0].u[0],0.0f));   // angle 0 along the start direction
}

static void Paths() {
    Polyline p{};
    for(int i=0;i<5;++i){p.points.push_back(static_cast<float>(i));p.points.push_back(0.0f);p.points.push_back(0.0f);}
    std::vector<ShapePrim> v;EmitPolyline(p,0.0f,1.0f,v);
    CHECK(v.size()==4);
    if(v.size()==4)CHECK(v[1].p[0]>v[0].p[0] && Near(v[0].p[0],v[3].p[0]) && Near(v[2].pos[0],2.0f) && Near(v[2].u[0],1.0f));
    CHECK(Near(Taper(0,5),0.35f) && Near(Taper(2,5),1.0f));

    // A ribbon: a point per Move (a near one moves the last), segments fading by age, old points dropped.
    ShapeSet set;
    Ribbon r{};r.persist=0.2f;r.minStep=0.5f;
    const Handle h=set.Add(r);
    const float a[3]{0.0f,0.0f,0.0f},b[3]{1.0f,0.0f,0.0f},c[3]{1.1f,0.0f,0.0f},d[3]{2.0f,0.0f,0.0f},e[3]{3.0f,0.0f,0.0f};
    set.Move(h,a);set.Move(h,b);
    std::vector<ShapePrim> out;set.Build(out);
    CHECK(out.size()==1);
    set.Move(h,c);   // within minStep: moves the last point
    out.clear();set.Build(out);
    CHECK(out.size()==1 && Near(out[0].u[0],1.1f));
    set.Step(0.0f);
    set.Step(0.1f);
    set.Move(h,d);
    set.Step(0.05f);
    set.Move(h,e);
    out.clear();set.Build(out);
    CHECK(out.size()==3 && out[0].color[0]<out[2].color[0]);   // the older segment dimmer
    set.Step(0.15f);set.Step(0.15f);   // every point past persist: the newest kept alone, nothing drawn
    out.clear();set.Build(out);
    CHECK(out.empty());
    CHECK(set.Alive(h));   // a ribbon lives until released
}

static void Soots() {
    ShapeSet set;
    Soot d{};d.center[1]=2.0f;d.radius=5.0f;d.wall[2]=1.0f;d.seed=9u;d.env={10.0f,0.0f,0.0f};
    const Handle h=set.Add(d);
    const float to[3]{7.0f,2.0f,0.0f};
    CHECK(set.Move(h,to));
    std::vector<ShapePrim> v;set.Build(v);
    CHECK(v.size()==1 && v[0].type==static_cast<std::uint32_t>(ShapeType::soot));
    CHECK(Near(v[0].pos[0],7.0f) && Near(v[0].u[2],1.0f) && Near(v[0].p[0],5.0f) && Near(v[0].p[1],d.dark) && Near(v[0].p[2],9.0f));
    CHECK(Near(v[0].color[0]+v[0].core[0],0.0f));      // it only darkens
}
static void Cracks() {
    GroundCrack k{};k.glowLife=2.0f;
    CHECK(Near(CrackHeat(k,0.0f),1.0f) && Near(CrackHeat(k,1.0f),0.25f) && Near(CrackHeat(k,3.0f),0.0f));
    std::vector<ShapePrim> v;EmitCrack(k,1.0f,1.0f,v);
    CHECK(v.size()==1 && Near(Len(v[0].u),k.radius) && Near(v[0].u[1],0.0f) && Near(v[0].p[3],k.thickness) && Near(v[0].core[3],k.crackWidth));
    GroundCrack other=k;other.seed=2u;
    std::vector<ShapePrim> w;EmitCrack(other,1.0f,1.0f,w);
    CHECK(!Near(v[0].u[0],w[0].u[0]) || !Near(v[0].u[2],w[0].u[2]));   // a different seed turns the pattern
}

static void Inverse() {
    // A view: rotation about y and a translation, row vectors (p' = p M).
    const float c=std::cos(0.6f),s=std::sin(0.6f);
    const float m[16]{c,0,-s,0, 0,1,0,0, s,0,c,0, 3,-2,7,1};
    float inv[16];
    CHECK(Invert4(m,inv));
    for(int r=0;r<4;++r)for(int k=0;k<4;++k) {
        float sum=0.0f;
        for(int j=0;j<4;++j)sum+=m[r*4+j]*inv[j*4+k];
        CHECK(Near(sum,r==k ? 1.0f : 0.0f,1e-4f));
    }
    const float zero[16]{};
    CHECK(!Invert4(zero,inv));
}

static void Determinism() {
    auto make=[]() {
        ShapeSet set;
        DarkCore d{};set.Add(d);
        RuneDisc r{};set.Add(r);
        Beam b{};b.flicker=0.4f;set.Add(b);
        GroundCrack k{};set.Add(k);
        for(int i=0;i<30;++i)set.Step(1.0f/60.0f);
        std::vector<ShapePrim> v;set.Build(v);
        return v;
    };
    const std::vector<ShapePrim> a=make(),b=make();
    CHECK(a.size()==b.size() && !a.empty() && std::memcmp(a.data(),b.data(),a.size()*sizeof(ShapePrim))==0);
}

int main() {
    Envelopes();
    Lifetimes();
    Bases();
    Runes();
    Beams();
    DarkCores();
    Arcs();
    Paths();
    Cracks();
    Soots();
    Inverse();
    Determinism();
    if(failures){std::printf("gpufx_shapes: %d failure(s)\n",failures);return 1;}
    std::printf("gpufx_shapes: ok\n");
    return 0;
}
