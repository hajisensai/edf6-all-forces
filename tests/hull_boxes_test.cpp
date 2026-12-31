#include "../src/hull_boxes.h"
#include "../src/hull_index.h"
#include "../src/jet_scan.h"

#include <cstdio>
#include <cstring>
#include <random>

namespace {
using crew::hullbox::Box;
using crew::hullbox::Boxes;

struct HullBox { float lo[3],hi[3]; const void* owner; };

// Keep the old loop independent of the production fallback so rule changes cannot move both sides.
struct Reference {
    std::vector<HullBox> bigHulls;
    static bool SegmentHitsBox(const float* a,const float* b,const HullBox& box) noexcept {
        // Fast bounding-box reject before slab clip.
        const float minX=a[0]<b[0] ? a[0] : b[0],maxX=a[0]>b[0] ? a[0] : b[0];
        if(maxX<box.lo[0] || minX>box.hi[0])return false;
        const float minZ=a[2]<b[2] ? a[2] : b[2],maxZ=a[2]>b[2] ? a[2] : b[2];
        if(maxZ<box.lo[2] || minZ>box.hi[2])return false;
        const float minY=a[1]<b[1] ? a[1] : b[1],maxY=a[1]>b[1] ? a[1] : b[1];
        if(maxY<box.lo[1] || minY>box.hi[1])return false;
        float tmin=0.0f,tmax=1.0f;
        for(int axis=0;axis<3;++axis) {
            const float d=b[axis]-a[axis];
            if(std::fabs(d)<1e-6f) {
                if(a[axis]<box.lo[axis] || a[axis]>box.hi[axis])return false;
                continue;
            }
            const float invD=1.0f/d;
            float t0=(box.lo[axis]-a[axis])*invD;
            float t1=(box.hi[axis]-a[axis])*invD;
            if(t0>t1){const float tmp=t0;t0=t1;t1=tmp;}
            if(t0>tmin)tmin=t0;
            if(t1<tmax)tmax=t1;
            if(tmin>tmax)return false;
        }
        return true;
    }
    bool AnyHullHit(const float* a,const float* b,const void* aircraft,const void* intentionalTarget) const noexcept {
        for(const HullBox& hb:bigHulls) {
            if(hb.owner && (hb.owner==aircraft || hb.owner==intentionalTarget))continue;
            if(SegmentHitsBox(a,b,hb))return true;
        }
        return false;
    }
};

int checks=0,failures=0;
void Check(bool ok,const char* what,int index=0) {
    ++checks;
    if(!ok) {
        if(++failures<=12)std::printf("FAIL %s index=%d check=%d\n",what,index,checks);
    }
}

const int first=1,second=2,other=3;
constexpr Box unit{{-1,-1,-1},{1,1,1}};
constexpr Box miss{{3,3,3},{4,4,4}};
constexpr Box invalid{{-1e30f,-1e30f,-1e30f},{1e30f,1e30f,1e30f}};

HullBox Original(const Box& box,const void* owner) {
    return {{box.lo[0],box.lo[1],box.lo[2]},{box.hi[0],box.hi[1],box.hi[2]},owner};
}

template<class Tracking>
void SwitchingTurns(int steps,Tracking tracking) {
    std::uint8_t sweep=0,cursor=0;
    int lastClose=-1,lastOuter[6]={-1,-1,-1,-1,-1,-1};
    const int order[]={0,2,1,3,4,5};   // two reaches then four envelopes in lastOuter
    int issued=0;
    for(int i=0;i<steps;++i) {
        const bool tracked=tracking(i);
        const auto t=crew::jetscan::Next(sweep,cursor,tracked,true);
        Check(t.close==(tracked || i%2==0),"switching close cadence",i);
        Check((t.reach>=0)+(t.envelope>=0)==(tracked || i%2!=0),"switching outer count",i);
        if(t.close)lastClose=i;
        if(t.reach>=0 || t.envelope>=0) {
            const int slot=t.reach>=0 ? t.reach : 2+t.envelope;
            Check(slot==order[issued%6],"outer order across tracking changes",i);
            if(slot<6)lastOuter[slot]=i;
            ++issued;
        }
        Check(i-lastClose<2,"close in last two steps",i);
        for(int last:lastOuter)Check(i-last<12,"outer in last twelve steps",i);
    }
}

void ScanTurns() {
    using namespace crew::jetscan;
    for(bool tracked:{false,true}) {
        int close=0,reach[2]{},envelope[4]{};
        std::uint8_t sweep=0,cursor=0;
        for(int i=0;i<(tracked ? 6 : 12);++i) {
            const Turn t=Next(sweep,cursor,tracked,true);
            Check(t.close==(tracked || i%2==0),"close cadence",i);
            Check(t.close+(t.reach>=0)+(t.envelope>=0)==(tracked ? 2 : 1),"segments per turn",i);
            Check(t.reach>=-1 && t.reach<2 && t.envelope>=-1 && t.envelope<4,"slot range",i);
            if(t.close)++close;
            if(t.reach>=0 && t.reach<2)++reach[t.reach];
            if(t.envelope>=0 && t.envelope<4)++envelope[t.envelope];
        }
        Check(close==6,"six close scans");
        for(int n:reach)Check(n==1,"reach once");
        for(int n:envelope)Check(n==1,"envelope once");
        for(int i=0;i<256;++i) {
            sweep=static_cast<std::uint8_t>(i);
            cursor=5;
            const Turn t=Next(sweep,cursor,tracked,false);
            Check(t.close && t.reach==i%2 && t.envelope==i%4,"old cadence",i);
            Check(sweep==(i+1)%256 && cursor==5,"old sweep wrap",i);
            sweep=static_cast<std::uint8_t>(i);
            Next(sweep,cursor,tracked,true);
            Check(sweep==(i+1)%12,"spread sweep wrap",i);
        }
    }
    SwitchingTurns(36,[](int i){return i>=4 && i<10;});
    SwitchingTurns(120,[](int i){return i%12>=2 && i%12<=6;});
    SwitchingTurns(120,[](int i){return i%12>=3 && i%12<=6;}); // acquired during step 2
    std::mt19937 rng(0x512345u);
    SwitchingTurns(200000,[&](int){return (rng()&1)!=0;});
}

void ReplaceBoxes() {
    for(int n=1;n<=9;++n)for(int at=0;at<n;++at) {
        Boxes changed,rebuilt;
        for(int i=0;i<n;++i) {
            const void* owner=i==at ? &first : &other;
            changed.Add(miss,owner);
            rebuilt.Add(i==at ? unit : miss,owner);
        }
        changed.Set(at,unit);
        for(int axis=0;axis<3;++axis)for(float x:{-1.f,0.f,1.f,2.f,3.f}) {
            float p[3]{};
            p[axis]=x;
            for(const void* skip:{&first,&other})
                Check(changed.Any(p,p,skip,nullptr)==rebuilt.Any(p,p,skip,nullptr),"replace lane",at);
        }
    }
}

constexpr unsigned capacity=600;
struct Body {
    Box box{};
    unsigned id=0,motion=2,filter=3;
    bool added=true;
    const void* owner=&first;
    bool Big() const {
        return added && motion && (filter==1 || filter==3) && owner &&
               (box.hi[0]-box.lo[0]>=11.5f || owner==&other);
    }
    bool Map() const { return added && motion==2 && (filter==2 || filter==3); }
    Box Padded() const {
        Box out=box;
        for(int axis=0;axis<3;++axis) {
            out.lo[axis]-=1;
            out.hi[axis]+=1;
        }
        return out;
    }
};

// Keep the fake layout independent of the offsets in the reader.
struct World {
    std::vector<unsigned char> bytes=std::vector<unsigned char>(capacity*0xB0);
    unsigned char props[0x28]{};
    std::uint32_t bits[(capacity+31)/32]{},layers[32]{};
    const void* owners[capacity]{};
    crew::hullbox::Bodies view{bytes.data(),0,props};
    World() {
        const auto* mask=bits;
        const void* const* values=owners;
        std::memcpy(props+8,&mask,sizeof mask);
        std::memcpy(props+0x18,&capacity,sizeof capacity);
        std::memcpy(props+0x20,&values,sizeof values);
        layers[11]=(1u<<1)|(1u<<3);
        layers[2]=layers[3]=1u<<22;
    }
    void Write(unsigned i,const Body& body) {
        auto* b=bytes.data()+i*0xB0;
        std::memcpy(b+0x50,&body.id,4);
        std::memcpy(b+0x54,&body.motion,4);
        const Box& box=body.box;
        const float raw[]={box.hi[0],box.hi[1],box.hi[2],box.lo[2],box.lo[0],box.lo[1]};
        std::memcpy(b+0x60,raw,sizeof raw);
        b[0x88]=body.added;
        std::memcpy(b+0x8C,&body.filter,4);
        owners[i]=body.owner ? body.owner : &other;
        if(body.owner)bits[i/32]|=1u<<(i%32);
        else bits[i/32]&=~(1u<<(i%32));
    }
    void Scan(crew::hullbox::Index& index) const {
        index.Scan(view,layers,22,11,[](const void* owner){return owner==&other;});
    }
};

void RandomIndex() {
    std::mt19937 rng(0x123105u);
    std::uniform_real_distribution<float> coord(-500.f,500.f);
    const void* owners[]={nullptr,&first,&second,&other};
    World w;
    crew::hullbox::Index index;
    std::vector<Body> bodies(capacity);
    const auto move=[&](unsigned i) {
        Box& box=bodies[i].box;
        for(int axis=0;axis<3;++axis) {
            box.lo[axis]=coord(rng);
            box.hi[axis]=box.lo[axis]+(axis==0 && i%2 ? 16.f : 5.f);
        }
        w.Write(i,bodies[i]);
    };
    for(unsigned i=0;i<capacity;++i) {
        Body& body=bodies[i];
        body.id=i;
        body.filter=rng()%4;
        body.motion=1+rng()%2;
        body.owner=owners[rng()%4];
        move(i);
    }
    w.view.count=200;
    bool big[capacity]{},map[capacity]{};
    int fullAt=-8;
    Reference hulls,maps;
    for(int step=0;step<4000;++step) {
        const unsigned oldCount=w.view.count;
        const unsigned i=rng()%w.view.count;
        Body& body=bodies[i];
        const Body before=body;
        switch(rng()%8) {
        case 0: body.added=!body.added;break;
        case 1: body.id+=1u<<24;break;
        case 2: body.filter=rng()%4;break;
        case 3: body.owner=owners[rng()%4];break;
        case 4: body.motion=rng()%4;break;
        case 5: if(w.view.count<capacity)++w.view.count;break;
        default: break;
        }
        move(i);
        const bool changed=before.added!=body.added || before.id!=body.id || before.filter!=body.filter ||
                           before.owner!=body.owner || before.motion!=body.motion;
        // An untracked slot that becomes eligible is invisible until the next full scan.
        bool rebuild=step-fullAt>=static_cast<int>(crew::hullbox::kFullEvery);
        if(!rebuild) {
            const bool refreshed=index.Refresh(w.view);
            rebuild=changed && (big[i] || map[i]);
            Check(refreshed==!rebuild,"refresh identity",step);
        }
        if(rebuild) {
            index.Clear();
            fullAt=step;
        }
        Check(index.Scanned()==(rebuild ? 0u : oldCount),"scan start",step);
        w.Scan(index);
        Check(index.Scanned()==w.view.count,"scan end",step);
        hulls.bigHulls.clear();
        maps.bigHulls.clear();
        for(unsigned j=0;j<w.view.count;++j) {
            const Body& current=bodies[j];
            if(rebuild || j>=oldCount) {
                big[j]=current.Big();
                map[j]=current.Map();
            }
            if(big[j])hulls.bigHulls.push_back(Original(current.Padded(),current.owner));
            if(map[j])maps.bigHulls.push_back(Original(current.Padded(),nullptr));
        }
        Check(index.bigHulls.Size()==hulls.bigHulls.size() && index.movingMaps.Size()==maps.bigHulls.size(),"membership",step);
        for(int ray=0;ray<20;++ray) {
            float a[3]={coord(rng),coord(rng),coord(rng)},b[3]={coord(rng),coord(rng),coord(rng)};
            // Aim some rays at the body that moved, including the padding and static bodies.
            if(ray<5)for(int axis=0;axis<3;++axis)a[axis]=body.box.lo[axis]-0.75f;
            const void* self=owners[rng()%4];
            const void* target=owners[rng()%4];
            Check(index.bigHulls.Any(a,b,self,target)==hulls.AnyHullHit(a,b,self,target),"indexed hull",step);
            Check(index.movingMaps.Any(a,b)==maps.AnyHullHit(a,b,nullptr,nullptr),"indexed map",step);
        }
    }
    Check(w.view.count==capacity,"all append slots used");
    --w.view.count;
    Check(!index.Refresh(w.view),"shrinking table");
}

void ReusedSlot() {
    World w;
    crew::hullbox::Index index;
    Body body;
    body.added=false;
    body.owner=&other;
    body.box=unit;
    w.view.count=1;
    w.Write(0,body);
    w.Scan(index);
    body.added=true;
    ++body.id;
    w.Write(0,body);
    const float p[3]{};
    for(unsigned step=1;step<=8;++step) {
        if(step>=crew::hullbox::kFullEvery || !index.Refresh(w.view))index.Clear();
        w.Scan(index);
        Check(index.bigHulls.Any(p,p)==(step==8) && index.movingMaps.Any(p,p)==(step==8),"slot reuse",step);
    }
    body.box={{3,2,1},{1,2,3}};
    body.owner=&first;
    body.filter=0x8000;
    w.Write(0,body);
    index.Clear();
    w.Scan(index);
    const float outside[3]={900,900,900};
    Check(index.bigHulls.Any(outside,outside) && index.movingMaps.Any(outside,outside),"invalid bounds");
    body.box=unit;
    w.Write(0,body);
    Check(index.Refresh(w.view) && !index.bigHulls.Any(outside,outside) && !index.movingMaps.Any(outside,outside),
          "valid bounds restored");
}

void Threshold() {
    for(int axis=0;axis<3;++axis) {
        float a[3]{},b[3]{};
        b[axis]=2e-6f;
        Box box=unit;
        box.lo[axis]=1e-6f;
        Boxes boxes;
        boxes.Add(box,nullptr);
        Check(Reference::SegmentHitsBox(a,b,Original(box,nullptr)),"scalar 2e-6",axis);
        Check(boxes.Any(a,b),"SIMD 2e-6",axis);
        b[axis]=1e-6f;
        Check(boxes.Any(a,b),"exact threshold",axis);
        b[axis]=5e-7f;
        box.lo[axis]=2e-7f;
        boxes.Clear();
        boxes.Add(box,nullptr);
        Check(!boxes.Any(a,b),"flat starts outside",axis);
    }
}

void OwnersAndPadding() {
    const float a[3]={-2,0,0},b[3]={2,0,0};
    Boxes boxes;
    boxes.Reserve(9);
    for(int i=0;i<9;++i)boxes.Add(unit,&other);
    for(int n=0;n<=9;++n) {
        boxes.Clear();
        for(int i=0;i<n;++i)boxes.Add(miss,nullptr);
        Check(boxes.Size()==static_cast<std::size_t>(n) && !boxes.Any(a,b),"clear and padding",n);
        boxes.Add(unit,&first);
        Check(!boxes.Any(a,b,&first,&second),"only hit is skip1",n);
        Check(!boxes.Any(a,b,nullptr,&first),"only hit is skip2",n);
        Check(boxes.Any(a,b,nullptr,nullptr),"empty skips",n);
        boxes.Add(unit,&second);
        Check(!boxes.Any(a,b,&first,&second),"both hits excluded",n);
        boxes.Add(unit,&other);
        Check(boxes.Any(a,b,&first,&second),"another owner",n);
    }
    boxes.Clear();
    boxes.Add(unit,nullptr);
    Check(boxes.Any(a,b,&first,nullptr) && boxes.Any(a,b,nullptr,nullptr),"null owner");
}

void NonFinite() {
    constexpr float nan=std::numeric_limits<float>::quiet_NaN();
    constexpr float inf=std::numeric_limits<float>::infinity();
    constexpr float high=std::numeric_limits<float>::max();
    for(int axis=0;axis<3;++axis) {
        for(float value:{nan,inf,-inf,high}) {
            float a[3]{},b[3]{};
            a[axis]=value;
            b[axis]=value==high ? -high : 0.0f;
            Check(!crew::hullbox::Ray4(a,b).finite,"nonfinite difference",axis);
            Boxes boxes;
            Reference ref;
            for(const Box& box:{miss,unit,invalid}) {
                const void* owner=boxes.Size()==1 ? &first : nullptr;
                boxes.Add(box,owner);
                ref.bigHulls.push_back(Original(box,owner));
                for(const void* skip:{&first,&other}) {
                    Check(boxes.Any(a,b,skip,nullptr)==ref.AnyHullHit(a,b,skip,nullptr),"nonfinite start",axis);
                    Check(boxes.Any(b,a,skip,nullptr)==ref.AnyHullHit(b,a,skip,nullptr),"nonfinite end",axis);
                }
            }
        }
        const float a[3]={-2,-2,-2},b[3]={2,2,2};
        Box box=unit;
        box.lo[axis]=nan;
        Boxes boxes;
        boxes.Add(box,nullptr);
        Check(boxes.Any(a,b)==Reference::SegmentHitsBox(a,b,Original(box,nullptr)),"NaN bound",axis);
    }
}

void Random() {
    std::mt19937 rng(0x123109u);
    std::uniform_real_distribution<float> coord(-20000.f,20000.f),span(0.001f,4000.f);
    std::uniform_real_distribution<float> dir(-1.f,1.f),radius(0.01f,200.f);
    const void* owners[]={nullptr,&first,&second,&other};
    const float tiny[]={0.f,5e-7f,2e-6f};
    Boxes boxes,single;
    Reference ref;
    int comparisons=0;
    for(int group=0;group<2000;++group) {
        for(int n:{0,1,3,4,5,300}) {
            boxes.Clear();
            boxes.Reserve(n);
            ref.bigHulls.clear();
            for(int i=0;i<n;++i) {
                Box box{};
                for(int k=0;k<3;++k) {
                    const float center=coord(rng),r=radius(rng);
                    box.lo[k]=center-r;
                    box.hi[k]=center+r;
                }
                if(i==n-1 && group%11==0)box=invalid;
                const void* owner=owners[rng()%4];
                boxes.Add(box,owner);
                ref.bigHulls.push_back(Original(box,owner));
            }
            for(int trial=0;trial<6;++trial) {
                float a[3]={coord(rng),coord(rng),coord(rng)},b[3]{};
                const int axis=group%3;
                const int mainAxis=(axis+1)%3;
                float delta[3]={dir(rng),dir(rng),dir(rng)};
                delta[mainAxis]=delta[mainAxis]<0 ? -1.f : 1.f;
                if(trial<2) {
                    // A large coordinate would round both small differences to zero.
                    a[axis]=0.f;
                    delta[axis]=0.f;
                }
                if(n && trial>=4) {
                    const HullBox& target=ref.bigHulls[rng()%n];
                    if(target.hi[0]!=1e30f) {
                        for(int k=0;k<3;++k) {
                            const float mid=(target.lo[k]+target.hi[k])*0.5f;
                            a[k]=trial==4 ? mid : mid+dir(rng)*300.f;
                        }
                        if(trial==4)a[axis]=group%2 ? target.lo[axis] : target.hi[axis];
                    }
                }
                const float length=span(rng);
                const float scale=length/std::sqrt(delta[0]*delta[0]+delta[1]*delta[1]+delta[2]*delta[2]);
                for(int k=0;k<3;++k)b[k]=a[k]+delta[k]*scale;
                if(trial<2)b[axis]=tiny[(group/3+trial)%3];
                const void* skip1=owners[rng()%4];
                const void* skip2=owners[rng()%4];
                Check(boxes.Any(a,b,skip1,skip2)==ref.AnyHullHit(a,b,skip1,skip2),"owners",group);
                Check(boxes.Any(a,b)==ref.AnyHullHit(a,b,nullptr,nullptr),"all boxes",group);
                // A hit in an earlier lane must not hide a disagreement on a later box.
                for(const HullBox& hb:ref.bigHulls) {
                    single.Clear();
                    single.Add({{hb.lo[0],hb.lo[1],hb.lo[2]},{hb.hi[0],hb.hi[1],hb.hi[2]}},hb.owner);
                    Check(single.Any(a,b)==Reference::SegmentHitsBox(a,b,hb),"single box",group);
                    ++comparisons;
                }
            }
        }
    }
    Check(comparisons>=2000000,"individual comparisons",comparisons);
    std::printf("%d individual random box comparisons\n",comparisons);
}
}  // namespace

int main() {
    ScanTurns();
    ReplaceBoxes();
    RandomIndex();
    ReusedSlot();
    Threshold();
    OwnersAndPadding();
    NonFinite();
    Random();
    std::printf("hull_boxes: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
