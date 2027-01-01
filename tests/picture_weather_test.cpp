// No native callbacks: the stand-in consumes only owned numeric inputs.
#include "picture_weather.h"
#include <algorithm>
#include <cstdio>
#include <limits>

namespace {
using namespace crew::picture::weather;
int checks=0,failures=0;
void Check(bool ok,const char* what) {
    ++checks;if(!ok){std::printf("FAIL %s\n",what);++failures;}
}

struct Fixture {
    Bytes primary,slots,heights;
    Input data{};
    explicit Fixture(Kind kind) {
        const auto count=kind==Kind::Leaves?10u:3u;
        primary.assign(count*0x30,0x13);
        data.primary={primary.data(),count,primary.size()};
        data.outputRows=count;
        data.opacity=.75f;
        if(kind==Kind::Rain || kind==Kind::Snow) {
            heights.assign(mapSide*mapSide*sizeof(float),0x41);
            data.heights={heights.data(),mapSide*mapSide,heights.size()};
            data.grid={mapSide,mapSide,12.5f,2.f,4.f,6.f,-10000.f};
        }
        if(kind==Kind::Rain) {
            slots.assign(7*0x20,0x7b);
            data.splashSlots={slots.data(),7,slots.size()};
            data.splashVertices=12;data.activeSplashes=1;
            data.outputRows=2;
        }
    }
    void DestroyLive() {
        for(auto* bytes:{&primary,&slots,&heights}) {
            std::fill(bytes->begin(),bytes->end(),static_cast<unsigned char>(0xdd));
            Bytes().swap(*bytes);
        }
        data={};
    }
};

void Draw(const View& view,Kind kind) {
    const auto& f=*view.input;
    Check(f.key.kind==kind && f.opacity==.75f,"metadata is a value");
    Check(f.primary.size()==(kind==Kind::Leaves?10u:3u)*0x30 && f.primary.front()==0x13 && f.primary.back()==0x13,
          "read recorded vertices or particles");
    if(kind==Kind::Rain || kind==Kind::Snow) {
        Check(f.heights.size()==1000000 && f.heights.back()==0x41 && f.grid.sx==4.f && f.grid.empty==-10000.f,
              "retain the entire height map and its sampling parameters");
    } else Check(f.heights.empty(),"no height data for a dry effect");
    if(kind==Kind::Rain) {
        Check(f.splashSlots.size()==7*0x20 && f.splashSlots.back()==0x7b && f.activeSplashes==1,
              "copy the splash slots, not only their active prefix");
        Check(view.output.size()==2*4*0x14 && view.splash.size()==12*0x14,"separate rain and splash capacities");
    } else if(kind==Kind::Leaves) {
        Check(view.output.empty(),"draw the recorded strip, never the 0x140 live particles");
    } else Check(view.output.size()==3*0x40,"particle output capacity");
}

void Lifetimes(Kind kind) {
    Key key{{12,2},11,kind};
    Recorder record;
    Fixture live(kind);
    Check(record.Record(key,true,live.data),"first capture");
    View a{},b{},c{};
    Check(record.Bind(key,a),"first viewport");
    if(!a.input)return;
    Check(a.input->primary.data()!=live.primary.data(),"owned input");
    if(!live.slots.empty())Check(a.input->splashSlots.data()!=live.slots.data(),"owned splash input");
    if(!live.heights.empty())Check(a.input->heights.data()!=live.heights.data(),"owned height input");
    if(!a.output.empty())a.output.front()=23;
    live.DestroyLive();
    Draw(a,kind);
    Check(record.Record(key,false,{}) && record.Bind(key,b),"same step after destruction of the original");
    Check(record.Record(key,false,{}) && record.Bind(key,c),"same step again");
    if(!b.input || !c.input)return;
    Draw(b,kind);Draw(c,kind);
    Check(record.copied==1 && a.input==b.input && b.input==c.input,"exactly one copy in three windows");
    if(!a.output.empty())Check(a.output.data()!=b.output.data() && b.output.front()==0,"isolated output by viewport");
    if(!a.splash.empty())Check(a.splash.data()!=c.splash.data(),"isolated splash output by viewport");
    ++key.tick;
    Check(!record.Record(key,false,{}) && !record.Bind(key,b),"miss cannot borrow an earlier step");
    Fixture later(kind);
    Check(record.Record(key,true,later.data),"next capture");
    Check(!record.Bind(key,a),"cannot reuse an outstanding viewport");
    View next;
    Check(record.Bind(key,next) && next.input!=a.input,"next generation uses another image");
    key.origin[1]+=150.;
    Check(!record.Record(key,false,{}),"origin changed within the same tick");
    Check(record.Record(key,true,later.data),"new origin requires fresh coordinates");
    ++key.owner.generation;
    Check(!record.Record(key,false,{}),"object address reused within the same tick");
    record.Reset();
    Draw(a,kind);
}

void BadInputs() {
    Check(!Key::Borrow({},{1,1},Kind::Rain).owner,"empty snapshot cannot supply weather inputs");
    Key rain{{1,2},123,Kind::Rain};
    Fixture live(Kind::Rain);
    Recorder record;
    View out;
    auto refuse=[&](Input d,const char* label) {
        const auto skipped=record.skipped;
        Check(record.Record(rain,true,live.data) && !record.Record(rain,true,d) &&
              record.skipped==skipped+1 && !record.Bind(rain,out),label);
    };
    auto d=live.data;
    d.primary.count=1ull<<31;refuse(d,"oversized count");
    d=live.data;d.primary.data=nullptr;refuse(d,"missing particles");
    d=live.data;--d.primary.bytes;refuse(d,"short input");
    d=live.data;--d.heights.bytes;refuse(d,"short height map");
    d=live.data;d.heights.count=UINT64_MAX;refuse(d,"overflowing height map");
    d=live.data;d.grid.sx=0;refuse(d,"zero cell size");
    d=live.data;d.grid.height=501;refuse(d,"wrong height");
    d=live.data;d.activeSplashes=8;refuse(d,"splash count exceeds slot count");
    d=live.data;d.splashSlots.data=nullptr;refuse(d,"missing splash table");
    d=live.data;d.splashVertices=13;refuse(d,"incomplete splash triangle pair");
    d=live.data;d.outputRows=5001;refuse(d,"unproven rain capacity");
    d=live.data;d.opacity=(std::numeric_limits<float>::quiet_NaN)();refuse(d,"nonfinite opacity");
    const Span huge{live.primary.data(),maxArray/0x30+1,UINT64_MAX};
    Check(!huge.Holds(0x30),"four MiB cap checked before touching a source");
    auto key=rain;key.kind=Kind::Leaves;
    Check(!record.Record(key,true,live.data),"particle count cannot pose as a strip");
    key.kind=Kind::Fog;
    d=live.data;d.outputRows=UINT64_MAX;
    Check(!record.Record(key,true,d),"oversized fog output");
}

void CameraOrder(Kind kind) {
    const Key k{{1,7},92,kind};
    Camera expected[2]{{0,{}},{1,{}}};expected[1].payload[31]=7;
    Camera got[3]{expected[0],expected[1],expected[1]};
    const Feedback base{k,expected,2},actual{k,got,2};
    Check(SameFeedback(base,actual,93),"same two camera entries consumed at the next step");
    Check(!SameFeedback(base,actual,94) && !SameFeedback(base,actual,92),"wrong consumption step");
    Check(!SameFeedback(base,{k,got,1},93) && !SameFeedback(base,{k,got,3},93),"missing or duplicated camera");
    std::swap(got[0],got[1]);
    Check(!SameFeedback(base,actual,93),"changed viewport order");
    std::swap(got[0],got[1]);
    got[1].payload[31]^=1;
    Check(!SameFeedback(base,actual,93),"same count and order, different camera");
}
}

int main() {
    for(auto kind:{Kind::Fog,Kind::Dust,Kind::Rain,Kind::Snow,Kind::Leaves})Lifetimes(kind);
    BadInputs();CameraOrder(Kind::Rain);CameraOrder(Kind::Snow);
    std::printf("picture weather: %d/%d checks passed\n",checks-failures,checks);
    return failures?1:0;
}
