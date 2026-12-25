// src/tactical_target.h offline: the gun reach test, the attacker ledger, the score, holding a target, the help board and
// the blast-among-friends rule (docs/feedback/feedback-1129-tactical-target.md).
#include "tactical_target.h"
#include "vehicle_candidates.h"
#include <algorithm>
#include <cstdio>

namespace {
int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
constexpr float kDeg=3.14159265f/180.0f;
}  // namespace

int main() {
    // Exact slot identity after every admission or rejection. The original
    // first-maximum rule determines later tie-breaking and visit order.
    {
        using Set=tactic::VehicleCandidates<128>;
        Set kept;
        Set::Item ref[128];
        unsigned char objects[4096]{};
        unsigned seed=2468;
        std::size_t count=0;
        for(auto& object:objects) {
            seed=seed*1664525u+1013904223u;
            const float score=static_cast<float>(static_cast<int>(seed>>27)-16);
            kept.Consider(&object,score);
            if(count<128)ref[count++]={&object,score};
            else {
                auto* worst=std::max_element(ref,ref+count,[](const Set::Item& a,const Set::Item& b){return a.score<b.score;});
                if(score<worst->score)*worst={&object,score};
            }
            Check(kept.count==count,"candidate count");
            for(std::size_t i=0;i<count;++i)
                Check(kept.items[i].obj==ref[i].obj && kept.items[i].score==ref[i].score,"candidate slot and tie order");
        }
    }
    using namespace tactic;
    // A tank's main gun: -10..+20 degrees, a 5 m barrel.
    const Mount gun{-10.0f*kDeg,20.0f*kDeg,true,5.0f};
    Check(GunReach(gun,0.0f,40.0f)==Reach::ok,"level target in reach");
    Check(GunReach(gun,-9.0f*kDeg,40.0f)==Reach::ok,"just inside the depression stop");
    Check(GunReach(gun,-11.5f*kDeg,40.0f)==Reach::ok,"within the stop's slack");
    Check(GunReach(gun,-30.0f*kDeg,10.0f)==Reach::belowStop,"an ant under the depression stop");
    Check(GunReach(gun,40.0f*kDeg,30.0f)==Reach::aboveStop,"over the elevation stop");
    // The gold ant 1 m off the hull, behind the muzzle: whatever the line from the muzzle says, the gun cannot lay on it.
    Check(GunReach(gun,0.0f,1.0f)==Reach::insideBarrel,"inside the barrel's length");
    Check(GunReach(gun,0.0f,5.4f)==Reach::insideBarrel,"just past the muzzle (slack)");
    Check(GunReach(gun,0.0f,6.0f)==Reach::ok,"past the muzzle");
    const Mount noPitch{0.0f,0.0f,false,0.0f};
    Check(GunReach(noPitch,-80.0f*kDeg,0.5f)==Reach::ok,"stops and barrel unknown: not judged");
    Check(std::fabs(LineElevation(1.0f,1.0f)-45.0f*kDeg)<1e-4f,"line elevation");
    // A side gun swung -60..+60 degrees about its yaw axis: a point behind is past its side stop; a full turn has none.
    Mount side{-10.0f*kDeg,20.0f*kDeg,true,0.0f,-60.0f*kDeg,60.0f*kDeg,true};
    Check(GunReach(side,0.0f,30.0f,AxisFor(0.0f,0.0f,40.0f*kDeg))==Reach::ok,"within the side stops");
    Check(GunReach(side,0.0f,30.0f,AxisFor(0.0f,0.0f,170.0f*kDeg))==Reach::sideStop,"behind: past the side stop");
    Check(GunReach(side,0.0f,30.0f,AxisFor(50.0f*kDeg,10.0f*kDeg,-150.0f*kDeg))==Reach::sideStop,"wrapped the short way");
    side.yawLo=-kPi;side.yawHi=kPi;
    Check(GunReach(side,0.0f,30.0f,4.0f)==Reach::ok,"a full turn: no side stop");
    Check(std::fabs(WrapPi(3.0f*kPi/2.0f)+kPi/2.0f)<1e-4f,"wrapped into -pi..pi");
    Check(GunLoaded(3) && !GunLoaded(0),"rounds left");
    // Differential check against the old combined predicate. NaNs and
    // infinities keep the old convention for a measurement not known.
    {
        auto reference=[](const Mount& m,float elevation,float across,float azimuth) {
            if(m.barrel>0.0f && std::isfinite(across) && across<m.barrel+kBarrelSlack)return Reach::insideBarrel;
            if(m.yawKnown && !FullTurn(m.yawLo,m.yawHi) && std::isfinite(azimuth) &&
               (azimuth<m.yawLo-kStopSlack || azimuth>m.yawHi+kStopSlack))return Reach::sideStop;
            if(!m.pitchKnown || !std::isfinite(elevation))return Reach::ok;
            if(elevation<m.lowest-kStopSlack)return Reach::belowStop;
            if(elevation>m.highest+kStopSlack)return Reach::aboveStop;
            return Reach::ok;
        };
        for(unsigned flags=0;flags<16;++flags) {
            const Mount m{-0.12f,0.75f,(flags&1)!=0,(flags&2) ? 3.0f : 0.0f,-kPi,(flags&4) ? kPi : 0.9f,(flags&8)!=0};
            const float values[]={0.0f,1.0f,-2.0f,6.0f,m.yawHi+kStopSlack,m.lowest-kStopSlack,
                                  m.highest+kStopSlack,m.barrel+kBarrelSlack,NAN,INFINITY,-INFINITY};
            for(float up:values)for(float across:values)for(float sideAngle:values) {
                const auto expected=reference(m,up,across,sideAngle);
                const auto first=HorizontalReach(m,across,sideAngle);
                const auto actual=first==Reach::ok ? PitchReach(m,up) : first;
                Check(actual==expected && GunReach(m,up,across,sideAngle)==expected,"split predicate matches reference");
            }
        }
    }

    // The ledger: a kind with heavy bites over one with light ones; a biting attacker over a quiet one.
    static Ledger l;Clear(l);
    int gold=0,grey=0,a1=0,a2=0,quiet=0;
    std::uint64_t now=1000;
    for(int i=0;i<40;++i)Note(l,&a2,&grey,10.0f,now+=10);
    Check(KindThreat(l,&gold)==1.0f,"an unseen kind: 1");
    for(int i=0;i<3;++i)Note(l,&a1,&gold,120.0f,now+=10);
    Check(KindThreat(l,&gold)==1.0f,"too few hits: 1");
    for(int i=0;i<6;++i)Note(l,&a1,&gold,120.0f,now+=10);
    const float goldThreat=KindThreat(l,&gold),greyThreat=KindThreat(l,&grey);
    Check(goldThreat>2.0f && goldThreat<=kKindMax,"heavy kind ranks up");
    Check(greyThreat<1.0f && greyThreat>=kKindMin,"light kind ranks down");
    Check(Hurting(l,&a1,now)>1.5f,"a biting attacker");
    Check(Hurting(l,&quiet,now)==1.0f,"a quiet one");
    Check(Hurting(l,&a1,now+10*kHalfLifeMs)<1.01f,"its bites fade");
    Note(l,&a1,&gold,-5.0f,now);Note(l,nullptr,&gold,5.0f,now);   // ignored
    // A full probe window still takes a new attacker (the stalest gives way).
    static int many[2000];
    for(int i=0;i<2000;++i)Note(l,&many[i],&grey,1.0f,now+static_cast<std::uint64_t>(i));
    Check(FindAttacker(l,&many[1999])!=nullptr,"the latest attacker is kept");

    // The score: the user's case (2026-11-28 chat): 1 gold ant 1 m off, 100 grey ants 50 m out. Out of the gun's reach
    // the gold ant is not scored at all (the caller drops it and raises help); in reach it ranks first.
    const Threat goldT{goldThreat,Hurting(l,&a1,now),false},greyT{greyThreat,1.0f,false};
    Check(Score(8.0f,goldT,0.0f)<Score(50.0f,greyT,0.0f),"a close gold ant over far grey ones");
    Check(Score(60.0f,goldT,0.0f)<Score(50.0f,greyT,0.0f),"a gold ant a little farther still first");
    Check(Score(50.0f,Threat{1,1,true},0.0f)<Score(50.0f,Threat{1,1,false},0.0f),"a help call ranks up");
    Check(Score(50.0f,Threat{1,1,false},3.0f)>Score(50.0f,Threat{1,1,false},0.0f),"a turn costs");
    Check(Score(50.0f,Threat{0.0f,1,false},0.0f)==50.0f,"a bad factor falls back to the distance");
    Check(Score(50.0f,Threat{1,1,false,2.0f},0.0f)==25.0f,"the side's weight (tactical_team.h) divides the distance");

    // Holding: kept for kHoldMs whatever, then until another is clearly better; dropped when no longer a target.
    const Held h{&gold,10000};
    Check(KeepHeld(h,true,50.0f,10.0f,10000+kHoldMs-1),"held inside the hold time");
    Check(!KeepHeld(h,true,50.0f,10.0f,10000+kHoldMs),"a much better one after it");
    Check(KeepHeld(h,true,50.0f,40.0f,10000+kHoldMs),"a slightly better one does not take it");
    Check(!KeepHeld(h,false,50.0f,1e30f,10001),"an unreachable held one is dropped at once");
    Check(!KeepHeld(Held{nullptr,0},true,1.0f,1e30f,1),"nothing held");

    // The help board.
    static HelpBoard b;Clear(b);
    int tank=0,other=0,ant=0;
    const float at[3]={1,2,3};
    Raise(b,&ant,&tank,at,5000);
    Check(Wanted(b,&ant,&other,5000+kHelpMs),"another sees the call");
    Check(!Wanted(b,&ant,&tank,5000),"the caller does not boost it for itself");
    Check(!Wanted(b,&ant,&other,5000+kHelpMs+1),"the call runs out");
    Raise(b,&ant,&tank,at,6000);Raise(b,&ant,&tank,at,7000);
    Check(b.n==1,"one call an enemy");
    static int ants[kHelps+5];
    for(int i=0;i<kHelps+5;++i)Raise(b,&ants[i],&tank,at,7000+static_cast<std::uint64_t>(i));
    Check(b.n==kHelps && Wanted(b,&ants[kHelps+4],&other,7100),"a full board drops the oldest");
    Expire(b,7000+kHelps+5+kHelpMs+1);
    Check(b.n==0,"all expired");

    // A blast among friends: only a round that hurts friends, only with a friend near where it lands.
    Check(BlastAmongFriends(10.0f,true,true),"friend near, friendly damage on: held");
    Check(!BlastAmongFriends(10.0f,false,true),"an NPC vehicle's blast spares its side");
    Check(!BlastAmongFriends(0.0f,true,true),"no blast");
    Check(!BlastAmongFriends(10.0f,true,false),"nobody near");
    Check(BlastCheckRadius(8.0f)==10.0f,"the checked radius");

    if(failures){std::printf("tactical_target_test: %d failure(s)\n",failures);return 1;}
    std::printf("tactical_target_test: ok\n");
    return 0;
}
