// The ground guns' War Thunder layers offline (src/sound_event.h, played by vehsound.cpp): the curves are straight in
// dB and geometric in Hz between their points and held past them; near a gun its shot, its own recording, its metal and
// its bass are heard and the far layers are not; far off the far recording and the ground's bump are, the near ones
// not; past 500 m 6 dB down a doubling; the whole event quieter the farther; the low layer alone goes to the LFE; every layer names
// a recording group of the set; the variants never repeat back to back and all come round; the machine guns' tails are
// the rounds' 6 dB down, the fast guns the MG42's grains. The explosions: their tiers by blast radius, the near layers
// near and the far ones far, the rumble alone to the LFE, no Doppler, a bomb carrying farthest; the voice budgets.
// The flybys: the calibres, the crack only supersonic, the chances, the 120 m limit; the closest point; where a round
// lands; the incoming whistle by where it lands. The autocannons: between the M2 and the 75 mm by their calibre with no
// step, their low end heavier and lower the bigger, each round cut to its time, the echo's layers and its length.
//
//   cmake --build build --target sound_event_check && build\sound_event_check.exe
#include "../src/sound_event.h"
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <cstring>

namespace {
using namespace crew::wtevent;
int failures=0;
void Check(bool ok,const char* what) {
    std::printf("%s  %s\n",ok ? "ok  " : "FAIL",what);
    if(!ok)++failures;
}
bool Near(float a,float b,float eps=1e-3f) { return std::fabs(a-b)<=eps*(1.0f+std::fabs(b)); }

bool Has(const Heard* h,int n,int clip) {
    for(int i=0;i<n;++i)if(h[i].clip==clip)return true;
    return false;
}
float GainOf(const Heard* h,int n,int clip) {
    for(int i=0;i<n;++i)if(h[i].clip==clip)return h[i].gain;
    return 0.0f;
}
float Power(const Event& e,float d) {
    Heard h[kMostLayers];
    const int n=Hear(e,d,h);
    float p=0.0f;
    for(int i=0;i<n;++i)p+=h[i].gain*h[i].gain;
    return p;
}

void Curves() {
    Check(Near(At(kShot,0.0f),6.0f) && Near(At(kShot,350.0f),-37.0f) && Near(At(kShot,5000.0f),-80.0f) &&
              Near(At(kShot,-3.0f),6.0f),"a gain curve: straight in dB, held past its ends");
    Check(Near(At(kFar,93.2203f),8.0f) && At(kFar,50.0f)<At(kFar,93.0f) && At(kFar,1000.0f)<At(kFar,200.0f),
          "the far layer: rising to 93 m, falling to 2000 m");
    Check(Near(At(kOpen,123.0f),0.0f) && Near(CutoffAt(kOpen,123.0f),24000.0f),"no curve: 0 dB, no low-pass");
    Check(Near(CutoffAt(kCannonEq,500.0f),std::sqrt(22000.0f*20.0f)) && Near(CutoffAt(kCannonEq,3000.0f),20.0f),
          "a cutoff curve: geometric between its points, held past them");
    Check(Near(CutoffAt(kMgFarEq,1000.0f),3500.0f) && CutoffAt(kMgFarEq,1500.0f)<3500.0f,"the MG far EQ: 3.5 kHz at 1 km, lower on");
}

void Layers() {
    const Event* all[]={&kMedium,&kTank,&kHeavy,&kHowitzer,&kM2.round,&kM2.last,&kMg42.round,&kMg42.last};
    bool clips=true,subs=true,times=true;
    for(const Event* e : all) {
        clips=clips && e->layers>0 && e->layers<=kMostLayers;
        for(int i=0;i<e->layers;++i) {
            const Layer& l=e->layer[i];
            clips=clips && l.clip>=0 && l.clip<crew::wt::kCount && crew::wt::kVariants[l.clip]>0;
            subs=subs && (l.sub==(l.clip==crew::wt::k_sub));
            times=times && l.after>=0.0f && l.after<1.0f;
        }
    }
    Check(clips,"every layer names a recording group of the set");
    Check(subs,"only the sub layer goes to the LFE");
    Check(times,"every layer starts within a second of the shot");
}

void Distances() {
    const Event* cannons[]={&kMedium,&kTank,&kHeavy,&kHowitzer};
    const int close[]={crew::wt::k_close_75,crew::wt::k_close_122,crew::wt::k_close_128,crew::wt::k_close_150};
    const int farOne[]={crew::wt::k_far_75,crew::wt::k_far_122,crew::wt::k_far_128,crew::wt::k_far_150};
    bool nearOk=true,farOk=true,beyond=true,falling=true,finite=true,loud=true;
    for(int k=0;k<4;++k) {
        const Event& e=*cannons[k];
        Heard h[kMostLayers];
        int n=Hear(e,10.0f,h);
        nearOk=nearOk && Has(h,n,close[k]) && Has(h,n,crew::wt::k_metal) && Has(h,n,crew::wt::k_bass) && Has(h,n,crew::wt::k_sub) &&
               !Has(h,n,farOne[k]) && !Has(h,n,crew::wt::k_bump_med) && !Has(h,n,crew::wt::k_bump_big);
        float most=0.0f;
        for(int i=0;i<n;++i){finite=finite && std::isfinite(h[i].gain) && h[i].gain>0.0f && std::isfinite(h[i].cutoff);most=std::fmax(most,h[i].gain);}
        loud=loud && most>0.5f && most<4.0f;   // about full scale near the gun (kTrimDb; the 150's Close track +10)
        const float closeNear=GainOf(h,n,close[k]);
        n=Hear(e,400.0f,h);
        farOk=farOk && Has(h,n,farOne[k]) && (Has(h,n,crew::wt::k_bump_med) || Has(h,n,crew::wt::k_bump_big)) &&
              !Has(h,n,crew::wt::k_metal) && !Has(h,n,crew::wt::k_bass) && GainOf(h,n,close[k])<closeNear*0.1f;
        n=Hear(e,1500.0f,h);
        farOk=farOk && Has(h,n,farOne[k]) && !Has(h,n,close[k]);
        beyond=beyond && Near(Power(e,2000.0f),Power(e,1000.0f)*0.25f,0.02f) && Hear(e,1e6f,h)==0;
        for(float d=100.0f;d<2000.0f;d+=50.0f)falling=falling && Power(e,d+50.0f)<Power(e,d);
    }
    Check(nearOk,"10 m from a gun: its own recording, the metal, the bass and the sub; no far layer, no bump");
    Check(loud,"near a gun its loudest layer is about full scale, every gain finite");
    Check(farOk,"400 m and 1500 m off: the far recording (and the bump), the near layers gone");
    Check(beyond,"past 500 m: 6 dB down a doubling, nothing at 1000 km");
    Check(falling,"from 100 m on, the farther the quieter");
    Heard h[kMostLayers];
    const int n=Hear(kTank,300.0f,h);
    float closeCut=0.0f,farCut=0.0f;
    for(int i=0;i<n;++i){if(h[i].clip==crew::wt::k_close_122)closeCut=h[i].cutoff;if(h[i].clip==crew::wt::k_far_122)farCut=h[i].cutoff;}
    Check(closeCut>0.0f && closeCut<4000.0f && farCut>closeCut,"300 m off: the close recording dulled by WT's EQ, the far one by the air");
    Check(Near(Doppler(kTank,1.2f),1.1f) && Near(Doppler(kTank,NAN),1.0f),"half the Doppler shift");
}

void Machine() {
    Check(&MgFor(2.0f)==&kMg42 && &MgFor(6.0f)==&kM2 && &MgFor(0.0f)==&kM2,"a fast gun the MG42's grains, a slower one the M2's");
    Check(Near(kM2.last.db,kM2.round.db-6.0f) && Near(kMg42.last.db,kMg42.round.db-6.0f),"the tails: the rounds' 6 dB down");
    Heard h[kMostLayers];
    int n=Hear(kM2.round,20.0f,h);
    Check(n==2,"20 m from an M2: its close and far grains");
    n=Hear(kM2.round,600.0f,h);
    Check(n==1 && h[0].clip==crew::wt::k_m2_far,"600 m off: the far grain alone");
}

void Autocannons() {
    namespace w=crew::wt;
    bool clips=true,subs=true,cut=true,smooth=true,heavier=true,lower=true,finite=true;
    const auto of=[](const Event& e,int clip,bool sub)->const Layer& {
        for(int i=0;i<e.layers;++i)if(e.layer[i].clip==clip && e.layer[i].sub==sub)return e.layer[i];
        return e.layer[0];
    };
    for(float mm=20.0f;mm<=40.0f;mm+=0.25f) {
        const Event e=Autocannon(mm,0.1f),up=Autocannon(mm+0.25f,0.1f),tail=AutocannonTail(mm);
        int lows=0;
        for(const Event* v:{&e,&tail})for(int i=0;i<v->layers;++i) {
            const Layer& l=v->layer[i];
            clips=clips && l.clip>=0 && l.clip<w::kCount && w::kVariants[l.clip]>0;
            finite=finite && std::isfinite(l.db) && l.ratio>0.4f && l.ratio<4.0f;
            lows+=l.sub;
        }
        for(int i=0;i<e.layers;++i) {
            cut=cut && Near(e.layer[i].play,0.1f*kRoundRing);
            smooth=smooth && std::fabs(e.layer[i].db-up.layer[i].db)<0.3f && std::fabs(e.layer[i].ratio/up.layer[i].ratio-1.0f)<0.01f;
        }
        subs=subs && lows==1 && of(e,w::k_ex_sub,true).sub;
        for(const bool sub:{false,true})heavier=heavier && of(up,w::k_ex_sub,sub).db>of(e,w::k_ex_sub,sub).db;
        for(const int c:{w::k_m2_close,w::k_shot_mid,w::k_m2_far,w::k_ex_sub})lower=lower && of(up,c,false).ratio<of(e,c,false).ratio;
    }
    Check(clips && finite,"20-40 mm: every layer a recording group, its level and rate finite");
    Check(subs,"...one low layer to the LFE");
    Check(cut,"...every layer cut to the round's time");
    Check(smooth,"...no step anywhere between two calibres a quarter mm apart");
    Check(heavier && lower,"...the bigger the heavier its low end and the lower its pitch");
    Heard h[kMostLayers];
    int n=Hear(Autocannon(35.0f,0.1f),10.0f,h);
    Check(Has(h,n,w::k_m2_close) && Has(h,n,w::k_shot_mid) && Has(h,n,w::k_ex_sub) && Has(h,n,w::k_dull_small),"10 m off: crack, shot, low end and metal");
    n=Hear(Autocannon(35.0f,0.1f),400.0f,h);
    Check(Has(h,n,w::k_m2_far) && !Has(h,n,w::k_m2_close) && !Has(h,n,w::k_dull_small),"400 m off: the far grain, the near ones and the metal gone");
    for(int i=0;i<kM2.round.layers;++i)cut=cut && kM2.round.layer[i].play==0.0f;
    for(int i=0;i<kTank.layers;++i)cut=cut && kTank.layer[i].play==0.0f;
    Check(cut,"the other guns' recordings played whole");
}

void Blasts() {
    namespace w=crew::wt;
    Check(BlastTier(0.0f)==Blast::minor && BlastTier(2.9f)==Blast::minor && BlastTier(3.0f)==Blast::shell &&
              BlastTier(7.9f)==Blast::shell && BlastTier(8.0f)==Blast::art && BlastTier(15.9f)==Blast::art &&
              BlastTier(16.0f)==Blast::bomb && BlastTier(80.0f)==Blast::bomb && BlastTier(NAN)==Blast::minor,
          "the tiers by blast radius: under 3 m, 3-8, 8-16, 16 on");
    const Event* all[]={&kBlastSmall,&kBlastMid,&kBlastBig,&kBlastHeavy};
    bool clips=true,subs=true,times=true,still=true,far=true;
    for(const Event* e : all) {
        clips=clips && e->layers>0 && e->layers<=kMostLayers;
        int lows=0;
        for(int i=0;i<e->layers;++i) {
            const Layer& l=e->layer[i];
            clips=clips && l.clip>=0 && l.clip<w::kCount && w::kVariants[l.clip]>0;
            lows+=l.sub;
            subs=subs && (l.sub==(l.clip==w::k_ex_sub));
            times=times && l.after>=0.0f && l.after<2.0f;
        }
        subs=subs && lows==1;
        still=still && e->doppler==0.0f;
        far=far && e->hold==kBlastHold;
    }
    Check(clips,"an explosion's every layer names a recording group of the set");
    Check(subs,"an explosion's rumble alone goes to the LFE, one a tier");
    Check(times,"an explosion's layers start within 2 s of it (the debris last)");
    Check(still && far,"an explosion stands still (no Doppler) and its curves run to 5000 m");
    Heard h[kMostLayers];
    int n=Hear(kBlastMid,20.0f,h);
    float most=0.0f;
    for(int i=0;i<n;++i)most=std::fmax(most,h[i].gain);
    Check(Has(h,n,w::k_ex_attack) && Has(h,n,w::k_ex_sweet) && Has(h,n,w::k_debris_small) && Has(h,n,w::k_ex_sub) &&
              !Has(h,n,w::k_ex_attack_far) && most>1.0f && most<4.0f,
          "20 m from a shell's: the attack, the sweetener, the debris and the rumble, near +9 dB; no far attack");
    const float nearCut=h[0].cutoff;
    n=Hear(kBlastMid,600.0f,h);
    Check(Has(h,n,w::k_ex_attack_far) && Has(h,n,w::k_ex_body) && !Has(h,n,w::k_debris_small) &&
              GainOf(h,n,w::k_ex_attack_far)>GainOf(h,n,w::k_ex_attack),
          "600 m off: the far attack over the near one, the body; the debris gone");
    float farCut=0.0f;
    for(int i=0;i<n;++i)if(h[i].clip==w::k_ex_attack)farCut=h[i].cutoff;
    Check(farCut>0.0f && farCut<nearCut,"far off the low-pass is lower");
    n=Hear(kBlastSmall,500.0f,h);
    Check(!Has(h,n,w::k_xs_close) && !Has(h,n,w::k_xs_far),"a small one is gone by 400 m (but its rumble)");
    n=Hear(kBlastBig,30.0f,h);
    Check(!Has(h,n,w::k_ex_sweet) && Has(h,n,w::k_art_attack),"an artillery shell's sweetener only from 50 m");
    n=Hear(kBlastBig,300.0f,h);
    Check(Has(h,n,w::k_ex_sweet) && Has(h,n,w::k_art_attack_far) && Has(h,n,w::k_art_body),"300 m off a shell: the sweetener, the far attack, the body");
    n=Hear(kBlastHeavy,3000.0f,h);
    Check(Has(h,n,w::k_bomb_far) && Has(h,n,w::k_ex_sub),"3 km from a bomb: its far body and its rumble");
    Check(Power(kBlastHeavy,2000.0f)>Power(kBlastMid,2000.0f)*10.0f,"a bomb carries farther than a shell");
    Check(Near(Power(kBlastHeavy,10000.0f),Power(kBlastHeavy,5000.0f)*0.25f,0.02f) && Hear(kBlastHeavy,1e7f,h)==0,
          "past 5000 m: 6 dB down a doubling, nothing at 10 000 km");
    // The budgets.
    const Budget b{3,0.06f,3.0f};
    const float none[3]={1e9f,1e9f,1e9f},d0[3]={0.0f,0.0f,0.0f};
    Check(BudgetSlot(b,100.0f,none,d0,3)==0,"no explosion yet: the first place");
    const float young[3]={0.01f,1.0f,1e9f},dy[3]={50.0f,60.0f,0.0f};
    Check(BudgetSlot(b,100.0f,young,dy,3)==-1,"within the cooldown of the last: not heard");
    const float live[3]={0.5f,1.0f,2.0f},dl[3]={50.0f,300.0f,100.0f};
    Check(BudgetSlot(b,400.0f,live,dl,3)==-1 && BudgetSlot(b,200.0f,live,dl,3)==1,
          "the budget full: farther than all of them not heard, nearer takes the farthest's place");
    const float spent[3]={0.5f,4.0f,2.0f};
    Check(BudgetSlot(b,400.0f,spent,dl,3)==1,"a spent one's place is free");
}

void Flybys() {
    namespace w=crew::wt;
    Check(CalibreOf(0.0f)==Calibre::rifle && CalibreOf(NAN)==Calibre::rifle && CalibreOf(1.0f)==Calibre::light &&
              CalibreOf(3.0f)==Calibre::medium && CalibreOf(8.0f)==Calibre::heavy,
          "a round's calibre by its blast radius: none a bullet, under 3 m light, 3-8 medium, 8 on heavy");
    const float hit[4]={0.0f,0.0f,0.0f,0.0f},miss[4]={0.99f,0.99f,0.99f,0.99f};
    Heard h[4];
    int n=HearPass(kPassRifle,5.0f,900.0f,hit,h);
    Check(n==3 && Has(h,n,w::k_crack_bullet) && Has(h,n,w::k_bypass_bullet) && Has(h,n,w::k_whiz_small),
          "a rifle round at 900 m/s 5 m off: its crack, bypass and whiz");
    n=HearPass(kPassRifle,5.0f,300.0f,hit,h);
    Check(!Has(h,n,w::k_crack_bullet) && Has(h,n,w::k_bypass_bullet),"under 600 m/s: no crack (subsonic), the bypass still");
    n=HearPass(kPassMedium,5.0f,450.0f,hit,h);
    Check(Has(h,n,w::k_crack_mid) && Has(h,n,w::k_whiz),"a 50-150 mm shell cracks from 400 m/s; the shells' whiz near");
    n=HearPass(kPassMedium,30.0f,450.0f,hit,h);
    Check(!Has(h,n,w::k_whiz) && Has(h,n,w::k_crack_mid),"the shells' whiz gone by 20 m off");
    Check(HearPass(kPassRifle,5.0f,900.0f,miss,h)==0,"the chances: none rolled, none heard");
    Check(HearPass(kPassHeavy,kPassbyFar+1.0f,900.0f,hit,h)==0,"past 120 m from its path: nothing");
    n=HearPass(kPassHeavy,2.0f,900.0f,hit,h);
    const float nearGain=GainOf(h,n,w::k_crack_big);
    n=HearPass(kPassHeavy,100.0f,900.0f,hit,h);
    Check(nearGain>GainOf(h,n,w::k_crack_big) && GainOf(h,n,w::k_crack_big)>0.0f,"a crack farther off is quieter");
    bool clips=true;
    const Passby* passbys[]={&kPassRifle,&kPassLight,&kPassMedium,&kPassHeavy};
    for(const Passby* p:passbys)
        for(int i=0;i<p->layers;++i)clips=clips && p->pass[i].clip>=0 && p->pass[i].clip<w::kCount && w::kVariants[p->pass[i].clip]>0;
    Check(clips,"a passby's every layer names a recording group of the set");
    // The closest point.
    float t=0.0f,m=0.0f;
    const float r[3]={-100.0f,10.0f,0.0f},v[3]={1000.0f,0.0f,0.0f};
    Check(Closest(r,v,&t,&m) && Near(t,0.1f) && Near(m,10.0f),"100 m short at 1000 m/s, 10 m to the side: closest in 0.1 s, 10 m off");
    const float gone[3]={100.0f,10.0f,0.0f};
    Check(Closest(gone,v,&t,&m) && t<0.0f,"one past: its closest behind it");
    const float still[3]={0.0f,0.0f,0.0f};
    Check(!Closest(r,still,&t,&m),"a still round never comes closer");
    // Where it lands.
    const float pos[3]={0.0f,200.0f,0.0f},down[3]={50.0f,-100.0f,0.0f},g[3]={0.0f,-9.8f,0.0f},flat[3]={0.0f,0.0f,0.0f};
    float at[3];
    Check(Lands(pos,down,flat,0.0f,&t,at) && Near(t,2.0f) && Near(at[0],100.0f),"200 m up at 100 m/s down: lands in 2 s, 100 m on");
    Check(Lands(pos,down,g,0.0f,&t,at) && t>1.6f && t<2.0f && Near(at[1],0.0f,1e-2f),"with gravity: sooner, on the ground");
    const float up[3]={0.0f,50.0f,0.0f};
    Check(Lands(pos,up,g,0.0f,&t,at) && t>10.0f,"thrown up: lands on its way down");
    Check(!Lands(pos,up,flat,0.0f,&t,at),"rising with no gravity: never lands");
    // The incoming whistle.
    n=Hear(kIncomingArt,0.0f,h);
    Check(n==1 && h[0].clip==w::k_incoming_art && Near(h[0].gain,std::pow(10.0f,(10.0f+6.0f-16.0f+kTrimDb)/20.0f)),
          "a shell landing on the ear: its whistle at 0 dB against the art bus (and the trim)");
    const float cut0=h[0].cutoff;
    n=Hear(kIncomingArt,300.0f,h);
    Check(n==1 && h[0].gain<0.05f && h[0].cutoff<cut0 && Hear(kIncomingArt,600.0f,h)==0,"landing 300 m off: 40 dB down and dull; 600 m: none");
    n=Hear(kIncomingBomb,0.0f,h);
    Check(n==1 && h[0].clip==w::k_incoming_bomb,"a bomb's its own");
}

void Rotations() {
    Rotation r{};
    bool repeat=false;
    int seen[crew::wt::kMostVariants]{};
    int last=-1;
    for(int i=0;i<200;++i) {
        const int v=Next(r,crew::wt::k_m2_close);
        repeat=repeat || v==last || v<0 || v>=crew::wt::kVariants[crew::wt::k_m2_close];
        if(v>=0 && v<crew::wt::kMostVariants)++seen[v];
        last=v;
    }
    bool all=true;
    for(int v=0;v<crew::wt::kVariants[crew::wt::k_m2_close];++v)all=all && seen[v]>0;
    Check(!repeat,"never the same variant twice running");
    Check(all,"every variant comes round");
    Check(Next(r,-1)==0 && Next(r,crew::wt::kCount)==0,"a bad group: the first variant");
}
// The rounds striking armour: the kind by class, piercing and angle; the events' layers, ranges and names.
void Hits() {
    Check(HitKind(false,false,1.0f)==Hit::bullet && HitKind(false,false,0.1f)==Hit::ricoBullet &&
          HitKind(false,true,0.1f)==Hit::bullet && HitKind(false,false,NAN)==Hit::bullet,
          "a bullet: its hit, a glancing one's ricochet, never one going through or of no angle");
    Check(HitKind(true,false,1.0f)==Hit::heavy && HitKind(true,false,0.2f)==Hit::ricoHeavy && HitKind(true,true,0.2f)==Hit::pierce,
          "a heavy round: its unpierced hit, its glancing blow's ricochet, its going through the pierce");
    bool named=true,clips=true,ranged=true;
    for(int k=0;k<kHitKinds;++k) {
        const Event& e=HitEvent(static_cast<Hit>(k));
        named=named && e.name && e.name[0];
        for(int i=0;i<e.layers;++i)clips=clips && e.layer[i].clip>=0 && e.layer[i].clip<crew::wt::kCount && !e.layer[i].sub;
        Heard h[kMostLayers];
        ranged=ranged && Hear(e,10.0f,h)>0 && Hear(e,kHitFar[k]+600.0f,h)==0 && kHitBudget[k].most>=1 && kHitBudget[k].most<=8;
    }
    Check(named,"every hit event named (the Debug tallies)");
    Check(clips,"every hit layer names a recording group, none to the LFE");
    Check(ranged,"every hit heard near, silent well past its range, its budget within the rows");
    Heard h[kMostLayers];
    const int n=Hear(kRicoBullet,5.0f,h);
    Check(n==2 && Near(h[0].ratio,kRicoPitch) && Near(h[1].ratio,kRicoPitch),"rico_mgun: its hit and whiz, +3.84 semitones");
    Check(Hear(kHitBullet,50.0f,h)==1 && h[0].cutoff<22000.0f && h[0].cutoff>4000.0f,"hit_mgun dulled over the distance");
    const int m=Hear(kArmourBig,150.0f,h);
    Check(m==2 && Has(h,m,crew::wt::k_hit_big_far),"150 m from a big round on armour: its distant layer too");
    Check(&ArmourEvent(Blast::minor)==&kArmourSmall && &ArmourEvent(Blast::shell)==&kArmourMid &&
          &ArmourEvent(Blast::art)==&kArmourBig && &ArmourEvent(Blast::bomb)==&kArmourBig,"the armour's layers by the tier");
    Check(std::strcmp(kTank.name,"122mm_d25t_ai")==0 && std::strcmp(kBlastMid.name,"explosion_ground")==0,"the events keep WT's names");
}
}  // namespace

int main() {
    Curves();
    Layers();
    Distances();
    Machine();
    Autocannons();
    Rotations();
    Blasts();
    Flybys();
    Hits();
    std::printf(failures ? "%d FAILED\n" : "all passed\n",failures);
    return failures ? 1 : 0;
}
