// The 整备 pages' grid and shared controls (src/armory_ui.h) and how the design space lies in a screen (src/ui_fit.h).
#include "../src/armory_ui.h"
#include "../src/ui_fit.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
bool Near(float a,float b,float e=0.02f) { return std::fabs(a-b)<=e; }
namespace fit=crew::uifit;
namespace ar=crew::armory;
namespace ui=crew::armory::ui;

void Fit() {
    const float sizes[][2]={{960,540},{1280,1024},{1920,1080},{1920,1200},{2560,1080},{2560,1440},{3440,1440},{5120,1440},{5760,3240}};
    for(const auto& z:sizes){
        const float w=z[0],h=z[1],aspect=w/h;
        const fit::Map m=fit::Fit(w,h),t=fit::Stretch(w,h);
        Check(m.sx==m.sy && m.sx>0,"round pictures: one scale for both axes");
        Check(m.ox>=0 && m.oy>=0 && (Near(m.ox,0) || Near(m.oy,0)),"the largest that fits, touching one pair of edges");
        Check(Near(m.ox*2+fit::kW*m.sx,w,0.5f) && Near(m.oy*2+fit::kH*m.sy,h,0.5f),"centred");
        Check((fit::kBleed*m.sx>=m.ox) && (fit::kBleed*m.sy>=m.oy),"what is left at the sides is covered by the bleed");
        for(const float x:{0.f,632.f,1920.f})for(const float y:{0.f,152.f,1080.f}){
            const fit::Pt p=fit::ToStretched(x,y,aspect),q=fit::FromStretched(p.x,p.y,aspect);
            Check(Near(q.x,x) && Near(q.y,y),"there and back");
            Check(Near(t.ox+p.x*t.sx,m.ox+x*m.sx,0.5f) && Near(t.oy+p.y*t.sy,m.oy+y*m.sy,0.5f),
                  "the pointer, the 3D view and the painter agree on the pixel");
        }
    }
    const fit::Pt p=fit::ToStretched(5,6,0.f);
    Check(p.x==5 && p.y==6,"no viewport: as it is");
}

void Grid() {
    Check(ui::kList.x0==ui::kX0 && ui::kDetail.x1==ui::kX1,"the columns end on the margins");
    Check(ui::kStage.x0-ui::kList.x1==ui::kGap && ui::kDetail.x0-ui::kStage.x1==ui::kGap,"one gap between columns");
    Check(ui::kStage.W()>ui::kList.W() && ui::kStage.W()>ui::kDetail.W(),"the 3D view is the largest column");
    Check(ui::kBar.y1<=ui::kSubY0 && ui::kSubY1<=ui::kY0 && ui::kY1<=ui::kStatus.y0 && ui::kStatus.y1<=crew::uichrome::kFootTop,
          "bar, tabs, page, status, keys: one under the other");
}

void Rows() {
    for(int n=0;n<40;++n)for(int vis=1;vis<20;++vis)for(int at=0;at<n;++at)for(const int first:{0,5,39}){
        const int f=ui::Scrolled(first,at,vis,n);
        Check(f>=0 && at>=f && at<f+vis && (n<=vis ? f==0 : f<=n-vis),"the row at the cursor is shown, no empty tail");
    }
    static ar::Layer b;
    b=ar::Layer{};
    ui::ScrollBar(b,ar::skin::Rect{0,0,6,100},0,10,10);
    Check(b.quads.n==0,"all shown: no bar");
    ui::Pair(b,ar::skin::Rect{0,0,400,44},L"label",L"value");
    Check(b.nt==2 && b.texts[0].yieldTo==1,"a label gives way to its value: never over it");
    const ar::skin::Rect r{100,0,580,44};
    const ar::skin::Rect prev=ui::StepAt(r,false),next=ui::StepAt(r,true);
    Check(prev.x0>r.x0 && prev.x1<next.x0 && next.x1==r.x1,"the stepper's arrows on either side of its value");
    for(int i=0;i<4;++i)Check(Near(ui::SegmentAt(r,i,5).x1,ui::SegmentAt(r,i+1,5).x0),"segments side by side");
}
}  // namespace

int main() {
    Fit();
    Grid();
    Rows();
    std::printf("armory_ui_test: %d checks passed\n",checks);
    return 0;
}
