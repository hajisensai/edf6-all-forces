// The 整备 screen painted: armory_draw.h.
#include "armory_draw.h"
#include "ui_chrome.h"
#include "ui_fit.h"

namespace crew::armory {
namespace {
uitext::Align ToText(Align a) noexcept {
    return a==Align::centre ? uitext::Align::centre : a==Align::right ? uitext::Align::right : uitext::Align::left;
}
// A flat quad as its colours; a stock piece as its texture's part (nothing when the skin file is missing: ui_skin.h).
void PaintQuads(uigpu::Painter& paint,uitext::Labels& labels,const Layer& layer,int from,int to) noexcept {
    for(int i=from;i<to && i<layer.quads.n;++i) {
        const skin::Quad& q=layer.quads.q[i];
        if(q.piece==uiskin::Piece::none){paint.QuadColours(q.xy,q.argb);continue;}
        ID3D11ShaderResourceView* const t=labels.Skin(paint,uiskin::TextureIndex(q.piece,q.set));
        if(t)paint.Image(t,q.xy[0][0],q.xy[0][1],q.xy[3][0],q.xy[3][1],q.uv[0],q.uv[1],q.uv[2],q.uv[3],q.argb[0]);
    }
}
void PaintChrome(uigpu::Painter& paint,uitext::Labels& labels,const Chrome& c,int set,hudtext::Lang lang,
                 unsigned frame) noexcept {
    uichrome::Canvas canvas{paint,labels,lang,frame};
    canvas.set=set;
    if(c.top)uichrome::DrawTopBar(canvas,c.title,c.subtitle,c.right,c.kind);
    if(c.bottom) {
        uichrome::Key keys[uichrome::kMostKeys];
        for(int i=0;i<c.keys;++i)keys[i]=c.KeyOf(i);
        uichrome::DrawBottomBar(canvas,keys,c.keys);
    }
}
}  // namespace

void Paint(uigpu::Painter& paint,uitext::Labels& labels,const View& view,hudtext::Lang lang,unsigned frame) noexcept {
    if(!view.open)return;
    for(const Layer& layer:view.layer) {
        int from=0;
        const skin::Rect& h=layer.hole;
        if(h.W()>0 && h.H()>0 && layer.holeQuads>0) {
            // the background around the hole (the 3D preview, drawn before every UI layer, shows through it): the bands
            // above, below, left and right of it
            // (past the design space too: ui_fit.h kBleed)
            constexpr float kOut=uifit::kBleed,kFarX=skin::kWidth+kOut,kFarY=skin::kHeight+kOut;
            const skin::Rect bands[4]={{-kOut,-kOut,kFarX,h.y0},{-kOut,h.y1,kFarX,kFarY},{-kOut,h.y0,h.x0,h.y1},
                                       {h.x1,h.y0,kFarX,h.y1}};
            for(const skin::Rect& b:bands) {
                if(b.W()<=0 || b.H()<=0)continue;
                paint.Clip(b.x0,b.y0,b.x1,b.y1);
                PaintQuads(paint,labels,layer,0,layer.holeQuads);
            }
            paint.Unclip();
            from=layer.holeQuads;
        }
        if(&layer==&view.layer[0] && (view.chrome.top || view.chrome.bottom)) {
            // the bars over the background (quads [0, at)), under what sits on them
            const int at=view.chrome.at>from ? view.chrome.at : from;
            PaintQuads(paint,labels,layer,from,at);
            PaintChrome(paint,labels,view.chrome,view.theme.set,lang,frame);
            from=at;
        }
        PaintQuads(paint,labels,layer,from,layer.quads.n);
        // the texts that yield last: what the others drew first (their drawn edges, Text::yieldTo)
        static Edge drawn[Layer::kTextMost];   // render thread only
        static hudtext::Lang font[Layer::kTextMost];
        for(int i=0,n;i<layer.nt;i=n) {   // a text and the rows it goes on in: one font
            hudtext::Lang one=lang;
            for(n=i;n==i || (n<layer.nt && layer.texts[n].goesOn);++n)one=labels.LangFor(layer.texts[n].s,one);
            for(int k=i;k<n;++k)font[k]=one;
        }
        for(int pass=0;pass<2;++pass)
            for(int i=0;i<layer.nt;++i) {
                const Text& t=layer.texts[i];
                const bool yields=t.yieldTo>=0 && t.yieldTo<layer.nt && t.yieldTo!=i;
                if(yields!=(pass==1))continue;
                drawn[i]=Edge{};
                if(!t.s[0])continue;
                uitext::Fit fit;
                fit.maxW=yields ? RoomBeside(t,drawn[t.yieldTo]) : t.maxW;
                if(yields && drawn[t.yieldTo].on && !(fit.maxW>0.f))continue;   // no room left beside it
                fit.size2=t.size2;fit.rowY[0]=t.rowY[0];fit.rowY[1]=t.rowY[1];
                const float y=t.mid ? t.y-labels.Get(paint,t.s,t.size,t.bold,font[i],frame).h*0.5f : t.y;
                const uitext::Label l=labels.DrawFit(paint,t.s,t.x,y,t.size,t.argb,ToText(t.align),t.bold,font[i],frame,fit);
                drawn[i]=EdgeOf(t,l.w);
            }
    }
}
}  // namespace crew::armory
