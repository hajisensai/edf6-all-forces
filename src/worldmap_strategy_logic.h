#pragma once
#include "base_view_logic.h"
#include "worldmap_logic.h"
namespace crew::strategy {
using namespace armory;
using namespace campaign;
using namespace armory::baseview;
using R=skin::Rect;
using P=worldmap::Pixel;
constexpr R open{500,104,1376,968};
constexpr int location[]={0,17,10,7,20,18,3,3};
constexpr const wchar_t* code[]={L"HQ",L"M01",L"M02",L"M03",L"S-A",L"S-B",L"SOS",L"SOS"};
constexpr const wchar_t* title[]={N_(L"御殿场行动基地"),N_(L"前哨觉醒"),N_(L"海湾锤砧"),N_(L"新宿苍穹"),N_(L"断翼行动"),N_(L"钢铁补给线"),N_(L"品川搜救"),N_(L"品川搜救")};
constexpr const wchar_t* threat[]={N_(L"整备编制，升级设施"),N_(L"钻土蚁群  /  迫击炮阵地"),N_(L"制空压制"),N_(L"E510 移动基地  /  三层防空网"),N_(L"四足要塞  /  无人机母舰"),N_(L"红蚁伏击  /  高速蜂群"),N_(L"街区合围  /  接回老兵"),N_(L"街区合围  /  接回老兵")};
constexpr const wchar_t* buffs[]={N_(L"共享航迹"),N_(L"航空整备"),N_(L"装甲强化"),N_(L"战地救护"),N_(L"试验弹药")};
struct Panel {
    bool active=false,pad=false,drag=false;
    Snapshot snap;
    focus::Focus focus;
    P anchors[8]{},pins[8]{},last{};
    int mission=M01;
    const wchar_t* note=nullptr;
};
struct InputFrame {
    P pointer{};
    bool shown=false,held=false,press=false,confirm=false,back=false,launch=false;
    int dx=0,dy=0,page=0,wheel=0;
};
int Act(Panel&,const InputFrame&,worldmap::View&,const worldmap::Screen&) noexcept;
inline void Locate(Panel& d,const worldmap::View& v,const worldmap::Screen& s) noexcept {
    // Spread nearby icons from their projected anchors, keeping Tokyo Bay and Shinagawa independently selectable.
    constexpr P offset[]={{-135,110},{-105,-55},{150,-22},{35,-163},{96,138},{-114,42},{25,66},{-30,162}};
    for(int i=0;i<8;++i){
        const auto& p=worldmap::kPlaces[location[i]];
        auto a=worldmap::ToScreen(v,s,worldmap::Project(p.lat,p.lon));
        d.anchors[i]=a;
        d.pins[i]={a.x+offset[i].x,a.y+offset[i].y};
    }
}
inline bool Visible(P p) noexcept {return p.x>=532 && p.x<=1344 && p.y>=144 && p.y<=904;}
inline R Row(int m) noexcept {
    const float y=m==0?846.f:m<=3?244+60.f*float(m-1):m<6?480+60.f*float(m-4):670+60.f*float(m-6);
    return {68,y,480,y+58};
}
inline R Tile(int i) noexcept {
    const float x=1396+232.f*float(i%2),y=424+68.f*float(i/2);
    return {x,y,x+224,y+60};
}
inline R BuffBox(int i) noexcept {
    const float x=1396+154.f*float(i%3),y=696+58.f*float(i/3);
    return {x,y,x+148,y+50};
}
constexpr R prepare{1396,890,1614,952},apply{1624,890,1852,952},normal{1160,910,1356,958};
inline void Spots(const Panel& d,focus::Spots& all) noexcept {
    const auto& s=d.snap.state;
    for(int i=0;i<4;++i)all.Add(40+i,nav::geo::kTopTab[i],3);
    all.Add(30,nav::geo::kPrimary,3,d.mission==0 || (!d.snap.guest && Available(s,d.mission)));
    for(int i=0;i<8;++i){
        if(i>=6 && !s.sos[i-6].active)continue;
        all.Add(i,Row(i),0);
        const P p=d.pins[i];
        if(Visible(p))all.Add(50+i,{p.x-22,p.y-22,p.x+22,p.y+22},1);
    }
    for(int i=0;i<6;++i)all.Add(10+i,Tile(i),2,!d.snap.guest && s.units[i].status<=Damaged);
    for(int i=0;i<5;++i)all.Add(20+i,BuffBox(i),2,!d.snap.guest && s.levels[i]>=2);
    all.Add(31,prepare,2);all.Add(32,apply,2,!d.snap.guest && d.mission!=0 && Available(s,d.mission));
    all.Add(33,normal,1);
}
inline void Segment(Layer& b,P a,P z,float w,unsigned c) noexcept {
    const float dx=z.x-a.x,dy=z.y-a.y,length=std::sqrt(dx*dx+dy*dy);
    if(length<0.01f)return;
    const float x=dy*w/length,y=-dx*w/length;
    b.quads.Add(a.x-x,a.y-y,a.x+x,a.y+y,z.x-x,z.y-y,z.x+x,z.y+y,c,c,c,c);
}
inline void Ring(Layer& b,P p,float radius,int n,unsigned c,bool fill=false) noexcept {
    P a{p.x,p.y-radius};
    for(int i=1;i<=n;++i){
        float t=6.2831853f*float(i)/float(n);
        P z{p.x+radius*std::sin(t),p.y-radius*std::cos(t)};
        if(fill)b.quads.Add(a.x,a.y,z.x,z.y,p.x,p.y,p.x,p.y,c,c,c,c);
        else Segment(b,a,z,1.25f,c);
        a=z;
    }
}
inline void Build(const Panel& d,armory::View& view,unsigned tick) noexcept {
    view.Clear();view.open=true;
    auto& b=view.layer[0];const auto& s=d.snap.state;const auto& f=d.focus;
    const int m=d.mission;
    wchar_t text[128];
    const auto ink=skin::kText;
    const auto dim=skin::kTextDim;
    const unsigned accent=ui::Bright();
    const auto panel=ui::Alpha(ui::Base(),243);
    P center=d.pins[5];center.x+=84;center.y-=44;
    if(center.x>873 && center.x<1002 && center.y>424 && center.y<628){
        Ring(b,center,298,48,ui::Alpha(accent,21),true);
        for(int i=0;i<80;i+=2){
            float t=float(i)*0.07854f;
            Segment(b,{center.x+302*std::cos(t),center.y+302*std::sin(t)},
                {center.x+302*std::cos(t+.07854f),center.y+302*std::sin(t+.07854f)},1,ui::Alpha(accent,160));
        }
    }
    for(int i=1;i<=4;++i){
        P a=d.pins[i==4?2:i-1],z=d.pins[i];
        if(!Visible(a) || !Visible(z))continue;
        const bool done=Cleared(s,i);
        const unsigned color=done?accent:i==4?ui::kAmber:ink;
        auto at=[&](float t){return P{a.x+(z.x-a.x)*t,a.y+(z.y-a.y)*t-42*t*(1-t)};};
        for(int k=0;k<18;++k){
            float t=(float(k)+(done?0.f:float(tick%60)/60.f))/18;
            if(t<=.97f)Segment(b,at(t),at(t+(done?1.f:.55f)/18),1.6f,color);
        }
    }
    for(int i=0;i<8;++i){
        const P p=d.pins[i];
        if(!Visible(p) || (i>=6 && !s.sos[i-6].active))continue;
        const bool done=Cleared(s,i);
        if(Visible(d.anchors[i])){
            Segment(b,d.anchors[i],p,.85f,ui::Alpha(ink,155));
            Ring(b,d.anchors[i],3,6,ink,true);
        }
        const unsigned c=done?dim:i==0?uiskin::PaletteOf(0).accent:i>=6?ui::kBad:i>=4?skin::kCursor:ui::kAmber;
        int n=done?18:i==0?6:i==4 || i==5?3:18;
        if(i>=6)Ring(b,p,26+5*std::sin(float(tick%120)*.05236f),24,ui::kBad);
        Ring(b,p,20,n,panel,true);Ring(b,p,18,n,c);
        Ring(b,p,9,n,c,true);
        if(m==i)Ring(b,p,25,24,accent);
        ui::Hot(b,{p.x-22,p.y-22,p.x+22,p.y+22},f.Of(50+i));
        b.quads.Box({p.x-30,p.y+25,p.x+30,p.y+49},panel);
        ui::Say(b,code[i],p.x,p.y+37,16,c,Align::centre);
    }
    b.quads.Box({-2000,0,3920,80},panel);
    b.quads.Box({48,104,500,968},panel);b.quads.Box({1376,104,1872,968},panel);
    const wchar_t* tabs[]={EDF_TR(L"房间"),EDF_TR(L"武器与外观"),EDF_TR(L"支援"),EDF_TR(L"基地"),EDF_TR(L"地图")};
    for(int i=0;i<5;++i)ui::Tab(b,nav::geo::kTopTab[i],tabs[i],i==4,f.Of(i+40),24);
    Resources(b,s);
    ui::Button(b,nav::geo::kPrimary,m==0?EDF_TR(L"进入基地"):EDF_TR(L"出击"),ui::Kind::primary,f.Of(30),m==0 || (!d.snap.guest && Available(s,m)),24);
    _snwprintf_s(text,_TRUNCATE,EDF_TR(L"关东战区    %d%%   /   SOS  %d"),int(s.theaterControl[0]),s.sos[0].active+s.sos[1].active);
    ui::Say(b,text,70,140,24);ui::Meter(b,{70,172,478,182},float(s.theaterControl[0])/100);
    ui::Section(b,68,480,196,EDF_TR(L"主线推进"));ui::Section(b,68,480,434,EDF_TR(L"可选战术支线"));ui::Section(b,68,480,616,EDF_TR(L"应急搜救与行动基地"));
    for(int i=0;i<8;++i){
        if(i>=6 && !s.sos[i-6].active)continue;
        auto r=Row(i);ui::RowFill(b,r,f.Of(i),m==i);
        _snwprintf_s(text,_TRUNCATE,L"%ls    %ls",code[i],i18n::Tr(Places[i]));
        ui::Say(b,text,84,ui::MidY(r),20);
        if(i>=6)_snwprintf_s(text,_TRUNCATE,EDF_TR(L"余 %d 关"),int(s.sos[i-6].turnsLeft));
        else wcscpy_s(text,Cleared(s,i)?EDF_TR(L"完成"):!Available(s,i)?EDF_TR(L"未解锁"):L"");
        ui::Say(b,text,462,ui::MidY(r),18,i>=6?ui::kBad:dim,Align::right);
    }
    for(int i=0;i<2;++i)if(s.sos[i].active){
        int count=0;
        for(auto& u:s.units)if(s.sos[i].members&(1<<u.id))++count;
        _snwprintf_s(text,_TRUNCATE,L"×%d",count);
        ui::Say(b,text,338,ui::MidY(Row(6+i)),16,skin::kTextDim);
    }
    ui::Say(b,EDF_TR(L"● 主线     ▲ 支线     SOS 搜救     ◆ 基地"),72,939,16,dim);
    ui::Say(b,i18n::Tr(title[m]),1396,148,30);ui::Say(b,i18n::Tr(Places[m]),1852,148,18,dim,Align::right);
    ui::Say(b,EDF_TR(L"地面 4–5 km    空中 7–8 km    预警 30–40 s"),1396,200,18);
    const bool green=Neutralized(s,m);
    ui::Say(b,i18n::Tr(threat[m]),1396,248,20,green?accent:ui::kAmber);
    if(green)b.quads.Box({1396,247,1476,249},accent);
    if(m==M02)ui::Say(b,EDF_TR(L"E508 传送舰   /   登陆艇"),1530,248,18);
    _snwprintf_s(text,_TRUNCATE,EDF_TR(L"战备物资 +%u      外星样本 +%u"),Rewards[m].supplies,Rewards[m].samples);
    ui::Say(b,text,1396,292,20);
    if(m>=Rescue)_snwprintf_s(text,_TRUNCATE,EDF_TR(L"%ls   /   60%% 归队"),Names[s.sos[m-6].unitId]);
    else if(m>0 && m<=M03 && !Cleared(s,m))_snwprintf_s(text,_TRUNCATE,EDF_TR(L"首次推进额外补给  +%u  /  +%u"),Grants[m].supplies,Grants[m].samples);
    else wcscpy_s(text,m==SideA || m==M02?EDF_TR(L"本牧完成后，台场无人机与空援冷却减半"):EDF_TR(L"留守部队自动休整"));
    ui::Say(b,text,1396,336,18,dim);
    ui::Section(b,1396,1852,370,d.snap.guest?EDF_TR(L"房主部署 · 只读"):EDF_TR(L"10 秒战前部署"),EDF_TR(L"最多 3 支"));
    for(int i=0;i<6;++i)ui::Chip(b,Tile(i),i18n::Tr(Names[i]),Contains(s.deployUnits,i),f.Of(10+i),18,!d.snap.guest && s.units[i].status<=Damaged);
    ui::Section(b,1396,1852,644,EDF_TR(L"基地战备增益"),EDF_TR(L"Lv.2   /   最多 2 项"));
    for(int i=0;i<5;++i)ui::Chip(b,BuffBox(i),i18n::Tr(buffs[i]),Contains(s.deployBuffs,i),f.Of(20+i),18,!d.snap.guest && s.levels[i]>=2);
    ui::Button(b,prepare,EDF_TR(L"前往基地整备"),ui::Kind::ghost,f.Of(31));
    ui::Button(b,apply,EDF_TR(L"确认本关部署"),ui::Kind::ghost,f.Of(32),m!=0 && !d.snap.guest && Available(s,m));
    b.quads.Box(normal,panel);ui::Button(b,normal,EDF_TR(L"全部任务"),ui::Kind::ghost,f.Of(33));
    if(d.note){b.quads.Box(ui::kStatus,panel);ui::Say(b,d.note,66,997,18);}
    auto& c=view.chrome;c.at=b.quads.n;
    using uichrome::Caps;
    nav::detail::AddKey(c,Caps(EDF_TR(L"确定"),L"A",nullptr,L"Enter",nullptr),d.pad);
    nav::detail::AddKey(c,Caps(EDF_TR(L"换页"),L"LB",L"RB",L"Q",L"E"),d.pad);
    nav::detail::AddKey(c,Caps(EDF_TR(L"全部任务"),L"B",nullptr,L"Esc",nullptr,true),d.pad);
}
}
