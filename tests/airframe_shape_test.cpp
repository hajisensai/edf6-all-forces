#include "airframe_shape_logic.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>

namespace {
using namespace crew::airframe;
unsigned tests=0;
void Check(bool ok,const char* label) {
    ++tests;
    if(!ok){std::printf("FAIL %s\n",label);std::exit(1);}
}

std::vector<Box> Row(int n,float width) {
    std::vector<Box> cells;
    for(int i=0;i<n;++i) {
        const float x=(width-.5f)*float(i)/float(n-1);
        cells.push_back({{x,0,0},{x+.5f,1.f,1.f}});
    }
    return cells;
}

bool Contains(const Box& envelope,const Box& box) {
    for(unsigned i=0;i<3;++i)
        if(envelope.low[i]>box.low[i]+1e-4f || envelope.high[i]<box.high[i]-1e-4f)return false;
    return true;
}

Box Span(const std::vector<Box>& cells) {
    Box b=cells.front();
    for(auto& cell:cells)for(unsigned i=0;i<3;++i) {
        b.low[i]=(std::min)(b.low[i],cell.low[i]);
        b.high[i]=(std::max)(b.high[i],cell.high[i]);
    }
    return b;
}

double Total(const std::vector<Box>& cells) {
    double sum=0;
    for(const auto& cell:cells)sum+=Volume(cell);
    return sum;
}

std::vector<Box> CheckCover(const std::vector<Box>& fine) {
    auto cover=Cover(fine);
    Check(!cover.empty() && cover.size()<=16,"one to sixteen regions");
    for(auto& cell:fine)Check(std::any_of(cover.begin(),cover.end(),
        [&](const Box& b){return Contains(b,cell);}),"cover keeps every cell whole");
    for(auto& box:cover)for(unsigned i=0;i<3;++i)
        Check(box.high[i]-box.low[i]>=.02f-1e-4f,"minimum thickness");
    Box b=Span(fine),out=Span(cover);
    for(unsigned i=0;i<3;++i)
        Check(std::abs(b.low[i]-out.low[i])<=.02f && std::abs(b.high[i]-out.high[i])<=.02f,"outer bounds preserved");
    return cover;
}

void Shuffle(std::vector<Box> cells,std::mt19937& rng) {
    const auto expected=CheckCover(cells);
    for(int i=0;i<8;++i) {
        std::shuffle(cells.begin(),cells.end(),rng);
        const auto next=Cover(cells);
        Check(expected.size()==next.size() &&
            !std::memcmp(expected.data(),next.data(),next.size()*sizeof(Box)),"order independent bounds");
    }
}
} // namespace

int main() {
    Check(Cover({}).empty() && Cover(Row(16,27)).empty(),"small shape retained");
    const auto reduced=Cover(Row(17,27));
    Check(!reduced.empty() && reduced.size()<=16,"seventeen cells must simplify");
    Check(Cover(Row(40,61)).empty(),"large wingspan retained");
    auto longBody=Row(40,61);
    for(auto& box:longBody){std::swap(box.low[0],box.low[2]);std::swap(box.high[0],box.high[2]);}
    Check(Cover(longBody).empty(),"large deck retained");
    CheckCover(Row(40,59));CheckCover(Row(40,60));
    auto broken=Row(40,59);
    broken[11].high[1]=std::numeric_limits<float>::quiet_NaN();
    Check(Cover(broken).empty(),"NaN rejected");
    broken[11].high[1]=std::numeric_limits<float>::infinity();
    Check(Cover(broken).empty(),"infinity rejected");
    broken[11].high[1]=-1.f;
    Check(Cover(broken).empty(),"inverted cell rejected");
    auto thin=Row(20,20);
    for(auto& box:thin)box.high[1]=box.low[1];
    CheckCover(thin);

    std::mt19937 rng(20261231);
    std::uniform_real_distribution<float> pos(-1.f,1.f),width(.1f,.5f);
    std::vector<Box> cells;
    for(int i=0;i<500;++i) {
        const Point mid{pos(rng)*15.f,pos(rng)*2.5f,pos(rng)*20.f};
        Box box{};
        for(unsigned j=0;j<3;++j) {
            const float h=.5f*width(rng);
            box.low[j]=mid[j]-h;box.high[j]=mid[j]+h;
        }
        cells.push_back(box);
    }
    Shuffle(cells,rng);
    cells.clear();
    for(int i=0;i<100;++i) {
        float a=float(i)*.2f-10.f,b=float(i+1)*.2f-10.f;
        cells.push_back({{-.5f,-.5f,a},{.5f,.5f,b}});
        cells.push_back({{a,-.15f,-1.f},{b,.15f,1.f}});
    }
    const auto plane=CheckCover(cells);
    Check(plane.size()>=2 && Total(plane)<=Total(cells)*1.05,"no filled corners between fuselage and wings");
    Shuffle(cells,rng);
    cells.clear();
    for(int i=0;i<120;++i) {
        const float x=float(i%3)*.25f,y=float((i/3)%2),a=float(i+1)/16.f,b=8.f-a;
        cells.push_back({{x-a,y-.125f,-b},{x+a,y+.125f,b}});
    }
    Shuffle(cells,rng);
    // Identical centroids on every axis, but the cover can still
    // separate a stack of wing cells from the fuselage.
    for(auto& box:cells) {
        const auto i=&box-cells.data();
        const float x=i%2 ? 14.f : 1.f,z=i%2 ? 1.f : 14.f;
        box={{-x,-.5f,-z},{x,.5f,z}};
    }
    Check(Cover(cells).size()==2,"separate axes despite identical centroids");
    Shuffle(cells,rng);
    const Identity key{cells.data(),120,Span(cells)};
    auto changed=key;
    Check(key.Same(changed),"cache identity agrees");
    ++changed.children;Check(!key.Same(changed),"address reuse different count");
    changed=key;changed.bounds.low[1]-=1.f;
    Check(!key.Same(changed) && !WithinBounds(key.bounds,changed.bounds),"address reuse different bounds");
    changed=key;changed.shape=&key;
    Check(!key.Same(changed),"two distinct shapes with equal bounds");
    std::printf("flight geometry: %u checks passed\n",tests);
}
