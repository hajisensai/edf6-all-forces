#include "worldmap_strategy_logic.h"
namespace crew::strategy {
int Act(Panel& d,const InputFrame& in,worldmap::View& view,const worldmap::Screen& screen) noexcept {
    if(!d.snap.available){d.active=false;return -1;}
    if(d.snap.guest)d.mission=d.snap.state.selected;
    if(d.mission>=6 && !Available(d.snap.state,d.mission))d.mission=d.snap.state.selected;
    Locate(d,view,screen);
    focus::Spots all;
    Spots(d,all);
    auto& f=d.focus;
    focus::Settle(f,all,d.mission);
    if(in.back)return 33;
    if(in.page)return in.page<0?43:40;
    const auto* hit=in.shown?all.At(in.pointer.x,in.pointer.y):nullptr;
    if(in.dx || in.dy)f.To(focus::Beside(all,f.id,in.dx,in.dy));
    const bool moved=d.last.x!=in.pointer.x || d.last.y!=in.pointer.y;
    if(in.press){d.drag=!hit && open.Contains(in.pointer.x,in.pointer.y);f.pressed=hit && hit->usable?hit->id:-1;}
    if(in.shown && open.Contains(in.pointer.x,in.pointer.y)){
        if(d.drag && in.held)worldmap::Pan(view,screen,in.pointer.x-d.last.x,in.pointer.y-d.last.y);
        if(in.wheel)worldmap::ZoomAt(view,screen,in.pointer,std::exp2(float(in.wheel)/480.f));
        Locate(d,view,screen);
    }
    d.last=in.pointer;
    if(hit && (moved || in.press) && !d.drag)f.To(hit);
    f.over=hit && hit->id==f.pressed;
    const bool click=!in.held && f.over;
    if(!in.held){d.drag=false;f.Let();}
    if(!click && !in.confirm && !in.launch)return -1;
    int id=in.launch?30:f.id;
    if(!all.Usable(id))return -1;
    if(id>=50)id-=50;
    d.note=nullptr;
    if(id<8){
        d.mission=id;
        if(!Available(d.snap.state,id))d.note=EDF_TR(L"完成前一主线后开放");
        return -1;
    }
    if(id==33 || id==31 || id>=40 || (id==30 && !d.mission))return id==30?31:id;
    if(d.snap.guest)return -1;
    auto& s=d.snap.state;
    if(id<20 && !Deploy(s,id-10)){d.note=EDF_TR(L"最多部署 3 支编制");return -1;}
    if(id>=20 && id<30 && !Buff(s,id-20)){d.note=EDF_TR(L"最多选择 2 项战备增益");return -1;}
    if(id>=30)s.selected=Byte(d.mission);
    if(!Store(d.snap)){d.snap=Read();d.note=EDF_TR(L"战略存档写入失败");return -1;}
    if(id==32)d.note=EDF_TR(L"本关部署已确认");
    return id;
}
}
