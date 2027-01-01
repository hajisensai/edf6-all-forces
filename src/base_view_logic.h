#pragma once
#include "armory_nav.h"
#include "campaign_strategy_save.h"
namespace crew::armory::baseview {
using namespace campaign;
inline const wchar_t* const Facilities[]={N_(L"情报与数据链中心"),N_(L"航空联队与机场"),N_(L"装甲整备厂"),N_(L"医疗与后勤动员中心"),N_(L"特研部")};
inline const wchar_t* const Names[]={N_(L"101 步兵连 · 铁壁"),N_(L"7 装甲排 · 黑豹"),N_(L"4 重装连 · 铁砧"),N_(L"3 防空连 · 天网"),N_(L"5 炮兵连 · 雷鸣"),N_(L"2 航空中队 · 苍鹰")};
inline const wchar_t* const Places[]={N_(L"御殿场 HQ"),N_(L"八王子丘陵"),N_(L"东京湾 · 台场"),N_(L"西新宿"),N_(L"横滨 · 本牧"),N_(L"多摩川"),N_(L"品川 SOS"),N_(L"品川 SOS")};
inline const wchar_t* const Effects[][3]={
    {N_(L"基础态势标绘"),N_(L"共享雷达航迹"),N_(L"全域交叉指示")},
    {N_(L"开放航空支援"),N_(L"缩短航空整备"),N_(L"联队连续出击")},
    {N_(L"装甲编队整备"),N_(L"强化装甲防护"),N_(L"重装火力协同")},
    {N_(L"每关恢复 35%"),N_(L"每关恢复 60%"),N_(L"安全撤退战损减半")},
    {N_(L"回收外星样本"),N_(L"试验弹药"),N_(L"开放非常规武器")}};
inline const wchar_t* const Equipment[][6]={
    {N_(L"步枪组"),N_(L"步枪组"),N_(L"重装班"),N_(L"步枪组"),N_(L"飞翼组"),N_(L"空袭排部")},
    {N_(L"主战坦克"),N_(L"主战坦克"),L"BMPT",L"BMPT"},
    {N_(L"泰坦"),N_(L"泰坦"),N_(L"战斗框架"),N_(L"战斗框架"),N_(L"护卫班")},
    {N_(L"通古斯卡"),N_(L"通古斯卡"),L"GDF-005",N_(L"爱国者")},
    {L"PZH 2000",L"PZH 2000",L"TOS-1",N_(L"喀秋莎")},
    {N_(L"歼-20"),N_(L"歼-20"),N_(L"歼-16"),N_(L"歼-16"),N_(L"直升机分队")}};
inline const wchar_t* const Goals[]={N_(L"守点"),N_(L"推进"),N_(L"炮火支援"),N_(L"占高侦察"),N_(L"制空巡航")};
inline const wchar_t* const States[]={N_(L"待命"),N_(L"战损"),N_(L"休整"),L"SOS"};
inline void Resources(Layer& b,const CampaignState& s) noexcept {
    wchar_t text[128];
    _snwprintf_s(text,_TRUNCATE,EDF_TR(L"战备物资  %u       外星样本  %u"),s.supplies,s.samples);
    ui::Say(b,text,708,40,24);
    _snwprintf_s(text,_TRUNCATE,EDF_TR(L"关东  %u%%   /   %ls"),unsigned(s.theaterControl[0]),Places[s.selected]);
    ui::Say(b,text,1570,40,20,skin::kTextDim,Align::right,420);
}
class BaseView final:public nav::DrawerView {
    using R=skin::Rect;
    static constexpr R goal{1396,452,1852,510},action{1396,880,1852,948},queue{1396,804,1852,862};
    static constexpr R blocks[]={{824,304,1144,412},{684,488,956,624},{1028,488,1300,624},{684,700,956,836},{1028,700,1300,836}};
    static R Row(int i) noexcept {const float y=222.f+76.f*float(i);return {68,y,588,y+76};}
    int take=-1;
    bool Allowed(int id) const noexcept {
        if(!data.available || data.guest)return false;
        const auto& s=data.state;
        if(!roster)return s.levels[index]<3 && CanPay(s,Prices[index][s.levels[index]-1]);
        const auto& u=s.units[index];
        if(id==30)return true;
        if(id==31)return u.status<=Damaged && (Contains(s.deployUnits,index) || Contains(s.deployUnits,Empty));
        return u.status==SosLost || (u.status==Damaged && RepairCost(u)<=s.supplies);
    }
public:
    Snapshot data;
    bool roster=false,dirty=false,go=false;
    int index=0;
    void Open(int,int) noexcept override {index=0;roster=dirty=go=false;take=-1;}
    void Frame(const nav::DrawerKeys& k) noexcept override {
        if(k.press[kSubNext] || k.press[kSubPrev])Use(roster?0:1,0,0);
    }
    void Spots(focus::Spots* out) const noexcept override {
        for(int i=0;i<2;++i)out->Add(i,nav::geo::PairTab(i),nav::kZoneSub);
        for(int i=0;i<(roster?6:5);++i){
            out->Add(10+i,Row(i),0);
            if(!roster)out->Add(20+i,blocks[i],1);
        }
        if(roster){out->Add(30,goal,2,Allowed(30));out->Add(31,queue,2,Allowed(31));}
        out->Add(32,action,2,Allowed(32));
    }
    int Home(int) const noexcept override {return 10+index;}
    int TakeFocus() noexcept override {const int id=take;take=-1;return id;}

    void Use(int id,float,float) noexcept override {
        if(id<2){roster=id==1;index=0;take=10;return;}
        if(id<30){index=id%10;return;}
        if(!Allowed(id))return;
        auto& s=data.state;
        auto& u=s.units[index];
        if(!roster)dirty=Upgrade(s,index);
        else if(id==30){u.defaultGoal=Byte((u.defaultGoal+1)%5);dirty=true;}
        else if(id==31)dirty=Deploy(s,index);
        else if(u.status==SosLost){s.selected=Byte(Rescue+((s.sos[0].members&(1<<index))?0:1));go=dirty=true;}
        else dirty=Repair(s,index);
    }
    const wchar_t* Verb(int id) const noexcept override {
        if(id==(roster?1:0) || id==10+index || id==20+index)return nullptr;
        return EDF_TR(L"确定");
    }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        if(most<1)return 0;
        out[0]=uichrome::Caps(EDF_TR(L"切换"),L"LT",L"RT",L"Z",L"C");return 1;
    }
    void DrawResources(Layer& b) const noexcept override {if(data.available)Resources(b,data.state);}
    void Build(Layer* layer,const focus::Focus& f) const noexcept override {
        auto& b=*layer;
        const auto& s=data.state;
        for(auto r:{ui::kList,ui::kStage,ui::kDetail})ui::Surface(b,r);
        ui::Chip(b,nav::geo::PairTab(0),EDF_TR(L"行动基地 · 设施建设"),!roster,f.Of(0),20);
        ui::Chip(b,nav::geo::PairTab(1),EDF_TR(L"常设部队 · 编制与休整"),roster,f.Of(1),20);
        if(!data.available){ui::Say(b,EDF_TR(L"战略存档或房主数据不可用"),680,194,24);return;}
        ui::Say(b,data.guest?EDF_TR(L"房主战略 · 只读"):EDF_TR(L"御殿场总部   /   关东战区"),1850,114,18,skin::kTextDim,Align::right);
        ui::Section(b,68,588,168,roster?EDF_TR(L"常设部队  /  06"):EDF_TR(L"基地功能区  /  05"));
        wchar_t text[96];
        for(int i=0;i<(roster?6:5);++i){
            const R r=Row(i);
            ui::RowFill(b,r,f.Of(10+i),index==i);
            const auto& v=s.units[i];
            ui::Say(b,roster?i18n::Tr(Names[i]):i18n::Tr(Facilities[i]),90,r.y0+23,20);
            if(roster){
                _snwprintf_s(text,_TRUNCATE,L"%ls  %ls   %d%%   ★%d",Contains(s.deployUnits,i)?L"◆":L"",States[v.status],int(v.integrity),int(v.veteran));
                ui::Meter(b,{90,r.y0+50,540,r.y0+58},float(v.integrity)/100.f);
            }else{
                const auto lv=s.levels[i];
                if(lv<3){
                    const auto c=Prices[i][lv-1];
                    _snwprintf_s(text,_TRUNCATE,L"%ls   %u / %u",CanPay(s,c)?EDF_TR(L"可升级"):EDF_TR(L"储备不足"),c.supplies,c.samples);
                }else wcscpy_s(text,EDF_TR(L"已满级"));
                for(int j=0;j<3;++j){const float x=90+54.f*float(j);b.quads.Box({x,r.y0+49,x+48,r.y0+57},j<lv?ui::Accent():ui::kLineInk);}
            }
            ui::Say(b,text,566,r.y0+23,18,skin::kTextDim,Align::right);
        }
        const auto& u=s.units[index];
        ui::Say(b,roster?EDF_TR(L"建制实装 · 战损矩阵"):EDF_TR(L"御殿场 HQ · 设施总览"),668,208,30);
        ui::Say(b,roster?i18n::Tr(Names[index]):i18n::Tr(Facilities[index]),1396,203,24);
        if(!roster){
            for(int i=0;i<17;++i){
                const float a=40.f*float(i);
                ui::Divider(b,664,1320,258+a);
                b.quads.Box({672+a,258,673+a,900},ui::kLineInk);
            }
            b.quads.Box({988,410,996,776},ui::kLineInk);
            for(float y:{556.f,768.f})b.quads.Box({944,y,1040,y+6},ui::kLineInk);
            for(int i=0;i<5;++i){
                auto r=blocks[i];
                b.quads.Box(r,index==i?ui::Picked():ui::Base());
                ui::Frame(b,r,index==i?ui::Bright():ui::Accent(),2);
                ui::Hot(b,r,f.Of(20+i));
                ui::Say(b,i18n::Tr(Facilities[i]),ui::MidX(r),ui::MidY(r)-16,20,skin::kText,Align::centre);
                _snwprintf_s(text,_TRUNCATE,L"%02d   /   Lv.%d",i+1,int(s.levels[i]));
                ui::Say(b,text,ui::MidX(r),ui::MidY(r)+18,18,skin::kTextDim,Align::centre);
            }
            const int lv=s.levels[index];
            for(int i=0;i<3;++i){
                const float y=264.f+155.f*float(i);
                R card{1396,y,1852,y+136};
                if(i<lv)b.quads.Box(card,ui::Picked());
                ui::Frame(b,card,i<lv?ui::Accent():ui::kLineInk);
                _snwprintf_s(text,_TRUNCATE,L"Lv.%d     %ls",i+1,i<lv?EDF_TR(L"已生效"):i==lv?EDF_TR(L"下一级"):EDF_TR(L"后续"));
                ui::Say(b,text,1420,y+38,18,skin::kTextDim);
                ui::Say(b,i18n::Tr(Effects[index][i]),1420,y+89,20);
            }
            if(lv<3){
                const auto c=Prices[index][lv-1];
                _snwprintf_s(text,_TRUNCATE,EDF_TR(L"战备物资  %u     外星样本  %u"),c.supplies,c.samples);
                ui::Say(b,text,1396,828,20);
                _snwprintf_s(text,_TRUNCATE,EDF_TR(L"升级至 Lv.%d"),lv+1);
            }else wcscpy_s(text,EDF_TR(L"已满级"));
        }else{
            for(int i=0;i<Slots[index];++i){
                const float x=660+224.f*float(i%3),y=286+184.f*float(i/3);
                const bool alive=(u.aliveSlotMask&(1<<i))!=0;
                R card{x,y,x+206,y+160};
                b.quads.Box(card,alive?ui::Picked():ui::Alpha(ui::kBad,32));
                if(alive)ui::Frame(b,card,ui::Accent());
                else {
                    for(float dx=0;dx<200;dx+=16)for(float h:{y,y+158})b.quads.Box({x+dx,h,x+dx+9,h+2},ui::kBad);
                    for(float dy=0;dy<160;dy+=16)for(float w:{x,x+204})b.quads.Box({w,y+dy,w+2,y+dy+9},ui::kBad);
                }
                ui::Say(b,i18n::Tr(Equipment[index][i]),x+18,y+49,20);
                ui::Say(b,alive?EDF_TR(L"● 完好"):EDF_TR(L"× 战损"),x+18,y+112,18,alive?skin::kText:ui::kBad);
            }
            _snwprintf_s(text,_TRUNCATE,EDF_TR(L"火控   /   %ls       数据链   Lv.%d"),index==3?EDF_TR(L"雷达"):index==0?EDF_TR(L"光学"):EDF_TR(L"计算机"),int(s.levels[Intel]));
            ui::Say(b,text,666,714,20);
            ui::Meter(b,{666,752,1312,760},float(s.levels[Intel])/3.f);
            _snwprintf_s(text,_TRUNCATE,EDF_TR(L"出击  %u          歼敌  %u          武器档位  %u"),unsigned(u.sorties),u.kills,unsigned(u.veteran));
            ui::Say(b,text,666,880,20);
            _snwprintf_s(text,_TRUNCATE,EDF_TR(L"%ls    完整度 %d%%    休整 %d 关"),States[u.status],int(u.integrity),int(u.restTurnsLeft));
            ui::Say(b,text,1396,294,20);
            _snwprintf_s(text,_TRUNCATE,EDF_TR(L"默认目标    /    %ls"),Goals[u.defaultGoal]);
            ui::Button(b,goal,text,ui::Kind::ghost,f.Of(30),Allowed(30));
            ui::Say(b,s.levels[Med]>=2?EDF_TR(L"留守每关恢复 60%"):EDF_TR(L"留守每关恢复 35%"),1396,582,20);
            ui::Say(b,EDF_TR(L"全灭需休整 3 关，前 2 关可搜救。"),1396,640,18);
            ui::Say(b,EDF_TR(L"救回保留老兵等级，以 60% 完整度归队。"),1396,680,18);
            ui::Button(b,queue,Contains(s.deployUnits,index)?EDF_TR(L"取消出战"):EDF_TR(L"加入出战队列"),ui::Kind::ghost,f.Of(31),Allowed(31));
            if(u.status==SosLost)wcscpy_s(text,EDF_TR(L"前往品川执行 SOS 搜救"));
            else _snwprintf_s(text,_TRUNCATE,EDF_TR(L"立即补员   /   %u 物资"),RepairCost(u));
        }
        ui::Button(b,action,text,roster && u.status==SosLost?ui::Kind::danger:ui::Kind::ghost,f.Of(32),Allowed(32),20);
    }
};
}
