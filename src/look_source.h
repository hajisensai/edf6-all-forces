#pragma once
// 外观页「共享唱片」的来源选择：代替外观页右栏的一层，列出正在发声的应用。选中一项 = 装备唱片并以它为来源；返回什么都不改。
// 没有来源就装备不上唱片。纯逻辑，运行时接 src/disc_ui.h，离线测试 tests/look_source_test.cpp 接假的。列表在别的线程上刷新，
// 条目位置在打开期间不变（disc_source.h），焦点下的应用不会在按下的瞬间换成另一个。
#include "armory_logic.h"
#include "armory_ui.h"
#include "disc_source_logic.h"
#include "hudtext.h"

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
    // `area` 的底边是返回按钮。
    static skin::Rect Back(const skin::Rect& area) noexcept { return skin::Rect{area.x0,area.y1-48,area.x0+242,area.y1}; }
    static skin::Rect Tile(const skin::Rect& area,int i) noexcept {
        const float w=(area.W()-8)/kColumns,x=area.x0+static_cast<float>(i%kColumns)*(w+8),y=area.y0+134+static_cast<float>(i/kColumns)*72;
        return skin::Rect{x,y,x+w,y+64};
    }
    void Open(Sources* sources) noexcept { sources_=sources;list_={}; }
    void Close() noexcept { sources_=nullptr; }
    bool Up() const noexcept { return sources_!=nullptr; }
    int Count() const noexcept { return list_.count; }
    // 列表跟着刷新；刚有内容时返回焦点该去的一项（现在的来源，没有就是第一项），平时 -1。
    int Follow() noexcept {
        const bool empty=list_.count==0;
        sources_->Watch(&list_);
        return empty && list_.count>0 ? (list_.chosen>0 && list_.chosen<list_.count ? list_.chosen : 0) : -1;
    }
    // 第 i 项：成了就关上。
    bool Use(int i) noexcept {
        if(i<0 || i>=list_.count || !sources_->Share(list_.serial,i))return false;
        Close();
        return true;
    }
    void Spots(focus::Spots* out,const skin::Rect& area,int id,int back,unsigned char zone) const noexcept {
        for(int i=0;i<list_.count;++i)out->Add(id+i,Tile(area,i),zone);
        out->Add(back,Back(area),zone);
    }
    void Build(Layer& b,const skin::Rect& area,const focus::Focus& f,int id,int back) const noexcept {
        using hudtext::Tr;
        using hudtext::Tx;
        const float x=area.x0,w=area.W();
        ui::Say(b,Tr(Tx::discPickTitle),x,area.y0+18,ui::kHead,skin::kText,Align::left,w);
        b.SayWrapped(Tr(Tx::discPickHelp),x,area.y0+44,ui::kSmall,skin::kTextDim,w,24,3);
        if(!list_.count)b.SayWrapped(Tr(list_.serial ? Tx::discPickNone : Tx::discPickWait),x,area.y0+144,ui::kBody,skin::kText,w,28,3);
        for(int i=0;i<list_.count;++i) {
            const skin::Rect r=Tile(area,i);
            const bool current=i==list_.chosen,live=list_.apps[i].live;
            ui::Chip(b,r,L"",current,f.Of(id+i));
            const std::uint32_t ink=current ? ui::kOnAccent : skin::kText;
            ui::Say(b,list_.apps[i].name,ui::MidX(r),live ? ui::MidY(r) : r.y0+22,ui::kBody,ink,Align::centre,r.W()-16);
            if(!live)ui::Say(b,Tr(Tx::discPickSilent),ui::MidX(r),r.y0+46,ui::kSmall,current ? ui::kOnAccent : skin::kTextDim,Align::centre,r.W()-16);
        }
        ui::Button(b,Back(area),EDF_TR(L"返回"),ui::Kind::ghost,f.Of(back));
    }
private:
    Sources* sources_=nullptr;
    disc_source::List list_{};
};

}  // namespace crew::armory::look
