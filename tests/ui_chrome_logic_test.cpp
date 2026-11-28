// src/ui_chrome_logic.h: the top / bottom bars' geometry and the stock frame's hiding rule.
#include "../src/ui_chrome_logic.h"

#include <cmath>
#include <cstdio>

namespace {
int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
bool Near(float a,float b) { return std::fabs(a-b)<0.01f; }
}  // namespace

namespace uc=crew::uichrome;

void FrameCoverRule() {
    // Nothing painted: the frame draws.
    uc::FrameCover c;
    Check(!uc::DrawHidden(c),"unmarked: drawn");
    Check(!uc::DrawHidden(c),"unmarked again: drawn");
    // The frame drawn after the plugin screen in each frame: hidden that same frame, drawn the frame after it stops.
    uc::FrameCover after;
    uc::Cover(after);
    Check(uc::DrawHidden(after),"after: hidden the frame painted");
    uc::Cover(after);
    uc::Cover(after);   // two plugin paints in one frame (整备 over the select, then the map): one mark
    Check(uc::DrawHidden(after),"after: still hidden");
    Check(!uc::DrawHidden(after),"after: the plugin stopped: drawn at once");
    // The frame drawn before the plugin screen: hidden from the next frame on, one frame late at both ends.
    uc::FrameCover before;
    Check(!uc::DrawHidden(before),"before: first frame drawn (nothing marked yet)");
    uc::Cover(before);
    Check(uc::DrawHidden(before),"before: hidden the next frame");
    uc::Cover(before);
    Check(uc::DrawHidden(before),"before: the plugin's last frame: hidden");
    Check(!uc::DrawHidden(before),"before: no paint since: drawn");
    Check(!uc::DrawHidden(before),"before: stays drawn");
    // A stale mark (the frame not drawn while marked, e.g. not created yet) hides at most one draw.
    uc::FrameCover stale;
    uc::Cover(stale);
    Check(uc::DrawHidden(stale),"stale: the draw it was meant for");
    Check(!uc::DrawHidden(stale),"stale: nothing after");
}

void TopBar() {
    const uc::TopMetrics hub=uc::Top(uc::TopKind::hub),map=uc::Top(uc::TopKind::map);
    Check(Near(hub.height,96.f) && Near(map.height,80.f),"bar heights 96 / 80 (Main / Map boards)");
    Check(hub.stacked && !map.stacked,"hub: subtitle under, map: after");
    // hub: title 48 tall, subtitle 20: the pair centred in 96.
    uc::TopPlaced p=uc::LayOutTop(uc::TopKind::hub,200.f,48.f,300.f,20.f,30.f);
    Check(Near(p.titleX,48.f) && Near(p.titleY,14.f) && Near(p.subX,48.f) && Near(p.subY,62.f),"hub: stacked left");
    Check(Near(p.rightX,1872.f) && Near(p.rightY,33.f),"hub: right text right-aligned, centred");
    Check(Near(p.rightMaxW,1920.f-96.f-300.f-32.f),"hub: the right text's room past the wider left line");
    // map: subtitle 20 after the title.
    p=uc::LayOutTop(uc::TopKind::map,120.f,44.f,180.f,24.f,0.f);
    Check(Near(p.titleY,18.f) && Near(p.subX,48.f+120.f+20.f) && Near(p.subY,28.f),"map: inline title / subtitle");
    // map without a subtitle: no gap reserved.
    p=uc::LayOutTop(uc::TopKind::map,120.f,44.f,0.f,0.f,0.f);
    Check(Near(p.rightMaxW,1920.f-96.f-120.f-32.f),"map: no subtitle, no gap");
}

void BottomBar() {
    Check(Near(uc::kFootTop,1016.f) && Near(uc::kFootCentre,1049.f),"footer 64 tall at the bottom, content centred under its edge");
    Check(Near(uc::PadWidth(10.f),34.f) && Near(uc::PadWidth(30.f),46.f),"pad button: round at 34, a pill when wider");
    // The Main board's footer: A Enter 更改 / Y F 方案 / ≡ Space 选关出击 ... B Esc 返回 (right).
    const uc::Key keys[]={{{L"A",nullptr},{L"Enter",nullptr},L"更改",false},
                          {{L"Y",nullptr},{L"F",nullptr},L"方案",false},
                          {{L"B",nullptr},{L"Esc",nullptr},L"返回",true},
                          {{L"≡",nullptr},{L"Space",nullptr},L"选关出击",false}};
    const uc::Measured m[]={{{12.f,0.f},{44.f,0.f},40.f},{{12.f,0.f},{10.f,0.f},40.f},{{12.f,0.f},{30.f,0.f},40.f},
                            {{12.f,0.f},{50.f,0.f},80.f}};
    uc::Placed out[4];
    Check(uc::LayOutBottom(keys,m,4,out)==4,"all four shown");
    // first: pad 34, gap 10, kbd 44+16=60, gap 10, label 40 = 154
    Check(Near(out[0].pad[0].x0,48.f) && Near(out[0].pad[0].x1,82.f),"A at the left padding, round");
    Check(Near(out[0].kbd[0].x0,92.f) && Near(out[0].kbd[0].x1,152.f),"Enter after it");
    Check(Near(out[0].labelX,162.f) && Near(out[0].whole.x1,202.f),"label after");
    Check(Near(out[1].whole.x0,202.f+36.f),"second key after the item gap");
    Check(Near(out[1].kbd[0].x1-out[1].kbd[0].x0,34.f),"F's frame no narrower than tall");
    // the right group ends at the right padding; the left group keeps its order past it (index 3 after index 1)
    Check(Near(out[2].whole.x1,1872.f),"返回 ends at the right padding");
    Check(out[3].whole.x0>out[1].whole.x1,"left order kept around the right key");
    Check(out[3].whole.x1+36.f<=out[2].whole.x0,"groups apart");
    // Too many to fit: the left group's last go first, the right group stays.
    uc::Key many[uc::kMostKeys];
    uc::Measured wide[uc::kMostKeys];
    for(int i=0;i<uc::kMostKeys;++i){many[i]=uc::Key{{L"X",nullptr},{nullptr,nullptr},L"label",i==0};wide[i].pad[0]=10.f;wide[i].label=300.f;}
    uc::Placed placed[uc::kMostKeys];
    const int shown=uc::LayOutBottom(many,wide,uc::kMostKeys,placed);
    // each item 34+10+300 = 344; room 1824: n items need 344n + 36(n-1) <= 1824 -> n <= 4
    Check(shown==4,"four of eight fit");
    Check(placed[0].shown,"the right key kept");
    Check(placed[1].shown && placed[2].shown && placed[3].shown && !placed[4].shown && !placed[7].shown,"left keys cut from the end");
    for(int i=0;i<uc::kMostKeys;++i)
        if(placed[i].shown)Check(placed[i].whole.x0>=48.f-0.01f && placed[i].whole.x1<=1872.f+0.01f,"inside the padding");
    // Absent pieces: empty strings take no room.
    const uc::Key bare[]={{{L"",nullptr},{nullptr,nullptr},L"only",false}};
    const uc::Measured bm[]={{{99.f,0.f},{0.f,0.f},50.f}};
    uc::Placed bp[1];
    uc::LayOutBottom(bare,bm,1,bp);
    Check(Near(bp[0].labelX,48.f) && Near(bp[0].whole.x1,98.f),"empty pad text: no button");
    // No keys: nothing placed.
    Check(uc::LayOutBottom(keys,m,0,out)==0,"none");
}

int main() {
    FrameCoverRule();
    TopBar();
    BottomBar();
    if(failures){std::printf("%d failure(s)\n",failures);return 1;}
    std::printf("ui_chrome_logic: ok\n");
    return 0;
}
