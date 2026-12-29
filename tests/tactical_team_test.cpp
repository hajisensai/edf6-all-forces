// src/tactical_team.h offline: the fire board and its crowding, the shooters' output rate, guarding the player, the
// key targets, the weights map, the vehicles' back-off and the soldiers' huddle, and a big battle (3000 enemies, 300
// shooters) where the side has to spread its fire (docs/feedback/feedback-1129-tactical-target.md).
#include "tactical_team.h"
#include <chrono>
#include <cstdio>
#include <vector>

namespace {
int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
constexpr float kDeg=3.14159265f/180.0f;
std::uint32_t rng=12345;
float Rand01() {
    rng=rng*1664525u+1013904223u;
    return static_cast<float>(rng>>8)/16777216.0f;
}

// The big battle: enemies spread over a front, shooters in a line behind it; every shooter in turn picks the enemy of
// the least distance / weight (the vehicles' Score), stakes it, the board rebuilt every kRebuildMs of picks.
struct Enemy { float pos[3];float hp; };
struct Result { int maxOnOne,distinct;double overkill;double ms; };
Result Battle(bool board,int enemies,int shooters,float rate) {
    rng=777;
    std::vector<Enemy> e(static_cast<std::size_t>(enemies));
    for(Enemy& x:e){x.pos[0]=(Rand01()-0.5f)*400.0f;x.pos[1]=0.0f;x.pos[2]=60.0f+Rand01()*300.0f;x.hp=50.0f+Rand01()*450.0f;}
    // A knot of the close ones every shooter sees nearest: the case where all of them pile on the same few.
    for(int i=0;i<12;++i){e[static_cast<std::size_t>(i)].pos[0]=(Rand01()-0.5f)*10.0f;e[static_cast<std::size_t>(i)].pos[2]=40.0f;}
    std::vector<int> on(static_cast<std::size_t>(enemies),0);
    static tactic::FireBoard fb;tactic::Clear(fb);
    std::vector<int> shooter(static_cast<std::size_t>(shooters));
    std::uint64_t now=100000;
    const auto t0=std::chrono::steady_clock::now();
    // Every shooter picks again each round (the game: every few frames), the board rebuilt between rounds (kRebuildMs);
    // the naive side picks once (its pick never changes: nothing tells it the others').
    const int rounds=board ? 8 : 1;
    for(int round=0;round<rounds;++round) {
        if(board){now+=tactic::kRebuildMs;tactic::Rebuild(fb,now);}
        for(int s=0;s<shooters;++s) {
            const float sx=(static_cast<float>(s)/static_cast<float>(shooters)-0.5f)*300.0f;
            const tactic::Claim* mine=board ? tactic::ClaimOf(fb,&shooter[static_cast<std::size_t>(s)],now) : nullptr;
            int best=-1;float bestScore=1e30f;
            for(int i=0;i<enemies;++i) {
                const Enemy& x=e[static_cast<std::size_t>(i)];
                const float dx=x.pos[0]-sx,dz=x.pos[2];
                const float d=std::sqrt(dx*dx+dz*dz);
                float w=1.0f;
                if(board) {
                    const bool own=mine && mine->target==&x;
                    w=tactic::TeamWeight(1.0f,1.0f,tactic::CrowdFactor(tactic::Covered(x.hp,tactic::SumOf(fb,&x),fb.meanRate,own ? mine->rate : 0.0f,own ? 1 : 0),false));
                }
                const float sc=tactic::Score(d,tactic::Threat{1.0f,1.0f,false,w},0.0f);
                if(sc<bestScore){bestScore=sc;best=i;}
            }
            shooter[static_cast<std::size_t>(s)]=best;
            if(board)tactic::Stake(fb,&shooter[static_cast<std::size_t>(s)],&e[static_cast<std::size_t>(best)],rate,now);
        }
    }
    for(int s=0;s<shooters;++s)++on[static_cast<std::size_t>(shooter[static_cast<std::size_t>(s)])];
    const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
    Result r{0,0,0.0,ms};
    for(int i=0;i<enemies;++i) {
        const int n=on[static_cast<std::size_t>(i)];
        if(!n)continue;
        ++r.distinct;
        if(n>r.maxOnOne)r.maxOnOne=n;
        // Fire past its HP within the horizon: wasted.
        const double fire=static_cast<double>(n)*rate*tactic::kKillHorizon;
        if(fire>e[static_cast<std::size_t>(i)].hp)r.overkill+=fire-e[static_cast<std::size_t>(i)].hp;
    }
    return r;
}
}  // namespace

int main() {
    using namespace tactic;
    std::uint64_t now=10000;

    // --- The output rate: a steady 100 HP/s reads back as about 100 HP/s ---
    static Ledger out;Clear(out);
    int gunner=0,idle=0;
    for(int i=0;i<200;++i)Note(out,&gunner,nullptr,10.0f,now+=100);
    const float r=OutputRate(out,&gunner,now);
    Check(r>90.0f && r<110.0f,"a steady 100 HP/s");
    Check(OutputRate(out,&idle,now)==0.0f,"no hits: not known");
    Check(OutputRate(out,&gunner,now+20*kHalfLifeMs)<1.0f,"it fades when it stops");

    // --- The fire board ---
    static FireBoard fb;Clear(fb);
    int a=0,b=0,c=0,ant=0,tank=0;
    Stake(fb,&a,&ant,50.0f,now);Stake(fb,&b,&ant,50.0f,now);Stake(fb,&c,&tank,0.0f,now);
    Check(Due(fb,now),"never built: due");
    Rebuild(fb,now);
    Check(!Due(fb,now+kRebuildMs-1) && Due(fb,now+kRebuildMs),"rebuilt every kRebuildMs");
    const Sum* su=SumOf(fb,&ant);
    Check(su && su->count==2 && su->rate==100.0f && su->unknown==0,"two on the ant at 100 HP/s");
    Check(fb.meanRate==50.0f && fb.shooters==3,"the mean known rate, the shooters");
    Check(SumOf(fb,&tank) && SumOf(fb,&tank)->unknown==1,"a rate not known");
    // 100 HP/s on an ant of 150 HP: covered twice over within 3 s; a newcomer weighs it down. Of 600 HP: half, no.
    Check(Covered(150.0f,su,fb.meanRate,0.0f,0)==2.0f,"covered twice");
    Check(CrowdFactor(2.0f,false)<0.5f,"a covered one weighs down");
    Check(CrowdFactor(0.5f,false)==1.0f && CrowdFactor(1.0f,false)==1.0f,"not yet covered: 1");
    Check(CrowdFactor(100.0f,false)==kCrowdMin,"never under the floor");
    Check(CrowdFactor(2.0f,true)==1.0f,"a help call takes twice the cover");
    // One of the two asking about its own target: its share taken off.
    Check(Covered(150.0f,su,fb.meanRate,50.0f,1)==1.0f,"its own share off");
    // A rate not known counts at the mean; with none known, by heads (kShootersPerTarget a target).
    Check(Covered(150.0f,SumOf(fb,&tank),fb.meanRate,0.0f,0)==1.0f,"an unknown rate at the mean");
    static FireBoard heads;Clear(heads);
    static int eight[8];
    for(int& h:eight)Stake(heads,&h,&ant,0.0f,now);
    Rebuild(heads,now);
    Check(Covered(100.0f,SumOf(heads,&ant),heads.meanRate,0.0f,0)==2.0f,"by heads: 8 shooters cover twice");
    // Restaking moves the claim; staking null drops it; claims lapse.
    Stake(fb,&a,&tank,50.0f,now+10);
    Rebuild(fb,now+10);
    Check(SumOf(fb,&ant)->count==1 && SumOf(fb,&tank)->count==2,"a claim moved");
    Check(ClaimOf(fb,&a,now+10) && ClaimOf(fb,&a,now+10)->target==&tank,"its claim");
    Stake(fb,&a,nullptr,0.0f,now+20);
    Check(!ClaimOf(fb,&a,now+20),"a dropped claim");
    Rebuild(fb,now+10+kClaimMs+1);
    Check(!SumOf(fb,&ant) && fb.shooters==0,"lapsed claims leave the sums");
    // A full board: kClaims+500 shooters, the latest still staked.
    static int many[kClaims+500];
    for(int i=0;i<kClaims+500;++i)Stake(fb,&many[i],&ant,10.0f,now+100+static_cast<std::uint64_t>(i));
    Check(ClaimOf(fb,&many[kClaims+499],now+100+kClaims+499)!=nullptr,"a full board takes the latest");

    // The sums follow a stake at once (the next shooter of the same frame sees it).
    static FireBoard inc;Clear(inc);
    Stake(inc,&a,&ant,30.0f,now);
    Check(SumOf(inc,&ant) && SumOf(inc,&ant)->count==1,"counted at once");
    Stake(inc,&a,&tank,30.0f,now);
    Check(SumOf(inc,&ant)->count==0 && SumOf(inc,&tank)->count==1,"moved at once");
    Stake(inc,&a,nullptr,0.0f,now);
    Check(SumOf(inc,&tank)->count==0,"dropped at once");
    // Fixed quantiles test the exact threshold independently of process address randomization.
    int stay=0;
    for(int i=0;i<40;++i)stay+=CrowdFactor(HolderCovered(4.0f,3.9f,i/40.0f),false)==1.0f ? 1 : 0;
    Check(stay==10 && HolderCovered(4.0f,3.9f,0.25f)==3.9f,"exactly the lowest quarter stays");
    // Also exercise the real hash on a large set of distinct addresses, not a single noisy sample of 40.
    static int squad[16384];int low=0;
    for(int& q:squad){
        const float lot=Lot(&q,&ant);
        Check(lot>=0.0f && lot<1.0f,"lot in range");
        low+=lot<0.25f ? 1 : 0;
    }
    Check(low>=3584 && low<=4608,"the address hash puts about a quarter below 0.25");
    Check(HolderCovered(0.8f,0.5f,0.99f)==0.5f,"not overcovered: everyone stays");
    Check(Lot(&squad[0],&ant)==Lot(&squad[0],&ant) && Lot(&squad[0],&ant)<1.0f,"a fixed lot in 0..1");

    // --- Guarding the player ---
    const float player[3]={0,0,0},look[3]={0,0,1};
    const float front[3]={0,0,20},back[3]={3,0,-20},farBack[3]={0,0,-80};
    Check(!Behind(player,look,front) && Behind(player,look,back) && !Behind(player,look,farBack),"behind the player");
    Check(!Behind(nullptr,look,back),"no player");
    Check(GuardFactor(1.0f,false)==1.0f && GuardFactor(1.6f,false)==1.6f,"biting the player");
    Check(GuardFactor(5.0f,true)==(1.0f+kGuardMax)*kBehind,"capped, and behind");

    // --- Key targets: kKey until a quarter of the side is on it ---
    Check(KeyQuota(0)==1 && KeyQuota(10)==3 && KeyQuota(100)==25,"the quota");
    Check(KeyFactor(true,2,3)==kKey && KeyFactor(true,3,3)==1.0f && KeyFactor(false,0,3)==1.0f,"the key factor");
    Check(TeamWeight(2.0f,3.0f,1.0f)==6.0f && TeamWeight(4.0f,3.0f,1.0f)==kWeightMax,"the weight, capped");
    Check(TeamWeight(1.0f,1.0f,0.0f)==1.0f && TeamWeight(1.0f,1.0f,0.01f)==kWeightMin,"a bad one: 1; the floor");

    // --- The soldiers' pull in metres ---
    Check(PullMetres(1.0f,false)==0.0f && PullMetres(2.0f,false)==kPullPerDoubling,"a doubling is kPullPerDoubling m");
    Check(PullMetres(0.25f,false)==-2.0f*kPullPerDoubling,"crowded: pushed off");
    Check(PullMetres(1.0f,true)==kHelpPull && PullMetres(100.0f,true)==kPullMax,"help, capped");

    // --- The weights map ---
    static WeightMap wm;std::memset(static_cast<void*>(&wm),0,sizeof(wm));
    Check(!Get(wm,&ant),"never built");
    Begin(wm);
    Check(Put(wm,&ant,2.0f,true),"put");
    const WeightEntry* we=Get(wm,&ant);
    Check(we && we->weight==2.0f && we->help,"got");
    Check(!Get(wm,&tank),"another not there");
    Begin(wm);
    Check(!Get(wm,&ant),"a new epoch clears it");
    // Opaque keys are never dereferenced. Fixed spacing keeps ASLR from changing
    // which probe windows fill up in this bulk round trip.
    const auto targetKey=[](std::uintptr_t n){return reinterpret_cast<const void*>(n*64);};
    int put=0;
    for(int i=1;i<=3000;++i)put+=Put(wm,targetKey(i),1.5f,false) ? 1 : 0;
    int got=0;
    for(int i=1;i<=3000;++i)got+=Get(wm,targetKey(i)) ? 1 : 0;
    Check(put==3000 && got==3000,"3000 targets in the map");
    Begin(wm);
    const auto bucket=Hash(targetKey(1),kWeights-1);
    int collisions=0;
    for(int i=1;i<=kWeights*kWeightProbe*4 && collisions<=kWeightProbe;++i) {
        const auto key=targetKey(i);
        if(Hash(key,kWeights-1)!=bucket)continue;
        const bool fits=collisions++<kWeightProbe;
        Check(Put(wm,key,1.5f,false)==fits && (Get(wm,key)!=nullptr)==fits,"bounded weight probe");
    }
    Check(collisions==kWeightProbe+1 && Get(wm,targetKey(1)),"full window preserves its first entry");

    // --- Backing off: a tank whose gun depresses 10 degrees, its muzzle 2.5 m up, a 5 m barrel ---
    const float so=StandOff(2.5f,-10.0f*kDeg,5.0f);
    Check(so>14.0f && so<14.4f,"stand off where the gun lays on it");
    Check(StandOff(2.5f,-60.0f*kDeg,5.0f)==kBackMin,"a gun that depresses well: the least");
    Check(StandOff(2.5f,0.0f,5.0f)==kBackMax,"a gun that cannot depress: the most");
    Check(StandOff(0.0f,-10.0f*kDeg,9.0f)>=10.5f,"past the barrel");
    BackOff bo{};
    float pos[3]={0,0,0};const float enemy[3]={0,0,3};
    BackStep st=StepBackOff(bo,pos,true,enemy,so,1000);
    Check(st.drive && st.goal[2]<-10.0f && std::fabs(st.goal[0])<1e-4f,"backs straight away");
    pos[2]=-5.0f;
    st=StepBackOff(bo,pos,true,enemy,so,1500);
    Check(st.drive,"still backing");
    pos[2]=-12.0f;
    st=StepBackOff(bo,pos,true,enemy,so,2000);
    Check(!st.drive && !bo.active,"far enough: done");
    // Stuck against a wall: gives up and cools.
    BackOff stuck{};const float wall[3]={0,0,0};
    StepBackOff(stuck,wall,true,enemy,so,1000);
    st=StepBackOff(stuck,wall,true,enemy,so,1000+kBackStuckMs+1);
    Check(!st.drive && stuck.cool>1000,"stuck: gives up");
    st=StepBackOff(stuck,wall,true,enemy,so,1000+kBackStuckMs+2);
    Check(!st.drive,"cooling down");
    st=StepBackOff(stuck,wall,true,enemy,so,1000+kBackStuckMs+2+kBackCoolMs);
    Check(st.drive,"tries again after the cool down");
    // Out of time though moving (circling it, its gun still off it).
    BackOff slow{};
    for(std::uint64_t t=1000;t<=1000+kBackMs+500;t+=500) {
        const float ang=static_cast<float>(t-1000)/500.0f*0.5f;
        const float p2[3]={enemy[0]+5.0f*std::sin(ang),0.0f,enemy[2]-5.0f*std::cos(ang)};
        st=StepBackOff(slow,p2,true,enemy,so,t);
    }
    Check(!st.drive && slow.cool>1000,"out of time");
    Check(!StepBackOff(bo,pos,false,enemy,so,9000).drive,"not wanted");

    // --- Surrounded: four ants round a soldier, on four sides; four on one side are not ---
    const float me[3]={0,0,0};
    const float ring[4][3]={{8,0,1},{-8,0,1},{1,0,-8},{-1,0,8}},line[4][3]={{8,0,1},{9,0,2},{10,0,-1},{7,0,3}};
    Check(Surrounded(me,4,[&](int i){return ring[i];}),"surrounded");
    Check(!Surrounded(me,4,[&](int i){return line[i];}),"a line on one side");
    Check(!Surrounded(me,3,[&](int i){return ring[i];}),"too few");
    const float friends[5][3]={{0,0,0},{30,0,0},{32,0,2},{28,0,-2},{44,0,0}};
    float hp[3];
    Check(HuddlePoint(me,5,[&](int i){return friends[i];},hp) && std::fabs(hp[0]-30.0f)<1e-3f,"to the nearest three");
    const float near1[2][3]={{3,0,0},{4,0,1}};
    Check(!HuddlePoint(me,2,[&](int i){return near1[i];},hp),"already with them");
    Check(!HuddlePoint(me,1,[&](int i){return friends[i];},hp),"nobody but itself");

    // --- The big battle ---
    const Result naive=Battle(false,3000,300,40.0f),spread=Battle(true,3000,300,40.0f);
    std::printf("battle naive: max %d on one, %d targets, overkill %.0f HP, %.1f ms\n",naive.maxOnOne,naive.distinct,naive.overkill,naive.ms);
    std::printf("battle board: max %d on one, %d targets, overkill %.0f HP, %.1f ms\n",spread.maxOnOne,spread.distinct,spread.overkill,spread.ms);
    Check(spread.maxOnOne*3<naive.maxOnOne,"the board spreads the pile");
    Check(spread.distinct>naive.distinct*2,"more targets under fire");
    Check(spread.overkill*3<naive.overkill,"much less fire wasted");
    // The rebuild: the full claims table and sums, cheap enough every kRebuildMs.
    static FireBoard big;Clear(big);
    static int bigS[1500],bigT[3000];
    for(int i=0;i<1500;++i)Stake(big,&bigS[i],&bigT[(i*7)%3000],30.0f,now);
    const auto t0=std::chrono::steady_clock::now();
    for(int i=0;i<100;++i)Rebuild(big,now+static_cast<std::uint64_t>(i));
    const double per=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count()/100.0;
    std::printf("rebuild of 1500 claims: %.3f ms\n",per);
    // The keys are the arrays' addresses (ASLR moves them every run): now and then a probe window holds more than
    // kClaimProbe of them and its stalest is pushed out by design (about 1 run in 80). So: Rebuild counts every claim
    // the table holds, and the table holds all but a handful.
    int held=0;
    for(int i=0;i<1500;++i)held+=ClaimOf(big,&bigS[i],now+99)!=nullptr;
    Check(big.shooters==held,"all claims live");
    Check(held>=1490,"the table keeps (nearly) every claim");
    Check(per<2.0f,"a rebuild well under a frame");

    if(failures){std::printf("tactical_team_test: %d failure(s)\n",failures);return 1;}
    std::printf("tactical_team_test: ok\n");
    return 0;
}
