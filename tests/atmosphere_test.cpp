#include "../src/gpufx/atmosphere.h"
#include <cstdio>
#include "../src/gpufx/history_transition.h"
int main(){
    using crew::gpufx::history::Sequence;
    Sequence seq{};
    const float pivot[]={10,20,30},hit[]={40,50,60};
    auto fog=[&]{return seq.Fade(10,14,2,2,2,1,5);};
    if(seq.Cue(L"BE013_063",9) || fog())return 10;
    seq.Track(1,pivot);
    seq.Position(2,hit);
    if(seq.frame.origin[0]!=10 || seq.Cue(L"BE013_064",9) || fog())return 11;
    seq.Position(1,hit);
    if(!seq.Cue(L"BE013_063",9) || seq.frame.origin[0]!=40)return 12;
    seq.Advance(9);
    if(seq.frame.transition>=0 || !fog() || seq.Fade(11,16,1,0,0,1,5))return 13;
    if(!seq.Fade(10,16,1,0,0,1,5) || seq.frame.transition>=0)return 14;
    if(!seq.Fade(10,13,-10,0,0,1,2) || seq.frame.transition!=0 || fog())return 15;
    seq.Advance(6);seq.Show(20,2);
    if(seq.frame.handOff>=0 || seq.frame.transition!=6)return 16;
    seq.Show(25,2);seq.Advance(2);
    if(seq.frame.age>=0 || seq.Cue(L"BE013_063",9))return 17;
    seq={};if(fog() || seq.frame.age>=0)return 18;
    float g[25]{},w[25]{};
    g[12]=-0.12f;
    atmosphere::PuddleWaterLevel<5>(g,w);
    if(w[12]!=0)return 1;
    g[13]=g[14]=-0.12f;
    atmosphere::PuddleWaterLevel<5>(g,w);
    if(w[12]!=g[12])return 2;
    g[13]=NAN;
    atmosphere::PuddleWaterLevel<5>(g,w);
    if(w[12]!=g[12])return 3;
    g[13]=g[14]=0;g[6]=g[0]=-0.12f;
    atmosphere::PuddleWaterLevel<5>(g,w);
    if(w[12]!=g[12])return 5;
    for(int i=0;i<25;++i)g[i]=float(i)*0.01f;
    atmosphere::PuddleWaterLevel<5>(g,w);
    for(int i=0;i<25;++i)if(w[i]!=g[i])return 4;
    int low=999,high=0;
    for(int i=0;i<600;++i){
        int n=0;
        atmosphere::Shower(float(i)/60,[&](float x,float y,float z,float tx,float ty,float tz,float r,float a){
            if(!(y>=20 && ty>y && r>0 && a>0 && a<=1 && std::isfinite(x+z+tx+tz)))n=-10000;
            ++n;
        });
        low=(std::min)(low,n);high=(std::max)(high,n);
    }
    std::printf("10 s shower: %d..%d simultaneous streaks\n",low,high);
    return low<4 || low==high;
}
