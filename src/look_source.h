#pragma once
// 外观页「共享唱片」的来源选择：盖住右侧面板的一层列表，列出正在发声的应用。选中一项 = 装备唱片并以它为来源；
// B / Esc / 右键返回，什么都不改。没有来源就装备不上唱片。纯逻辑，运行时接 src/disc_ui.h，离线测试
// tests/look_source_test.cpp 接假的。列表在别的线程上刷新，条目位置在打开期间不变（disc_source.h），
// 光标下的应用不会在按下的瞬间换成另一个。
#include "armory_logic.h"
#include "disc_source_logic.h"
#include "hudtext.h"
#include "ui_chrome_logic.h"

namespace crew::armory::look {

class Sources {
public:
    virtual void Watch(disc_source::List* out) noexcept=0;              // 显示期间每帧
    virtual bool Share(unsigned serial,int app) noexcept=0;             // 装备唱片，来源为该项
    virtual void Name(wchar_t (&out)[disc_source::kNameChars]) const noexcept=0;   // 现在的来源
protected:
    ~Sources()=default;
};

class SourcePicker {
public:
    static constexpr int kColumns=2;
    static skin::Rect Tile(const skin::Rect& area,int i) noexcept {
        const float x0=area.x0+24,w=(area.W()-48-8)/kColumns;
        const float x=x0+static_cast<float>(i%kColumns)*(w+8),y=area.y0+134+static_cast<float>(i/kColumns)*72;
        return skin::Rect{x,y,x+w,y+64};
    }
    void Open(Sources* sources) noexcept { sources_=sources;list_={};at_=0;hover_=false; }
    void Close() noexcept { sources_=nullptr; }
    bool Up() const noexcept { return sources_!=nullptr; }
    int At() const noexcept { return at_; }

    // 打开期间的一帧（按键与鼠标全归它）。
    void Frame(const Input& in,const bool (&press)[kKeyCount],const skin::Rect& area) noexcept {
        const unsigned was=list_.serial;
        sources_->Watch(&list_);
        if(list_.serial!=was)at_=list_.chosen>0 ? list_.chosen : 0;
        if(at_>=list_.count)at_=list_.count>0 ? list_.count-1 : 0;
        if(press[kCancel] || (in.pointer && press[kMouseRight])){Close();return;}
        const int dx=(press[kRight] ? 1 : 0)-(press[kLeft] ? 1 : 0);
        const int dy=(press[kDown] || press[kKeyS] ? 1 : 0)-(press[kUp] || press[kKeyW] ? 1 : 0);
        const int to=at_+dx+dy*kColumns;
        if((dx || dy) && to>=0 && to<list_.count)at_=to;
        bool use=press[kConfirm];
        if(in.pointer) {
            const bool moved=!hover_ || in.x!=x_ || in.y!=y_;
            hover_=true;x_=in.x;y_=in.y;
            for(int i=0;i<list_.count;++i) {
                if(!Tile(area,i).Contains(in.x,in.y))continue;
                if(moved || press[kMouseLeft])at_=i;
                use=use || press[kMouseLeft];
            }
        }
        if(use && list_.count && sources_->Share(list_.serial,at_))Close();
    }
    void Build(Layer& b,const skin::Rect& area) const noexcept {
        using hudtext::Tr;
        using hudtext::Tx;
        const float x=area.x0+24,w=area.W()-48;
        b.Say(Tr(Tx::discPickTitle),x,area.y0+24,26,skin::kText,Align::left,true,w);
        b.SayWrapped(Tr(Tx::discPickHelp),x,area.y0+66,19,skin::kTextDim,w,25,2);
        if(!list_.count)b.Say(Tr(list_.serial ? Tx::discPickNone : Tx::discPickWait),x,area.y0+144,22,skin::kText,Align::left,false,w);
        for(int i=0;i<list_.count;++i) {
            const skin::Rect r=Tile(area,i);
            const bool current=i==list_.chosen,live=list_.apps[i].live;
            skin::Button(&b.quads,r,current);
            b.Say(list_.apps[i].name,(r.x0+r.x1)*0.5f,r.y0+(live ? 19.f : 9.f),22,live || current ? skin::TextOn(current) : skin::kTextDim,
                  Align::centre,i==at_,r.W()-16);
            if(!live)b.Say(Tr(Tx::discPickSilent),(r.x0+r.x1)*0.5f,r.y0+37,16,current ? skin::TextOn(true) : skin::kTextDim,Align::centre,false,r.W()-16);
            if(i==at_)skin::Cursor(&b.quads,r);
        }
    }
    int Hints(const wchar_t* pick,const wchar_t* use,const wchar_t* back,uichrome::Key* out,int most) const noexcept {
        using uichrome::Caps;
        const uichrome::Key keys[3]={Caps(pick,L"\x271A",nullptr,L"\x2191\x2193\x2190\x2192",nullptr),
            Caps(use,L"A",nullptr,L"Enter",nullptr),Caps(back,L"B",nullptr,L"Esc",nullptr,true)};
        int n=0;
        for(int i=0;i<3 && n<most;++i)if(i==2 || list_.count)out[n++]=keys[i];
        return n;
    }
private:
    Sources* sources_=nullptr;
    disc_source::List list_{};
    int at_=0;
    bool hover_=false;
    float x_=0,y_=0;
};

}  // namespace crew::armory::look
