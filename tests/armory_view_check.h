#pragma once
// 一帧整备画面（armory_logic.h View）的可读性检查：每段文字的底色按画的次序合成出来算对比度，字宽按「全角一个字高、
// 半角 0.56 个字高」估，查越界、截断和互相压住。不依赖字体文件，结果每台机器一样。tests/armory_walk_test.cpp 用。
#include "../src/text_fit.h"
#include "../src/armory_logic.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace armorycheck {
namespace ar=crew::armory;
namespace skin=crew::armory::skin;

struct Rgb { double r=0,g=0,b=0; };
inline Rgb Of(std::uint32_t c) noexcept { return Rgb{((c>>16)&255)/255.0,((c>>8)&255)/255.0,(c&255)/255.0}; }
inline Rgb Over(const Rgb& under,const Rgb& c,double a) noexcept {
    return Rgb{under.r+(c.r-under.r)*a,under.g+(c.g-under.g)*a,under.b+(c.b-under.b)*a};
}
inline double Luminance(const Rgb& c) noexcept {
    const auto lin=[](double v){ return v<=0.04045 ? v/12.92 : std::pow((v+0.055)/1.055,2.4); };
    return 0.2126*lin(c.r)+0.7152*lin(c.g)+0.0722*lin(c.b);
}
inline double Contrast(const Rgb& a,const Rgb& b) noexcept {
    const double x=Luminance(a),y=Luminance(b);
    return ((std::max)(x,y)+0.05)/((std::min)(x,y)+0.05);
}
// (x, y) 在四边形里：它的颜色（三角 TL TR BL / TR BL BR，角上的颜色按重心插值）和不透明度。
inline bool Hit(const skin::Quad& q,float x,float y,Rgb* c,double* a) noexcept {
    static constexpr int kTri[2][3]={{0,1,2},{1,2,3}};
    for(const auto& t:kTri){
        const float* p[3]={q.xy[t[0]],q.xy[t[1]],q.xy[t[2]]};
        const double d=(p[1][1]-p[2][1])*(p[0][0]-p[2][0])+(p[2][0]-p[1][0])*(p[0][1]-p[2][1]);
        if(std::fabs(d)<1e-6)continue;
        const double u=((p[1][1]-p[2][1])*(x-p[2][0])+(p[2][0]-p[1][0])*(y-p[2][1]))/d;
        const double v=((p[2][1]-p[0][1])*(x-p[2][0])+(p[0][0]-p[2][0])*(y-p[2][1]))/d,w=1-u-v;
        if(u<-1e-6 || v<-1e-6 || w<-1e-6)continue;
        const double k[3]={u,v,w};
        Rgb s{};double sa=0;
        for(int i=0;i<3;++i){const Rgb o=Of(q.argb[t[i]]);s.r+=o.r*k[i];s.g+=o.g*k[i];s.b+=o.b*k[i];sa+=k[i]*((q.argb[t[i]]>>24)/255.0);}
        *c=s;*a=sa;
        return true;
    }
    return false;
}
// (x, y) 处文字的底色。`through`：3D 洞后面的颜色（洞里没有底）。
inline Rgb Ground(const ar::Layer& l,float x,float y,const Rgb& base,const Rgb& through) noexcept {
    const bool hole=l.hole.W()>0 && l.hole.Contains(x,y);
    Rgb at=hole ? through : base;
    for(int i=hole ? l.holeQuads : 0;i<l.quads.n;++i){
        Rgb c;double a;
        if(Hit(l.quads.q[i],x,y,&c,&a))at=Over(at,c,a);
    }
    return at;
}
inline double WidthOf(const wchar_t* s,double size) noexcept {
    double w=0;
    for(;*s;++s)w+=*s>=0x2E80 ? 1.0 : 0.56;
    return w*size;
}
// 一行字最多缩到多少（src/text_fit.h：比例和最小字号都不能破），再长就被截断。
inline double Least(float size) noexcept { return crew::textfit::MinSizeOf(size)/size; }
struct Laid { skin::Rect r{}; double scale=1; bool on=false; };   // 画出来的框、缩到多少
inline std::vector<Laid> LayOut(const ar::Layer& l) {
    std::vector<Laid> out(static_cast<std::size_t>(l.nt));
    for(int pass=0;pass<2;++pass)
        for(int i=0;i<l.nt;++i){
            const ar::Text& t=l.texts[i];
            const bool yields=t.yieldTo>=0 && t.yieldTo<l.nt && t.yieldTo!=i;
            if(yields!=(pass==1) || !t.s[0])continue;
            const double natural=WidthOf(t.s,t.size);
            double room=t.maxW;
            if(yields){
                const Laid& o=out[static_cast<std::size_t>(t.yieldTo)];
                room=ar::RoomBeside(t,ar::Edge{o.on,o.r.x0,o.r.x1});
                if(o.on && !(room>0)){out[static_cast<std::size_t>(i)].scale=0;continue;}
            }
            Laid& me=out[static_cast<std::size_t>(i)];
            me.scale=room>0 && natural>room ? room/natural : 1;
            const float w=static_cast<float>(natural*me.scale),h=t.size*static_cast<float>(me.scale<Least(t.size) ? Least(t.size) : me.scale);
            const ar::Edge e=ar::EdgeOf(t,w);
            const float y=t.mid ? t.y-h*0.5f : t.y;
            me.r=skin::Rect{e.x0,y,e.x1,y+h};
            me.on=true;
        }
    return out;
}
inline std::string Utf8(const wchar_t* s) {
    std::string o;
    for(;*s;++s){
        const unsigned c=static_cast<unsigned>(*s);
        if(c<0x80)o+=static_cast<char>(c);
        else if(c<0x800){o+=static_cast<char>(0xC0|(c>>6));o+=static_cast<char>(0x80|(c&63));}
        else{o+=static_cast<char>(0xE0|(c>>12));o+=static_cast<char>(0x80|((c>>6)&63));o+=static_cast<char>(0x80|(c&63));}
    }
    return o;
}
// 玩家起的名字、武器和模型的长名可以截断，界面自己的词不行。
struct Rules { double contrast=4.5; bool (*mayCut)(const wchar_t*)=nullptr; std::uint32_t off=0; };
// 一层画面的毛病，一条一句。
inline void Check(const ar::Layer& l,const Rgb& base,const Rules& k,std::vector<std::string>* bad) {
    char line[512];
    if(l.quads.dropped || l.droppedTexts){std::snprintf(line,sizeof(line),"overflow: %d quads %d texts dropped",l.quads.dropped,l.droppedTexts);bad->push_back(line);}
    const std::vector<Laid> laid=LayOut(l);
    for(int i=0;i<l.nt;++i){
        const Laid& a=laid[static_cast<std::size_t>(i)];
        const ar::Text& t=l.texts[i];
        if(!t.s[0])continue;
        const std::string s=Utf8(t.s);
        const bool cut=k.mayCut && k.mayCut(t.s);
        if(a.scale<Least(t.size)-1e-3 && !cut){std::snprintf(line,sizeof(line),"cut: \"%s\" needs %.0f%% of its width",s.c_str(),a.scale*100);bad->push_back(line);}
        if(!a.on)continue;
        if(a.r.x0<0 || a.r.y0<0 || a.r.x1>skin::kWidth || a.r.y1>crew::uichrome::kFootTop+2.f){
            std::snprintf(line,sizeof(line),"outside: \"%s\" %.0f,%.0f..%.0f,%.0f",s.c_str(),a.r.x0,a.r.y0,a.r.x1,a.r.y1);bad->push_back(line);
        }
        if(k.off!=t.argb){
            double least=99;
            for(const std::uint32_t through:{0xFFD8D8D0u,0xFF101010u})
                for(const float u:{0.02f,0.5f,0.98f}){
                    const Rgb g=Ground(l,a.r.x0+a.r.W()*u,(a.r.y0+a.r.y1)*0.5f,base,Of(through));
                    least=(std::min)(least,Contrast(Over(g,Of(t.argb),(t.argb>>24)/255.0),g));
                }
            if(least<k.contrast){std::snprintf(line,sizeof(line),"contrast %.2f: \"%s\" at %.0f,%.0f",least,s.c_str(),a.r.x0,a.r.y0);bad->push_back(line);}
        }
        for(int j=i+1;j<l.nt;++j){
            const Laid& b=laid[static_cast<std::size_t>(j)];
            if(!b.on)continue;
            const float w=(std::min)(a.r.x1,b.r.x1)-(std::max)(a.r.x0,b.r.x0),h=(std::min)(a.r.y1,b.r.y1)-(std::max)(a.r.y0,b.r.y0);
            if(w>1.f && h>2.f){std::snprintf(line,sizeof(line),"texts overlap: \"%s\" and \"%s\" at %.0f,%.0f",s.c_str(),Utf8(l.texts[j].s).c_str(),b.r.x0,b.r.y0);bad->push_back(line);}
        }
    }
}
}  // namespace armorycheck
