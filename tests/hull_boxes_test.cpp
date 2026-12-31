#include "../src/hull_boxes.h"
#include "../src/jet_scan.h"

#include <cstdio>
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

void ScanTurns() {
    using namespace crew::jetscan;
    for(bool tracked:{false,true}) {
        int close=0,reach[2]{},envelope[4]{};
        unsigned sweep=0;
        for(int i=0;i<(tracked ? 6 : 12);++i) {
            const Turn t=TurnAt(sweep,tracked,true);
            Check(t.close==(tracked || i%2==0),"close cadence",i);
            Check(t.close+(t.reach>=0)+(t.envelope>=0)==(tracked ? 2 : 1),"segments per turn",i);
            Check(t.reach>=-1 && t.reach<2 && t.envelope>=-1 && t.envelope<4,"slot range",i);
            if(t.close)++close;
            if(t.reach>=0 && t.reach<2)++reach[t.reach];
            if(t.envelope>=0 && t.envelope<4)++envelope[t.envelope];
            sweep=Next(sweep,true);
        }
        Check(close==6,"six close scans");
        for(int n:reach)Check(n==1,"reach once");
        for(int n:envelope)Check(n==1,"envelope once");
        for(int i=0;i<256;++i) {
            const Turn t=TurnAt(i,tracked,false);
            Check(t.close && t.reach==i%2 && t.envelope==i%4,"old cadence",i);
            Check(Next(i,false)==(i+1)%256 && Next(i,true)==(i+1)%12,"sweep wrap",i);
        }
    }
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
    Threshold();
    OwnersAndPadding();
    NonFinite();
    Random();
    std::printf("hull_boxes: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
