// The streamed world's site props, pure part (src/streamworld_props_logic.h): the PROPS table's rules, the template's
// resource names, the prop's map fragment read back the way 0x1169B0 reads a stock map, the destruction states and the
// blocks made ready ahead.
//   cmake --build build --target streamworld_props_check && build\streamworld_props_check.exe
//   build\streamworld_props_check.exe --file T.PROPS    a table pylib/streamworld_props.py wrote: one summary line
//                                                       (tests/streamworld_props_test.py compares it with Python's)
#include "streamworld_props_logic.h"
#include "streamworld_earth_travel.h"
#include "thread_cpu.h"
#include "thread_watch.h"
#include "heap_census.h"
#include "heap_trace.h"
#include "worker_end.h"
#include "streamworld_packs.h"
#include "streamworld_walk_logic.h"
#include "streamworld_fall_logic.h"
#include "ai_ground_logic.h"
#include "map_packs_logic.h"
#include <algorithm>
#include <atomic>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <thread>
#include <vector>

namespace {
namespace sp=crew::swprops;
namespace sw=crew::streamworld;
int failures=0,checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
std::int32_t I32(const unsigned char* b,std::size_t at) { std::int32_t v;std::memcpy(&v,b+at,4);return v; }
float F32(const unsigned char* b,std::size_t at) { float v;std::memcpy(&v,b+at,4);return v; }
const unsigned char* Rel(const unsigned char* base,const unsigned char* field) {
    const std::int32_t r=I32(field,0);
    return r ? base+r : nullptr;
}
bool WideIs(const unsigned char* p,const char* s) {
    if(!p)return false;
    for(std::size_t i=0;;++i) {
        const unsigned c=static_cast<unsigned>(p[2*i]|(p[2*i+1]<<8));
        if(c!=static_cast<unsigned char>(s[i]))return false;
        if(!c)return true;
    }
}

// --- a small writer (the format again, independently of the parser) ---
void Put(std::vector<unsigned char>& b,const void* p,std::size_t n) { const auto* c=static_cast<const unsigned char*>(p);b.insert(b.end(),c,c+n); }
template<class T> void PutV(std::vector<unsigned char>& b,T v) { Put(b,&v,sizeof v); }
void PutWide(std::vector<unsigned char>& b,const char* s) {
    unsigned char f[2*sp::kWide]{};
    for(std::size_t i=0;s[i] && i<sp::kWide-1;++i)f[2*i]=static_cast<unsigned char>(s[i]);
    Put(b,f,sizeof f);
}
struct TPart { const char* names[6]; bool v3=true,v4=false,rot=false; std::int32_t mode=0,kind=0; };
struct TTemplate {
    const char* name;
    const char* defName;
    const char* entry[3];
    std::vector<TPart> parts;
    std::size_t sgo=0;
    std::vector<float> hull={-5,0,-5, 5,0,-5, 5,0,5, -5,0,5, -5,20,-5, 5,20,-5, 5,20,5, -5,20,5};   // x y z each
    std::vector<unsigned char> structure={};
    std::vector<float> stems={};   // x z radius each
    int type=1;
};
std::vector<unsigned char> TemplateBytes(const TTemplate& t) {
    std::vector<unsigned char> body;
    for(const TPart& p:t.parts) {
        PutV<std::int32_t>(body,p.kind);PutV<float>(body,0.0f);PutV<float>(body,-1.0f);PutV<float>(body,0.0f);
        PutV<std::uint32_t>(body,(p.v3 ? 1u : 0u)|(p.v4 ? 2u : 0u)|(p.rot ? 4u : 0u));
        const float v3[3]={0,0,16},v4[4]={1,1,1,0};
        const float rot[4]={0,0.6f,0,p.rot ? 0.8f : 0.0f};
        Put(body,v3,12);Put(body,v4,16);Put(body,rot,16);PutV(body,p.mode);
        for(const char* n:p.names)PutWide(body,n ? n : "");
    }
    if(t.sgo) {
        std::vector<unsigned char> s(t.sgo);
        std::memcpy(s.data(),"SGO\0",4);
        for(std::size_t i=4;i<s.size();++i)s[i]=static_cast<unsigned char>(i*7);
        Put(body,s.data(),s.size());
    }
    if(!t.structure.empty())Put(body,t.structure.data(),t.structure.size());
    if(!t.stems.empty())Put(body,t.stems.data(),t.stems.size()*sizeof(float));
    const std::size_t size=(sp::kTemplateHead+body.size()+15)&~std::size_t{15};
    std::vector<unsigned char> b;
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(size));PutV<std::uint32_t>(b,static_cast<std::uint32_t>(t.parts.size()));
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(t.sgo));PutV<std::int32_t>(b,t.type);PutV<float>(b,300.0f);PutV<float>(b,1000.0f);
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(t.hull.size()/3));PutV<std::uint32_t>(b,static_cast<std::uint32_t>(t.structure.size()));
    unsigned char name[sp::kNameBytes]{};
    std::memcpy(name,t.name,std::strlen(t.name));
    Put(b,name,sizeof name);
    PutWide(b,t.defName);
    unsigned char rec[sp::kRecordBytes]{};
    const float rot[3]={0,90,0};
    std::memcpy(rec+0x10,rot,12);
    rec[0x20]=3;
    Put(b,rec,sizeof rec);
    for(const char* e:t.entry)PutWide(b,e ? e : "");
    std::vector<float> hull(t.hull);
    hull.resize(sp::kMostHull*3,0.0f);
    Put(b,hull.data(),hull.size()*sizeof(float));
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(t.stems.size()/3));
    Put(b,body.data(),body.size());
    b.resize(size);
    return b;
}
struct TProp { std::uint64_t id; double x,dy,z; float yaw; std::uint16_t tpl; float scale=1.0f; std::uint32_t group=0; };
struct TFar { double x,dy,z; float yaw; std::uint16_t tpl; std::uint32_t members; };
std::vector<unsigned char> TableBytes(const std::vector<TTemplate>& ts,std::vector<TProp> props,const std::vector<TFar>& fars={}) {
    std::vector<unsigned char> section;
    for(const TTemplate& t:ts){const auto tb=TemplateBytes(t);section.insert(section.end(),tb.begin(),tb.end());}
    std::sort(props.begin(),props.end(),[](const TProp& a,const TProp& b){
        const sw::BlockKey ka=sw::BlockOf(a.x,a.z),kb=sw::BlockOf(b.x,b.z);
        return ka<kb || (ka==kb && a.id<b.id);
    });
    std::vector<std::pair<sw::BlockKey,std::uint32_t>> buckets;
    for(const TProp& p:props) {
        const sw::BlockKey k=sw::BlockOf(p.x,p.z);
        if(buckets.empty() || buckets.back().first!=k)buckets.emplace_back(k,0);
        ++buckets.back().second;
    }
    std::vector<unsigned char> b;
    Put(b,"SWPR",4);PutV<std::uint32_t>(b,sp::kVersion);PutV<std::uint32_t>(b,static_cast<std::uint32_t>(ts.size()));
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(buckets.size()));PutV<std::uint32_t>(b,static_cast<std::uint32_t>(props.size()));
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(section.size()));PutV<std::uint32_t>(b,static_cast<std::uint32_t>(fars.size()));
    PutV<std::uint32_t>(b,0);
    Put(b,section.data(),section.size());
    std::uint32_t first=0;
    for(const auto& bk:buckets){PutV(b,bk.first.x);PutV(b,bk.first.z);PutV(b,first);PutV(b,bk.second);first+=bk.second;}
    for(const TProp& p:props) {
        PutV(b,p.id);PutV(b,p.x);PutV(b,p.dy);PutV(b,p.z);PutV(b,p.yaw);PutV(b,p.scale);PutV(b,p.tpl);
        PutV<std::uint16_t>(b,0);PutV<std::uint32_t>(b,p.group);
    }
    for(const TFar& f:fars) {
        PutV(b,f.x);PutV(b,f.dy);PutV(b,f.z);PutV(b,f.yaw);PutV(b,f.tpl);PutV<std::uint16_t>(b,0);PutV(b,f.members);
        PutV<std::uint32_t>(b,0);
    }
    return b;
}
std::vector<TTemplate> Sample() {
    TTemplate a{"bd7040_a","com_ym_bd7040.mosb",{"ym_bd7040_gr.mdb","ym_bd7040_gr.hkt",nullptr},{},64};
    a.parts.push_back(TPart{{"p1.hkt","p1_hk.mdb","p1_hk.hkt","p1.mdb","p1_lod.mdb",nullptr},true,true});
    a.parts.push_back(TPart{{"p2.hkt",nullptr,nullptr,"p2.mdb",nullptr,nullptr},false,false});
    a.parts.push_back(TPart{{"p1.hkt",nullptr,nullptr,"p1.mdb",nullptr,nullptr},true,false,true,6});
    TTemplate b{"bridge","ksm_nw_pbridge01.MOSB",{nullptr,nullptr,nullptr},{},0};
    b.parts.push_back(TPart{{"br.hkt","br_hk.mdb","br_hk.hkt","br.mdb","br_lod.mdb",nullptr},true,true});
    return {a,b};
}
std::vector<TProp> SampleProps() {
    return {{5,100.0,0.0,100.0,0.5f,0},{2,200.0,1.5,300.0,-1.0f,1},{9,-10.0,0.0,5.0,3.1f,0},{7,1500.0,0.0,-20.0,0.0f,1},
            {3,1600.0,0.0,-900.0,0.0f,0}};
}

bool Parses(const std::vector<unsigned char>& b,const char** why=nullptr) {
    sp::Table t;
    const char* w=nullptr;
    const bool ok=t.Parse(b,&w);
    if(why)*why=w;
    return ok;
}

void TableChecks() {
    const std::vector<unsigned char> bytes=TableBytes(Sample(),SampleProps());
    sp::Table t;
    const char* why=nullptr;
    Check(t.Parse(bytes,&why),"the sample table parses");
    if(why)std::printf("  why: %s\n",why);
    Check(t.Templates()==2 && t.Props()==5 && t.Buckets().size()==3,"2 templates, 5 props, 3 buckets");
    const sp::Bucket b00=t.Find({0,0});
    Check(b00.count==2 && t.PropAt(b00.first).id==2 && t.PropAt(b00.first+1).id==5,"block (0, 0): ids 2 and 5, by id");
    Check(t.Find({-1,0}).count==1 && t.PropAt(t.Find({-1,0}).first).id==9,"block (-1, 0): id 9 (negative x)");
    Check(t.Find({1,-1}).count==2 && t.PropAt(t.Find({1,-1}).first).id==3 && t.Find({1,0}).count==0,"block (1, -1) has ids 3 and 7, (1, 0) none");
    Check(t.TemplateNamed("bridge")==1 && t.TemplateNamed("nope")<0,"templates by name");
    const sp::TemplateView& tv=t.Template(0);
    Check(tv.parts==3 && tv.sgoBytes==64 && tv.defType==1 && tv.durability==300.0f && WideIs(tv.DefName(),"com_ym_bd7040.mosb"),
          "the template's head read back");
    const sp::Prop& p=t.PropAt(t.Find({0,0}).first);
    Check(p.dy==1.5 && p.yaw==-1.0f && p.tpl==1,"a prop read back");

    auto broken=[&](auto&& edit,const char* what) {
        std::vector<unsigned char> b=bytes;
        edit(b);
        Check(!Parses(b),what);
    };
    broken([](std::vector<unsigned char>& b){b[0]='X';},"refused: magic");
    broken([](std::vector<unsigned char>& b){b.push_back(0);},"refused: a byte past the counts");
    broken([](std::vector<unsigned char>& b){b[32+sp::kTName]='!';},"refused: a template name with '!'");
    broken([](std::vector<unsigned char>& b){b[32+sp::kTRecord+4]=1;},"refused: a template record with a position");
    broken([](std::vector<unsigned char>& b){b[32+sp::kTemplateHead+sp::kPFlags]=8;},"refused: a part's vector flags");
    broken([](std::vector<unsigned char>& b){b[32+sp::kTemplateHead+sp::kPFlags]|=4;},"refused: a rotation that is none");
    broken([](std::vector<unsigned char>& b){b[32+4]=0;},"refused: a template with no parts");
    {
        std::vector<TProp> ps=SampleProps();
        ps[0].scale=2.0f;
        Check(!Parses(TableBytes(Sample(),ps)),"refused: scale 2");
        ps=SampleProps();
        ps[1].id=5;
        Check(!Parses(TableBytes(Sample(),ps)),"refused: two props with one id (same block)");
        ps=SampleProps();
        ps[4].id=5;
        Check(!Parses(TableBytes(Sample(),ps)),"refused: two props with one id (other blocks)");
        ps=SampleProps();
        ps[0].tpl=2;
        Check(!Parses(TableBytes(Sample(),ps)),"refused: a template index past the table");
        ps=SampleProps();
        ps[0].yaw=4.0f;
        Check(!Parses(TableBytes(Sample(),ps)),"refused: yaw past pi");
        ps=SampleProps();
        ps[0].id=0;
        Check(!Parses(TableBytes(Sample(),ps)),"refused: id 0");
        std::vector<TTemplate> ts=Sample();
        ts[1].name="bd7040_a";
        Check(!Parses(TableBytes(ts,SampleProps())),"refused: two templates with one name");
        ts=Sample();
        ts[1].parts[0].names[3]=nullptr;
        Check(!Parses(TableBytes(ts,SampleProps())),"refused: a part without a model");
        ts=Sample();
        ts[1].defName="ktg_yy_tvtower.mdx";
        Check(!Parses(TableBytes(ts,SampleProps())),"refused: a .mdx def (.mosb only)");
        ts=Sample();
        ts[0].hull={0,0,0, 1,0,0};
        Check(!Parses(TableBytes(ts,SampleProps())),"refused: a hull of 2 points");
        ts=Sample();
        ts[0].hull[4]=2000.0f;
        Check(!Parses(TableBytes(ts,SampleProps())),"refused: a hull point past 1000 m");
        ts=Sample();
        ts[0].hull.clear();
        Check(Parses(TableBytes(ts,SampleProps())),"a template without a hull (no obstacle) parses");
        ts=Sample();
        ts[0].hull.resize(17*3,1.0f);
        Check(!Parses(TableBytes(ts,SampleProps())),"refused: 17 hull points");
        ts=Sample();
        ts[1].stems={1.0f,2.0f,0.3f, -4.0f,0.5f,0.24f};
        sp::Table trunks;
        float v[3]{};
        const bool read=trunks.Parse(TableBytes(ts,SampleProps()),nullptr);
        if(read)trunks.Template(1).Stem(1,v);
        Check(read && trunks.Template(0).stems==0 && trunks.Template(1).stems==2 && v[0]==-4.0f && v[1]==0.5f && v[2]==0.24f,"a clump's trunks read back");
        ts[1].stems[5]=0.0f;
        Check(!Parses(TableBytes(ts,SampleProps())),"refused: a trunk of no width");
    }
    // A prop outside its bucket's block: move the first prop of bucket (-1, 0) into block (0, 0) in place.
    {
        std::vector<unsigned char> b=bytes;
        const std::uint32_t tb=static_cast<std::uint32_t>(I32(b.data(),20));
        const std::size_t props=32+tb+3*sp::kBucketBytes;
        const double x=10.0;
        std::memcpy(b.data()+props+8,&x,8);   // the first prop in file order is block (-1, 0)'s
        Check(!Parses(b),"refused: a prop not in its bucket's block");
    }
    // Buckets out of order: swap the first two bucket records.
    {
        std::vector<unsigned char> b=bytes;
        const std::uint32_t tb=static_cast<std::uint32_t>(I32(b.data(),20));
        unsigned char* const q=b.data()+32+tb;
        unsigned char tmp[16];
        std::memcpy(tmp,q,16);std::memcpy(q,q+16,16);std::memcpy(q+16,tmp,16);
        Check(!Parses(b),"refused: buckets out of order");
    }
    Check(Parses(TableBytes(Sample(),{})),"a table of templates and no props parses");
}

// Far groups: a low-model template (index 2) and two groups in block (0, 0) and one in (1, -1).
std::vector<TTemplate> FarSample() {
    std::vector<TTemplate> ts=Sample();
    TTemplate f{"far_0","far_0.mosb",{nullptr,nullptr,nullptr},{},0};
    f.parts.push_back(TPart{{nullptr,nullptr,nullptr,"far_0.mdb","far_0_lod.mdb",nullptr},false,false});
    f.hull.clear();
    ts.push_back(f);
    return ts;
}
std::vector<TProp> FarProps() {
    std::vector<TProp> ps=SampleProps();
    ps[0].group=1;ps[1].group=1;   // ids 5 and 2, block (0, 0)
    ps[4].group=3;               // id 3, block (1, -1)
    return ps;                 // ids 9 and 7: no far group
}
std::vector<TFar> Fars() { return {{150.0,0.0,200.0,0.0f,2,2},{900.0,0.0,900.0,0.0f,2,0},{1600.0,0.0,-500.0,0.5f,2,1}}; }

void FarChecks() {
    std::vector<TFar> fs=Fars();
    fs[1].members=1;
    std::vector<TProp> ps=FarProps();
    ps[3].group=2;   // id 7 at (1500, -20): block (1, -1), not group 2's (0, 0)
    Check(!Parses(TableBytes(FarSample(),ps,fs)),"refused: a far group's member in another block");
    ps=FarProps();
    fs=Fars();
    const char* why=nullptr;
    Check(!Parses(TableBytes(FarSample(),ps,fs),&why),"refused: a far group with no members");
    fs.erase(fs.begin()+1);
    ps[4].group=2;
    sp::Table t;
    why=nullptr;
    Check(t.Parse(TableBytes(FarSample(),ps,fs),&why),"two far groups parse");
    if(why)std::printf("  why: %s\n",why);
    const sp::Bucket f00=t.FarsOf({0,0}),f1m1=t.FarsOf({1,-1});
    Check(t.Fars()==2 && f00.first==0 && f00.count==1 && f1m1.first==1 && f1m1.count==1 && t.FarsOf({5,5}).count==0,
          "the far groups by block");
    const sp::Bucket b00=t.Find({0,0});
    Check(t.PropAt(b00.first).group==1 && t.PropAt(b00.first+1).group==1 && t.FarAt(1).members==1 && t.FarAt(1).yaw==0.5f,
          "the members' far numbers and the group's fields read back");
    auto refused=[&](auto&& edit,const char* what) {
        std::vector<TTemplate> ts2=FarSample();
        std::vector<TProp> ps2=ps;
        std::vector<TFar> fs2=fs;
        edit(ts2,ps2,fs2);
        Check(!Parses(TableBytes(ts2,ps2,fs2)),what);
    };
    refused([](auto&,auto&,auto& f){f[0].members=3;},"refused: a member count not the props naming the group");
    refused([](auto&,auto& p,auto&){p[0].group=3;},"refused: a prop naming a far group past the table");
    refused([](auto&,auto&,auto& f){std::swap(f[0],f[1]);},"refused: far groups not by block");
    refused([](auto& t,auto&,auto&){t[2].hull={0,0,0, 1,0,0, 0,0,1};},"refused: a far template with a hull");
    refused([](auto& t,auto&,auto&){t[2].parts[0].names[0]="far_0.hkt";},"refused: a far template with collision");
    refused([](auto& t,auto&,auto&){t[2].entry[0]="far_gr.mdb";},"refused: a far template with a _gr ground");
    refused([](auto&,auto&,auto& f){f[0].tpl=0;},"refused: a far group on a prop's template");
    refused([](auto&,auto& p,auto&){p[2].tpl=2;},"refused: a prop on a far template");
    refused([](auto&,auto&,auto& f){f[0].yaw=4.0f;},"refused: a far group's yaw past pi");
}

void SurveyTravelChecks() {
    namespace site=sw::site;
    struct Frame {
        unsigned place;
        double shift;
        explicit operator bool() const {return true;}
        bool PreservesHandedness() const {return true;}
        double Rotation() const {return 0.;}
        unsigned Ordinal() const {return place;}
        bool ToWorld(double x,double z,double& wx,double& wz) const {
            wx=x+shift;wz=z;return true;
        }
    };
    auto groups=Fars();groups.erase(groups.begin()+1);
    auto rows=FarProps();rows[4].group=2;
    const auto bytes=TableBytes(FarSample(),rows,groups);
    const auto load=[&](unsigned place,double shift) {
        auto projected=std::make_shared<sp::Table>();
        const char* why=nullptr;
        Check(projected->Parse(bytes,&why) && projected->Reproject(Frame{place,shift}),
              "Earth survey: project the verified table");
        return projected;
    };
    const site::SurveySpot first{1,0.,0.},next{2,5600.,0.},lap{1,40030228.,0.};
    Check(site::DesiredSurvey(first,next,2800.,0.).Same(first) &&
          site::DesiredSurvey(first,next,5400.,0.).Same(next),"Earth survey: no churn on shared borders");
    Check(!site::DesiredSurvey(first,{},100000.,0.) && !first.Same(lap) &&
          site::DesiredSurvey({},lap,40030228.,0.).Same(lap),"Earth survey: empty region and repeat after a full lap");
    Check(site::CanRebind(0,0,0,0) && !site::CanRebind(1,0,0,0) &&
          !site::CanRebind(0,1,0,0) && !site::CanRebind(0,0,1,0) &&
          !site::CanRebind(0,0,0,1),"Earth survey: await every native lifetime and renderer fence");
    site::SurveyBlocks live;
    live.Observe({-2,3},true);live.Observe({-2,3},true);live.Observe({0,0},true);
    live.Observe({-2,3},false);
    Check(live.count==1 && live.keys[0]==sw::BlockKey{0,0},"Earth survey: replay only the current terrain");
    sp::States states;
    std::uint64_t firstId=0;
    std::weak_ptr<sp::Table> released;
    {
        auto projected=load(0,900.);
        released=projected;
        Check(projected->Props()==5 && projected->Fars()==2 && projected->Spill()==24.,
              "Earth survey: whole authored units cross their source edge without duplication");
        sp::OpenGround open(projected);
        unsigned found=0;
        open.Nearby(1000.,100.,1.,[&](const sp::Prop& p,const sp::TemplateView&) {
            ++found;firstId=p.id;
            Check(projected->Owner(p)==sw::BlockKey{1,0} && sw::BlockOf(p.x,p.z)==sw::BlockKey{0,0},
                  "Earth survey: a member in another block keeps one far owner");
        });
        Check(found==1 && firstId && states.Apply({1,firstId,sp::EventKind::kDestroyed}),
              "Earth survey: spatial query reaches the overhanging member and records the destruction");
    }
    Check(released.expired(),"Earth survey: no source pointer held in the state ledger");
    {
        auto other=load(1,6500.);
        Check(other->PropNamed(firstId)<0,"Earth survey: identical local IDs cannot damage a neighbouring town");
    }
    auto returned=load(0,40030228.);
    const auto at=returned->PropNamed(firstId);
    Check(at>=0 && sp::BuildFor(returned->Template(returned->PropAt(std::size_t(at)).tpl),
                                states.Of(firstId)).destroyed,
          "Earth survey: the original destroyed model stays destroyed on another visit");
    Check(!sp::Table::EarthId(4096,0) && !sp::Table::EarthId(0,sp::kMostProps),
          "Earth survey: reject out-of-range source IDs");
}

void MotionChecks() {
    sp::MotionParams mp;
    sp::Motion m;
    Check(sp::TrackMotion(m,0,0,1000,mp)==sp::Moved::kStart && m.vx==0.0,"motion: the first sample only places it");
    Check(sp::TrackMotion(m,1,0,1020,mp)==sp::Moved::kWait && m.x==0.0,"motion: a step under 50 ms waits");
    for(int i=1;i<=100;++i)sp::TrackMotion(m,200.0*0.1*i,0,1000+100*static_cast<std::uint64_t>(i),mp);
    Check(std::fabs(m.vx-200.0)<1.0 && m.vz==0.0,"motion: 200 m/s held 10 s eases to 200");
    sp::TrackMotion(m,m.x+200.0*0.8,0,m.ms+800,mp);
    Check(std::fabs(m.vx-200.0)<1.0,"motion: a 0.8 s frame at the same speed keeps it");
    const double vBefore=m.vx;
    sp::TrackMotion(m,m.x+20.0,0,m.ms+800,mp);   // a slow step's noise: 25 m/s for one sample
    Check(m.vx>vBefore*0.5 && m.vx<vBefore,"motion: one slow step eased in, not taken whole");
    double jumped=0.0;
    Check(sp::TrackMotion(m,m.x+2509.0,0,m.ms+50,mp,&jumped)==sp::Moved::kJump && jumped==2509.0 && m.vx==0.0,
          "motion: 2509 m in 50 ms is a jump, no speed made of it");
    Check(sp::TrackMotion(m,m.x+10.0,0,m.ms+100,mp)==sp::Moved::kStep && m.vx>0.0 && m.vx<100.0,"motion: on from the jump's spot");
    sp::Motion n;
    sp::TrackMotion(n,0,0,0,mp);
    Check(sp::TrackMotion(n,500.0,0,1000,mp)==sp::Moved::kStep,"motion: 500 m in 1 s is a move (under 300 + 400)");
    Check(sp::TrackMotion(n,500.0+800.0,0,2000,mp)==sp::Moved::kJump,"motion: 800 m in 1 s is a jump");
    // swprops6: the warp lands 16 ms after the last sample; waited out to 50 ms its first frames were a run's.
    sp::Motion w;
    sp::TrackMotion(w,0,0,0,mp);
    sp::TrackMotion(w,10.0,0,100,mp);
    jumped=0.0;
    Check(sp::TrackMotion(w,10.0+4344.0,0,116,mp,&jumped)==sp::Moved::kJump && jumped==4344.0 && w.x==4354.0 && w.vx==0.0,
          "motion: a 4344 m warp 16 ms after a sample is a jump on that sample (not waited out to 50 ms)");
    Check(sp::TrackMotion(w,4354.0+3.0,0,133,mp)==sp::Moved::kWait,"motion: and a step 17 ms on from it still waits");
}

// The racetrack's right-angle corner (swprops6, SWTOW: 200 m/s north up x=1700 to z=1000, then west): every unit that
// comes within `near` of the player is built (ready or placed) the step before (its batch: one step on the worker).
// `prepOn` false is the singles built only once wanted (near the lead segment): the eased lead points north past the
// corner, a unit on the way west came within `near` the step it was first wanted.
int CornerLate(bool prepOn) {
    sp::NearParams np;
    sp::MotionParams mp;
    sp::Motion m;
    struct U { double box[4]; bool isNear=false,prep=false,built=false; };
    std::vector<U> units;
    for(double x=-500.0;x<=2400.0;x+=40.0)
        for(double z=0.0;z<=2200.0;z+=40.0) {
            U u;
            u.box[0]=x;u.box[1]=z;u.box[2]=x+10.0;u.box[3]=z+10.0;
            units.push_back(u);
        }
    int late=0;
    double px=1700.0,pz=-2000.0;
    for(std::uint64_t step=0;step<1200;++step) {
        const std::uint64_t ms=step*50/3;
        const double sp200=200.0/60.0;
        if(pz<1000.0)pz=(std::min)(1000.0,pz+sp200);else px-=sp200;
        sp::TrackMotion(m,px,pz,ms,mp);
        double ax=0,az=0;
        sp::LeadPoint(px,pz,m.vx,m.vz,np,ax,az);
        for(U& u:units) {
            const double dist=sp::SegmentBoxDistance(px,pz,ax,az,u.box),now=sp::PointBoxDistance(px,pz,u.box);
            if(now<=np.radius && !u.built)++late;
            const bool wasNear=u.isNear;
            u.isNear=sp::NearNow(u.isNear,dist,np);
            u.prep=prepOn && sp::PrepNow(u.prep,wasNear && !u.isNear,now,np);
            const sp::ItemUse use=sp::UseOf(sp::UnitShow(false,u.isNear,false,u.built,false),u.built && wasNear,u.prep,false);
            u.built=use.want || use.prep;   // what the batch started this step has built by the next
        }
    }
    return late;
}

void CornerChecks() {
    Check(CornerLate(false)>0,"corner: wanted only near the eased lead, a unit past the corner came near unbuilt (the bug's shape)");
    const int late=CornerLate(true);
    if(late)std::printf("corner: %d unit steps near unbuilt\n",late);
    Check(late==0,"corner: built ahead within near + prep of the player, every unit near is built a step before");
    sp::NearParams np;
    Check(sp::PrepNow(false,false,650.0,np) && !sp::PrepNow(false,false,651.0,np) && sp::PrepNow(true,false,800.0,np) &&
          !sp::PrepNow(true,false,801.0,np),"prep: built ahead at 650 m, let go past 800 m");
    const sp::Show none{},all{true,false,false};
    Check(sp::UseOf(none,false,true,false).prep && !sp::UseOf(none,false,true,false).want && sp::UseOf(all,false,true,false).want &&
          !sp::UseOf(all,true,true,true).want && !sp::UseOf(all,true,true,true).prep,"made ahead though not wanted, but not the one the probe holds down");
    Check(!sp::PrepNow(true,true,700.0,np),"prep: a unit leaving near is not kept built ahead (its singles are taken down)");
}

void TierChecks() {
    sp::NearParams np;
    double ax=0,az=0;
    sp::LeadPoint(0,0,100.0,0.0,np,ax,az);
    Check(ax==400.0 && az==0.0,"lead: 100 m/s east for 4 s");
    sp::LeadPoint(0,0,0.0,4000.0,np,ax,az);
    Check(ax==0.0 && az==1600.0,"lead: the speed capped at 400 m/s");
    const double box[4]={100,100,200,200};
    Check(sp::SegmentBoxDistance(150,0,150,300,box)==0.0,"segment through the box: 0");
    Check(sp::SegmentBoxDistance(150,150,150,150,box)==0.0,"a point inside: 0");
    Check(std::fabs(sp::SegmentBoxDistance(0,0,0,300,box)-100.0)<1e-9,"segment beside the box: 100");
    Check(std::fabs(sp::SegmentBoxDistance(0,0,50,50,box)-std::sqrt(2.0)*50.0)<1e-9,"segment pointing at the corner: its end to the corner");
    Check(std::fabs(sp::SegmentBoxDistance(0,150,150,0,box)-50.0/std::sqrt(2.0))<1e-9,"the box's corner nearest the segment's middle");
    Check(sp::NearNow(false,500.0,np) && !sp::NearNow(false,501.0,np) && sp::NearNow(true,640.0,np) && !sp::NearNow(true,651.0,np),
          "near at 500 m, left past 650 m");
    sp::Table t;
    t.Parse(TableBytes(Sample(),SampleProps()),nullptr);
    double pb[4];
    sp::Prop p;
    p.x=100;p.z=100;p.yaw=static_cast<float>(sp::kPi/2);p.tpl=0;
    sp::PropBox(t.Template(0),p,pb);
    Check(std::fabs(pb[0]-95.0)<1e-4 && std::fabs(pb[2]-105.0)<1e-4 && std::fabs(pb[1]-95.0)<1e-4 && std::fabs(pb[3]-105.0)<1e-4,
          "a prop's box: its 10 m hull about its position");
    // Handing over (hasFar, near, marked, singlesIn, farIn).
    auto show=[](bool f,bool n,bool m,bool si,bool fi){const sp::Show s=sp::UnitShow(f,n,m,si,fi);return (s.singles ? 1 : 0)|(s.farModel ? 2 : 0)|(s.keep ? 4 : 0);};
    Check(show(true,false,false,false,true)==2,"far and clean: the far model only");
    Check(show(true,true,false,false,true)==3,"coming near: the far model stays until the singles are in");
    Check(show(true,true,false,true,true)==1,"near and the singles in: the far model goes");
    // The live run of 2026-12-22: every far group's singles built and attached for want of its far model, then taken down (922 of
    // the 2549 attaches of the start, and again every lap).
    Check(show(true,false,false,true,false)==6 && show(true,false,false,false,false)==6,
          "far, the far model not in: the singles that stand stay, none is built for it");
    Check(sp::ItemWant(false,true,true) && !sp::ItemWant(false,true,false) && sp::ItemWant(true,false,false) && !sp::ItemWant(false,false,true),
          "kept: only what is placed; wanted: placed or not; neither: goes");
    // The worker's order: what is wanted now before what is built ahead, the nearest first.
    Check(sp::BuildFirst(true,900.0,false,10.0) && !sp::BuildFirst(false,10.0,true,900.0) && sp::BuildFirst(true,1.0,true,2.0) &&
          !sp::BuildFirst(false,2.0,false,1.0),"the wanted built before the ones built ahead");
    // A frame's share of a list: the budget, never less than the least.
    Check(sp::StepMore(0,1,9999.0,1500.0) && !sp::StepMore(1,1,1500.0,1500.0) && sp::StepMore(40,1,1499.0,1500.0) &&
          sp::StepMore(15,16,9999.0,1500.0) && !sp::StepMore(16,16,9999.0,1500.0),"a step goes on to the frame's budget, its least done whatever the time");
    Check(show(true,false,true,false,false)==1,"far but a member destroyed: the singles, not the far model");
    Check(show(true,false,true,false,true)==3,"a member destroyed while the far model stands: it stays until the singles are in");
    Check(show(false,false,false,true,false)==0 && show(false,true,false,false,false)==1,"no far group: the single near only");
    Check(show(false,false,true,true,false)==0,"no far group, destroyed, far: nothing (no far model to be wrong)");
    // Missing from the draw near the player (none, placed, given up).
    Check(sp::NearMissing(false,false,false),"near, builds something, not placed: missing");
    Check(!sp::NearMissing(false,true,false) && !sp::NearMissing(true,false,false) && !sp::NearMissing(false,false,true),
          "placed, building nothing (a ruin without `_gr`) or given up: not missing");
}

void NeedsChecks() {
    sp::Table t;
    t.Parse(TableBytes(Sample(),SampleProps()),nullptr);
    std::vector<sp::NeedName> n;
    sp::TemplateNeeds(t.Template(0),n);
    const char* const want[][2]={{"p1.mdb","m"},{"p1_lod.mdb","m"},{"p1_hk.mdb","m"},{"p2.mdb","m"},{"ym_bd7040_gr.mdb","m"},
                                 {"p1.hkt","c"},{"p1_hk.hkt","c"},{"p2.hkt","c"},{"ym_bd7040_gr.hkt","c"}};
    bool ok=n.size()==sizeof want/sizeof want[0];
    for(std::size_t i=0;ok && i<n.size();++i) {
        std::u16string w;
        for(const char* c=want[i][0];*c;++c)w.push_back(static_cast<char16_t>(*c));
        ok=n[i].name==w && n[i].collision==(want[i][1][0]=='c');
    }
    Check(ok,"the template's needs: models (parts, then the _gr), then collision, each once");
}

void FragmentChecks() {
    sp::Table t;
    t.Parse(TableBytes(Sample(),SampleProps()),nullptr);
    const sp::TemplateView& tv=t.Template(0);
    std::vector<unsigned char> buf(sp::FragmentSize(tv));
    sp::Place pl;
    pl.local=5000;
    pl.pos[0]=10.0f;pl.pos[1]=2.0f;pl.pos[2]=-3.0f;
    pl.yaw=static_cast<float>(sp::kPi/2);
    pl.omit=2;   // part 1 broken off
    sp::Layout o;
    Check(sp::BuildPropFragment(buf.data(),buf.size(),tv,pl,o),"the fragment builds");
    Check(o.size<=buf.size() && o.parts==2,"within FragmentSize, 2 of 3 parts kept");
    const unsigned char* const b=buf.data();
    const unsigned char* const rec=b+o.mapb+I32(b,o.mapb+sp::kMapbRecords)+std::size_t{5000}*sp::kRecordSize;
    Check(rec==b+o.record,"mapb header +0x20 + local * 0x48 = the record");
    const unsigned char* const ent=b+o.mapo+I32(b,o.mapo+sp::kMapoEntries)+std::size_t{5000}*sp::kEntrySize;
    Check(ent==b+o.entry,"mapo header +8 + local * 0x1C = the entry");
    const unsigned char* const def=Rel(rec,rec);
    Check(def==b+o.def && I32(def,0)==1 && F32(def,0x18)==300.0f && WideIs(Rel(def+0xC,def+0xC),"com_ym_bd7040.mosb"),
          "the def: type, durability, name");
    const unsigned char* const sgo=Rel(def+4,def+4);
    Check(sgo && std::memcmp(sgo,tv.Sgo(),64)==0,"the def's SGO is the template's, copied whole");
    Check(F32(rec,4)==10.0f && F32(rec,8)==2.0f && F32(rec,12)==-3.0f && std::fabs(F32(rec,0x14)-90.0f)<1e-4f && rec[0x20]==3,
          "the record: position, yaw in degrees, the template's other fields kept");
    Check(I32(ent,8)==2 && F32(ent,0xC)==1000.0f && WideIs(Rel(ent,ent+0x10),"ym_bd7040_gr.mdb") &&
          WideIs(Rel(ent,ent+0x14),"ym_bd7040_gr.hkt") && I32(ent,0x18)==0,"the entry: 2 parts, +0xC, the _gr names, +0x18 none");
    const unsigned char* const arr=Rel(ent,ent+4);
    const unsigned char* const p0=Rel(arr,arr);
    const unsigned char* const p1=Rel(arr+4,arr+4);
    Check(WideIs(Rel(p0,p0+0x20),"p1.mdb") && WideIs(Rel(p0,p0+0x28),"p1_lod.mdb") && I32(p0,0x30)==0 && F32(p0,0x24)==-1.0f,
          "part 0 kept: its names, an absent LOD 0");
    Check(WideIs(Rel(p1,p1+0x20),"p1.mdb") && WideIs(Rel(p1,p1+4),"p1.hkt") && I32(p1,0x14)==0,"part 1 is the template's part 2 (part 1 left out)");
    const unsigned char* const v3=Rel(p0,p0+0xC);
    const unsigned char* const v4=Rel(p0,p0+0x10);
    Check(v3 && v4 && F32(v3,8)==16.0f && F32(v4,0)==1.0f,"part 0's vectors");
    Check(I32(p1,0x10)==0 && Rel(p1,p1+0xC),"part 1: vec3, no vec4");
    const unsigned char* const rot=Rel(p1,p1+8);
    Check(rot && F32(rot,0)==0.0f && F32(rot,4)==0.6f && F32(rot,12)==0.8f && I32(p1,0x38)==6,"part 1: its rotation at +8 and its +0x38");
    Check(I32(p0,8)==0 && I32(p0,0x38)==0,"part 0: turned by nothing");
    // Destroyed: every part left out, the entry alone.
    sp::Place gone=pl;
    gone.omit=~std::uint64_t{0};
    Check(sp::BuildPropFragment(buf.data(),buf.size(),tv,gone,o) && o.parts==0,"destroyed: no part, the entry and its _gr stay");
    Check(!sp::BuildPropFragment(buf.data(),sp::FragmentSize(tv)-16,tv,pl,o),"refused: a buffer short of FragmentSize");
    float m[16];
    sp::YawMatrix(0.0f,pl.pos,m);
    Check(m[0]==1.0f && m[10]==1.0f && m[12]==10.0f && m[15]==1.0f,"yaw 0: identity rotation, the position in row 4");
}

void StateChecks() {
    std::vector<sp::StateEvent> evs={
        {1,10,sp::EventKind::kHp,250.0f,0},{2,10,sp::EventKind::kHp,120.0f,0},{3,11,sp::EventKind::kBroken,0.0f,0x5},
        {4,11,sp::EventKind::kBroken,0.0f,0x2},{5,12,sp::EventKind::kDestroyed,0.0f,0},{6,10,sp::EventKind::kHp,200.0f,0}};
    sp::States a,b;
    for(const auto& e:evs)a.Apply(e);
    for(auto it=evs.rbegin();it!=evs.rend();++it)b.Apply(*it);
    Check(a.Hash()==b.Hash() && a.Of(10).hp==120.0f && b.Of(10).hp==120.0f,"order-free: hp the lowest whatever the order");
    Check(a.Of(11).broken==0x7 && a.Of(12).destroyed && !a.Of(10).destroyed && a.Of(99).hp<0.0f,"broken parts add up; destroyed sticks");
    Check(!a.Apply(evs[0]) && a.Count()==6,"a seq applied twice is refused");
    Check(!a.Apply({7,0,sp::EventKind::kHp,1.0f,0}) && !a.Apply({8,1,sp::EventKind::kHp,-1.0f,0}) &&
          !a.Apply({9,1,sp::EventKind::kBroken,0.0f,0}) && !a.Apply({0,1,sp::EventKind::kDestroyed,0.0f,0}),
          "refused: id 0, hp < 0, no parts, seq 0");
    const std::vector<unsigned char> bytes=a.Serialize();
    sp::States c;
    Check(c.Deserialize(bytes.data(),bytes.size()) && c.Hash()==a.Hash() && c.Of(11).broken==0x7 && c.LastSeq()==6,
          "serialised and read back: the same states and hash");
    std::vector<unsigned char> bad=bytes;
    bad[12+12]=9;   // the first event's kind
    sp::States d;
    Check(!d.Deserialize(bad.data(),bad.size()) && d.Count()==0,"refused whole: a bad event in the bytes");
    Check(!d.Deserialize(bytes.data(),bytes.size()-1),"refused: a short buffer");
}

void EventDataChecks() {
    const sp::StateEvent e{0,0x1234567890ull,sp::EventKind::kBroken,12.5f,0x30};
    unsigned char d[sp::kEventDataBytes];
    sp::EncodeEventData(e,d);
    sp::StateEvent r;
    Check(sp::DecodeEventData(77,d,sizeof d,r) && r.seq==77 && r.id==e.id && r.kind==e.kind && r.hp==12.5f && r.parts==0x30,
          "event data: encoded and decoded, the channel's seq taken");
    Check(!sp::DecodeEventData(77,d,sizeof d-1,r) && !sp::DecodeEventData(0,d,sizeof d,r),"event data refused: short, seq 0");
    d[0]=2;
    Check(!sp::DecodeEventData(77,d,sizeof d,r),"event data refused: version 2");
    sp::StateEvent out[2];
    sp::State known;
    Check(sp::NewEvents(known,{false,300.0f},300.0f,0.05f,out)==0,"untouched: no event");
    {
        // A guest fells a prop: it reports the fall; the host takes the event and its standing one follows; the one that
        // reported has nothing more to say; the storey collapse's are BULD's.
        sp::States room;
        sp::StateEvent fall[2];
        Check(sp::NewEvents(room.Of(77),{true,0.0f},300.0f,0.05f,fall)==1,"a guest's fall: one event");
        fall[0].id=77;fall[0].seq=9;
        Check(!sp::FollowsFall(room.Of(77),false),"the host's stands until the event");
        room.Apply(fall[0]);
        Check(sp::FollowsFall(room.Of(77),false) && !sp::FollowsFall(room.Of(77),true) && !sp::FollowsFall(room.Of(78),false),
              "the event taken: a standing one falls, a managed or another one does not");
        Check(sp::NewEvents(room.Of(77),{true,0.0f},300.0f,0.05f,fall)==0,"its own fall then: no event again");
        // The same for a prop with no `_gr` ground and no storeys (a tree, a one-storey house): destroyed it builds nothing,
        // yet the one standing here has to fall all the same.
        sp::Table t;
        t.Parse(TableBytes(Sample(),SampleProps()),nullptr);
        const sp::TemplateView& tree=t.Template(1);
        Check(!tree.structureBytes && sp::BuildFor(tree,room.Of(77)).none && !sp::BuildFor(tree,room.Of(78)).none,"a tree felled builds nothing");
        sp::Standing here;
        here.placed=true;
        here.nothing=sp::NothingOf(sp::BuildFor(tree,room.Of(77)).none,false,false);
        Check(sp::FallOf(room.Of(77),false,here)==sp::Fall::kNow,"a tree standing here that another machine felled falls here");
        Check(sp::FallOf(room.Of(77),true,here)==sp::Fall::kNone && sp::FallOf(room.Of(78),false,here)==sp::Fall::kNone,"not a managed one, nor one that stands");
        here.placed=false;here.building=true;
        Check(sp::FallOf(room.Of(77),false,here)==sp::Fall::kWait,"still being built: asked again once it stands");
        here.building=false;here.placed=true;here.fell=true;
        Check(sp::FallOf(room.Of(77),false,here)==sp::Fall::kNone,"fallen here already: not again");
        Check(sp::NothingOf(true,true,false) && sp::NothingOf(true,false,true) && !sp::NothingOf(false,true,true),
              "nothing of it: gone or never here; the room's states cleared bring it back");
    }
    Check(sp::NewEvents(known,{false,290.0f},300.0f,0.05f,out)==0,"down 10 of 300 (< 5 %): no event");
    Check(sp::NewEvents(known,{false,200.0f},300.0f,0.05f,out)==1 && out[0].kind==sp::EventKind::kHp && out[0].hp==200.0f,"down 100: an hp event");
    known.hp=200.0f;
    Check(sp::NewEvents(known,{false,200.0f},300.0f,0.05f,out)==0,"the hp known: no event again");
    Check(sp::NewEvents(known,{true,0.0f},300.0f,0.05f,out)==1 && out[0].kind==sp::EventKind::kDestroyed,"destroyed: one event");
    known.destroyed=true;
    Check(sp::NewEvents(known,{true,0.0f},300.0f,0.05f,out)==0,"destroyed known: nothing more");
    sp::State k2;
    k2.hp=300.0f;
    Check(sp::NewEvents(k2,{false,300.0f,0x6},300.0f,0.05f,out)==1 && out[0].kind==sp::EventKind::kBroken && out[0].parts==0x6,
          "parts 1 and 2 broken off: a broken event");
    k2.broken=0x6;
    Check(sp::NewEvents(k2,{false,300.0f,0x6},300.0f,0.05f,out)==0,"the broken parts known: no event");
    const int n=sp::NewEvents(k2,{false,100.0f,0x8},300.0f,0.05f,out);
    Check(n==2 && out[0].kind==sp::EventKind::kBroken && out[0].parts==0xE && out[1].kind==sp::EventKind::kHp,
          "a new part and the hp down: both, the parts with what was known");
    Check(sp::TemplatePart(5,0,3)==3 && sp::TemplatePart(5,0x5,0)==1 && sp::TemplatePart(5,0x5,1)==3 && sp::TemplatePart(5,0x5,2)==4 &&
          sp::TemplatePart(5,0x5,3)==-1,"a Preload part's template part: the kept ones in order");
    // A built Preload's records: the root first (no part of its own, its draw the first part's), then a part each.
    const auto broken=[](std::uint32_t parts,std::uint64_t omit,std::uint64_t hidden) {   // hidden: of the parts built
        const std::uint64_t built=parts-std::bitset<64>(omit).count();
        return sp::BrokenMask(parts,omit,built+1,[&](std::uint64_t j){return hidden>>(j ? j-1 : 0)&1u ? 0 : 1;},
                              [](std::uint64_t j){return static_cast<int>(j)-1;});
    };
    for(std::uint32_t high=1;high<=12;++high)for(std::uint32_t k=0;k<high;++k)
        Check(broken(high,0,std::uint64_t{1}<<k)==std::uint64_t{1}<<k,"a storey broken off is that storey in the state, the top one too");
    Check(broken(5,0x5,0x2)==0x8 && broken(5,0,0)==0,"with storeys already gone: the kept ones in order");
}

void BuildForChecks() {
    sp::Table t;
    t.Parse(TableBytes(Sample(),SampleProps()),nullptr);
    sp::State s;
    sp::Build b=sp::BuildFor(t.Template(0),s);
    Check(!b.none && !b.omit && b.hp<0.0f && !b.destroyed,"untouched: whole, the def's hp");
    s.hp=50.0f;s.broken=0x2|0x100;
    b=sp::BuildFor(t.Template(0),s);
    Check(b.omit==0x2 && b.hp==50.0f,"damaged: the broken part left out (bits past the part count ignored), hp 50");
    s.broken=0x7;
    b=sp::BuildFor(t.Template(0),s);
    Check(b.omit==0x6,"every part broken but standing: the first part stays");
    s.destroyed=true;
    b=sp::BuildFor(t.Template(0),s);
    Check(b.destroyed && b.omit==0x7 && b.hp==0.0f && !b.none,"destroyed with a _gr ground: every part left out, the ground built");
    b=sp::BuildFor(t.Template(1),s);
    Check(b.none,"destroyed and no _gr ground: nothing built");
}

// A stack of `n` storeys (4 m each, 10 x 10 m) as a template's structure: part k carries k + 1. `edit` breaks a rule.
std::vector<unsigned char> Storeys(std::uint32_t n,int edit=0) {
    namespace bd=::buildingdata;
    std::vector<unsigned char> b;
    PutV<std::uint32_t>(b,n);PutV<std::uint32_t>(b,n-1);PutV<std::uint32_t>(b,4*(n-1));PutV<std::uint32_t>(b,0);
    for(std::uint32_t k=0;k<n;++k) {
        const float y=4.0f*static_cast<float>(k);
        bd::Part p{{-5,y,-5},{5,y+4,5},{0,y+2,0},100.0f,k==0 ? 1u : 0u};
        if(edit==1 && k==1)p.anchored=1;                  // a second part on the ground
        if(edit==4)p.anchored|=(k+1)<<16;                 // each part its own kind, (k + 1) << 8: matching Tower's
        if(edit==2 && k==1)p.anchored|=1u<<9;             // mode 2 (a fitting), not the part's kind 0
        PutV(b,p);
    }
    for(std::uint32_t k=0;k+1<n;++k) {
        bd::Contact c{k,k+1,{0,4.0f*static_cast<float>(k+1),0},4*k,4,bd::kACarriesB,100.0f};
        if(edit==3 && k==0)c.kind=bd::kBCarriesA;        // upside down
        PutV(b,c);
    }
    for(std::uint32_t k=0;k+1<n;++k)for(float x:{-5.0f,5.0f})for(float z:{-5.0f,5.0f})PutV(b,bd::Point{x,z});
    return b;
}
TTemplate Tower(std::uint32_t n,int edit=0) {
    TTemplate t{"gen_tower","gen_tower.mosb",{nullptr,nullptr,nullptr},{},32};
    for(std::uint32_t k=0;k<n;++k)t.parts.push_back(TPart{{"s.hkt","s_hk.mdb","s_hk.hkt","s.mdb",nullptr,nullptr},true,false});
    if(edit==4)for(std::uint32_t k=0;k<n;++k)t.parts[k].kind=static_cast<std::int32_t>((k+1)<<8);
    t.structure=Storeys(n,edit);
    return t;
}
void StructureChecks() {
    namespace bd=::buildingdata;
    sp::Table t;
    const char* why=nullptr;
    Check(t.Parse(TableBytes({Tower(5)},{{11,10.0,0.0,10.0,0.0f,0},{4,20.0,0.0,10.0,0.0f,0}}),&why),"a 5-storey structure parses");
    const bd::Model* m=t.Structure(0);
    Check(m && m->parts.size()==5 && m->links.size()==4 && t.Template(0).structureBytes==Storeys(5).size(),"its model: 5 parts, 4 contacts");
    Check(t.PropNamed(11)>=0 && t.PropAt(static_cast<std::size_t>(t.PropNamed(11))).id==11 && t.PropNamed(4)>=0 &&
          t.PropNamed(5)<0,"a prop by its id (the room's building id names it)");
    sp::Table plain;
    plain.Parse(TableBytes(Sample(),SampleProps()),nullptr);
    Check(!plain.Structure(0) && !plain.Structure(1),"a stock template has none");
    for(int edit:{1,2,3}) {
        Check(!Parses(TableBytes({Tower(5,edit)},{{11,10.0,0.0,10.0,0.0f,0}}),&why),"a structure that is not a plain stack is refused");
    }
    Check(Parses(TableBytes({Tower(5,4)},{{11,10.0,0.0,10.0,0.0f,0}}),&why),"every part's own kind is read, not only part 0's");
    TTemplate swapped=Tower(5,4);swapped.parts[3].kind=0;
    Check(!Parses(TableBytes({swapped},{{11,10.0,0.0,10.0,0.0f,0}}),&why),"an upper part of another kind than its storey is refused");
    TTemplate shortOne=Tower(5);shortOne.structure=Storeys(4);
    Check(!Parses(TableBytes({shortOne},{{11,10.0,0.0,10.0,0.0f,0}})),"a structure of fewer parts than the template is refused");
    TTemplate one=Tower(1);one.structure=Storeys(2);one.structure.resize(16+44);
    Check(!Parses(TableBytes({one},{{11,10.0,0.0,10.0,0.0f,0}})),"a 1-part structure is refused");
    TTemplate trail=Tower(3);trail.structure.push_back(0);
    Check(!Parses(TableBytes({trail},{{11,10.0,0.0,10.0,0.0f,0}})),"a byte past the model is refused");
    Check(!Parses(TableBytes({Tower(3)},{{(std::uint64_t{1}<<63)|11,10.0,0.0,10.0,0.0f,0}}),&why) && why && std::strstr(why,"top bit"),
          "a prop id with its top bit set is refused");
    TTemplate farTower=Tower(2);farTower.hull.clear();
    for(auto& p:farTower.parts){p.names[0]=nullptr;p.names[1]=nullptr;p.names[2]=nullptr;}
    Check(!Parses(TableBytes({farTower},{{11,10.0,0.0,10.0,0.0f,0,1.0f,1}},{{10.0,0.0,10.0,0.0f,0,1}})),"a far template with a structure is refused");

    // The end state a prop is rebuilt as: the storeys still carried, from the lowest broken off up none.
    const sp::TemplateView& tv=t.Template(0);
    sp::State s;
    sp::Build b=sp::BuildFor(tv,s);
    Check(!b.omit && !b.destroyed,"untouched: every storey");
    s.broken=1u<<2;
    b=sp::BuildFor(tv,s);
    Check(b.omit==0x1c && !b.destroyed,"storey 2 broken off: 2..4 left out (the ones it carried fell)");
    s.broken=(1u<<3)|(1u<<1);
    b=sp::BuildFor(tv,s);
    Check(b.omit==0x1e,"storeys 1 and 3: from 1 up");
    for(std::uint32_t j=0;j<1;++j)Check(sp::TemplatePart(5,b.omit,j)==static_cast<int>(j),"the kept storeys are the template's parts in order");
    s.broken=1;
    b=sp::BuildFor(tv,s);
    Check(b.destroyed && b.omit==0x1f && b.none && b.hp==0.0f,"the ground storey broken: all of it gone, destroyed (no _gr: nothing built)");

    // The storeys' dependence: the one carrying the others goes, everything above it is unsupported as one group, and
    // the collapse's bands go bottom first (the plugin's queue releases them in that order).
    std::vector<std::uint8_t> active(5,1);
    active[1]=0;
    const auto lost=bd::Unsupported(*m,active,bd::SupportRules{});
    Check(lost.size()==1 && lost[0].parts==std::vector<std::uint32_t>({2,3,4}),"storey 1 gone: 2, 3, 4 unsupported together");
    active.assign(5,1);active[3]=0;
    const auto top=bd::Unsupported(*m,active,bd::SupportRules{});
    Check(top.size()==1 && top[0].parts==std::vector<std::uint32_t>({4}),"storey 3 gone: only 4 falls; 0..2 still stand");
    const auto bands=bd::SplitByHeight(*m,lost[0],4.0f);
    bool upward=bands.size()>=2;
    for(std::size_t i=1;i<bands.size();++i)upward=upward && m->parts[bands[i].parts.front()].centre[1]>m->parts[bands[i-1].parts.front()].centre[1];
    Check(upward,"split by height: the bands go up storey by storey");
}
void PrefetchChecks() {
    sp::LeadParams lp;
    std::vector<sw::BlockKey> got;
    sp::PrefetchBlocks(512.0,512.0,0.0,0.0,lp,got);
    Check(!got.empty() && got[0]==sw::BlockKey{0,0},"standing: its own block first");
    bool all=true,ring=false,edge=false;
    for(const auto& k:got) {
        const double cx=sw::BlockCentreX(k),cz=sw::BlockCentreZ(k);
        all=all && std::fabs(cx-512.0)<=lp.reach+512.0 && std::fabs(cz-512.0)<=lp.reach+512.0;
        ring=ring || (k==sw::BlockKey{2,2});
        edge=edge || (k==sw::BlockKey{2,0});
    }
    Check(all && edge && !ring && got.size()==21,"standing: the blocks within 2048 m (21: the 5 x 5 less its corners, 2172 m off)");
    sp::PrefetchBlocks(512.0,512.0,200.0,0.0,lp,got);   // 200 m/s east: 1200 m ahead in 6 s
    bool ahead=false;
    for(const auto& k:got)ahead=ahead || (k==sw::BlockKey{3,0});
    Check(ahead && got[0]==sw::BlockKey{1,0},"moving east: block 3 (2560 m off, 1360 m past the lead point) included, the block at the lead point first");
    std::vector<sw::BlockKey> capped;
    sp::PrefetchBlocks(512.0,512.0,4000.0,0.0,lp,capped);
    bool past=false;
    for(const auto& k:capped)past=past || k.x>=5;
    Check(!past,"the speed capped: 4000 m/s leads no farther than 400 m/s");
}

// The let-go items' Preloads against the render thread (the 4344 m jump's purecall): a frame's draw, recorded at the
// frame's start, runs under that frame's steps and is done at its end's fence. Items attached are in every draw
// recorded while they are; a block torn down in the steps lets its items go and the same tick (and every one after)
// releases what is due. Nothing may be freed while a draw that holds it runs, and everything is freed in the end.
void RetireChecks() {
    constexpr int kItems=40;
    sp::RetireQueue<int> q;
    q.Reserve(kItems);
    Check(q.Capacity()>=kItems,"the retire queue reserved");
    bool attached[kItems],freed[kItems]{};
    for(bool& a:attached)a=true;
    std::uint64_t fences=0;
    bool underDraw=false,doubleFree=false;
    for(int frame=0;frame<8;++frame) {
        bool drawing[kItems];                         // the draw recorded at this frame's start, running under its steps
        for(int i=0;i<kItems;++i)drawing[i]=attached[i];
        // The steps: frame 2 jumps (every item let go at once, detached first); frame 3 its expiries ticked again.
        if(frame==2)
            for(int i=0;i<kItems;++i){attached[i]=false;Check(q.Push(i),"a let-go item retired");}
        q.Release(fences,[](int&){return true;},[&](int& i){doubleFree=doubleFree || freed[i];underDraw=underDraw || drawing[i];freed[i]=true;});
        ++fences;                                     // the frame's end: its draw done
    }
    Check(!underDraw,"no Preload freed while a draw that holds it runs (the jump's purecall)");
    Check(!doubleFree,"each retired item freed once");
    bool all=true;
    for(bool f:freed)all=all && f;
    Check(all && q.Size()==0,"every retired item freed once its fences passed");
    // The place run's crash: a Preload is in the culling from its build on (its ctor queues its render objects), and only
    // an attached one is taken out by its object's dtor. Ready ones, never attached, are let go (the player left before
    // their batch was attached; a ready one laid out again): still culled in, they stay in every draw until taken out.
    {
        sp::RetireQueue<int> w;
        w.Reserve(kItems);
        bool culled[kItems],gone[kItems]{};
        for(bool& c:culled)c=true;
        std::uint64_t at=0;
        bool under=false;
        for(int frame=0;frame<8;++frame) {
            bool drawing[kItems];
            for(int i=0;i<kItems;++i)drawing[i]=culled[i];
            if(frame==2)for(int i=0;i<kItems;++i)w.Push(i);
            // Out of the culling as asked, but every third one only from frame 4 on (the registrations still queued).
            w.Release(at,[&](int& i){if(i%3==0 && frame<4)return false;culled[i]=false;return true;},
                      [&](int& i){under=under || drawing[i] || culled[i];gone[i]=true;});
            ++at;
        }
        Check(!under,"no never-attached Preload freed while the culling still has it");
        bool allGone=true;
        for(bool g:gone)allGone=allGone && g;
        Check(allGone && w.Size()==0,"every never-attached one freed in the end");
    }
    // Not before kRetireFences ends, freed at it, in the order let go.
    sp::RetireQueue<int> r;
    r.Reserve(3);
    std::vector<int> out;
    auto take=[&](int& v){out.push_back(v);};
    auto leave=[](int&){return true;};
    r.Push(7);
    Check(r.Release(10,leave,take)==0,"not freed as it leaves the culling");
    r.Push(8);r.Push(9);
    Check(r.Release(11,leave,take)==0,"not freed before two fences");
    Check(r.Release(12,leave,take)==1 && out.size()==1 && out[0]==7 && r.Size()==2,"freed at the second fence, the rest kept");
    Check(r.Release(14,leave,take)==2 && out.size()==3 && out[1]==8 && out[2]==9,"the rest freed in order");
    Check(!sp::RetireDue(5,3),"a stamp past the count is not due");
    // The live run of 2026-12-22: a 6.5 km warp let go of 1900 in one step, all freed in one tick two frames later: 11.7 ms of it.
    {
        constexpr int kBurst=1900;
        constexpr std::size_t kShare=16;
        sp::RetireQueue<int> b;
        b.Reserve(kBurst);
        for(int i=0;i<kBurst;++i)b.Push(i);
        std::size_t most=0,went=0;
        int next=0,ticks=0;
        bool order=true;
        for(std::uint64_t at=100;b.Size() && ticks<1000;++at,++ticks) {
            std::size_t did=0;
            went+=b.Release(at,[&](int&){++did;return true;},[&](int& v){++did;order=order && v==next++;},[](std::size_t n){return sp::StepMore(n,kShare,9999.0,1500.0);});
            most=(std::max)(most,did);
        }
        Check(most==kShare,"a tick over its budget lets go of its least share only");
        Check(went==kBurst && order && !b.Size(),"all of them freed in the end, in order");
    }
    // Full: refused, nothing taken; the map's end drains whatever the count.
    sp::RetireQueue<int> f;
    f.Reserve(1);
    const std::size_t cap=f.Capacity();
    for(std::size_t i=0;i<cap;++i)f.Push(1);
    Check(!f.Push(2) && f.Size()==cap,"a full queue refuses without growing");
    std::size_t drained=0;
    f.Drain([&](int&){++drained;});
    Check(drained==cap && f.Size()==0,"drained at the map's end");
}

// The thread's own processor time (src/thread_cpu.h): what it stood waiting is not in it.
// A block let go and wanted again, as src/streamworld_props.cpp runs it: TeardownStep (TearWalk), BringBack (BackSt), the build
// (kIdle -> kPlaced, `most` a tick) and what each item holds in the world, an object and an obstacle that go in and out with it.
struct Torn {
    struct One { sp::ItemSt st=sp::ItemSt::kPlaced; bool held=false,destroyed=false,standing=true; int going=0; };
    std::vector<One> items;
    sp::TearWalk tear;
    bool tearing=false,gone=false;
    int obstacles=0,put=0,taken=0,rose=0,doubled=0;
    explicit Torn(std::size_t n) { items.resize(n);obstacles=put=static_cast<int>(n); }
    void Down(One& it) {
        if(it.st==sp::ItemSt::kPlaced){--obstacles;++taken;it.st=sp::ItemSt::kGoing;it.going=2;}else it.st=sp::ItemSt::kIdle;
    }
    void Tick(std::size_t most,bool holding=false) {
        for(One& it:items)if(it.st==sp::ItemSt::kGoing && !--it.going){it.st=sp::ItemSt::kIdle;it.standing=false;}
        std::size_t done=0;
        if(tearing) {
            const bool all=tear.Step(items.size(),holding,[&](std::size_t i){return items[i].st;},[&](std::size_t i){return items[i].held;},
                                     [&]{return done<most;},[&](std::size_t i){Down(items[i]);++done;});
            bool about=false;
            for(const One& it:items)about=about || it.st==sp::ItemSt::kGoing;
            if(all && !about){gone=true;tearing=false;items.clear();}
            return;
        }
        for(One& it:items) {
            if(done>=most)break;
            if(it.st!=sp::ItemSt::kIdle || it.destroyed)continue;
            if(it.standing)++doubled;
            it.st=sp::ItemSt::kPlaced;it.standing=true;++obstacles;++put;++done;
            if(it.destroyed)++rose;
        }
    }
    void LetGo() { tearing=true;tear=sp::TearWalk{}; }
    void Back() { tearing=false;for(One& it:items)it.st=sp::BackSt(it.st); }
    int Missing() const { int n=0;for(const One& it:items)n+=it.st!=sp::ItemSt::kPlaced && !it.destroyed ? 1 : 0;return n; }
};
void TearChecks() {
    using sp::ItemSt;
    {   // half let go, then wanted again: the other half never left, what went is built at once
        Torn b(2000);
        b.LetGo();
        for(int t=0;t<62;++t)b.Tick(16);
        const int missing=b.Missing();
        b.Back();
        Check(missing==992 && b.Missing()==992,"back half way down: what still stood is kept, nothing more taken");
        int ticks=0;
        while(b.Missing() && ticks<500){b.Tick(32);++ticks;}
        Check(ticks<=33 && b.taken==992,"back half way down: whole again as soon as the budget builds what went");
        Check(b.obstacles==2000 && b.put-b.taken==2000 && !b.doubled,"back half way down: one object and one obstacle each");
    }
    {   // over and over: nothing counted twice, nothing left behind
        Torn b(300);
        for(int k=0;k<40;++k) {
            b.LetGo();
            for(int t=0;t<k%7;++t)b.Tick(16);
            b.Back();
            for(int t=0;t<k%5;++t)b.Tick(32);
        }
        for(int t=0;t<40;++t)b.Tick(32);
        Check(!b.Missing() && b.obstacles==300 && b.put-b.taken==300 && !b.doubled,"in and out 40 times: 300 stand, 300 obstacles, none doubled");
        b.LetGo();
        for(int t=0;t<40;++t)b.Tick(16);
        Check(b.gone && !b.obstacles && b.put==b.taken,"then let go for good: none left, the counts even");
    }
    {   // felled while it was away: what stood falls by its event, what went does not rise
        Torn b(100);
        b.LetGo();
        b.Tick(16);b.Tick(16);
        b.items[3].destroyed=true;   // went already
        b.Back();
        for(int t=0;t<20;++t)b.Tick(32);
        Check(b.items[3].st==ItemSt::kIdle && b.Missing()==0 && b.obstacles==99 && !b.rose,"one felled while its block went does not rise with it");
    }
    {   // the held ones: passed over while the hold lasts, taken after it, the rest not kept waiting for them
        Torn b(100);
        for(std::size_t i=0;i<40;++i)b.items[i].held=true;
        b.LetGo();
        for(int t=0;t<10;++t)b.Tick(16,true);
        Check(!b.gone && b.taken==60 && b.obstacles==40,"held: the rest let go, the held stand");
        b.Back();
        Check(b.Missing()==60,"back within the hold: what stood near the player never went");
        b.LetGo();
        for(int t=0;t<10 && !b.gone;++t)b.Tick(16,false);
        Check(b.gone && !b.obstacles,"the hold over: they go too");
    }
    {   // the hold ends in the middle of the walk
        Torn b(50);
        b.items[0].held=b.items[49].held=true;
        b.LetGo();
        b.Tick(16,true);
        for(int t=0;t<10 && !b.gone;++t)b.Tick(16,false);
        Check(b.gone,"the hold over half way: the first held one is gone back to");
    }
    {   // out, back with all of it kept, over 3 s there, out and back again: held the second time as the first
        struct Held { bool active=true,tearing=false;std::uint64_t until=0,tornAt=0; } b;
        const auto out=[&](std::uint64_t now,bool letGoFirst) {
            if(letGoFirst){b.active=false;b.tearing=true;b.tornAt=now;}
            if(sp::HoldAnew(b.active,b.tearing,b.tornAt==now))b.until=now+sp::kHoldMs;
            b.active=false;
            if(!b.tearing){b.tearing=true;b.tornAt=now;}
        };
        const auto back=[&]{b.active=true;b.tearing=false;};
        out(1000,true);
        Check(b.until==4000,"let go in the tick the player went: held");
        back();out(9000,true);
        Check(b.until==12000,"gone again long after the hold: held anew");
        back();out(9500,true);
        Check(b.until==12500,"gone again within the hold: its full time anew");
        out(20000,false);
        Check(b.until==12500,"let go long before another jump: not near then, not held");
        back();out(30000,false);
        Check(b.until==33000,"live when the player goes: held");
    }
    {   // felled while nobody was there: what is left of it at once, the storey collapse's own falls left to it
        sp::State fell;fell.destroyed=true;
        const sp::Standing stands{false,false,false,false,true},ready{false,false,false,true,false},ruin{false,false,true,false,true};
        Check(sp::RuinAtOnce(ItemSt::kPlaced,sp::FallOf(fell,false,stands)),"standing, felled meanwhile: no collapse played for who comes back");
        Check(!sp::RuinAtOnce(ItemSt::kPlaced,sp::FallOf(sp::State{},false,stands)) && !sp::RuinAtOnce(ItemSt::kPlaced,sp::FallOf(fell,true,stands)) &&
              !sp::RuinAtOnce(ItemSt::kReady,sp::FallOf(fell,false,ready)) && !sp::RuinAtOnce(ItemSt::kPlaced,sp::FallOf(fell,false,ruin)),
              "whole, managed, not standing yet or a ruin already: left as it is");
    }
    {   // a hundred of them at once: the tick's share each, the nearest first, none of them forgotten or taken twice
        struct Fallen { double dist; int id; };
        std::vector<Fallen> left;
        for(int i=0;i<100;++i)left.push_back({static_cast<double>((i*37)%100),i});
        double reached=-1.0;
        int ticks=0,most=0,out=0;
        bool nearest=true;
        for(;!left.empty() && ticks<100;++ticks) {
            std::size_t letGo=0;
            std::vector<int> gone;
            sp::TakeNearest(left,[&]{return sp::StepMore(letGo,16,2000.0,1500.0);},[&](const Fallen& f){nearest=nearest && f.dist>reached;reached=f.dist;gone.push_back(f.id);++letGo;});
            most=(std::max)(most,static_cast<int>(gone.size()));out+=static_cast<int>(gone.size());
            left.erase(std::remove_if(left.begin(),left.end(),[&](const Fallen& f){return std::find(gone.begin(),gone.end(),f.id)!=gone.end();}),left.end());
        }
        Check(nearest && out==100 && most==16 && ticks==7,"felled meanwhile, a hundred: the nearest first, 16 a tick on a dear one, over in 7");
    }
    // The map changed or loaded anew: every record is dropped (Reset), a walk starts from its first item.
    sp::TearWalk w;
    Check(w.to==0 && !w.passed,"a new block's walk begins at its first item");
    Check(sp::BackSt(ItemSt::kFailed)==ItemSt::kIdle && sp::BackSt(ItemSt::kStuck)==ItemSt::kIdle && sp::BackSt(ItemSt::kGoing)==ItemSt::kGoing &&
          sp::BackSt(ItemSt::kPlaced)==ItemSt::kPlaced && sp::BackSt(ItemSt::kReady)==ItemSt::kReady && sp::BackSt(ItemSt::kQueued)==ItemSt::kQueued,
          "back: what is there stays, what goes goes on, what was given up is tried anew");
    // Near when the player jumped away: neither its far model nor its going, unless it was not whole; near again: as ever.
    const sp::Show held=sp::UnitShow(true,false,false,true,false,true),part=sp::UnitShow(true,false,false,false,false,true),back=sp::UnitShow(true,true,false,true,false,true);
    Check(held.keep && !held.farModel && !held.singles,"held: the whole group stands as it is");
    Check(part.farModel,"held but not whole: the far model as ever");
    Check(back.singles && !back.farModel,"near again: the singles");
}

// The player put out of a building that came up where it had walked to.
void WayOutChecks() {
    const auto at=[](double x,double z,double yaw,double w,double d){sp::Footprint f;f.x=x;f.z=z;f.yaw=yaw;f.lo[0]=-w/2;f.hi[0]=w/2;f.lo[1]=-d/2;f.hi[1]=d/2;return f;};
    constexpr double kRight=1.5707963267948966;
    Check(at(0,0,0,20,4).Holds(9,1,0) && !at(0,0,0,20,4).Holds(1,9,0) && at(0,0,kRight,20,4).Holds(1,9,0) && !at(0,0,kRight,20,4).Holds(9,1,0),"a footprint turns with its yaw");
    {   // the same frame as PropBox: a corner of the turned hull is in, a point past it is not
        const double yaw=0.6,c=std::cos(yaw),s=std::sin(yaw);
        const double cx=9.9*c+1.9*s,cz=-9.9*s+1.9*c;
        Check(at(0,0,yaw,20,4).Holds(cx,cz,0) && !at(0,0,yaw,20,4).Holds(cx*1.05,cz*1.05,0) && !at(0,0,-yaw,20,4).Holds(cx,cz,0),"turned as the hull's points are");
    }
    Check(!sp::Footprint{}.Holds(0,0,5),"no hull holds nobody");
    // The world as the rays see it: its floors at (x, z), the one nearest the height asked.
    using Heights=std::vector<double>;
    const auto world=[](std::function<Heights(double)> floors){return [floors](double x,double y,double,double& h){
        bool any=false;
        for(const double f:floors(x))if(!any || std::fabs(f-y)<std::fabs(h-y)){h=f;any=true;}
        return any;};};
    const auto flat=world([](double){return Heights{0.0};});
    const sp::Solid coming{at(10,0,0,12,12),false};   // walked 1 m into it, from -10
    sp::Spot s=sp::WayOut(-10,0,5,0,0,{coming},flat);
    Check(s.ok && s.x<=4-sp::kBodyRadius && s.x>4-sp::kBodyRadius-0.3 && s.z==0.0 && s.y==0.0,"put just outside, on the way it came");
    s=sp::WayOut(-10,0,5,0,0,{coming,{at(0,0,0,9,9),true}},flat);
    Check(s.ok && s.x<=-4.5-sp::kBodyRadius && s.x>-4.5-sp::kBodyRadius-0.3,"past the other one that stands there");
    Check(!sp::WayOut(-10,0,5,0,0,{coming,{at(-10,0,0,40,40),true}},flat).ok,"a building that holds the landing too is a wall as any other");
    Check(!sp::WayOut(5,0,5,0,0,{coming},flat).ok && !sp::WayOut(8,0,5,0,0,{coming},flat).ok,"landed in its very place: nowhere to go");
    Check(!sp::WayOut(-10,0,5,0,0,{coming,{at(-4,0,0,18,3),false}},flat).ok,"another coming up on all the way: nowhere");
    s=sp::WayOut(-10,0,5,-1.5,0,{coming},world([](double x){return Heights{x>3.5 ? -1.5 : x>0 ? -4.0 : 0.0};}));
    Check(s.ok && s.y==-4.0,"a crater beside it: on its bottom, not where the ground was");
    // A bridge at 6 m over ground that climbs from 0 to 3 where it walks out from under it, and the same on the deck.
    const auto bridge=world([](double x){return Heights{x<5 ? 3.0*(5-x)/5 : 0.0,6.0};});
    const sp::Spot under=sp::WayOut(-10,0,5,0,0,{coming},bridge),deck=sp::WayOut(-10,0,5,6,0,{coming},bridge);
    Check(under.ok && under.y<2.0 && deck.ok && deck.y==6.0,"under a bridge it stays under, on it on it");
    s=sp::WayOut(-10,0,5,0,0,{coming},world([](double x){return x>-3 ? Heights{} : Heights{0.0};}));
    Check(s.ok && s.x<=-3 && s.x>-3.3,"no ground (a block not laid, no room to stand): on along the way");
    Check(!sp::WayOut(-10,0,5,0,0,{coming},world([](double){return Heights{};})).ok,"no ground anywhere: nowhere");
    s=sp::WayOut(-10,0,5,0,0,{coming,{at(0,0,0,9,9),true}},world([](double x){return std::fabs(x)<4.5 ? Heights{3.0} : Heights{0.0,4.0};}));
    Check(s.ok && s.y==0.0,"the roof of one it goes past is not the height it goes on at");
    s=sp::WayOut(-20,0,5,0,0,{{at(0,0,0,20,20),false}},world([](double x){return Heights{-8.0*(5-x)/15.6,3.0};}));
    Check(s.ok && s.y<-7.9,"the height goes along down a slope: not up on the bridge that is nearer to where it began");
    Check(!sp::WayOut(-500,0,5,0,0,{coming,{at(-97,0,0,206,9),true}},flat).ok,"no farther back than kWayMost");
}
// The buildings by the living units while the player is away, and what is done with one still in a building's place (run 21 of 2026-12-24).
void WardChecks() {
    // One left fighting 60 m from a building's wall walks at it at 10 m/s, the player 6.7 km off: it stands before the unit is there, so
    // the unit is stopped at the wall, and nobody is in its place when the player is back 30 s later. The building is attached `late`
    // ticks after it is wanted.
    const auto away=[](double from,double speed,int late) {
        const double box[4]={0.0,-10.0,20.0,10.0};
        double x=from;
        bool warded=false;
        int wanted=0;
        for(int tick=0;tick<30*60;++tick) {
            if(tick%static_cast<int>(sp::kWardTicks)==0)warded=sp::WardNow(warded,sp::WardGap(sp::PointBoxDistance(x,0.0,box),0.0,12.0));
            const sp::Show s=sp::UnitShow(true,warded,false,wanted>late,wanted<=late);
            wanted=s.singles ? wanted+1 : 0;
            const bool wall=wanted>late;
            const double next=x+speed/60.0;
            if(!(wall && x<=0.0 && next>0.0))x=next;
            if(x>20.0)x=20.0-0.5;   // it stays about there
        }
        return x;
    };
    Check(away(-60.0,10.0,5)<=0.0 && away(-600.0,40.0,5)<=0.0,"whoever walks at a building the player left finds its wall");
    Check(sp::WardNow(false,48.0) && !sp::WardNow(false,48.5) && sp::WardNow(true,63.0) && !sp::WardNow(true,64.5),"kept a little farther than it is begun");
    Check(sp::WardGap(3.0,5.0,12.0)==3.0 && sp::WardGap(0.0,112.0,12.0)==100.0 && !sp::WardNow(true,sp::WardGap(0.0,112.0,12.0)),"one flying high over the roofs keeps nothing standing");
    // Granted to the nearest first, what the player has standing anyway for nothing, and what stands not taken down for one as near.
    std::vector<sp::WardAsk> asks={{30.0,60,false,nullptr,false},{10.0,60,false,nullptr,false},{40.0,60,true,nullptr,false},{45.0,0,false,nullptr,false},{31.0,20,false,nullptr,false}};
    const std::size_t refused=sp::GrantWards(asks,140);
    const auto on=[&](double gap){return std::any_of(asks.begin(),asks.end(),[&](const sp::WardAsk& a){return a.gap==gap && a.on;});};
    Check(refused==1 && on(10.0) && on(40.0) && !on(30.0) && on(45.0) && on(31.0),"the nearest first up to the most, the rest counted");
    std::vector<sp::WardAsk> few(19,sp::WardAsk{1.0,60,false,nullptr,false});   // 56 units each on its own over Prague: 1140
    Check(sp::GrantWards(few)==0,"a fight's all granted");
    Check(sp::TurnDist(700.0,-1.0,500.0)==700.0 && sp::TurnDist(6000.0,10.0,500.0)==510.0 && sp::TurnDist(505.0,30.0,500.0)==505.0,
          "after what stands round the player, before what it is only on its way to");
    // Who is in the place of one about to come up. A player's vehicle there, this machine's or another's, or another's soldier: no time makes
    // it come up over them, and nobody else is moved while they stay (run 23: the units walking in were put out twice a second).
    struct Body { double x,z; bool player; };
    const auto within=[](const Body& b){return std::fabs(b.x)<=10.0;};
    sp::Inside in=sp::WhoIsIn(std::vector<Body>{{3,0,false},{5,0,true},{40,0,true},{-4,0,false}},within);
    Check(in.unit && in.person && in.x==5.0,"a player in a vehicle, two units, one player elsewhere");
    in=sp::WhoIsIn(std::vector<Body>{{3,0,false},{40,0,true}},within);
    Check(in.unit && !in.person && in.x==3.0,"a unit alone");
    {
        using D=sp::RoomDo;
        const auto next=[](bool unit,bool person,int alone,int tried){return sp::RoomNext(unit,person,alone,tried);};
        Check(next(false,false,-1,-1)==D::up && next(false,true,-1,-1)==D::wait && next(true,true,-1,-1)==D::wait && next(true,true,-1,60000)==D::wait,
              "nobody: at once; a person: never, and the units with them left alone");
        Check(next(true,false,0,-1)==D::clear && next(true,false,16,16)==D::wait && next(true,false,500,500)==D::clear && next(true,false,9999,499)==D::wait &&
              next(true,false,10000,500)==D::up,"units alone: put out, looked at again, tried again, up in the end");
        // The player leaves after a minute with a unit still in: put out first, not come up over (the wait counts from then).
        Check(next(true,false,0,-1)==D::clear && next(true,false,60000,-1)==D::clear,"never over a unit nothing was tried for");
        // Ten seconds of a player sitting there at 60 a second, a unit walking in all the time; then they leave.
        int moved=0,ups=0;
        std::int64_t alone=-1,tried=-1,since=-1;
        bool unit=true;
        for(int tick=0;tick<720;++tick) {
            const std::int64_t ms=tick*50/3;
            const bool person=tick<600;
            if(person)unit=true;
            if(person || !unit)since=-1;
            else if(since<0)since=ms;
            alone=since<0 ? -1 : ms-since;
            const D d=next(unit,person,static_cast<int>(alone),tried<0 ? -1 : static_cast<int>(ms-tried));
            if(d==D::clear){++moved;tried=ms;unit=false;}
            if(d==D::up){ups=tick;break;}
        }
        Check(moved==1 && ups==601,"put out once, as it comes up");
    }
    // The probe's five (RoomTick).
    {
        const auto of=[](sp::RoomKind k,bool placed,bool out,bool inside,std::uint64_t ms,std::int64_t left=-1){return sp::RoomOf(k,{placed,out,inside,ms,left});};
        using K=sp::RoomKind;using E=sp::RoomEnd;
        Check(of(K::goes,false,false,true,40)==E::going && of(K::goes,true,true,false,60)==E::good && of(K::goes,true,true,true,60)==E::bad &&
              of(K::goes,true,false,true,10016)==E::bad && of(K::goes,true,false,false,60)==E::bad && of(K::goes,false,true,false,5001)==E::bad,
              "put out and up at once, an empty tank too: not over them, not by their own walking off, not late");
        Check(of(K::person,false,false,true,45000)==E::going && of(K::person,true,false,true,10016)==E::bad && of(K::person,false,true,true,9000)==E::bad &&
              of(K::person,false,false,false,45016,1)==E::going && of(K::person,true,false,false,45032,2)==E::good && of(K::person,true,false,true,45032,2)==E::bad &&
              of(K::person,false,false,false,45200,6)==E::bad,"the player aboard: down for as long as they stay, nobody put out, up as soon as they have left");
    }
    // A script's group on a place: the same spot on every machine, whichever has the buildings up. Over a building the game's ray says the roof
    // or the ground; here beside it either way, a neighbour's (across a block's edge too) no answer.
    {
        auto t=std::make_shared<sp::Table>();
        const bool read=t->Parse(TableBytes(Sample(),{{1,1020.0,0.0,100.0,0.0f,0},{2,1032.0,0.0,100.0,0.0f,0},{3,400.0,0.0,400.0,0.0f,0}}),nullptr);
        const sp::OpenGround open(t);
        double x=0,z=0;
        Check(read && !open.Of(500.0,500.0,x,z) && !open.Of(406.0,400.0,x,z),"in the open: where it was due");
        Check(open.Of(403.0,400.0,x,z) && std::fabs(z-400.0)<1e-6 && x>=405.6 && x<406.0,"over a building: beside it, by the wall it is nearest to");
        Check(open.Of(1024.0,100.0,x,z) && !sp::FootprintOf(t->Template(0),t->PropAt(0)).Holds(x,z,0.0) && !open.Of(x,z,x,z),"not into the neighbour in the next block");
        // Clear of a tree's trunk, and between a clump's (whose hull is a box round all of it).
        std::vector<TTemplate> ts=Sample();
        ts[0].stems={-6.0f,0.0f,0.4f, 6.0f,0.0f,0.4f};ts[0].type=6;
        auto w=std::make_shared<sp::Table>();
        const bool woods=w->Parse(TableBytes(ts,{{1,400.0,0.0,400.0,0.0f,0}}),nullptr);
        const sp::OpenGround wood(w);
        Check(woods && !wood.Of(400.0,400.0,x,z),"between a clump's trunks: where it was due");
        Check(wood.Of(394.2,400.0,x,z) && std::hypot(x-394.0,z-400.0)>=1.0 && std::hypot(x-394.0,z-400.0)<1.5,"at a trunk: beside it");
        // A whole block built wall to wall, 20 x 20 of them 10 m wide: from its middle out past the last one (64 m found no way out of it).
        std::vector<TProp> row;
        for(int i=0;i<20;++i)for(int k=0;k<20;++k)row.push_back({static_cast<std::uint64_t>(1+i*20+k),405.0+i*10.0,0.0,405.0+k*10.0,0.0f,0});
        auto c=std::make_shared<sp::Table>();
        const bool packed=c->Parse(TableBytes(Sample(),row),nullptr);
        const sp::OpenGround city(c);
        Check(packed && city.Of(497.0,500.0,x,z) && std::fabs(x-399.4)<0.1 && std::fabs(z-500.0)<1e-6,"amid a block built wall to wall: out of all of it");
    }
    // Out by the nearest side; past a neighbour; nowhere without ground.
    const auto at=[](double x,double z,double w,double d){sp::Footprint f;f.x=x;f.z=z;f.lo[0]=-w/2;f.hi[0]=w/2;f.lo[1]=-d/2;f.hi[1]=d/2;return f;};
    const auto flat=[](double,double,double,double& h){h=0.0;return true;};
    const sp::Solid coming{at(0,0,20,40),false};
    const auto of=[](std::vector<sp::Solid> all){return [all=std::move(all)](double){return all;};};
    sp::Spot s=sp::WayOutRound(7,0,0,of({coming}),flat);
    Check(s.ok && s.x>=10.0+sp::kBodyRadius && s.x<10.0+sp::kBodyRadius+0.3 && std::fabs(s.z)<1e-6,"out by the wall it is nearest to");
    s=sp::WayOutRound(7,0,0,of({coming,{at(20,0,20,40),true}}),flat);
    Check(s.ok && s.x<=-10.0-sp::kBodyRadius && std::fabs(s.z)<1e-6,"the other way when a neighbour stands wall to wall");
    s=sp::WayOutRound(7,0,0,of({coming}),[](double x,double,double,double& h){h=0.0;return x<0.0;});
    Check(s.ok && s.x<0.0,"no ground on the nearest side: the next one");
    Check(!sp::WayOutRound(7,0,0,of({coming}),[](double,double,double,double&){return false;}).ok && !sp::WayOutRound(0,0,0,of({{at(0,0,2000,2000),true}}),flat).ok,"nowhere: not moved");
    // A tank, 8 x 4 m along x: clear of the walls by its own size, through no gap a body would take; its corners on the ground too.
    const sp::Shape tank{4.0,2.0,sp::kVehicleAir};
    s=sp::WayOutRound(7,0,0,of({coming}),flat,tank);
    Check(s.ok && s.x>=14.3 && s.x<14.6 && std::fabs(s.z)<1e-6,"a tank: its whole length clear");
    Check(!sp::Shape{}.Touches(at(0,0,20,40),0.0,20.7) && tank.Touches(at(0,0,20,40),0.0,20.7),"a body is clear where a tank is not");
    s=sp::WayOutRound(0,0,15,of({coming}),flat,tank);
    Check(s.ok && std::fabs(s.x)<1e-6 && s.z>=22.3 && s.z<22.6,"by the side it is nearest to, its width clear");
    sp::Footprint turned=at(0,0,20,40);
    turned.yaw=1.5707963267948966;
    s=sp::WayOutRound(0,0,7,of({{turned,false}}),flat,tank);
    Check(s.ok && s.z>=12.3 && s.z<12.6,"a building turned a quarter");
    s=sp::WayOutRound(7,0,0,of({coming,{at(18,0,4,60),true}}),flat,tank);
    Check(s.ok && s.x>=24.3 && s.x<24.6,"not into the 6 m lane it lies across: past the next wall");
    const auto cliff=[](double x,double,double,double& h){h=x>16.0 ? -30.0 : 0.0;return true;};
    s=sp::WayOutRound(7,0,0,of({coming}),cliff,tank);
    Check(s.ok && s.x<=-14.3,"not half over a drop");
    const auto kerb=[](double x,double,double,double& h){h=x>16.0 ? 0.4 : 0.0;return true;};
    s=sp::WayOutRound(7,0,0,of({coming}),kerb,tank);
    Check(s.ok && s.x>=14.3 && s.y==0.4,"on the highest ground under it");
    // A vehicle's own limit: 128 m, where a soldier still finds the way out.
    const std::vector<sp::Solid> broad={{at(0,0,300,300),true}},half={{at(0,0,200,200),true}};
    Check(!sp::WayOutRound(0,0,0,of(broad),flat,tank,sp::kVehicleWayMost).ok && sp::WayOutRound(0,0,0,of(broad),flat).ok,"no tank half a kilometre off");
    s=sp::WayOutRound(0,0,0,of(half),flat,tank,sp::kVehicleWayMost);
    Check(s.ok && std::hypot(s.x,s.z)<sp::kVehicleWayMost,"within it, out as before");
    Check(!sp::Aloft(5.1,true,5.0) && !sp::Aloft(2.0,true,5.0) && !sp::Aloft(8.0,true,5.0) && sp::Aloft(8.1,true,5.0) && sp::Aloft(5.0,false,0.0),
          "in the air: over 3 m off the ground, or none under it");
    // Run 25's ant, by its 2 m ball (insectbase_CollisionSetting), among the footprints of the two places' own data: put by a body's 0.6 m as it
    // was, its ball is in the wall it was put beside (and in Sakae the one across the 1.8 m lane too); by its own size it is clear of all of them.
    const auto foot=[](double x,double z,double yaw,double u0,double u1,double v0,double v1,bool stands){
        sp::Footprint f;f.x=x;f.z=z;f.yaw=yaw;f.lo[0]=u0;f.hi[0]=u1;f.lo[1]=v0;f.hi[1]=v1;return sp::Solid{f,stands};};
    struct Run25 { const char* place; double x,z,putX,putZ; std::vector<sp::Solid> round; };
    const Run25 run25[]={
        {"Sakae",49.3,112.8,50.5,126.8,{foot(49.31,112.77,-1.4854,-13.5,13.5,-10.5,10.5,false),foot(63.73,113.87,-1.4839,-11.75,11.75,-3,3,true),
            foot(59.47,144.25,-3.0483,-43,43,-17,17,true),foot(43.31,134.79,-1.4965,-6.75,6.75,-3.25,3.25,true),foot(68.94,106.64,-1.4830,-9.75,9.75,-2.5,2.5,true),
            foot(84.97,99.64,0.0827,-13.5,13.5,-4.5,4.5,true),foot(83.57,114.09,-3.0390,-16,16,-8.75,8.75,true),foot(26.30,121.65,1.6513,-21.25,21.25,-12,12,true),
            foot(45.67,74.62,-3.0494,-19.25,19.25,-8.75,8.75,true),foot(18.09,79.92,-3.0629,-7.75,7.75,-6,6,true),foot(79.71,70.0,-3.0549,-14,14,-9.5,9.5,true)}},
        {"Prague",67.3,-64.3,71.5,-54.5,{foot(67.31,-64.21,-2.7358,-15.25,15.25,-10,10,false),foot(76.38,-69.90,1.8425,-12,12,-9.5,9.5,true),
            foot(53.34,-82.73,0.3638,-19.5,19.5,-12.75,12.75,true),foot(43.07,-60.90,-1.2827,-7.75,7.75,-7.75,7.75,true),foot(84.27,-33.30,2.3301,-13.75,13.75,-9,9,true),
            foot(73.31,-28.56,2.0929,-11.25,11.25,-3.5,3.5,true),foot(67.81,-101.19,1.8478,-12.75,12.75,-5.25,5.25,true),foot(95.77,-94.50,-1.3524,-30.25,30.25,-15.25,15.25,true),
            foot(28.78,-71.20,-1.4334,-23.5,23.5,-6.25,6.25,true),foot(73.28,-105.71,-1.2754,-9.25,9.25,-5,5,true)}}};
    for(const Run25& r:run25) {
        const auto hits=[&](double x,double z,double radius){return std::any_of(r.round.begin(),r.round.end(),[&](const sp::Solid& o){return sp::Shape{0,0,radius}.Touches(o.at,x,z);});};
        const sp::Spot was=sp::WayOutRound(r.x,0,r.z,of(r.round),flat);
        Check(was.ok && std::hypot(was.x-r.putX,was.z-r.putZ)<0.15 && !hits(was.x,was.z,0.5) && hits(was.x,was.z,1.0),"run 25's ant: a body's way out is where it was put, a wall within its ball");
        for(const double radius:{2.0,4.5,10.0,20.0}) {   // an ant, a Humanoid, the queen, a Monster
            const sp::Spot to=sp::WayOutRound(r.x,0,r.z,of(r.round),flat,sp::RoundOf(radius));
            Check(to.ok && !hits(to.x,to.z,radius+sp::kVehicleAir-0.01),"each by its own size: clear of every wall");
            if(!to.ok || hits(to.x,to.z,radius))std::printf("  %s, a %g m one: ok=%d (%.1f,%.1f)\n",r.place,radius,to.ok ? 1 : 0,to.x,to.z);
        }
    }
    Check(sp::RoundOf(0.0).r==sp::kBodyRadius && sp::RoundOf(0.4).r>=sp::kBodyRadius && sp::RoundOf(2.0).r==2.0+sp::kVehicleAir,"a soldier's no less than a body's");
    s=sp::WayOutRound(30,0,0,of({{at(0,0,400,400),true}}),flat);
    Check(s.ok && std::fabs(s.x-200.61)<0.01 && std::fabs(s.z)<1e-6,"out of one 400 m wide: past 64 m");
    // Two wall to wall and a gap further on: the nearest free point of them all, not the nearest in eight directions.
    s=sp::WayOutRound(5,0,0,of({{at(0,0,60,20),true},{at(0,-20,60,20),true},{at(0,21,60,20),true}}),flat);
    Check(s.ok && std::fabs(s.x-30.61)<0.01 && std::fabs(s.z)<1e-6,"the 1 m gap between two is no place for a body");
}
// The AI's command ring: 1448 obstacles attached at 64 a tick as in run 21, the AI's thread a second at its step every time.
void RingChecks() {
    struct Ran { int waits=0,told=0,ticks=0,least=9999; };
    const auto run=[](bool asks,int step) {   // `asks`: ObstacleStep; else told as attached, the game's thread waiting
        Ran r;
        int left=sp::kRingCells,queued=0,read=0,attached=0;
        const auto drain=[&]{read+=queued;queued=0;const int back=read/sp::kRingBatch*sp::kRingBatch;left+=back;read-=back;};
        for(;r.ticks<20000 && r.told<1448;++r.ticks) {
            if(r.ticks%step==0)drain();
            attached=(std::min)(attached+64,1448);
            while(r.told<attached) {
                if(asks && !sp::RingTakes(left))break;
                if(left<sp::kObstacleCells){++r.waits;drain();if(left<sp::kObstacleCells)return r;}
                left-=sp::kObstacleCells;queued+=sp::kObstacleCells;++r.told;
            }
            r.least=(std::min)(r.least,left);
        }
        return r;
    };
    const Ran was=run(false,60),now=run(true,60),idle=run(true,1);
    Check(was.waits>10 && was.told==1448,"told as they are attached the game's thread waits for the AI's again and again");
    Check(now.waits==0 && now.told==1448 && now.least>=sp::kRingKeep,"told as the ring has room: no wait, all told, room left for the game's own");
    Check(idle.waits==0 && idle.told==1448 && idle.ticks<60,"and within a second with the AI not busy");
}
// One shut in by a building coming up: its outline, its height, and only what is hollow.
void ShutsInChecks() {
    std::vector<unsigned char> raw(sizeof(float)*3*sp::kMostHull+4096,0);
    sp::TemplateView t;
    t.at=raw.data();
    const auto hull=[&](std::initializer_list<std::pair<double,double>> xz) {   // the outline at 0 and at 12 m
        t.hull=0;
        for(const float y:{0.0f,12.0f})for(const auto& q:xz) {
            const float v[3]={static_cast<float>(q.first),y,static_cast<float>(q.second)};
            std::memcpy(raw.data()+sp::kTHull+12*t.hull++,v,12);
        }
    };
    sp::Prop p;p.x=100;p.z=50;p.yaw=0.0f;
    t.defType=1;
    hull({{-5,-5},{5,-5},{5,5},{-5,5}});
    const auto in=[&](double x,double y,double z){return sp::ShutsIn(t,p,20.0,x,y,z);};
    Check(in(100,20,50) && in(104.9,20,54.9) && !in(105.1,20,50) && !in(0,20,0),"inside its outline, not beside it");
    Check(in(100,31,50) && !in(100,31.8,50) && !in(100,40,50) && in(100,18.5,50) && !in(100,18,50),"between its foot and its roof; one on the roof, over it or below is not");
    p.yaw=0.785398f;
    Check(in(106.5,20,50) && !in(104.5,20,54.5),"turned with it");
    p.yaw=0.0f;
    hull({{-5,-5},{5,-5},{5,5}});
    Check(in(103,20,47) && !in(97,20,53),"the corner of the rectangle a triangle does not fill");
    t.defType=6;
    Check(!in(103,20,47),"trees are walked between");
    t.defType=11;t.hull=0;
    Check(!in(100,20,50),"no hull holds nobody");
}

// A landing's tick: what it is beside built in it, within its share, whatever the worker and the slots do.
void FeetChecks() {
    // `each` ms a batch, `slots` the items that can be laid out, `stuck`: the worker never ends. Returns the ms waited; `ready` built, `tries`
    // the batches tried, `drained` the ones waited for.
    struct Run { double ms=0; int ready=0,tries=0,drained=0,steps=0; };
    const auto land=[](int feet,int out,double each,int slots,bool stuck,double most) {
        Run r;
        int queued=0,idle=feet,batches=out,own=0;
        bool begin=slots>0;
        for(;r.steps<1000;++r.steps) {
            const sp::FeetDo next=sp::FeetNext(static_cast<std::size_t>(queued),static_cast<std::size_t>(idle),static_cast<std::size_t>(batches),2,begin,most-r.ms);
            if(next==sp::FeetDo::kDone)break;
            if(next==sp::FeetDo::kBegin) {
                ++r.tries;
                const int n=(std::min)((std::min)(32,idle),slots);
                begin=n>0;
                if(!n)continue;
                slots-=n;idle-=n;queued+=n;++batches;++own;
                continue;
            }
            if(stuck || r.ms+each>most){r.ms=most;break;}
            r.ms+=each;++r.drained;--batches;
            if(batches<own){--own;const int n=(std::min)(32,queued);queued-=n;r.ready+=n;}
        }
        return r;
    };
    const Run plain=land(20,0,10,100,false,sp::kFeetWaitMs),behind=land(20,2,16,100,false,sp::kFeetWaitMs);
    Check(plain.ready==20 && plain.ms==10 && behind.ready==20 && behind.ms==48,"built in the tick: at once, or behind two batches that were out");
    const Run stuck=land(20,1,10,100,true,sp::kFeetWaitMs),slow=land(20,0,400,100,false,sp::kFeetWaitMs),many=land(2000,0,16,5000,false,sp::kFeetWaitMs);
    Check(stuck.ms<=sp::kFeetWaitMs && slow.ms<=sp::kFeetWaitMs && many.ms<=sp::kFeetWaitMs && stuck.steps<10 && many.ready>=64,"a stuck or slow worker, two thousand buildings: never past the landing's share");
    const Run full=land(20,2,10,0,false,sp::kFeetWaitMs),fullIdle=land(20,0,10,0,false,sp::kFeetWaitMs);
    Check(full.tries==0 && full.drained==0 && full.ms==0 && fullIdle.steps==0,"no slot: passed over, the batches out not run dry for it");
    const Run some=land(20,0,10,8,false,sp::kFeetWaitMs);
    Check(some.ready==8 && some.tries==2 && some.drained==1,"slots for a few: those, and one try more at most");
    const Run spent=land(20,2,10,100,false,0.0);
    Check(spent.tries==0 && spent.drained==0 && sp::FeetNext(20,0,2,2,true,0.0)==sp::FeetDo::kDone && sp::FeetNext(0,20,0,2,true,-1.0)==sp::FeetDo::kDone,"its share spent: the ordinary batches from then on");
}

// Whose the machine's work is, and how many bodies a building owes.
void MeasureChecks() {
    Check(sp::OthersShare(20,80,80)==0.0 && sp::OthersShare(20,80,30)==50.0 && sp::OthersShare(20,80,0)==80.0,"the others' share: busy without the game's own");
    Check(sp::OthersShare(0,0,5)==0.0 && sp::OthersShare(50,50,60)==0.0,"no time passed, or the game's clock ahead of the machine's: none");
    Check(sp::PartsLeft(5,0)==5 && sp::PartsLeft(5,0b10010)==3 && sp::PartsLeft(5,~std::uint64_t{0})==0 && sp::PartsLeft(64,1ull<<63)==63,"the parts a building still has");
}

// A landing beside `n` wanted singles, every tick with nothing of its budget left (another program has the processor): each tick takes the
// batches the worker is done with, sends the next ones and attaches. The ticks till all stand.
int LandingTicks(int n,std::size_t lay,std::size_t batches,std::size_t least) {
    std::vector<int> out;
    int idle=n,ready=0,placed=0,ticks=0;
    for(;placed<n && ticks<10000;++ticks) {
        for(const int b:out)ready+=b;
        out.clear();
        while(idle && out.size()<batches){const int b=(std::min)(idle,static_cast<int>(lay));out.push_back(b);idle-=b;}
        for(std::size_t done=0;ready && sp::StepMore(done,least,9999.0,1500.0);++done){--ready;++placed;}
    }
    return ticks;
}
void LandingChecks() {
    // run 10 of 2026-12-23: 25 within 60 m; four laid out and one attached a tick, one batch sent
    Check(LandingTicks(25,4,1,1)==26,"as it was: a frame a building");
    Check(LandingTicks(25,sp::kBatchMost,sp::kBatches,sp::AttachLeast(25))==2,"those beside the player stand in the second tick, however busy the machine");
    Check(LandingTicks(957,sp::kBatchMost,sp::kBatches,sp::AttachLeast(957))==16,"the whole near radius in 16");
    Check(sp::AttachLeast(0)==1 && sp::AttachLeast(7)==7 && sp::AttachLeast(5000)==sp::kAttachLeast,"one at least, a bounded share at most");
    using T=sp::AttachTurn;
    Check(sp::AttachFirst(T{true,false,0,400.0},T{false,false,0,10.0}) && !sp::AttachFirst(T{false,false,0,10.0},T{true,false,0,400.0}) &&
          sp::AttachFirst(T{true,false,0,10.0},T{true,false,0,20.0}) && sp::AttachFirst(T{false,false,0,10.0},T{false,false,0,20.0}),
          "what stands round the player now before what it flies to, then the nearest");
    // Sixty kept back nearest of all and ten with room behind them, five a tick with nothing of the budget left: each look is one of the
    // five, the ten are all in after two ticks, and every one kept back is looked at again in turn.
    struct One { T turn; bool room; int looks; };
    std::vector<One> all;
    for(int i=0;i<60;++i)all.push_back({T{true,false,0,1.0+i},false,0});
    for(int i=0;i<10;++i)all.push_back({T{true,false,0,100.0+i},true,0});
    int in=0,most=0,inBy=0;
    for(std::uint64_t tick=1;tick<=40;++tick) {
        std::sort(all.begin(),all.end(),[](const One& x,const One& y){return sp::AttachFirst(x.turn,y.turn);});
        int looks=0;
        for(std::size_t i=0,done=0;i<all.size() && sp::StepMore(done,5,1.0,0.0);++i,++done) {
            ++looks;++all[i].looks;
            if(all[i].room)++in;else{all[i].turn.waits=true;all[i].turn.looked=tick;}
        }
        most=(std::max)(most,looks);
        all.erase(std::remove_if(all.begin(),all.end(),[](const One& o){return o.room && o.looks;}),all.end());
        if(in==10 && !inBy)inBy=static_cast<int>(tick);
    }
    Check(most==5 && inBy==14 && std::all_of(all.begin(),all.end(),[](const One& o){return o.looks>=2;}),
          "one kept back counts as the tick's work, does not keep the ones behind it out for ever, and is looked at again in turn");
}
// Which blocks the probe may destroy in: those the same way round takes down again (run 8 of 2026-12-23: two that were only brought back).
void FlownFromChecks() {
    constexpr std::uint64_t window=10000;
    Check(sp::FlownFrom(true,100000,125000,window) && sp::FlownFrom(true,0,5,window),"flown away from: it goes again");
    Check(!sp::FlownFrom(true,100000,100000,window) && !sp::FlownFrom(true,100000,109999,window) && !sp::FlownFrom(true,100000,99990,window),
          "left behind by a jump: not told");
    Check(!sp::FlownFrom(false,0,125000,window),"nothing of it stood");
}
// What a slow frame can owe the build worker (run 11 of 2026-12-23: a batch out at the tick's start in 27 of 33 slow frames, which says
// nothing of either thread's part in them), by rule and on real threads.
void ThreadWatchChecks() {
    namespace tw=crew::threadwatch;
    using tw::Is;
    Check(tw::Of(2,0)==Is::kRun && tw::Of(1,0)==Is::kReady && tw::Of(3,0)==Is::kReady && tw::Of(7,0)==Is::kReady && tw::Of(5,37)==Is::kLock &&
          tw::Of(5,28)==Is::kLock && tw::Of(5,6)==Is::kWait && tw::Of(5,9)==Is::kPage && tw::Of(5,32)==Is::kReady && tw::Of(4,0)==Is::kUnknown,
          "the kernel's states and wait reasons read");
    Check(tw::Of(5,4)==Is::kLock,"a sleep: the renderer's spin lock backs off so");
    const auto owes=[](bool at,Is game,Is worker,Is render,bool inTick=false){return tw::Holds(at,inTick,game,worker,render);};
    Check(!owes(false,Is::kLock,Is::kUnknown,Is::kUnknown,true) && owes(true,Is::kLock,Is::kReady,Is::kWait) && owes(true,Is::kPage,Is::kReady,Is::kWait) &&
          !owes(true,Is::kReady,Is::kReady,Is::kWait) && owes(true,Is::kReady,Is::kRun,Is::kWait) && !owes(true,Is::kRun,Is::kRun,Is::kLock) &&
          owes(true,Is::kReady,Is::kUnknown,Is::kWait),"the game thread at a lock, or a worker on the processor it lacks: the worker's");
    // Its fence wait on the render thread (run 13 of 2026-12-23: game_wait=262 game_lock=0).
    Check(owes(true,Is::kWait,Is::kReady,Is::kLock) && owes(true,Is::kWait,Is::kReady,Is::kUnknown) && owes(true,Is::kWait,Is::kRun,Is::kReady) &&
          !owes(true,Is::kWait,Is::kReady,Is::kReady) && !owes(true,Is::kWait,Is::kReady,Is::kWait) && !owes(true,Is::kWait,Is::kRun,Is::kRun) &&
          owes(true,Is::kWait,Is::kReady,Is::kWait,true),"in another wait: the worker's when the render thread is at a lock or not seen, or in the props' tick");
    Check(tw::Together(Is::kWait,Is::kRun)==Is::kRun && tw::Together(Is::kReady,Is::kUnknown)==Is::kUnknown &&
          tw::Together(Is::kLock,Is::kWait)==Is::kLock,
          "the worker's: a wait while it builds, or a processor it has");
    // A 1913 ms frame, the batch done after 40 ms of it: the rest is not the worker's whatever the game thread stood in.
    tw::Frame f;
    for(int i=0;i<10;++i)tw::Account(f,{true,false,Is::kWait,Is::kReady},4.0);
    for(int i=0;i<468;++i)tw::Account(f,{false,i>455,i%2 ? Is::kReady : Is::kWait,Is::kUnknown},4.0);
    Check(f.held==40.0 && f.at==40.0 && f.worker.ready==40.0 && f.unseen==0.0 && f.game.ready+f.game.wait==1912.0 && f.tick.ready+f.tick.wait==48.0,
          "a frame long after the batch was done keeps its length without the worker");
    tw::Frame g;
    tw::Account(g,{true,false,Is::kRun,Is::kRun},300.0);
    tw::Account(g,{false,false,Is::kUnknown,Is::kUnknown},4.0);
    tw::Account(g,{true,false,Is::kUnknown,Is::kUnknown},4.0);
    Check(g.unseen==308.0 && g.held==304.0 && g.game.run==0.0,"what nobody saw is said, and the worker's while a build is out");

    // Real threads: this one (the game's part) stands at a lock the worker holds, at an event with no build out, and works.
    static tw::Watch watch;
    Check(watch.Start() && watch.On(),"the threads' states can be asked");
    CRITICAL_SECTION cs;
    InitializeCriticalSection(&cs);
    static HANDLE holds=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    watch.Close();
    HANDLE worker=tw::MakeWorker(watch,tw::kPack,[](void* p)->DWORD {
        CRITICAL_SECTION& at=*static_cast<CRITICAL_SECTION*>(p);
        EnterCriticalSection(&at);
        SetEvent(holds);
        Sleep(300);
        LeaveCriticalSection(&at);
        return 0;
    },&cs);
    Check(worker!=nullptr,"a worker made");
    watch.InTick(true);
    WaitForSingleObject(holds,INFINITE);
    EnterCriticalSection(&cs);
    LeaveCriticalSection(&cs);
    const tw::Frame locked=watch.Close();
    watch.InTick(false);
    crew::workerend::WaitOver(worker);
    Check(locked.held>150.0 && locked.game.lock+locked.unseen>150.0 && locked.at>=locked.held,"at a lock the worker holds: the worker's");
    Check(locked.tickHeld+locked.unseen>150.0 && locked.tickHeld<=locked.held,"in the props' tick: said apart");
    const auto told=[](const tw::Frame& x){return x.worker.run+x.worker.ready+x.worker.page+x.worker.lock+x.worker.wait+x.worker.unknown;};
    Check(locked.by[tw::kPack]>150.0 && locked.by[tw::kProps]==0.0 && std::fabs(told(locked)-locked.at)<0.001,"whose it was, all of its time told");
    watch.Close();
    Sleep(300);
    const tw::Frame slept=watch.Close();
    Check(slept.held==0.0 && slept.at==0.0 && slept.game.lock+slept.game.ready+slept.unseen>250.0 && slept.why[4]+slept.unseen>250.0,"asleep with no build out: not the worker's");
    LARGE_INTEGER hz,a,b;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&a);
    do QueryPerformanceCounter(&b); while((b.QuadPart-a.QuadPart)*5<hz.QuadPart);
    const tw::Frame worked=watch.Close();
    Check(worked.game.run+worked.game.ready+worked.unseen>150.0 && worked.game.lock+worked.game.wait<20.0 && worked.held==0.0,"at work: neither lock nor wait");
    // One that stays: at work only while it says so.
    static std::atomic<bool> busy{true};
    static HANDLE leave=CreateEventW(nullptr,TRUE,FALSE,nullptr),stood=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    HANDLE stays=CreateThread(nullptr,0,[](void*)->DWORD{watch.Standing(tw::kGround,busy);SetEvent(stood);WaitForSingleObject(leave,INFINITE);return 0;},nullptr,0,nullptr);
    WaitForSingleObject(stood,INFINITE);
    watch.Close();
    Sleep(100);
    const tw::Frame builds=watch.Close();
    busy=false;
    watch.Close();
    Sleep(100);
    const tw::Frame idles=watch.Close();
    Check(builds.by[tw::kGround]>60.0 && builds.held>60.0 && idles.at==0.0 && idles.held==0.0,"a standing worker: counted while it is at something");
    SetEvent(leave);
    crew::workerend::WaitOver(stays);
    CloseHandle(leave);CloseHandle(stood);
    watch.Stop();
    Check(!watch.On(),"the watch over");
    watch.Close();   // what it saw before it was over
    const tw::Frame blind=watch.Close();
    Check(blind.game.run==0.0 && blind.unseen>=0.0,"no watch: nothing told");
    CloseHandle(holds);
    DeleteCriticalSection(&cs);
}
// The workers' level, and the chain a frame can stand in: a worker holds a lock, the render thread comes to it, the game thread waits for
// the render thread's event. Neither the game thread's own state nor both being about at once says whose that is.
void WorkerLevelChecks() {
    namespace tw=crew::threadwatch;
    constexpr int kNone=THREAD_PRIORITY_ERROR_RETURN;
    Check(tw::Level(0,0,1)==1 && tw::Level(1,0,1)==2 && tw::Level(0,1,0)==1 && tw::Level(2,0,1)==2 && tw::Level(15,0,1)==15 && tw::Level(-1,-2,0)==-1 &&
          tw::Level(0,kNone,1)==1 && tw::Level(kNone,1,0)==1 && tw::Level(kNone,kNone,1)==1,"a worker's level: over both of the game's threads' own");
    Check(tw::Takes(tw::kProps)==1 && tw::Takes(tw::kPack)==1 && tw::Takes(tw::kObjects)==1 && tw::Takes(tw::kGround)==0 && tw::Takes(tw::kPlace)==0,
          "above them only what takes the renderer's or the resources' locks");
    // The renderer as the game keeps it: the ids of the two threads. The "render" thread runs above the calling one.
    static unsigned char renderer[0x2A00]{};
    struct Draw { HANDLE up=CreateEventW(nullptr,TRUE,FALSE,nullptr),go=CreateEventW(nullptr,TRUE,FALSE,nullptr),fence=CreateEventW(nullptr,TRUE,FALSE,nullptr),
                  held=CreateEventW(nullptr,TRUE,FALSE,nullptr);CRITICAL_SECTION own{};bool takes=true; };
    static Draw d;
    InitializeCriticalSection(&d.own);
    DWORD id=0;
    const auto draw=[](void*)->DWORD {
        SetEvent(d.up);
        WaitForSingleObject(d.go,INFINITE);
        if(d.takes){EnterCriticalSection(&d.own);LeaveCriticalSection(&d.own);}
        else WaitForSingleObject(d.fence,300);   // at something that is no lock
        SetEvent(d.fence);
        return 0;
    };
    const auto works=[](void*)->DWORD {
        EnterCriticalSection(&d.own);
        SetEvent(d.held);
        Sleep(300);
        LeaveCriticalSection(&d.own);
        return 0;
    };
    const DWORD self=GetCurrentThreadId();
    std::memcpy(renderer+tw::kGameThread,&self,sizeof self);
    // Whether a job holds this process's class: asked by asking for another. (Not of the job itself: only the innermost can be asked, and
    // ctest puts its own round each test, inside the one tools/gentle.py holds.)
    const DWORD was=GetPriorityClass(GetCurrentProcess()),other=was==NORMAL_PRIORITY_CLASS ? BELOW_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS;
    SetPriorityClass(GetCurrentProcess(),other);
    const bool held=GetPriorityClass(GetCurrentProcess())!=other;
    SetPriorityClass(GetCurrentProcess(),was);
    HANDLE plain=CreateThread(nullptr,0,[](void*)->DWORD{return 0;},nullptr,CREATE_SUSPENDED,nullptr);
    SetThreadPriority(plain,THREAD_PRIORITY_HIGHEST);
    const int most=GetThreadPriority(plain);
    ResumeThread(plain);
    WaitForSingleObject(plain,INFINITE);
    CloseHandle(plain);
    std::printf("a thread asked for +2 has %+d, the job holds the class: %d\n",most,held ? 1 : 0);
    Check(held || most==THREAD_PRIORITY_HIGHEST,"nothing but such a job keeps a thread down");
    static tw::Watch watch;
    tw::Frame frame[2];
    for(int k=0;k<2;++k) {
        d.takes=!k;
        for(const HANDLE e:{d.up,d.go,d.fence,d.held})ResetEvent(e);
        HANDLE render=CreateThread(nullptr,0,draw,nullptr,0,&id);
        SetThreadPriority(render,THREAD_PRIORITY_ABOVE_NORMAL);
        std::memcpy(renderer+tw::kRenderThread,&id,sizeof id);
        tw::renderer.store(renderer);
        WaitForSingleObject(d.up,INFINITE);
        Check(watch.Start(),"watched with a render thread");
        HANDLE worker=tw::MakeWorker(watch,tw::kProps,works,nullptr);
        // (in a job that holds its processes at a class, tools/gentle.py's, the system raises no thread: as far as it lets one asked by hand)
        Check(worker && GetThreadPriority(worker)==most,"made above the render thread, itself above the game's");
        WaitForSingleObject(d.held,INFINITE);
        watch.Close();
        SetEvent(d.go);
        WaitForSingleObject(d.fence,INFINITE);
        frame[k]=watch.Close();
        crew::workerend::WaitOver(worker);
        crew::workerend::WaitOver(render);
        watch.Stop();
    }
    Check(frame[0].held>150.0 && frame[0].game.lock==0.0 && frame[0].render.lock+frame[0].unseen>150.0 && frame[0].beside<50.0,
          "the render thread at the worker's lock, the game thread in its fence wait: the worker's");
    Check(frame[1].at>150.0 && frame[1].beside+frame[1].unseen>150.0 && frame[1].held-frame[1].unseen<50.0 && frame[1].render.lock==0.0,
          "the same with the render thread at something else: said beside, not the worker's");
    char why[64];
    tw::Reasons(frame[1].why,why,sizeof why);
    Check(std::strncmp(why,"6:",2)==0 || frame[1].unseen>150.0,"the reason of the game thread's wait said");
    double at[tw::kReasons]{};
    tw::Reasons(at,why,sizeof why);
    Check(!std::strcmp(why,"-"),"no wait: said so");
    at[6]=120.0;at[37]=30.0;at[4]=30.0;at[15]=2.0;
    tw::Reasons(at,why,sizeof why);
    Check(!std::strcmp(why,"6:120,4:30,37:30"),"the three longest, equal ones each once");
    tw::renderer.store(nullptr);
    DeleteCriticalSection(&d.own);
    for(const HANDLE e:{d.up,d.go,d.fence,d.held})CloseHandle(e);
}
// A heap whose one kind grows among others that come and go: the census names it by size and vtable.
void HeapCensusChecks() {
    namespace hc=crew::heapcensus;
    Check(hc::SizeOf(24)==24 && hc::SizeOf(4096)==4096 && hc::SizeOf(4097)==8192 && hc::SizeOf(70000)==131072,"a block's size class");
    Check(hc::BandOf(0)==0 && hc::BandOf(32)==0 && hc::BandOf(33)==1 && hc::BandOf(1048576)==7 && hc::BandOf(1048577)==8,"its band");
    const HANDLE heap=HeapCreate(0,0,0);
    static const unsigned char vtables[256]{};
    const hc::Module modules[2]={{vtables,sizeof vtables},{}};
    const auto make=[&](std::size_t bytes,const void* first){void* const p=HeapAlloc(heap,HEAP_ZERO_MEMORY,bytes);std::memcpy(p,&first,sizeof first);return p;};
    std::vector<void*> come;
    for(int i=0;i<2000;++i)come.push_back(make(static_cast<std::size_t>(16+i%900),nullptr));
    for(int i=0;i<100;++i)make(24,vtables+0x40);
    static hc::Census since,now;
    Check(since.Take(heap,modules) && since.Of(24,0x40)==100 && since.Lost()==0,"a heap walked to its end, a kind's blocks counted");
    for(void* p:come)HeapFree(heap,0,p);
    come.clear();
    for(int i=0;i<2000;++i)come.push_back(make(static_cast<std::size_t>(16+i%900),nullptr));
    for(int i=0;i<4500;++i)make(24,vtables+0x40);
    for(int i=0;i<3;++i)make(20000,nullptr);
    Check(now.Take(heap,modules) && now.At(0).busyN>=4600,"walked again");
    hc::Kind top[2];
    Check(now.Grown(since,top,2)==2 && top[0].bytes==24 && top[0].tag==0x40 && top[0].n==4500 && top[1].bytes==32768 && top[1].n==3,
          "the kind that grew named, the ones that came and went not");
    now.Swap(since);
    Check(since.Of(24,0x40)==4600 && now.Of(24,0x40)==100,"the later walk kept to compare with");
    HeapDestroy(heap);
    // What a lap pays for it.
    const HANDLE big=HeapCreate(0,0,0);
    for(int i=0;i<400000;++i)HeapAlloc(big,0,static_cast<std::size_t>(16+i%600));
    LARGE_INTEGER hz,a,b;
    QueryPerformanceFrequency(&hz);QueryPerformanceCounter(&a);
    const bool walked=now.Take(big,modules);
    QueryPerformanceCounter(&b);
    std::printf("heap census: 400000 blocks in %.0f ms\n",static_cast<double>(b.QuadPart-a.QuadPart)*1000.0/static_cast<double>(hz.QuadPart));
    Check(walked,"a heap of 400000 blocks walked");
    HeapDestroy(big);
}
// Two places take blocks of one size, one gives them back: the other's stack is named, with a module's name in it.
__declspec(noinline) void* TakesAndKeeps(HANDLE heap,std::size_t bytes) { void* const p=HeapAlloc(heap,0,bytes);if(p)std::memset(p,7,bytes);return p; }
__declspec(noinline) void* TakesAndGives(HANDLE heap,std::size_t bytes) { void* const p=HeapAlloc(heap,HEAP_ZERO_MEMORY,bytes);return p; }
void FarBlastChecks() {
    sw::FarShell shot{120000.,500000.,3.,0.,1,14.,30.f,terraindig::kBreakBuilding};
    sp::Footprint f{120000.,500000.,1.5707963267948966,{-1,-4},{1,4},0,6};
    Check(sp::BlastTouches(f,shot,10.,false),"unloaded building at a remote coordinate");
    shot.x+=7;
    Check(sp::BlastTouches(f,shot,10.,false),"rotated wall tangent");
    shot.z+=3;
    Check(!sp::BlastTouches(f,shot,10.,false),"sphere misses the rotated corner");
    shot.z-=3;shot.x-=7;
    Check(!sp::BlastTouches(f,shot,30.,false),"building on different level");
    sp::States states;
    sp::StateEvent event{};event.id=701;
    for(unsigned i=1;i<=4;++i) {
        event.seq=i;
        Check(sp::BlastState(shot,states.Of(701),100.f,event),"impact charged");
        Check(states.Apply(event) && !states.Apply(event),"remote damage applied once");
        if(i<4)Check(states.Of(701).hp==100.f-30.f*i,"hp persisted before reload");
    }
    Check(states.Of(701).destroyed && !sp::BlastState(shot,states.Of(701),100.f,event),"no damage to rubble");
    shot.flags=0;
    Check(!sp::BlastState(shot,{},100.f,event),"non-demolition blast does not fell building");
    shot.flags=terraindig::kForceBreakBuilding;
    Check(sp::BlastState(shot,{},100.f,event) && event.kind==sp::EventKind::kDestroyed,"force demolition");
    sw::FarShells queue;
    Check(queue.Push(shot) && queue.TakeDue(0).empty(),"no premature impact and no crater required");
    const auto due=queue.TakeDue(1);
    Check(due.size()==1 && due[0].damage==30.f && due[0].flags==shot.flags && queue.TakeDue(2).empty(),"round drained once");
}
void HeapTraceChecks() {
    namespace ht=crew::heaptrace;
    static ht::Trace trace;
    const HANDLE heap=HeapCreate(0,0,0);
    for(int i=0;i<30;++i)TakesAndKeeps(heap,184);
    trace.Lap(1);
    const auto committed=[]{
        PROCESS_MEMORY_COUNTERS_EX m{};
        m.cb=sizeof m;
        GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof m);
        return static_cast<double>(m.PrivateUsage)/1048576.0;
    };
    const double before=committed();
    Check(trace.Reserve() && committed()-before>15.0,"the rows are the ones Reserve takes");
    const double reserved=committed();
    Check(trace.Start(184) && trace.Slots()>0 && !trace.Start(200),"the imports taken, once");
    Check(committed()-reserved<1.0,"what a flight's commit is judged by does not step when the trace starts");
    std::vector<void*> come;
    const auto lap=[&](int n) {
        trace.Lap(n);
        for(void* p:come)HeapFree(heap,0,p);
        come.clear();
        for(int i=0;i<500;++i){come.push_back(TakesAndGives(heap,184));TakesAndGives(heap,185);}
        for(int i=0;i<40;++i)TakesAndKeeps(heap,184);
    };
    for(int n=1;n<=4;++n)lap(n);
    static ht::Said kept[8];
    std::uint32_t unnoted=0;
    const int stacks=trace.Kept(heap,4,kept,8,unnoted);
    std::uint32_t sum=0;
    for(int i=0;i<stacks;++i)sum+=kept[i].blocks;
    Check(stacks==1 && sum==120 && unnoted==30 && !trace.Lost(),"the ones kept of three laps, not the ones that came and went; those of before apart");
    Check(kept[0].first[0]==0x0707070707070707ull && kept[0].n>=2,"what they begin with, and the stack");
    const auto within=[&](const void* p,const void* f){const auto a=reinterpret_cast<std::uint64_t>(p),b=reinterpret_cast<std::uint64_t>(f);return a>b && a-b<256;};
    Check(within(kept[0].by[0],reinterpret_cast<const void*>(&TakesAndKeeps)),"the stack begins at the one that asked");
    char said[400],tight[40];
    ht::NamesOf(kept[0].by,static_cast<int>(kept[0].n),said,sizeof said);
    ht::NamesOf(kept[0].by,static_cast<int>(kept[0].n),tight,sizeof tight);
    std::printf("heap trace: %s\n",said);
    Check(std::strstr(said,"streamworld_props_check.exe+")==said && std::strchr(said,'<') && !std::strchr(tight,'<'),"by module and offset, whole ones only");
    // Many threads at once, over the same addresses as they come free.
    HANDLE t[6];
    for(HANDLE& h:t)h=CreateThread(nullptr,0,[](void* at)->DWORD {
        for(int i=0;i<20000;++i)HeapFree(static_cast<HANDLE>(at),0,TakesAndGives(static_cast<HANDLE>(at),184));
        return 0;
    },heap,0,nullptr);
    WaitForMultipleObjects(6,t,TRUE,INFINITE);
    for(HANDLE h:t)CloseHandle(h);
    Check(trace.Kept(heap,4,kept,8,unnoted)==1 && kept[0].blocks==120 && unnoted==30,"the same after six threads");
    trace.Stop();
    TakesAndKeeps(heap,184);
    Check(!trace.On() && trace.Kept(heap,99,kept,8,unnoted)>0,"off");
    HMODULE self=GetModuleHandleW(nullptr);
    char name[80];
    ht::NameOf(reinterpret_cast<const void*>(reinterpret_cast<std::uint64_t>(self)+16),name,sizeof name);
    Check(!std::strcmp(name,"streamworld_props_check.exe+10"),"an address named");
    ht::NameOf(nullptr,name,sizeof name);
    Check(!std::strcmp(name,"0"),"no address: the number");
    HeapDestroy(heap);
}
// Run 12 of 2026-12-23, bigworld_run.log 9044: the game thread 139 ms in a wait for a build thread that had said it was done and had not
// come to its end. Here it says so and stays 2 s at most, until let go: the game thread's take must come back while it is still there.
void WorkerEndChecks() {
    struct Late { HANDLE done,leave; } late{CreateEventW(nullptr,TRUE,FALSE,nullptr),CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    HANDLE t=CreateThread(nullptr,0,[](void* p)->DWORD {
        const Late& l=*static_cast<Late*>(p);
        SetEvent(l.done);
        WaitForSingleObject(l.leave,2000);
        return 0;
    },&late,0,nullptr);
    WaitForSingleObject(late.done,INFINITE);
    const bool took=crew::workerend::Take(t);
    Check(!took && t && WaitForSingleObject(t,0)==WAIT_TIMEOUT,"done said, its thread not over: not taken, not waited for");
    Check(!crew::workerend::Within(t,1.0) && !crew::workerend::Within(t,-5.0) && !crew::workerend::Within(t,std::nan("")),"a landing's wait ends with its time");
    SetEvent(late.leave);
    Check(crew::workerend::Within(t,60000.0) && crew::workerend::Take(t) && !t,"over: taken the next time it is asked");
    Check(!crew::workerend::Take(t) && !crew::workerend::Over(nullptr),"none out: nothing taken");
    CloseHandle(late.done);CloseHandle(late.leave);
}
void ThreadCpuChecks() {
    double few[]={3000.0,2100.0,2990.0},apart[]={3000.0,2100.0,2500.0},none[]={0.0,0.0};
    Check(crew::threadcpu::Agreed(few,3)==3000.0 && crew::threadcpu::Agreed(apart,3)==0.0 && crew::threadcpu::Agreed(none,2)==0.0,
          "the rate two undisturbed spins agree on, else none");
    // A busy machine's eight spins (run 8 of 2026-12-23, no window of it measured): one left alone, the others pushed off for longer and
    // longer. No two agree; the one tells by itself.
    using crew::threadcpu::Spin;
    double busy[8]{},whole=0.0;
    for(int i=0;i<8;++i) {
        const Spin s{i==5 ? 940000u : 940000u-60000u*static_cast<unsigned>(i+1),940400u,2000u};   // 0.2 ms at 10 MHz, 4700 cycles a us
        busy[i]=static_cast<double>(s.cycles)/200.0;
        if(const double r=crew::threadcpu::Whole(s,10000000u);r>0.0)whole=r;
    }
    Check(crew::threadcpu::Agreed(busy,8)==0.0 && whole==4702.0,"one whole spin of eight tells the rate, where no two agree");
    Check(crew::threadcpu::Whole({0,940400,2000},10000000)==0.0 && crew::threadcpu::Whole({940000,940400,0},10000000)==0.0 &&
          crew::threadcpu::Whole({940000,470000,2000},10000000)==0.0,"no cycles, no time, or cycles of another unit: not told");
    double rate=0.0;
    for(int i=0;i<200 && rate<=0.0;++i)rate=crew::threadcpu::Rate();   // on a machine this busy no two spins may be left alone
    Check(rate>0.0,"the cycles a microsecond measured");
    LARGE_INTEGER f,a,b;
    QueryPerformanceFrequency(&f);
    const auto wall=[&]{return static_cast<double>(b.QuadPart-a.QuadPart)*1.0e6/static_cast<double>(f.QuadPart);};
    std::uint64_t c=crew::threadcpu::Cycles();
    QueryPerformanceCounter(&a);
    Sleep(50);
    QueryPerformanceCounter(&b);
    const double slept=static_cast<double>(crew::threadcpu::Cycles()-c)/rate;
    Check(slept<wall()*0.2,"a wait is on the wall clock alone");
    c=crew::threadcpu::Cycles();
    QueryPerformanceCounter(&a);
    do QueryPerformanceCounter(&b); while(static_cast<double>(crew::threadcpu::Cycles()-c)/rate<5000.0 && wall()<1.0e7);
    const double worked=static_cast<double>(crew::threadcpu::Cycles()-c)/rate;
    QueryPerformanceCounter(&b);
    Check(worked>=5000.0 && worked<=wall()*1.02,"work is on both");
}

// The open packs' list (src/map_packs_logic.h): a lookup loading a model out of one must not hold up the game thread putting
// another in or taking one out, and none may be closed under it.
void PackSlotChecks() {
    using List=crew::mappacks::LiveList<4>;
    static List list;
    int caches[4]{};
    unsigned char resources[4]{};
    for(int i=0;i<2;++i)list.Add(i,&caches[i],&resources[i]);
    List::Pass in;
    Check(!list.Enter(&caches[1],in) && in.n==0 && list.Idle(0),"packs: a pack's own lookup goes to no other");
    Check(list.Enter(nullptr,in) && in.n==2 && in.caches[1]==&caches[1],"packs: a lookup sees the open packs");
    // This thread is now inside a slow load; the game thread's list changes go through meanwhile.
    const HANDLE through=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    std::thread game([&]{list.Add(2,&caches[2],&resources[2]);list.Remove(0);SetEvent(through);});
    const bool went=WaitForSingleObject(through,5000)==WAIT_OBJECT_0;   // only a hang waits it out
    Check(went,"packs: the list changes while a lookup loads");
    const bool busy=!list.Idle(0);
    list.Leave(in);
    game.join();
    CloseHandle(through);
    Check(busy && list.Idle(0),"packs: one taken out is not closed until the lookup in it is over");
    Check(list.Enter(nullptr,in) && in.n==2 && in.ids[0]==1 && in.ids[1]==2 && list.Count()==2,"packs: no new lookup in the one taken out");
    list.Leave(in);
    int seen=0;
    Check(list.Any([&](unsigned char* r){++seen;return r==&resources[1];}) && seen==1,"packs: a read stops at its hit");
    Check(!list.Any([](unsigned char*){return false;}),"packs: a read with no hit");

    // Who holds a pack's resources from outside, over as many as a real block of buildings has (2026-12-23: a count that
    // stopped at 2048 never closed one of them, and they stayed open for good).
    std::vector<int> uses(15000,1);
    std::vector<int*> entries;
    for(int& u:uses)entries.push_back(&u);
    for(int i=0;i<4000;++i){++uses[static_cast<std::size_t>(i)];entries.push_back(&uses[static_cast<std::size_t>(i)]);}   // under two names
    const auto count=[](const int* u){return *u;};
    Check(crew::mappacks::OutsideRefs(entries,count)==0,"packs: 15000 resources, none held outside");
    uses[0]+=2;uses[14999]+=1;
    Check(crew::mappacks::OutsideRefs(entries,count)==3,"packs: three references from outside");
    entries.clear();
    Check(crew::mappacks::OutsideRefs(entries,count)==0,"packs: an empty one");

    // Which a tick looks at: one, the longest unseen, none of the loaded place's own.
    using crew::mappacks::Closing;
    Closing c[4]={{false,false,0},{true,true,0},{true,false,900},{true,false,700}};
    const auto at=[&](int i){return c[i];};
    Check(crew::mappacks::NextToClose(4,at,1200,250)==3,"packs: the one counted longest ago");
    c[3].counted=1200;
    Check(crew::mappacks::NextToClose(4,at,1200,250)==2,"packs: then the next");
    c[2].counted=1200;
    Check(crew::mappacks::NextToClose(4,at,1200,250)==-1,"packs: a kept one is left until its scene ends");
}

// Scene after scene (maps changed, missions retried): what a scene leaves is freed at its end, or the packs its Preloads
// were built from stay open for good and the slots run out (32: map_packs.cpp).
void SceneEndChecks() {
    constexpr int kSlots=32,kPerMap=12,kScenes=40;
    struct Pack { bool used=false,closing=false; int refs=0; } packs[kSlots];
    struct Held { int pack; int* object; };   // a Preload: its pack, whether its object is still there
    sp::RetireQueue<Held> retired;
    sp::Leftovers<Held> left;
    retired.Reserve(256);left.Reserve(256);
    std::uint64_t fences=0,waits=0;
    std::size_t outOfCulling=0;
    bool refused=false,early=false;
    auto leave=[&](Held&){++outOfCulling;return true;};
    auto pass=[&]{++fences;++waits;return true;};
    auto free=[&](Held& h){early=early || *h.object!=0;--packs[h.pack].refs;};
    const auto close=[&](int i){if(!packs[i].closing || packs[i].refs)return false;packs[i]=Pack{};return true;};
    int objects[2]={0,0};   // none / the ones the scene's end takes
    for(int scene=0;scene<kScenes && !refused;++scene) {
        int mine[kPerMap];
        for(int& m:mine) {
            m=crew::mappacks::SlotFor(kSlots,[&](int i){return !packs[i].used;},close);
            if(m<0){refused=true;break;}
            packs[m].used=true;
        }
        if(refused)break;
        objects[1]=1;
        for(int k=0;k<kPerMap;++k)for(int kind=0;kind<3;++kind) {
            ++packs[mine[k]].refs;
            const Held h{mine[k],&objects[kind==1 ? 1 : 0]};
            if(kind==2)retired.Push(h);   // let go in the last tick, its draw still out
            else left.Push(h);            // built and never attached; standing
        }
        left.Step([](const Held& h){return *h.object!=0;},[&](Held& h){retired.Push(h);});
        Check(scene || left.Size()==kPerMap,"scene end: one whose object is there waits for it");
        objects[1]=0;   // the stock's own end of the scene
        left.Step([](const Held& h){return *h.object!=0;},[&](Held& h){retired.Push(h);});
        retired.Settle(fences,leave,pass,free);
        for(int m:mine)packs[m].closing=true;
    }
    Check(!refused,"scene end: a map after another never runs out of pack slots");
    Check(!early && !left.Size() && !retired.Size() && outOfCulling==std::size_t{kScenes}*kPerMap*3 && waits==std::uint64_t{kScenes}*sp::kRetireFences,
          "scene end: everything freed, out of the culling first, its fences waited out");
    // No fence to wait on: nothing is freed under a draw, it stays for the ticks.
    retired.Push(Held{0,&objects[0]});
    Check(retired.Settle(fences,leave,[]{return false;},free)==0 && retired.Size()==1,"scene end: no fence, nothing freed");
}

int FileMode(const char* path) {
    std::FILE* f=nullptr;
    if(fopen_s(&f,path,"rb") || !f){std::printf("cannot open %s\n",path);return 2;}
    std::vector<unsigned char> b;
    unsigned char chunk[65536];
    std::size_t n;
    while((n=std::fread(chunk,1,sizeof chunk,f))>0)b.insert(b.end(),chunk,chunk+n);
    std::fclose(f);
    sp::Table t;
    const char* why=nullptr;
    if(!t.Parse(b,&why)){std::printf("refused: %s\n",why ? why : "?");return 1;}
    // templates, buckets, props; per template: name, parts, SGO bytes, needs; per bucket: key and ids.
    std::printf("templates=%zu buckets=%zu props=%zu\n",t.Templates(),t.Buckets().size(),t.Props());
    std::vector<sp::NeedName> needs;
    for(std::size_t i=0;i<t.Templates();++i) {
        const sp::TemplateView& tv=t.Template(i);
        sp::TemplateNeeds(tv,needs);
        std::vector<unsigned char> buf(sp::FragmentSize(tv));
        sp::Place pl;
        pl.local=100000;
        sp::Layout o;
        const bool built=sp::BuildPropFragment(buf.data(),buf.size(),tv,pl,o);
        double hullSum=0.0;
        for(std::uint32_t h=0;h<tv.hull;++h){float v[3];tv.HullPoint(h,v);hullSum+=static_cast<double>(v[0])+v[1]+v[2];}
        std::printf("template %s parts=%u sgo=%u structure=%u/%zu needs=%zu fragment=%d hull=%u/%.3f\n",tv.Name(),tv.parts,tv.sgoBytes,
                    tv.structureBytes,t.Structure(i) ? t.Structure(i)->parts.size() : 0,needs.size(),
                    built ? 1 : 0,tv.hull,hullSum);
    }
    for(const sp::Bucket& k:t.Buckets()) {
        std::printf("bucket %d %d",k.key.x,k.key.z);
        for(std::uint32_t i=k.first;i<k.first+k.count;++i)std::printf(" %llu",static_cast<unsigned long long>(t.PropAt(i).id));
        std::printf("\n");
    }
    // far groups: index, block, template, members (the ids naming it, by bucket order).
    for(std::size_t i=0;i<t.Fars();++i) {
        const sp::Far& g=t.FarAt(i);
        std::printf("far %zu %d %d %s %u",i,g.key.x,g.key.z,t.Template(g.tpl).Name(),g.members);
        for(std::size_t k=0;k<t.Props();++k)if(t.PropAt(k).group==i+1)std::printf(" %llu",static_cast<unsigned long long>(t.PropAt(k).id));
        std::printf("\n");
    }
    return 0;
}
// A place's pack list (streamworld_packs.h).
void PackListChecks() {
    namespace pk=sw::packs;
    std::vector<pk::File> f;
    const auto parse=[&f](const char* s) { return pk::Parse(reinterpret_cast<const unsigned char*>(s),std::strlen(s),f); };
    Check(parse("EDF6 place packs 1\nA.IDX\t12\t0000000a\nA.MAC\t5\tcbf43926\nP.PROPS\t9\tcbf43926\n") && f.size()==3 && f[0].size==12 &&
          f[0].crc==10 && f[2].name=="P.PROPS" && f[2].crc==0xCBF43926u,"list: three files");
    Check(pk::Packs(f)==std::vector<std::string>{"A"},"list: a pack once");
    const char nine[]="123456789";
    Check(static_cast<std::uint32_t>(~sw::site::Crc32Part(sw::site::Crc32Part(0xFFFFFFFFu,reinterpret_cast<const unsigned char*>(nine),4),
          reinterpret_cast<const unsigned char*>(nine)+4,5))==0xCBF43926u,"crc in pieces is the whole's");
    const auto same=[&f](const std::string& n,std::uint64_t* size,std::uint32_t* crc) {
        for(const pk::File& e:f)if(e.name==n){*size=e.size;*crc=e.crc;return true;}
        return false;
    };
    Check(!pk::Bad(f,same),"list: every file as listed");
    const auto changed=[&same](const std::string& n,std::uint64_t* size,std::uint32_t* crc) { const bool ok=same(n,size,crc);if(n=="A.MAC")*crc^=1;return ok; };
    const pk::File* bad=pk::Bad(f,changed);
    Check(bad && bad->name=="A.MAC","list: a changed byte is found");
    const auto gone=[&same](const std::string& n,std::uint64_t* size,std::uint32_t* crc) { return n!="P.PROPS" && same(n,size,crc); };
    bad=pk::Bad(f,gone);
    Check(bad && bad->name=="P.PROPS","list: a missing file is found");
    for(const char* s:{"","EDF6 place packs 1\n","EDF6 place packs 2\nA\t1\t00000000\n","EDF6 place packs 1\nA\t1\t00000000","EDF6 place packs 1\nA\t\t00000000\n",
                       "EDF6 place packs 1\nA\t1\t0000000\n","EDF6 place packs 1\nA\t1\t0000000G\n","EDF6 place packs 1\n..\\A\t1\t00000000\n",
                       "EDF6 place packs 1\nB\t1\t00000000\nA\t1\t00000000\n","EDF6 place packs 1\nA\t1\t00000000\nA\t1\t00000000\n"})
        Check(!parse(s),"list: not one written whole");
}
// The probe's walk (streamworld_walk_logic.h): the outline, a path's depth in it, the props crossed and the ends.
// A block's watch: every item once in the window, a share a tick, a full block's never in one tick.
void WatchChecks() {
    for(const std::size_t n:{0,1,29,30,31,496,629}) {
        std::vector<int> seen(n,0);
        std::size_t at=0,most=0;
        for(int tick=0;tick<30;++tick) {
            const std::size_t share=sp::WatchShare(n,30);
            most=(std::max)(most,share);
            for(std::size_t k=0;k<share;++k){if(at>=n)at=0;++seen[at++];}
        }
        const bool all=std::all_of(seen.begin(),seen.end(),[](int s){return s>0;});
        Check(all && most<=n/30+1,"watch: every item within the window, a thirtieth a tick");
    }
}

// The navigation graph's metadata, as pylib/nvmd.py writes it: records 1 and 3 of 4 linked.
void GroundChecks() {
    namespace g=crew::aiground;
    unsigned char meta[64]{};
    const std::uint32_t head[5]={g::kMagic,g::kVersion,4,3,0x30};
    std::memcpy(meta,head,sizeof head);
    const std::uint16_t links[4]={0xFFFF,1,0xFFFF,2};
    std::memcpy(meta+0x30,links,sizeof links);
    Check(!g::Links(meta,0) && g::Links(meta,1) && !g::Links(meta,2) && g::Links(meta,3),"ground: the graph's own records");
    Check(!g::Links(meta,4) && !g::Links(meta,0x40000001u) && !g::Links(nullptr,1),"ground: past the table, a streamed record, no graph");
    meta[4]^=1;
    Check(!g::Links(meta,1),"ground: another version is not read");
    // Standing on a graph that has it: nothing said, or every path past every building is the grid router's (the live run's).
    Check(!g::ChangeOf({true,true},true).open && !g::ChangeOf({true,true},true).recheck,"ground: a baked prop standing changes nothing");
    Check(g::ChangeOf({true,true},false).open && g::ChangeOf({true,true},false).recheck,"ground: a baked prop fallen opens its ground, the rubble looked at");
    Check(!g::ChangeOf({},true).open && g::ChangeOf({},true).recheck && !g::ChangeOf({},false).open && g::ChangeOf({},false).recheck,
          "ground: one the graph does not know is always looked at");
    // Two graphs, the big agents' without record 1's group.
    meta[4]^=1;
    unsigned char big[64];
    std::memcpy(big,meta,sizeof big);
    const std::uint16_t none=0xFFFF;
    std::memcpy(big+0x30+2,&none,2);
    const unsigned char* const both[2]={meta,big};
    const g::Baked one=g::BakedIn(both,2,1),two=g::BakedIn(both,2,3),no=g::BakedIn(both,2,0);
    Check(two.any && two.all && !no.any && !no.all && !g::BakedIn(both,0,1).any,"ground: in both graphs, in none, no graph up");
    Check(one.any && !one.all && g::ChangeOf(one,false).open && g::ChangeOf(one,true).recheck,"ground: in one graph only: opened there when it falls");
    // Before the graphs are up a standing one is not marked: the mark is the mission's, every path past it the grid router's.
    Check(!g::ChangeOf({},true,false).recheck && !g::ChangeOf({},true,false).open && g::ChangeOf({},false,false).recheck,
          "ground: no graph up yet: standing nothing said, fallen looked at");
    using Said=g::Ledger::Said;
    g::Ledger l;
    l.Reset(4);
    int calls=0;
    bool takes=true;
    const auto tell=[&](std::uint32_t,bool){++calls;return takes;};
    Check(l.Set(2,true,false,tell)==Said::told && l.Set(2,true,false,tell)==Said::nothing && calls==1 && l.IsOpen(2) && !l.IsOpen(1) &&
          l.Set(4,true,false,tell)==Said::nothing && calls==1,"ground: a record opened once, none past the table");
    Check(l.Set(2,true,true,tell)==Said::told && calls==2,"ground: said again to new graphs");
    Check(l.Set(2,false,false,tell)==Said::told && !l.IsOpen(2) && l.Set(1,false,true,tell)==Said::nothing,"ground: closed again, one never opened left alone");
    takes=false;
    Check(l.Set(3,true,false,tell)==Said::failed && !l.IsOpen(3),"ground: one the game did not take is not noted open");
    takes=true;
    Check(l.Set(3,true,false,tell)==Said::told && l.IsOpen(3),"ground: ...so the next asking opens it");
    g::Told<4> told;
    const unsigned char* const other[2]={meta,meta};
    Check(!told.Fresh(both,0,1) && told.Fresh(both,2,1) && !told.Fresh(both,2,1),"ground: the graphs come up are new once");
    Check(told.Fresh(other,2,1) && told.Fresh(other,1,1) && !told.Fresh(other,1,1),"ground: one of them replaced, or one fewer: new");
    Check(!told.Fresh(other,0,1) && told.Fresh(other,1,1),"ground: gone and back at the same address: new");
    Check(told.Fresh(other,1,2) && !told.Fresh(other,1,2),"ground: another run's at the same address, never seen gone: new, once");
    // The same graph in the next run, what the last opened standing again: closed, the ledger kept over it.
    calls=0;
    Check(l.IsOpen(3) && l.Set(3,false,true,tell)==Said::told && calls==1 && !l.IsOpen(3),"ground: a new run on the same graph closes what the last opened");
    // Another EDF.dll: looked at and said once, nothing owed.
    g::Print print;
    int looked=0,said=0;
    bool off=true;
    for(int tick=0;tick<100;++tick)off=off && !print.Ok([&]{++looked;return false;},[&]{++said;});
    Check(off && looked==1 && said==1,"ground: code that is not the one written for: one line, off for good");
    g::Print good;
    Check(good.Ok([]{return true;},[&]{++said;}) && good.Ok([]{return false;},[&]{++said;}) && said==1,"ground: ...and the one it is: on, nothing said");
    sp::States room;
    sp::StateEvent e;
    e.id=9;e.seq=1;e.kind=sp::EventKind::kDestroyed;
    room.Apply(e);
    e.id=4;e.seq=2;e.kind=sp::EventKind::kHp;e.hp=5.0f;
    room.Apply(e);
    std::vector<std::uint64_t> seen;
    room.Each([&](std::uint64_t id,const sp::State& s){if(s.destroyed)seen.push_back(id);});
    Check(seen.size()==1 && seen[0]==9,"the room's states gone through whole");
}

void WalkChecks() {
    namespace w=crew::swwalk;
    const auto box=[](double x0,double z0,double x1,double z1) {   // a cube's eight points from above, unordered
        return w::OutlineOf({{x0,z0},{x1,z1},{x0,z1},{x1,z0},{x1,z1},{x0,z0},{x1,z0},{x0,z1}});
    };
    const w::Outline a=box(100,0,120,10);
    Check(a.hull.size()==4 && a.box[0]==100 && a.box[3]==10,"walk: a cube's outline is its four corners");
    Check(std::fabs(w::Depth(a,{110,5})-5.0)<1e-9 && w::Depth(a,{110,-3})<0.0 && w::Depth(a,{121,5})<0.0,"walk: the depth in the outline");
    const auto walls=[](w::Point,double){return true;};
    const auto yard=[](w::Point p,double){return p.x>106.0;};      // an L: the outline's west 6 m are open
    Check(w::LegDepth(a,{104,-4},{104,14},walls)>3.9 && w::LegDepth(a,{104,-4},{104,14},yard)<=w::kInset,"walk: a leg through the yard of an L is not in it");
    Check(w::LegDepth(a,{98,5},{122,5},yard)>4.7,"walk: one on through its wing is");
    Check(w::LegDepth(a,{110,-4},{110,14},walls)>4.7,"walk: a leg through the prop is as deep as its middle");
    Check(w::LegDepth(a,{98,-4},{98,14},walls)<0.0 && w::LegDepth(a,{100.5,-4},{100.5,14},walls)<=w::kInset,"walk: a leg past it, or under its eaves, is not in it");
    Check(w::OutlineOf({{0,0},{1,1}}).hull.empty() && w::Depth(w::OutlineOf({}),{0,0})<0.0,"walk: no outline, nothing inside");
    const w::Outline turned=w::OutlineOf({{50,0},{60,10},{50,20},{40,10}});
    Check(turned.hull.size()==4 && w::Depth(turned,{41,2})<0.0 && w::Depth(turned,{50,10})>7.0,"walk: a turned prop by its own sides, not its box");
    // The nearest first; a trunk, a mall, a row and one by the player are not crossed.
    const std::vector<w::Outline> all={box(200,0,220,10),a,box(40,40,41,41),box(-300,0,-200,80),box(0,200,20,220),box(22,200,40,220),box(-6,2,6,12),w::Outline{}};
    const auto plan=w::Plan(all,{0,0},8,13.0);
    Check(plan.size()==2 && plan[0].prop==1 && plan[1].prop==0,"walk: the free props, the nearest first");
    Check(plan[0].a.x==110 && plan[0].a.z==-16 && plan[0].b.z==26,"walk: across the shorter way, the order done only past the outline");
    for(const auto& c:plan)Check(w::Depth(all[c.prop],c.a)<0.0 && w::LegDepth(all[c.prop],c.a,c.b,walls)>w::kInset,"walk: straight across is through it");
    Check(w::Plan(all,{0,0},1,13.0).size()==1 && w::Plan({},{0,0},3,13.0).empty(),"walk: at most as many as asked");
    // A walker's end in another prop is no end.
    Check(w::Plan({a,box(90,25.5,130,40)},{0,0},3,13.0).empty() && w::Plan({a,box(90,28,130,40)},{0,0},3,13.0).size()==2,
          "walk: no end inside or against another prop");
}
// The storeys probe's burst: before a wall, never on it nor in the middle. The house of the run where nothing came of
// either hit: 19 x 13.5 m turned 85 degrees, 3.2 m of reach; its walls a shell.
void FallShotChecks() {
    namespace w=crew::swwalk;
    namespace f=crew::swfall;
    constexpr double kReach=3.2;
    const auto gap=[](const std::vector<w::Point>& walls,w::Point p) {   // m to the nearest wall
        double least=1e30;
        for(std::size_t i=0;i<walls.size();++i) {
            const auto a=walls[i],b=walls[(i+1)%walls.size()];
            const double ex=b.x-a.x,ez=b.z-a.z,s=std::clamp(((p.x-a.x)*ex+(p.z-a.z)*ez)/(ex*ex+ez*ez),0.0,1.0);
            least=(std::min)(least,std::hypot(p.x-a.x-s*ex,p.z-a.z-s*ez));
        }
        return least;
    };
    const auto rayAt=[](const std::vector<w::Point>& walls) {
        return [&walls](w::Point a,w::Point b) {
            const double len=std::hypot(b.x-a.x,b.z-a.z),dx=(b.x-a.x)/len,dz=(b.z-a.z)/len;
            double first=-1.0;
            for(std::size_t i=0;i<walls.size();++i) {
                const auto p=walls[i],q=walls[(i+1)%walls.size()];
                const double ex=q.x-p.x,ez=q.z-p.z,det=ex*dz-ez*dx;
                if(std::fabs(det)<1e-9)continue;
                const double t=(ex*(p.z-a.z)-ez*(p.x-a.x))/det,u=(dx*(p.z-a.z)-dz*(p.x-a.x))/det;
                if(t>=0.0 && t<=len && u>=0.0 && u<=1.0 && (first<0.0 || t<first))first=t;
            }
            return first;
        };
    };
    const double c=std::cos(-1.478),s=std::sin(-1.478);
    std::vector<w::Point> house;
    for(const auto& p:{w::Point{-9.5,-6.75},w::Point{9.5,-6.75},w::Point{9.5,6.75},w::Point{-9.5,6.75}})
        house.push_back({p.x*c+p.z*s-27.925,-p.x*s+p.z*c+57.255});
    const auto o=w::OutlineOf(house);
    Check(gap(house,{-27.925,57.255})>kReach,"storeys: under the middle of the house no wall is in reach");
    const auto one=f::Before(o,{0,10},static_cast<std::size_t>(-1),rayAt(house));
    Check(one.found && std::fabs(gap(house,one.at)-f::kStandOff)<1e-6 && w::Depth(o,one.at)<0.0 && std::fabs(one.wall)<1e-6,
          "storeys: the first burst is a metre before the nearest wall");
    const auto two=f::Before(o,{0,10},one.side,rayAt(house));
    Check(two.found && two.side!=one.side && std::fabs(gap(house,two.at)-f::kStandOff)<1e-6 && w::Depth(o,two.at)<0.0,
          "storeys: the second before another one");
    // Watched from before that wall, over the roof, the whole height within some 60 degrees below the horizon; 100 m tall too.
    for(const double high:{9.6,100.0}) {
        float eye[3],look[3];
        f::View(o,one,-13.0,high,eye,look);
        const w::Point e{eye[0],eye[2]};
        const double away=gap(house,e),down=(eye[1]-look[1])/std::hypot(eye[0]-look[0],eye[2]-look[2]);
        Check(w::Depth(o,e)<0.0 && away>high && eye[1]>-13.0+high+10.0 && look[1]>-13.0 && look[1]<-13.0+high && down>0.2 && down<1.7 &&
              w::Depth(o,{look[0],look[2]})>0.0,"storeys: the view is outside, over the roof, on the building's middle");
    }
    // An L: the outline's slanted side stands before an open corner; the burst goes to the wall behind it.
    const std::vector<w::Point> ell={{0,0},{20,0},{20,8},{8,8},{8,20},{0,20}};
    const auto lo=w::OutlineOf(ell);
    const auto in=f::Before(lo,{40,40},static_cast<std::size_t>(-1),rayAt(ell));
    Check(in.found && in.wall>1.0 && gap(ell,in.at)>0.5 && gap(ell,in.at)<=f::kStandOff+1e-6,"storeys: a wall behind the outline is the one hit");
    Check(!f::Before(o,{0,10},static_cast<std::size_t>(-1),[](w::Point,w::Point){return -1.0;}).found &&
          !f::Before(w::Outline{},{0,0},0,rayAt(house)).found,"storeys: no wall found, no burst");
}
}  // namespace

int main(int argc,char** argv) {
    if(argc==3 && std::strcmp(argv[1],"--file")==0)return FileMode(argv[2]);
    TableChecks();
    NeedsChecks();
    FragmentChecks();
    StateChecks();
    EventDataChecks();
    BuildForChecks();
    PrefetchChecks();
    FarChecks();
    SurveyTravelChecks();
    MotionChecks();
    TierChecks();
    CornerChecks();
    RetireChecks();
    TearChecks();
    WayOutChecks();
    WardChecks();
    RingChecks();
    ShutsInChecks();
    FeetChecks();
    MeasureChecks();
    ThreadCpuChecks();
    ThreadWatchChecks();
    WorkerLevelChecks();
    HeapCensusChecks();
    FarBlastChecks();
    HeapTraceChecks();
    WorkerEndChecks();
    FlownFromChecks();
    LandingChecks();
    PackSlotChecks();
    SceneEndChecks();
    StructureChecks();
    PackListChecks();
    WatchChecks();
    GroundChecks();
    WalkChecks();
    FallShotChecks();
    std::printf("streamworld_props_check: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
