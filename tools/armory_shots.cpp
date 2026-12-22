// 整备画面离线截图：真的绘制链（nav::Build → armory_draw.cpp → uigpu::Renderer / uitext::Labels / 原版界面贴图），跑在
// D3D11 WARP 上，游戏侧全是假数据，不开游戏。每页一张 BMP。3D 预览是洞：这里在洞里垫一块渐变和人形剪影代替。
//   armory_shots <uiskin.bin 所在目录> <输出目录> [宽 高 [页名...]]
// 环境变量 EDF6_SHOT_FONTS：放着游戏字体（Root.cpk 的 UI/*.TTF 解出来）的目录，不设就用系统替代字体。
// 例：armory_shots "D:/.../Mods-AllForces/Plugins" tmp/ui-1222/after 1920 1080
#include "../src/armory_draw.h"
#include "../src/armory_nav.h"
#include "../src/config.h"
#include "../src/hardpoint_view_logic.h"
#include "../src/look_view_logic.h"
#include "../src/room_workspace_logic.h"
#include "../src/squad_view_logic.h"
#include "../src/ui_chrome.h"
#include "../src/weapon_view_logic.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
using hudtext::Tx;
namespace {
wchar_t iniPath[MAX_PATH]{};
}
namespace crew {
// 运行时那几样的替身（ui_skin.cpp / ui_chrome.cpp 只用到这些）。
unsigned char* image=nullptr;
void Log(const char* f,...) noexcept { va_list a;va_start(a,f);std::vprintf(f,a);va_end(a);std::printf("\n"); }
const wchar_t* ConfigPath() noexcept { return iniPath; }

}

namespace {
namespace ar=crew::armory;
namespace nav=crew::armory::nav;
namespace rm=crew::roommenu;
namespace sp=crew::supportpages;
namespace rw=crew::armory::roomws;
namespace rv=crew::armory::roomview;
namespace pm=crew::pvp_match;
namespace wlist=crew::wlist;
namespace wpage=crew::armory::wpage;
namespace look=crew::armory::look;
[[noreturn]] void Die(const char* what) { std::printf("FAIL %s\n",what);std::exit(1); }

// --- 假的游戏侧 ---
std::map<std::wstring,int> rowOf;
int Row(const wchar_t* id) { const auto it=rowOf.emplace(id,static_cast<int>(rowOf.size())).first;return it->second; }
class Weapons final : public wpage::Game {
public:
    const wlist::Catalog* catalog=nullptr;
    std::array<std::array<int,wlist::kSlotsMost>,wpage::kClasses> on{};
    bool Ready() const noexcept override { return true; }
    int CurrentClass() const noexcept override { return cls; }
    int Classes() const noexcept override { return 6; }
    int cls=0;
    bool Read(int c,wlist::Loadout* out) noexcept override {
        out->owned=[](int row){ return row%5!=3; };
        out->badge=[](int row){ return row%11==0 ? wlist::Badge::fresh : wlist::Badge::none; };
        out->levelCap=-1;
        out->equipped=on[static_cast<std::size_t>(c)];
        return true;
    }
    wlist::Verdict Equip(int c,int s,int row) noexcept override { on[static_cast<std::size_t>(c)][static_cast<std::size_t>(s)]=row;return wlist::Verdict::ok; }
    void Preview(int,int,int) noexcept override {}
    bool UseClass(int c) noexcept override { cls=c;return true; }
    void SaveFavourites(const std::set<std::wstring>&) noexcept override {}
    bool ReadSpec(int row,wlist::WeaponSpec* out) noexcept override {
        struct L { const wchar_t* label;const wchar_t* fmt;float v;int curve; };
        const float k=1.f+static_cast<float>(row%7)*0.13f;
        const L ls[]={{L"弹仓容量",L"$0",120*k,0},{L"连射速度",L"$0 发/秒",12*k,0},{L"伤害",L"$0",38.5f*k,0},
                      {L"射程",L"$0 米",150*k,0},{L"装填时间",L"$0 秒",2.4f*k,1},{L"命中精度",L"$0",0.7f,-1}};
        for(const L& l:ls){
            wlist::SpecLine ln;ln.label=l.label;ln.format=l.fmt;ln.nodes=3;
            wlist::SpecParam p;p.value=l.v;p.curve=l.curve;ln.params.push_back(p);out->push_back(ln);
        }
        return true;
    }
};
struct Look final : look::Game {
    look::Palette pal{};
    Look() {
        static const float base[12][3]={{.86f,.85f,.8f},{.55f,.55f,.52f},{.2f,.21f,.23f},{.7f,.15f,.12f},{.85f,.45f,.1f},{.85f,.75f,.2f},
                                        {.3f,.5f,.22f},{.15f,.4f,.35f},{.15f,.35f,.65f},{.2f,.2f,.5f},{.45f,.25f,.5f},{.75f,.5f,.55f}};
        for(int ch=0;ch<look::kChannels;++ch){
            pal.selected[ch]=ch;
            for(int i=0;i<look::kSwatches;++i)for(int c=0;c<4;++c)pal.rgba[ch][i][c]=c==3 ? 1.f : base[i%12][c];
        }
    }
    int Accessory() const noexcept override { return 0; }
    bool Listening() const noexcept override { return true; }
    void Equip(int) noexcept override {}
    void Listen(bool) noexcept override {}
    bool Ready() const noexcept override { return true; }
    int CurrentClass() const noexcept override { return 0; }
    int Classes() const noexcept override { return 6; }
    int Outfit() const noexcept override { return 1; }
    int WornOutfit() const noexcept override { return 1; }
    bool Unlocked() const noexcept override { return true; }
    bool Edf41Offered(int c) const noexcept override { return c<4; }
    bool Edf41Chosen() const noexcept override { return false; }
    bool PickOutfit(const look::Option&) noexcept override { return true; }
    bool ReadColours(int,int,look::Palette* o) noexcept override { *o=pal;return true; }
    bool PickColour(int,int,int,int) noexcept override { return true; }
};
class Classes final : public nav::Classes {
public:
    Weapons* g=nullptr;
    int Count() const noexcept override { return 6; }
    int Current() const noexcept override { return g->cls; }
    const wchar_t* Name(int c) const noexcept override {
        static const wchar_t* n[]={L"游骑兵",L"飞翼潜兵",L"空袭突击兵",L"枪击兵",L"载具手",L"刻印剑士"};
        return n[c];
    }
    bool Use(int c) noexcept override { g->cls=c;return true; }
};
// 玩家 ini 里会有的几行（其余原版）。
std::size_t Ini(void*,const wchar_t* key,wchar_t* out,std::size_t cap) noexcept {
    static const struct { const wchar_t* k;const wchar_t* v; } kLines[]={
        {L"SupportVehicle_OWN_CRAWLER",L"GROUNDROBO01,CRAWLER,COMPACT_CANNON,COMPACT_CANNON,FK200,-,QSB45"}};
    out[0]=0;
    for(const auto& l:kLines)if(!_wcsicmp(l.k,key))wcscpy_s(out,cap,l.v);
    return std::wcslen(out);
}
bool Save(void*,const crew::roomui::SaveItem*,int,wchar_t*,std::size_t) noexcept { return true; }

struct Page {
    ar::View view;
    sp::Model model;
    rm::Menu menu;
    wlist::Catalog catalog;
    Weapons weapons;
    Look lookGame;
    Classes classes;
    wpage::Texts wt;
    wpage::WeaponsPage page;
    ar::wview::Words wvw;
    ar::wview::WeaponView weaponView;
    sp::SquadEdit squad;
    sp::VehicleEdit vehicle;
    sp::squadview::SquadView squadView;
    sp::hardpointview::HardpointView hardView;
    look::Texts lt;
    look::LookEdit lookEdit;
    ar::lookview::LookView lookView;
    rw::RoomWorkspaceView roomView;
    rw::Data room;
    rv::Panel panel;
    rv::Words roomWords;
    nav::Hub hub;
    nav::HubState h;
    nav::HubWords hw;
    ar::Presets ps;
    ar::Words w;
    ar::StatusLines status;

    void Words() {
        for(int c=0;c<6;++c){wt.cls[c]=classes.Name(c);lt.cls[c]=wt.cls[c];}
        wt.slotFormat=hudtext::Tr(Tx::armorySlot);wt.empty=hudtext::Tr(Tx::armoryEmpty);wt.notReady=hudtext::Tr(Tx::armoryNoPlayer);
        wt.noWeapons=hudtext::Tr(Tx::armoryWpNone);wt.all=hudtext::Tr(Tx::armoryWpAll);wt.search=hudtext::Tr(Tx::armoryWpSearch);
        wt.owned=hudtext::Tr(Tx::armoryWpOwned);wt.expand=hudtext::Tr(Tx::armoryWpExpand);wt.collapse=hudtext::Tr(Tx::armoryWpCollapse);
        wt.badgeNew=hudtext::Tr(Tx::armoryWpNew);wt.badgeUp=hudtext::Tr(Tx::armoryWpUp);wt.previewOther=hudtext::Tr(Tx::armoryWpPreviewOther);
        wt.verdict[static_cast<int>(wlist::Verdict::notOwned)]=hudtext::Tr(Tx::armoryWpNotOwned);
        wt.verdict[static_cast<int>(wlist::Verdict::capped)]=hudtext::Tr(Tx::armoryWpCapped);
        wt.verdict[static_cast<int>(wlist::Verdict::wrongSlot)]=hudtext::Tr(Tx::armoryWpWrongSlot);
        wt.verdict[static_cast<int>(wlist::Verdict::duplicate)]=hudtext::Tr(Tx::armoryWpDuplicate);
        wt.verdict[static_cast<int>(wlist::Verdict::absent)]=hudtext::Tr(Tx::armoryWpAbsent);
        wt.typingHint=hudtext::Tr(Tx::armoryWpHintTyping);wt.lang=static_cast<int>(hudtext::InUse());
        wvw.ownedOnly=hudtext::Tr(Tx::armoryWvOwnedOnly);
        wvw.favourites=hudtext::Tr(Tx::armoryWvFavourites);wvw.versus=hudtext::Tr(Tx::armoryWvVersus);wvw.equipTo=hudtext::Tr(Tx::armoryWvEquipTo);
        wvw.equipped=hudtext::Tr(Tx::armoryWvEquipped);wvw.noSpec=hudtext::Tr(Tx::armoryWvNoSpec);
        static constexpr Tx kWv[]={Tx::armoryWvHintAct,Tx::armoryWvHintFav,Tx::armoryWvHintCat,Tx::armoryWvHintSlot,Tx::armoryWvHintSearch,Tx::armoryWvHintClose};
        for(std::size_t i=0;i<std::size(kWv);++i)wvw.hints[i]=hudtext::Tr(kWv[i]);
        wvw.filterHint=hudtext::Tr(Tx::armoryWvHintFilter);
        lt.outfit=hudtext::Tr(Tx::armoryLookOutfit);lt.primary=hudtext::Tr(Tx::armoryLookPrimary);lt.secondary=hudtext::Tr(Tx::armoryLookSecondary);
        lt.accessory=hudtext::Tr(Tx::armoryLookAccessory);lt.accessories[0]=hudtext::Tr(Tx::armoryLookEmpty);
        lt.accessories[1]=hudtext::Tr(Tx::armoryLookDisc);lt.accessories[2]=hudtext::Tr(Tx::armoryLookBadge);
        lt.shareSource=hudtext::Tr(Tx::armoryLookShareSource);lt.shareRange=hudtext::Tr(Tx::armoryLookShareRange);
        lt.receive=hudtext::Tr(Tx::armoryLookReceive);lt.reception[0]=hudtext::Tr(Tx::armoryLookMute);lt.reception[1]=hudtext::Tr(Tx::armoryLookListen);
        lt.mission=hudtext::Tr(Tx::armoryLookMission);lt.numbered=hudtext::Tr(Tx::armoryLookNumbered);lt.colour=hudtext::Tr(Tx::armoryLookColour);
        lt.edf41=hudtext::Tr(Tx::outfit41Item);lt.locked=hudtext::Tr(Tx::armoryLookLocked);lt.hintRow=hudtext::Tr(Tx::armoryLookHintRow);
        lt.hintPick=hudtext::Tr(Tx::armoryLookHintPick);lt.hintUse=hudtext::Tr(Tx::armoryLookHintUse);lt.hintClass=hudtext::Tr(Tx::armoryLookHintClass);
        lt.hintBack=hudtext::Tr(Tx::armoryUnitHintBack);
        w.actions[ar::kActNew]=hudtext::Tr(Tx::armoryActNew);w.actions[ar::kActCopy]=hudtext::Tr(Tx::armoryActCopy);
        w.actions[ar::kActRename]=hudtext::Tr(Tx::armoryActRename);w.actions[ar::kActDelete]=hudtext::Tr(Tx::armoryActDelete);
        w.actions[ar::kActStore]=hudtext::Tr(Tx::armoryActStore);w.actions[ar::kActUndo]=hudtext::Tr(Tx::armoryActUndo);
        w.actions[ar::kActShare]=hudtext::Tr(Tx::armoryActShare);w.actions[ar::kActImport]=hudtext::Tr(Tx::armoryActImport);
        w.actions[ar::kActTakeRoom]=hudtext::Tr(Tx::armoryActTakeRoom);w.confirmDelete=hudtext::Tr(Tx::armoryConfirmDelete);
        w.renameTitle=hudtext::Tr(Tx::armoryRenameTitle);w.renameHint=hudtext::Tr(Tx::armoryHintRename);
        hw.sortie=hudtext::Tr(Tx::armoryHubSortie);hw.ready=hudtext::Tr(Tx::armoryRoomReady);hw.unready=hudtext::Tr(Tx::armoryRoomUnready);
        hw.next=hudtext::Tr(Tx::armoryHubNext);hw.hostPick=hudtext::Tr(Tx::armoryHubHostPick);
        rv::Words& r=roomWords;
        r.membersHead=hudtext::Tr(Tx::armoryRoomMembers);r.member=hudtext::Tr(Tx::armoryRoomMember);r.you=hudtext::Tr(Tx::armoryRoomYou);
        r.hostMark=hudtext::Tr(Tx::armoryRoomHostMark);r.armed=hudtext::Tr(Tx::armoryRoomArmed);r.notArmed=hudtext::Tr(Tx::armoryRoomNotArmed);
        r.hostPicks=hudtext::Tr(Tx::armoryRoomHostPicks);r.checking=hudtext::Tr(Tx::armoryRoomChecking);r.generating=hudtext::Tr(Tx::armoryRoomGenerating);
        r.failed=hudtext::Tr(Tx::armoryRoomFailed);r.old=hudtext::Tr(Tx::armoryRoomOld);r.startHead=hudtext::Tr(Tx::armoryRoomStart);
        r.startRule=hudtext::Tr(Tx::armoryRoomStartRule);r.startGo=hudtext::Tr(Tx::armoryRoomStartGo);r.rulesHead=hudtext::Tr(Tx::armoryRoomRules);
        r.rulesLine=hudtext::Tr(Tx::armoryRoomRulesLine);r.rulesNone=hudtext::Tr(Tx::armoryRoomRulesNone);r.rulesWaiting=hudtext::Tr(Tx::armoryRoomRulesWaiting);
        r.rulesNote=hudtext::Tr(Tx::armoryRoomRulesNote);r.rulesHost=hudtext::Tr(Tx::armoryRoomRulesHost);
    }
    void Room(bool online) {
        room=rw::Data{};
        room.online=online;room.host=true;
        rv::Member m[7]{};
        static const wchar_t* names[]={L"hajimi",L"StormOne",L"夜航_西瓜",L"Commander-Of-The-Fourth-Fleet",L"moko",L"第八小队队长",L"rin"};
        for(int i=0;i<7;++i){
            m[i].ordinal=i;m[i].host=i==0;m[i].self=i==0;m[i].armed=i%3!=1;m[i].cls=i%4;
            m[i].files=i==4 ? rv::Files::generating : rv::Files::ready;m[i].missing=i==4 ? 3 : 0;
            ar::CopyText(m[i].displayName,std::size(m[i].displayName),names[i]);
        }
        const wchar_t* cn[6];for(int i=0;i<6;++i)cn[i]=classes.Name(i);
        const wchar_t* need[]={L"StormOne 还没有完成出击准备",L"moko 正在生成 3 个支援文件"};
        const bool warn[]={true,false};
        rv::Compose(m,7,cn,6,need,warn,2,false,roomWords,&panel);
        rv::ComposeRules(true,true,1.5f,L"轰炸机编队、卫星炮、自定义机甲",roomWords,&panel);
        ar::CopyText(room.roomName,std::size(room.roomName),L"全军出击 · 周六开荒房");
        ar::CopyText(room.missionTitle,std::size(room.missionTitle),L"M058 破坏者的巢穴 · 柏林");
        ar::CopyText(room.missionDifficulty,std::size(room.missionDifficulty),L"难度 INFERNO");
        room.weaponLimit=true;room.panel=&panel;room.hasRoomOffer=true;room.chatReady=room.kickReady=true;
        room.pvp.host=room.pvp.online=true;room.pvp.settings.enabled=true;
        room.pvp.settings.relations.preset=static_cast<std::uint8_t>(pm::Preset::custom);
        static const wchar_t* chat[][2]={{L"StormOne",L"等我换个狙击"},{L"moko",L"支援文件还在生成，再等一下"},{L"第八小队队长",L"这关建议至少两个人带防空，上次地面全被飞的带走了，别都拿火箭筒"},{L"rin",L"好"}};
        room.chatCount=4;
        for(int i=0;i<4;++i){ar::CopyText(room.chat[i].sender,64,chat[i][0]);ar::CopyText(room.chat[i].text,ar::kTextMost,chat[i][1]);}
        roomView.SetData(&room);
        hub.room=online;
        int n=0;
        if(online)for(const wchar_t* s:{L"战历",L"选项",L"房间设置",L"离开房间"})hub.system[n++]=s;
        else for(const wchar_t* s:{L"战历",L"游戏设置、操作说明书",L"系统设置",L"返回标题"})hub.system[n++]=s;
        hub.systems=n;
    }
    void Setup() {
        classes.g=&weapons;
        Words();
        catalog=wlist::Catalog::BuildGenerated([](const wchar_t* id){ return Row(id); });
        weapons.catalog=&catalog;
        for(auto& c:weapons.on)c.fill(-1);
        page.Attach(&weapons,&catalog,&wt);
        // 每个兵种每个槽装上该槽第一把能装的
        for(int c=0;c<6;++c)
            for(int s=0;s<wlist::kSlotsMost;++s){
                wlist::Loadout l;weapons.Read(c,&l);
                int skip=s;
                for(const auto& kv:rowOf){
                    if(wlist::CheckEquip(catalog,l,c,s,kv.second)!=wlist::Verdict::ok)continue;
                    if(skip-->0)continue;
                    weapons.on[static_cast<std::size_t>(c)][static_cast<std::size_t>(s)]=kv.second;break;
                }
            }
        page.Refresh();
        rm::Load(menu,rm::kDefaultUnits,rm::kDefaultUnitCount,&Ini,nullptr);
        sp::Bind(model,&menu);
        model.env=sp::Env{};model.env.previewOn=true;model.saver=&Save;
        squad.Bind(&model);vehicle.Bind(&model);
        weaponView.Attach(&page,&wvw,true);
        squadView.Attach(&squad,true);hardView.Attach(&vehicle,true);
        lookEdit.Attach(&lookGame,&lt);lookView.Attach(&lookEdit,true);
        hub.views[nav::kWeapons]=&weaponView;hub.views[nav::kSquads]=&squadView;hub.views[nav::kVehicles]=&hardView;
        hub.views[nav::kLook]=&lookView;hub.views[nav::kRoom]=&roomView;
        hub.classes=&classes;hub.home=true;
        hub.mission=L"破坏者的巢穴 · 柏林";hub.missionDifficulty=L"难度 INFERNO";
        ps.count=3;ps.current=0;ps.modified=true;ps.canUndo=true;
        ar::CopyText(ps.names[0],ar::kTextMost,L"主力");ar::CopyText(ps.names[1],ar::kTextMost,L"对空");ar::CopyText(ps.names[2],ar::kTextMost,L"据守");
        Room(false);
    }
    void Go(int drawer) { nav::Open(h,ar::Input{},hub,drawer); }
    void Tap(int key,int times=1) {
        for(int i=0;i<times;++i){
            ar::Input in;in.held[key]=true;nav::Step(h,hub,ps,w,hw,in);
            nav::Step(h,hub,ps,w,hw,ar::Input{});
        }
    }
    void Type(const wchar_t* t) { ar::Input in;for(;*t && in.ntyped<8;++t)in.typed[in.ntyped++]=*t;nav::Step(h,hub,ps,w,hw,in); }
    void Click(const ar::skin::Rect& r) {
        ar::Input in;in.pointer=true;in.x=(r.x0+r.x1)/2;in.y=(r.y0+r.y1)/2;
        nav::Step(h,hub,ps,w,hw,in);
        in.held[ar::kMouseLeft]=true;nav::Step(h,hub,ps,w,hw,in);
        in.held[ar::kMouseLeft]=false;nav::Step(h,hub,ps,w,hw,in);
    }
    bool Unit(const wchar_t* key) {   // 载具页的光标到这个单位
        for(int r=0;r<vehicle.Rows();++r)
            if(!_wcsicmp(vehicle.UnitOfRow(r)->key,key)){hardView.Open(r,0);return true;}
        std::printf("no unit %ls\n",key);return false;
    }
};
Page page;   // 大：静态

struct Target {
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> tex,read;ComPtr<ID3D11RenderTargetView> rtv;
    int w=0,h=0;
    void Make(int W,int H) {
        w=W;h=H;
        const D3D_FEATURE_LEVEL want=D3D_FEATURE_LEVEL_11_1;
        if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,&want,1,D3D11_SDK_VERSION,&device,nullptr,&context)))Die("WARP");
        D3D11_TEXTURE2D_DESC d{};d.Width=static_cast<UINT>(w);d.Height=static_cast<UINT>(h);d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_RENDER_TARGET;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&tex)) || FAILED(device->CreateRenderTargetView(tex.Get(),nullptr,&rtv)))Die("target");
        d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&read)))Die("staging");
    }
    void Save(const std::wstring& path) {
        context->CopyResource(read.Get(),tex.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if(FAILED(context->Map(read.Get(),0,D3D11_MAP_READ,0,&m)))Die("map");
        BITMAPFILEHEADER f{};BITMAPINFOHEADER b{};
        b.biSize=sizeof(b);b.biWidth=w;b.biHeight=-h;b.biPlanes=1;b.biBitCount=32;
        f.bfType=0x4D42;f.bfOffBits=sizeof(f)+sizeof(b);f.bfSize=f.bfOffBits+static_cast<DWORD>(w*h*4);
        FILE* out=nullptr;
        if(_wfopen_s(&out,path.c_str(),L"wb") || !out)Die("output file");
        std::fwrite(&f,sizeof(f),1,out);std::fwrite(&b,sizeof(b),1,out);
        for(int y=0;y<h;++y)std::fwrite(static_cast<const char*>(m.pData)+static_cast<std::size_t>(y)*m.RowPitch,4,static_cast<std::size_t>(w),out);
        std::fclose(out);
        context->Unmap(read.Get(),0);
    }
};
// 洞后面的「3D」：地面渐变、一个剪影。
void Stage(crew::uigpu::Painter& p,const ar::skin::Rect& r,bool machine) {
    p.Gradient(r.x0,r.y0,r.x1,r.y1,0xFF24343Eu,0xFF5C6E74u,true);
    p.Gradient(r.x0,r.y1-r.H()*0.22f,r.x1,r.y1,0xFF6E7C7Eu,0xFF39474Eu,true);
    const float cx=(r.x0+r.x1)/2,h=r.H()*0.78f,y1=r.y1-r.H()*0.08f,y0=y1-h;
    const std::uint32_t body=0xFFB9B49Eu,dark=0xFF4A4E4Cu;
    if(machine){
        const float w=r.W()*0.34f;
        p.Rect(cx-w,y1-h*0.52f,cx+w,y1-h*0.2f,body);p.Rect(cx-w*0.4f,y1-h*0.72f,cx+w*0.4f,y1-h*0.5f,body);
        p.Rect(cx-w*0.9f,y1-h*0.2f,cx-w*0.5f,y1,dark);p.Rect(cx+w*0.5f,y1-h*0.2f,cx+w*0.9f,y1,dark);
        return;
    }
    const float u=h/8;
    p.Rect(cx-u*0.5f,y0,cx+u*0.5f,y0+u,dark);p.Rect(cx-u*1.1f,y0+u*1.1f,cx+u*1.1f,y0+u*4,body);
    p.Rect(cx-u*1.7f,y0+u*1.3f,cx-u*1.2f,y0+u*4.2f,dark);p.Rect(cx+u*1.2f,y0+u*1.3f,cx+u*1.7f,y0+u*4.2f,dark);
    p.Rect(cx-u*0.9f,y0+u*4,cx-u*0.1f,y1,body);p.Rect(cx+u*0.1f,y0+u*4,cx+u*0.9f,y1,body);
}
}  // namespace

int wmain(int argc,wchar_t** argv) {
    if(argc<3){std::printf("armory_shots <plugins dir> <out dir> [w h [pages...]]\n");return 2;}
    _snwprintf_s(iniPath,_TRUNCATE,L"%ls\\EDF6VehicleCrew.ini",argv[1]);
    const std::wstring out=argv[2];
    const int w=argc>4 ? _wtoi(argv[3]) : 1920,h=argc>4 ? _wtoi(argv[4]) : 1080;
    i18n::Use(i18n::kSource);
    wchar_t fonts[MAX_PATH]{};
    if(GetEnvironmentVariableW(L"EDF6_SHOT_FONTS",fonts,MAX_PATH)>0)
        for(const wchar_t* f:{L"ARUDJINGXIHEIG30_BD.TTF",L"TT_NEWCEZANNE-DB.TTF"})
            std::printf("font %ls %d\n",f,AddFontResourceExW((std::wstring(fonts)+L"/"+f).c_str(),FR_PRIVATE,nullptr));
    Target t;t.Make(w,h);
    page.Setup();
    crew::uigpu::Renderer r;r.SetFit(true);crew::uitext::Labels labels;
    const crew::uigpu::Viewport vp{0,0,static_cast<float>(w),static_cast<float>(h)};
    struct Shot { const wchar_t* name;void (*set)();bool machine; };
    static const Shot shots[]={
        {L"weapons",[]{page.Go(nav::kWeapons);page.Tap(ar::kDown,2);},false},
        {L"popup",[]{page.Room(false);page.Go(nav::kWeapons);page.Tap(ar::kPresetMenu);},false},
        {L"system",[]{page.Go(nav::kWeapons);page.Tap(ar::kCancel);},false},
        {L"weapons-search",[]{page.Go(nav::kWeapons);page.Tap(ar::kSearch);page.Type(L"雷");},false},
        {L"look",[]{page.Go(nav::kLook);page.Tap(ar::kDown,1);},false},
        {L"squads",[]{page.Go(nav::kSquads);},false},
        {L"vehicles-jet",[]{page.Go(nav::kVehicles);page.Unit(L"STRIKE");},true},
        {L"vehicles-crawler",[]{page.Go(nav::kVehicles);page.Unit(L"OWN_CRAWLER");},true},
        {L"vehicles-parts",[]{page.Go(nav::kVehicles);page.Unit(L"OWN_CRAWLER");page.Tap(ar::kConfirm);page.Tap(ar::kDown,2);page.Tap(ar::kConfirm);},true},
        {L"vehicles-pylon",[]{page.Go(nav::kVehicles);page.Unit(L"STRIKE");page.Tap(ar::kConfirm);page.Tap(ar::kDown,2);page.Tap(ar::kConfirm);},true},
        {L"vehicles-crew",[]{page.Go(nav::kVehicles);page.Unit(L"TANK_CREWED");for(int i=0;i<40 && !rm::IsCrewUnit(*page.vehicle.UnitOfRow(page.hardView.At().row));++i)page.Tap(ar::kDown);page.Tap(ar::kConfirm);page.Tap(ar::kConfirm);},true},
        {L"squads-edit",[]{page.Go(nav::kSquads);page.Tap(ar::kDown,2);for(int i=0;i<6;++i)page.Click(sp::squadview::geo::kAdd);page.Tap(ar::kConfirm);page.Tap(ar::kDown);},false},
        {L"weapons-empty",[]{page.Go(nav::kWeapons);page.Tap(ar::kSearch);page.Type(L"zzzz");},false},
        {L"room-offline",[]{page.Room(false);page.Go(nav::kRoom);},false},
        {L"room",[]{page.Room(true);page.Go(nav::kRoom);},false},
    };
    unsigned frame=0;
    for(const Shot& s:shots) {
        bool want=argc<=5;
        for(int i=5;i<argc;++i)want=want || !_wcsicmp(argv[i],s.name);
        if(!want)continue;
        s.set();
        nav::Build(page.h,page.hub,page.ps,page.w,page.hw,&page.status,&page.view);
        const float clear[4]{0.06f,0.09f,0.11f,1};
        ID3D11RenderTargetView* const rt=t.rtv.Get();
        t.context->ClearRenderTargetView(rt,clear);
        t.context->OMSetRenderTargets(1,&rt,nullptr);
        if(r.Begin(t.context.Get(),vp)!=crew::uigpu::Renderer::Begun::ok)Die(r.Why());
        const ar::Layer& base=page.view.layer[0];
        if(base.hole.W()>0)Stage(r,base.hole,s.machine);
        ar::Paint(r,labels,page.view,hudtext::InUse(),++frame);
        r.End();
        t.Save(out+L"/"+s.name+L".bmp");
        std::printf("%ls quads %d (dropped %d) texts %d (dropped %d)\n",s.name,base.quads.n,base.quads.dropped,base.nt,base.droppedTexts);
        if(base.quads.dropped || base.droppedTexts || page.view.layer[1].droppedTexts)return 1;
    }
    return 0;
}
