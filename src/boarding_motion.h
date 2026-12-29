#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew::accessmotion {
enum class Action { step, mount, climb, lift, fly };
enum class Route { ordinary, rearDeck, keiCab, tractorCab, saddle, lowDoor, footwell };
struct Profile { float seconds, rise, lean; Action action=Action::step; Route route=Route::ordinary; };
inline Profile Choose(const char* type,std::uint32_t mask) noexcept {
    const auto has=[&](const char* part){return type && std::strstr(type,part);};
    Profile p{0.85f,0.32f,0.24f};
    if(has("Bike"))p={0.94f,0.32f,0.18f,Action::mount};
    else if(has("Fortress"))p={2.f,0.4f,0.08f,Action::lift};
    else if(has("Robo") || has("egaruta") || has("nix"))p={1.2f,0.62f,0.23f,Action::climb};
    else if(has("Tank") || has("Flak") || has("Rocket"))p={1.3f,0.86f,0.34f,Action::climb};
    else if(has("Helicopter"))p={1.f,0.36f,0.22f};
    if(mask==2){p.action=Action::fly;p.rise+=0.38f;p.seconds*=0.82f;p.lean*=0.5f;}
    if(mask==4){p.seconds*=1.12f;p.lean*=0.72f;}
    if(mask==8)p.seconds*=0.91f;
    return p;
}
inline float Smooth(float x) noexcept {
    return x<=0.f ? 0.f : x>=1.f ? 1.f : x*x*(3.f-2.f*x);
}
inline float Pulse(float t,float begin,float peak,float end) noexcept {
    return Smooth((t-begin)/(peak-begin))*Smooth((end-t)/(end-peak));
}
inline float Between(float t,float a,float b) noexcept {return Smooth((t-a)/(b-a));}
inline float Open(float t) noexcept {
    return Between(t,.13f,.35f)*(1.f-Between(t,.81f,1.f));
}
struct Point {float x,y,z;};
struct Key {float at;Point p;float yaw;};
// C1 monotone Hermite tangents. A continuous traverse must not brake at
// every waypoint, or overshoot a clearance bound at a change of direction.
inline float Tangent(float a,float b,float c,float da,float db) noexcept {
    const float l=(b-a)/da,r=(c-b)/db;
    return l*r>0.f ? 2.f*l*r/(l+r) : 0.f;
}
template<int N> inline Key SampleKeys(const Key (&keys)[N],float t) noexcept {
    for(int i=1;i<N;++i)if(t<=keys[i].at){
        const auto& a=keys[i-1];const auto& b=keys[i];
        const auto& lo=keys[i>1 ? i-2 : 0];const auto& hi=keys[i+1<N ? i+1 : i];
        const float span=b.at-a.at,u=std::fmax(0.f,(t-a.at)/span);
        const auto at=[&](float p,float x,float y,float q){
            const float m=i>1 ? Tangent(p,x,y,a.at-lo.at,span) : 0.f;
            const float n=i+1<N ? Tangent(x,y,q,span,hi.at-b.at) : 0.f;
            return x+(y-x)*Smooth(u)+span*u*(1-u)*((1-u)*m-u*n);
        };
        return {t,{at(lo.p.x,a.p.x,b.p.x,hi.p.x),at(lo.p.y,a.p.y,b.p.y,hi.p.y),
                   at(lo.p.z,a.p.z,b.p.z,hi.p.z)},at(lo.yaw,a.yaw,b.yaw,hi.yaw)};
    }
    return keys[N-1];
}
// Coordinates relative to the model's actual entry locator. Positive X is
// vehicle left. A closed hull has no interior animation: the last visible
// pose stays at its boarding surface until native ownership changes.
inline Key Track(Route route,Point start,float t,bool flight) noexcept {
    constexpr float halfPi=1.57079633f;
    if(route==Route::rearDeck){
        const float side=start.x<-.15f ? -1.f : 1.f;
        // 403: rear at z=.90, gun counterweight spans x=+/-1.63,
        // deck height 1.43..1.70. Pass outside both, then plant on the track.
        const Key keys[]={
            {0,start,0},{.19f,{side*1.32f,start.y,.05f},side*1.35f},
            {.34f,{side*2.22f,start.y-.13f,.49f},side*.10f},
            {.50f,{side*2.28f,.47f,1.00f},-side*1.05f},
            {.67f,{side*2.27f,1.18f,1.43f},-side*1.20f},
            {.82f,{side*1.90f,1.49f,2.26f},-side*.59f},
            {1,{side*1.72f,1.14f,2.72f},-side*.54f}};
        const Key jets[]={
            {0,start,0},{.17f,{side*.54f,start.y-.16f,.04f},side*.2f},
            {.44f,{side*2.14f,1.48f,.32f},-side*.18f},
            {.68f,{side*2.08f,2.02f,1.78f},-side*.26f},
            {.86f,{side*1.74f,1.63f,2.52f},-side*.52f},
            {1,{side*1.72f,1.14f,2.72f},-side*.54f}};
        return flight ? SampleKeys(jets,t) : SampleKeys(keys,t);
    }
    if(route==Route::saddle){
        // 503 saddle top y=1.02, tail fairing y=1.20. Reach the bar from
        // the near side before the far boot passes over the rear fairing.
        const float side=start.x<-.15f ? -1.f : 1.f;
        const Key keys[]={{0,start,0},{.22f,{side*.52f,-.04f,.05f},-side*.55f},
            {.39f,{side*.42f,.06f,0},-side*.35f},{.61f,{side*.19f,.32f,-.03f},-side*.20f},
            {.79f,{0,.24f,0},0},{1,{0,.105f,0},0}};
        return SampleKeys(keys,t);
    }
    if(route==Route::footwell){
        // The 504 locator is between the legs. Keep the visible climb on
        // the outside of the central spine, stopping below the cockpit.
        const Key steps[]={{0,start,0},{.16f,{0,0,-.4f},0},{.38f,{0,1.2f,-.75f},0},
            {.61f,{0,2.3f,-1.65f},0},{.81f,{0,3.28f,-2.56f},0},{1,{0,4.40f,-2.67f},0}};
        return SampleKeys(steps,t);
    }
    const bool tall=route==Route::tractorCab;
    if(route==Route::lowDoor){
        const Key steps[]={{0,start,0},{.20f,{-.08f,-.14f,-.25f},-halfPi},
            {.44f,{-.27f,.42f,-.40f},-halfPi},{.65f,{-.56f,.76f,-.28f},-halfPi},
            {.83f,{-.83f,.92f,-.15f},-.94f},{1,{-1.03f,.82f,-.10f},-.59f}};
        return SampleKeys(steps,t);
    }
    // Cab doors sweep outwards in front of the driver. Step back before
    // opening, enter behind the moving edge, then rotate onto the cushion.
    const float dy=tall ? 1.03f : 0.f;
    const float dz=tall ? -.24f : 0.f;
    const Key steps[]={{0,start,0},{.15f,{-.17f,start.y,-.54f+dz},.81f},
        {.33f,{-.14f,start.y-.11f,-.49f+dz},1.07f},
        {.50f,{.17f,.44f*dy-.26f,-.15f+dz},halfPi},
        {.65f,{.50f,.91f*dy-.38f,.01f+dz},1.24f},
        {.80f,{1.03f,dy-.45f,.09f+dz},.39f},
        {1,{tall ? 1.29f : 1.12f,dy-.49f,.12f+dz},0}};
    return SampleKeys(steps,t);
}
inline void Place(float* out,const float* frame,Key k) noexcept {
    const float c=std::cos(k.yaw),s=std::sin(k.yaw);
    std::memcpy(out,frame,64);
    for(int j=0;j<3;++j){
        out[12+j]+=frame[j]*k.p.x+frame[j+4]*k.p.y+frame[j+8]*k.p.z;
        out[j]=frame[j]*c-frame[j+8]*s;
        out[8+j]=frame[j]*s+frame[j+8]*c;
    }
}
struct Move {
    Profile profile{};
    float local[3]{};
    bool Start(const float* from,const float* seat,Profile p) noexcept {
        profile=p;
        const float x=from[0]-seat[12],y=from[1]-seat[13],z=from[2]-seat[14];
        const float d=x*x+y*y+z*z;
        if(!std::isfinite(d) || d>2500.f)return false;
        for(int i=0;i<3;++i){
            const float* axis=seat+4*i;
            local[i]=x*axis[0]+y*axis[1]+z*axis[2];
            if(!std::isfinite(local[i]))return false;
        }
        return true;
    }
    // Work on a render copy only. The native seat, collision controller, camera and network
    // position retain their actual transform. Local offsets follow a turning vehicle.
    void Draw(float* out,const float* seat,float phase,bool enclosed=false,bool leaving=false) const noexcept {
        std::memcpy(out,seat,16*sizeof(float));
        if(profile.route!=Route::ordinary){
            const Point from{local[0],local[1],local[2]};
            Place(out,seat,Track(profile.route,from,leaving ? 1.f-phase : phase,profile.action==Action::fly));
            return;
        }
        if(phase>=1.f)return;
        const bool high=enclosed && (profile.action==Action::climb || profile.action==Action::fly);
        // A straight line enters through the hull. Gain height before crossing the deck,
        // then lower through the hatch. Travel down the same route when dismounting.
        const float begin=high ? 0.29f : 0.f,end=high ? 0.84f : 1.f;
        const float travel=leaving ? Smooth((1.f-phase-begin)/(end-begin)) :
                                    1.f-Smooth((phase-begin)/(end-begin));
        const float lift=Smooth(phase*2.f)*Smooth((1.f-phase)*2.f);
        const float angle=profile.lean*.32f*lift;
        const float c=std::cos(angle),s=std::sin(angle);
        for(int j=0;j<3;++j){
            out[12+j]+=travel*(local[0]*seat[j]+local[1]*seat[4+j]+local[2]*seat[8+j]);
            out[4+j]=seat[4+j]*c+seat[8+j]*s;
            out[8+j]=seat[8+j]*c-seat[4+j]*s;
        }
        if(high){
            const float t=leaving ? 1.f-phase : phase;
            const float entryHeight=leaving ? seat[13] : seat[13]+local[1];
            const float hatchHeight=leaving ? seat[13]+local[1] : seat[13];
            const float clearance=entryHeight+1.39f+profile.rise*0.53f;
            const float above=clearance>hatchHeight+0.46f ? clearance : hatchHeight+0.46f;
            out[13]=entryHeight+(above-entryHeight)*Smooth(t/0.47f)+(hatchHeight-above)*Smooth((t-0.7f)/0.3f);
            const float side=local[0]<0.f ? -1.f : 1.f;
            for(int j=0;j<3;++j)out[12+j]+=side*seat[j]*0.88f*lift;
        }else out[13]+=profile.rise*lift;
        const float u=leaving ? 1.f-phase : phase;
        const float load=Pulse(u,0.f,0.16f,0.36f);
        const float tuck=Pulse(u,0.42f,0.73f,1.f);
        out[13]-=.24f*load+.33f*tuck;
        if(profile.action==Action::mount){
            // Keep the pelvis over the supporting leg until the far boot clears the saddle.
            const float startY=leaving ? seat[13] : seat[13]+local[1];
            const float endY=leaving ? seat[13]+local[1] : seat[13];
            const float saddle=std::fmax(startY+.13f,endY);
            out[13]=startY+(saddle-startY)*Smooth(u/.58f)+.22f*Pulse(u,.18f,.58f,.9f)
                        -.085f*load+(endY-saddle)*Smooth((u-.86f)/.14f);
        }
        if(profile.action==Action::step && enclosed){
            // Duck into a side door and turn from the step to the seat.
            const float yaw=-std::atan2(local[0],-local[2])*Pulse(u,0.f,.33f,.88f);
            const float co=std::cos(yaw),si=std::sin(yaw);
            for(int j=0;j<3;++j){
                const float axis=out[j];
                out[j]=axis*co-out[8+j]*si;
                out[8+j]=axis*si+out[8+j]*co;
            }
            out[13]-=.43f*Smooth((u-.37f)/.45f);
        }
    }
};

// Only the local soldier button performs a survey. The native team walk owns
// the candidates for its duration. Acquire strong identity outside the walk.
struct Survey {
    void* rider=nullptr;
    unsigned char* vehicle=nullptr;
    unsigned seat=0;
    float distance=0.f;
};
inline Survey survey{};
struct Claim {
    const void* rider=nullptr;
    const void* vehicle=nullptr;
    const void* seat=nullptr;
    std::uint64_t start=0;
    Profile profile{};
    float origin[3]{};
    Move approach{};
    float destination[16]{};
    bool enclosed=false,committing=false,hasGrips=false;
    float grips[6]{};
};
inline Claim claims[4]{};
inline Claim* For(const void* rider) noexcept {
    if(rider)for(auto& c:claims)if(c.rider==rider)return &c;
    return nullptr;
}
inline bool Taken(const void* seat,const void* requester) noexcept {
    for(const auto& c:claims)if(c.rider && c.rider!=requester && c.seat==seat)return true;
    return false;
}
inline bool installed=false;
}
