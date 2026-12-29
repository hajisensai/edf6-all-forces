#pragma once
#include "boarding_motion.h"
#include "fp_view.h"
#include "step_fresh.h"
#include <atomic>
#include <mutex>

namespace crew::boardrig {
using fpview::M4;
using accessmotion::Action;
using accessmotion::Pulse;
using accessmotion::Smooth;
struct Chain { int root=-1,mid=-1,end=-1; };
struct Sample {
    const void* instance=nullptr;
    const void* records=nullptr;
    const void* weapons[12]{};
    stepfresh::Step tick=0;
    int hip=-1;
    Chain leg[2],arm[2];
    M4 frame{},fixture{};
    float phase=0,grips[6]{},fromSide=0;
    Action action{};
    accessmotion::Route route{};
    bool hasGrips=false,hidden=false;
};
inline Sample entries[48]{};
inline std::mutex guard;
inline std::atomic<stepfresh::Step> last{};
inline void Reset(){
    std::lock_guard<std::mutex> lock(guard);
    for(auto& s:entries)s={};
    last.store(0);
}
inline void Publish(const Sample& s){
    std::lock_guard<std::mutex> lock(guard);
    Sample* empty=nullptr;
    for(auto& item:entries){
        if(item.instance==s.instance){empty=&item;break;}
        if(!empty && !stepfresh::Fresh(item.tick,s.tick,2))empty=&item;
    }
    if(empty){*empty=s;last.store(s.tick,std::memory_order_release);}
}
inline bool Get(const void* inst,const void* records,Sample& out){
    if(!stepfresh::Fresh(last.load(std::memory_order_acquire),1))return false;
    std::lock_guard<std::mutex> lock(guard);
    for(const auto& s:entries)if(s.instance==inst && s.records==records && stepfresh::Fresh(s.tick,1)){
        out=s;return true;
    }
    return false;
}
inline bool Stowed(const void* model){
    if(!stepfresh::Fresh(last.load(std::memory_order_acquire),1))return false;
    std::lock_guard<std::mutex> lock(guard);
    for(const auto& s:entries)if(s.instance && stepfresh::Fresh(s.tick,1))
        for(auto* weapon:s.weapons)if(weapon && weapon==model)return true;
    return false;
}
inline float Fold(const Sample& s){
    const float t=s.phase;
    using accessmotion::Route;
    if(s.route==Route::saddle)return .58f*Smooth(t/.32f)-.20f*Smooth((t-.65f)/.35f);
    if(s.route==Route::keiCab || s.route==Route::tractorCab)return .25f*Pulse(t,0,.20f,.42f)+
        .83f*Pulse(t,.24f,.62f,.97f)+.17f*Smooth((t-.7f)/.25f);
    if(s.route==Route::rearDeck && s.action!=Action::fly)
        return .29f*Pulse(t,0,.2f,.38f)+.82f*Pulse(t,.26f,.49f,.80f)+.94f*Smooth((t-.60f)/.37f);
    if(s.action==Action::fly)return 0.59f*Pulse(t,0,.18f,.52f)+.79f*Pulse(t,.29f,.80f,1.12f);
    if(s.action==Action::mount)return .54f*Pulse(t,0,.41f,1.f);
    return .76f*Pulse(t,0,.29f,.69f)+.98f*Pulse(t,.36f,.74f,1.13f);
}
inline M4 Chest(const Sample& s,const float* hip){
    return fpview::TurnAbout(hip,s.frame.m,Fold(s));
}
inline bool Valid(Chain a,int count){
    return a.root>=0 && a.mid>a.root && a.end>a.mid && a.end<count;
}
// Solve from the free end back towards a fixed shoulder/hip. Each transform
// is subsequently inherited by the complete branch, including armour and fingers.
inline void Solve(const Sample& s,Chain chain,bool leg,int side,const float* pose,
                  const M4& torso,M4* motion,bool* fixed){
    const float* pivot=pose+16*chain.root+12;
    const float* joint=pose+16*chain.mid+12;
    const float* tip=pose+16*chain.end+12;
    const float t=s.phase,sign=side ? -1.f : 1.f;
    const float lead=Pulse(t,0.f,.30f,.66f),trail=Pulse(t,.22f,.58f,.87f);
    const float brace=Smooth((t-.57f)/.27f);
    const float contact=(s.hidden || s.action==Action::mount) ? Smooth(t/.18f) : Smooth(t/.18f)*Smooth((1.f-t)/.17f);
    const float* basis=s.frame.m;
    float anchor[3],dest[3],pole[3];
    if(leg)std::memcpy(anchor,pivot,12);
    else fpview::Point(torso,pivot,anchor);
    float d[3];fpview::Sub(pivot,joint,d);const float upper=fpview::Length(d);
    fpview::Sub(joint,tip,d);const float length=upper+fpview::Length(d);
    if(!(length>.12f && length<2.f))return;
    float x,y,z;
    const float stride=side ? trail : lead;
    using accessmotion::Route;
    const bool cab=s.route==Route::keiCab || s.route==Route::tractorCab;
    const bool deck=s.route==Route::rearDeck && s.action!=Action::fly;
    if(leg){
        // Normalised ankle targets. The forward knee is the pole, never
        // the ankle: the lower leg folds underneath the raised thigh.
        x=.09f; y=-.90f+.65f*stride+.46f*brace;z=-.12f+.49f*stride+.49f*brace;
        if(deck){
            // Two approach steps, the lead knee on the corner, then the trailing boot.
            const float step=side ? Pulse(t,.15f,.25f,.36f) : Pulse(t,0,.095f,.20f);
            const float knee=side ? Pulse(t,.42f,.68f,.89f) : Pulse(t,.27f,.49f,.75f);
            const float plant=Smooth((t-.76f)/.21f);
            x=.15f; y=-.96f+.28f*step+.76f*knee+.51f*plant;
            z=.27f*step+.39f*knee+(side ? -.34f : .34f)*plant;
        }else if(cab){
            const float up=side ? Pulse(t,.42f,.70f,.92f) : Pulse(t,.25f,.48f,.72f);
            const float sit=Smooth((t-.57f)/.28f);
            x=.11f;y=-.91f+.60f*up+.47f*sit;z=.43f*up+.52f*sit;
        }else if(s.action==Action::mount){
            const bool farBoot=sign*s.fromSide<0.f;
            const float sweep=Pulse(t,.12f,.54f,.88f);
            x=.16f+.11f*brace+(farBoot ? .50f*sweep : 0.f);
            y=-.96f+.38f*brace+(farBoot ? 1.12f*sweep : .03f);
            z=.31f*brace-(farBoot ? .60f*sweep : 0.f);
        }else if(s.action==Action::fly){
            x=.16f; y=side ? -.63f+.38f*brace : -.30f+.04f*brace;
            z=side ? -.52f+.73f*brace : -.06f+.48f*brace;
        }else if(s.action==Action::step){
            y=-.94f+.68f*stride+.52f*brace;z=.40f*stride+.46f*brace;
        }
    }else{
        const float pull=side ? lead : trail;
        x=.21f; y=.52f-.88f*pull-.46f*brace;z=.72f-.14f*pull;
        if(s.action==Action::fly){y=-.32f+.5f*brace;z=-.55f+1.2f*brace;x=.46f;}
        if(s.action==Action::step){y=side ? -.40f : .22f;z=.80f;}
        if(deck){
            const float walk=1.f-Smooth((t-.21f)/.16f);
            const float pullBack=Smooth((t-.33f)/.38f);
            x=.16f;y=.47f-.97f*pullBack-.91f*walk;
            z=.76f-.51f*walk+.25f*walk*sign*std::sin(t*26.f);
        }
        if(cab){
            const float in=Smooth((t-.24f)/.42f);
            x=.08f;y=side ? -.59f+.46f*in : .39f-.72f*in;z=.62f;
        }
        if(s.action==Action::mount){y=-.36f;z=.81f;}
    }
    float weight=0.f;
    accessmotion::Point lock{};
    if(deck){
        const float lane=s.fromSide<-.15f ? -1.f : 1.f;
        const bool inside=sign!=lane;
        if(!leg){
            // Grab the actual rear armour edge before pulling the body up.
            weight=Pulse(t,inside ? .27f : .34f,inside ? .40f : .49f,inside ? .70f : .72f);
            lock={lane*1.96f,1.60f,inside ? 1.34f : 1.04f};
        }else if(inside){
            weight=Pulse(t,.39f,.58f,.85f);
            lock={lane*2.12f,1.09f,1.45f};
        }else{
            weight=Pulse(t,.22f,.36f,.51f);
            lock={lane*2.28f,.14f,.36f};
        }
    }else if(cab){
        const bool tall=s.route==Route::tractorCab;
        if(!leg){
            weight=Pulse(t,.20f,.40f,.68f);
            lock=side ? accessmotion::Point{-.16f,tall ? 1.56f : .85f,tall ? -.20f : .12f}
                      : accessmotion::Point{.65f,tall ? 2.01f : 1.28f,tall ? -.65f : -.44f};
        }else if(!side){
            weight=Pulse(t,.30f,.54f,.82f);
            lock={.70f,tall ? 1.41f : .18f,tall ? -.38f : -.10f};
        }
    }
    float fixture[3]{};
    const float loc[]={lock.x,lock.y,lock.z};
    if(weight>0.f)fpview::Point(s.fixture,loc,fixture);
    for(int j=0;j<3;++j){
        float aim=anchor[j]+length*(sign*x*basis[j]+y*basis[4+j]+z*basis[8+j]);
        aim+=(fixture[j]-aim)*weight;
        if(!leg && s.hasGrips)aim=s.grips[3*side+j];
        dest[j]=tip[j]+(aim-tip[j])*contact;
        const float bend=sign*basis[j];
        pole[j]=leg ? basis[8+j]+bend*.22f : bend*.68f-basis[4+j]-.25f*basis[8+j];
    }
    if(deck && leg && t>.30f && t<.78f){
        const float offset=s.fromSide<-.15f ? -1.f : 1.f;
        float localX=0.f;
        for(int j=0;j<3;++j)localX+=(dest[j]-s.fixture.m[12+j])*s.fixture.m[j]*offset;
        const float push=std::fmax(0.f,2.13f-localX)*(1.f-Smooth((t-.63f)/.15f));
        for(int j=0;j<3;++j){
            dest[j]+=s.fixture.m[j]*offset*push;
            pole[j]=s.fixture.m[8+j]+s.fixture.m[j]*offset*.32f;
        }
    }
    // Keep true bone lengths even as the torso pitches forward.
    float old[3],mid[3];
    for(int j=0;j<3;++j){old[j]=tip[j]+anchor[j]-pivot[j];mid[j]=joint[j]+anchor[j]-pivot[j];}
    M4 low{},high{};
    if(!fpview::ArmChainTo(old,mid,anchor,anchor,dest,pole,&low,&high))return;
    const M4 shift=fpview::Translate(anchor[0]-pivot[0],anchor[1]-pivot[1],anchor[2]-pivot[2]);
    motion[chain.root]=fpview::Mul(shift,high);
    motion[chain.mid]=fpview::Mul(shift,low);
    fixed[chain.root]=fixed[chain.mid]=true;
}
// Input is the actual interpolated pose immediately before skin palette
// construction. Never edit CAS locals, the physics pose or the shared vertex buffer.
inline bool Compose(const Sample& s,const unsigned char* records,const float* pose,int count,float* output){
    if(!pose || !records || count>256 || s.hip<0 || s.hip>=count)return false;
    M4 motion[256];bool fixed[256]{};
    const M4 torso=Chest(s,pose+16*s.hip+12);
    motion[s.hip]=torso;fixed[s.hip]=true;
    for(int i=0;i<2;++i){
        if(Valid(s.leg[i],count))Solve(s,s.leg[i],true,i,pose,torso,motion,fixed);
        if(Valid(s.arm[i],count))Solve(s,s.arm[i],false,i,pose,torso,motion,fixed);
    }
    for(int i=0;i<count;++i){
        if(!fixed[i]){
            int parent;
            std::memcpy(&parent,records+0x110*i+0x10,4);
            motion[i]=parent>=0 && parent<i ? motion[parent] : fpview::Identity();
        }
        M4 raw;std::memcpy(raw.m,pose+16*i,64);
        const auto result=fpview::Mul(raw,motion[i]);
        if(!fpview::Finite(result))return false;
        std::memcpy(output+16*i,result.m,64);
    }
    return true;
}
}
