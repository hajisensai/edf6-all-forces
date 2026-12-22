// 整备界面逐控件遍历：真的外壳和页面（armory_nav.h + 各页 *_view_logic.h），游戏侧是假数据（armory_fixture.h）。
#include "armory_fixture.h"
#include "armory_view_check.h"
#include <cstring>

namespace {
using namespace armoryfix;
namespace ck=armorycheck;
int failures=0,checks=0;
std::map<std::string,int> tally;
void Bad(const char* kind,const std::string& what) {
    ++failures;
    if(tally[kind]++<12)std::printf("FAIL [%s] %s\n",kind,what.c_str());
}
Page page;
struct Scene { const char* name; void (*set)(); };
const Scene kScenes[]={
    {"weapons",[]{page.Room(false);page.Go(nav::kWeapons);}},
    {"look",[]{page.Room(false);page.Go(nav::kLook);}},
    {"squads",[]{page.Room(false);page.Go(nav::kSquads);}},
    {"vehicles",[]{page.Room(false);page.Go(nav::kVehicles);}},
    {"room-offline",[]{page.Room(false);page.Go(nav::kRoom);}},
    {"room",[]{page.Room(true);page.Go(nav::kRoom);}},
    {"presets",[]{page.Room(false);page.Go(nav::kWeapons);page.Tap(ar::kPresetMenu);}},
    {"system",[]{page.Room(false);page.Go(nav::kWeapons);page.Tap(ar::kCancel);}},
};
// 会变的一切：页、弹窗、存着的改动、画出来的字。
std::string Signature() {
    nav::Build(page.h,page.hub,page.ps,page.w,page.hw,&page.status,&page.view);
    std::string s=std::to_string(page.h.drawer)+"/"+std::to_string(static_cast<int>(page.h.screen.popup));
    for(const ar::Layer& l:page.view.layer)for(int i=0;i<l.nt;++i){s+='|';s+=ck::Utf8(l.texts[i].s);}
    for(const auto& c:page.weapons.on)for(const int r:c)s+=","+std::to_string(r);
    return s;
}
bool Acts(const nav::HubEffects& e) {
    rw::Action a;
    return e.sortie || e.ready || e.classChanged || e.nextPlayer || e.roomCopy || e.roomPaste || e.system>=0 || e.fx.close ||
           e.fx.op!=ar::Op::none || page.roomView.TakeAction(&a);
}
nav::HubEffects Frame(const ar::Input& in) { return nav::Step(page.h,page.hub,page.ps,page.w,page.hw,in); }

void Readable(int lang) {
    for(const Scene& s:kScenes){
        s.set();
        Signature();
        std::vector<std::string> bad;
        const ck::Rgb base=ck::Of(0xFF000000u|crew::uiskin::ScreenBase(crew::uiskin::Current().bg));
        ck::Rules k;
        k.off=0xFF6C675Au;
        const int layer=page.h.screen.popup==ar::Popup::none ? 0 : 1;
        ck::Check(page.view.layer[layer],base,k,&bad);
        checks+=page.view.layer[layer].nt;
        for(const std::string& b:bad)Bad(b.substr(0,b.find_first_of(" :")).c_str(),std::string(s.name)+" lang"+std::to_string(lang)+": "+b);
    }
}
// 按下、移开、松开：什么都不发生。
void PressIsNotClick() {
    for(const Scene& s:kScenes)
        for(float y=20;y<1000;y+=20)for(float x=40;x<1900;x+=40){
            s.set();
            ar::Input in;in.pointer=true;in.x=x;in.y=y;
            Frame(in);
            const std::string was=Signature();
            in.held[ar::kMouseLeft]=true;
            bool acted=Acts(Frame(in));
            const std::string held=Signature();
            in.x=3;in.y=3;acted=Acts(Frame(in)) || acted;
            in.held[ar::kMouseLeft]=false;acted=Acts(Frame(in)) || acted;
            ++checks;
            if(acted || held!=was)Bad("press",std::string(s.name)+": the press at "+std::to_string(static_cast<int>(x))+","+std::to_string(static_cast<int>(y))+" already acts");
        }
}
// 没点进搜索框就打字：不搜。
void TypingNeedsTheBox() {
    page.Room(false);page.Go(nav::kWeapons);
    for(const wchar_t* t:{L"雷",L"x",L"0",L"/"}){
        page.Go(nav::kWeapons);
        page.Type(t);
        ++checks;
        if(page.weaponView.Typing() || !page.page.Search().empty())Bad("typing","\""+ck::Utf8(t)+"\" typed outside the box starts a search");
        page.page.ClearSearch();
    }
}
}  // namespace

int main() {
    page.Setup();
    for(int l=0;l<4;++l){i18n::Use(l);page.Words();page.Room(false);Readable(l);}
    i18n::Use(i18n::kSource);page.Words();
    PressIsNotClick();
    TypingNeedsTheBox();
    std::printf("armory_walk_test: %d checks, %d failures\n",checks,failures);
    for(const auto& t:tally)std::printf("  %-12s %d\n",t.first.c_str(),t.second);
    return failures ? 1 : 0;
}
