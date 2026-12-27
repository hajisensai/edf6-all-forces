// Local surface water. The queries that populate a survey are the only game
// dependency. All distances in metres and all times in simulation seconds.
#pragma once
#include "atmosphere.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace crew::gpufx::water {
constexpr float kMissing=std::numeric_limits<float>::quiet_NaN();
inline float Unit(float a) noexcept {return a>0.f ? (std::min)(a,1.f) : 0.f;}
inline float DryDust(float film) noexcept {
    const float dry=1.f-Unit(film);
    return dry*dry;
}
// Three stores, all driven by the same measured precipitation. Shallow
// water and roof runoff empty first. Soil moisture can outlive both.
struct Stores {
    float film=0.f,pond=0.f,eave=0.f;
    void Step(float dt,float rain) noexcept {
        if(!(dt>0.f) || !std::isfinite(dt))return;
        rain=Unit(rain);
        auto follow=[&](float& v,float fill,float dry) {
            v+=(rain-v)*(1.f-std::exp(-dt/(rain>v ? fill : dry)));
            if(v<1.e-4f && rain==0.f)v=0.f;
        };
        follow(film,3.f,45.f);follow(pond,6.f,14.f);follow(eave,1.5f,4.f);
    }
    bool SurveyRain() const noexcept {return film>.005f || pond>.002f || eave>.01f;}
};

// Phase along the two wave vectors used by Liquid. Integrate an eased
// velocity so a gust changes the drift without teleporting any crest.
// Keep only the phase modulo 2 pi, even on long streamed missions.
struct WindWaves {
    float phase[2]{},velocity[2]{};
    void Offset(float dx,float dz) noexcept {
        constexpr double turn=6.283185307179586;
        phase[0]=float(std::remainder(phase[0]+.7*dx+.5*dz,turn));
        phase[1]=float(std::remainder(phase[1]-.6*dx+.85*dz,turn));
    }
    void Step(float dt,float windX,float windZ) noexcept {
        if(!(dt>0.f) || !std::isfinite(dt+windX+windZ))return;
        constexpr float tau=.55f;
        const float portion=1.f-std::exp(-dt/tau);
        auto distance=[&](float& speed,float target) {
            target=std::clamp(target,-20.f,20.f);
            const float metres=target*dt+(speed-target)*(tau*portion);
            speed+=(target-speed)*portion;
            return .23f*metres;
        };
        Offset(distance(velocity[0],windX),distance(velocity[1],windZ));
    }
};

struct Surface {
    float floor=kMissing,water=kMissing,roof=kMissing,film=0.f;
    bool exposed=true;
    bool Wet() const noexcept {return std::isfinite(water);}
    bool Covered(float y) const noexcept {return std::isfinite(roof) && y<roof-.04f;}
};
struct Column {
    float floor=kMissing,sea=kMissing,roof=kMissing;
};
// Points are in a small square, at the floor of the listener's storey.
// Double-buffer the survey: no frame can combine an old surface height
// with the coordinates of a new, partially sampled window.
template<int N> struct Basin {
    static_assert(N>2 && (N&1));
    static constexpr int kCells=N*N;
    static constexpr float pitch=1.35f;
    float origin[3]{};
    std::array<Column,kCells> columns{};
    std::array<float,kCells> outlets{};
    std::array<float,kCells> capacity{};
    bool hasWater=false;
    float X(int i) const noexcept {return origin[0]+pitch*float(i%N-N/2);}
    float Z(int i) const noexcept {return origin[2]+pitch*float(i/N-N/2);}
    bool Nearby(const float* eye,float limit) const noexcept {
        return std::fabs(eye[0]-origin[0])<limit && std::fabs(eye[2]-origin[2])<limit &&
               std::fabs(eye[1]-origin[1])<(std::max)(limit,3.f);
    }
    int Index(float x,float z) const noexcept {
        const float tx=(x-origin[0])/pitch+float(N/2)+.5f,tz=(z-origin[2])/pitch+float(N/2)+.5f;
        if(!(tx>=0 && tx<N && tz>=0 && tz<N))return -1;
        return static_cast<int>(tz)*N+static_cast<int>(tx);
    }
    void MoveOrigin(const float* off) noexcept {
        for(int j=0;j<3;++j)origin[j]+=off[j];
        for(auto& c:columns){c.floor+=off[1];c.sea+=off[1];c.roof+=off[1];}
        for(auto& h:outlets)h+=off[1];
    }
    void Finish(bool wet) {
        // A covered cell has no rainfall feeding it, and drains adjacent
        // cells like a missing one. Never fill an interior through a roof.
        capacity.fill(0.f);hasWater=false;
        for(const auto& c:columns)if(std::isfinite(c.sea)){hasWater=true;break;}
        if(!wet){outlets.fill(kMissing);return;}
        float floors[kCells];
        for(int i=0;i<kCells;++i) {
            const Column& c=columns[i];
            floors[i]=std::isfinite(c.roof) || c.sea>=c.floor ? kMissing : c.floor;
        }
        atmosphere::PuddleWaterLevel<N>(floors,outlets.data(),pitch);
        // One water line per connected depression. Two adjacent cells of
        // different floor heights must still meet along a flat water plane
        // when the basin is only half full.
        int queue[kCells];
        for(int i=0;i<kCells;++i) {
            if(capacity[i]!=0.f || !(outlets[i]>floors[i]))continue;
            int count=1;queue[0]=i;capacity[i]=-1.f;
            float head=outlets[i]-floors[i];
            for(int at=0;at<count;++at) {
                const int c=queue[at];
                for(int next:{c-N,c-1,c+1,c+N}) {
                    if(next<0 || next>=kCells || capacity[next]!=0.f ||
                       !(outlets[next]>floors[next]) || outlets[i]!=outlets[next])continue;
                    head=(std::max)(head,outlets[i]-floors[next]);
                    queue[count++]=next;capacity[next]=-1.f;
                }
            }
            for(int j=0;j<count;++j)capacity[queue[j]]=head;
            hasWater=true;
        }
    }
    Surface At(int i,const Stores& stores) const noexcept {
        if(i<0 || i>=kCells)return {};
        const Column& c=columns[i];
        Surface result{};
        result.floor=c.floor;result.roof=c.roof;
        result.exposed=!std::isfinite(c.roof);
        result.film=result.exposed ? stores.film : 0.f;
        if(std::isfinite(c.sea) && (!std::isfinite(c.floor) || c.sea>c.floor+.01f))result.water=c.sea;
        else if(result.exposed && stores.pond>.002f) {
            // Bound the amount of rain water independently of the depth
            // of the depression: no instant half-metre puddles in a crater.
            const float head=capacity[i];
            if(head>0.f && head<.5f) {
                const float level=outlets[i]-head+(std::min)(head,.16f)*Unit(stores.pond*1.3f);
                if(level>c.floor+.002f)result.water=level;
            }
        }
        return result;
    }
    // Use a roof edge only when the connected floor continues beyond it.
    // This excludes a vertical cliff, a wall base, an unobserved cell,
    // and the outer border of the sampling window.
    int RunoffNeighbour(int i) const noexcept {
        if(i<0 || i>=kCells || i%N==0 || i%N==N-1 || i<N || i>=kCells-N)return -1;
        const Column& c=columns[i];
        const float clearance=c.roof-c.floor;
        if(!(clearance>1.5f && clearance<17.f))return -1;
        for(const int n:{i-1,i+1,i-N,i+N}) {
            const auto& other=columns[n];
            if(!std::isfinite(other.roof) && std::fabs(c.floor-other.floor)<.55f)return n;
        }
        return -1;
    }
};

template<int N> struct Window {
    Basin<N> active{},next{};
    bool ready=false,hydrology=false;
    int cursor=0;
    float refresh=0;
    void Clear() noexcept {ready=hydrology=false;cursor=0;refresh=0;}
    void MoveOrigin(const float* off) noexcept {active.MoveOrigin(off);next.MoveOrigin(off);}
    template<class Probe>
    void Survey(float dt,const float* eye,bool wet,int budget,Probe probe) {
        if(!eye || !std::isfinite(eye[0]+eye[1]+eye[2])){Clear();return;}
        if(!(dt>0.f))return;
        if(ready && !active.Nearby(eye,12.f))Clear();
        if(hydrology!=wet){hydrology=wet;cursor=0;refresh=0;}
        if(cursor && !next.Nearby(eye,4.f)) {
            // A fast vehicle can outrun a full scan. Publish any finished
            // concentric rings and move on, never filling unknown edges.
            if(cursor>=25 && next.Nearby(eye,10.f)) {
                for(int k=cursor;k<Basin<N>::kCells;++k)next.columns[IndexOf(k)]={};
                next.Finish(wet);active=next;ready=true;
            }
            cursor=0;refresh=0;
        }
        if(!cursor) {
            refresh-=dt;
            if(ready && refresh>0.f && active.Nearby(eye,Basin<N>::pitch*2.f))return;
            next.origin[0]=std::round(eye[0]/Basin<N>::pitch)*Basin<N>::pitch;
            next.origin[1]=eye[1];
            next.origin[2]=std::round(eye[2]/Basin<N>::pitch)*Basin<N>::pitch;
        }
        // Sample in centre-out order so nearby roof data is available
        // for sounds even when this is the first survey in a new area.
        while(budget-->0 && cursor<Basin<N>::kCells) {
            const int i=IndexOf(cursor++);
            next.columns[i]=probe(next.X(i),next.origin[1],next.Z(i),wet);
        }
        if(cursor==Basin<N>::kCells) {
            next.Finish(wet);active=next;ready=true;cursor=0;
            refresh=wet ? .65f : 4.f;
        }
    }
    static int IndexOf(int step) noexcept {
        if(!step)return N*N/2;
        const int ring=(static_cast<int>(std::sqrt(float(step)))+1)/2;
        const int side=2*ring,begin=(side-1)*(side-1),offset=step-begin;
        const int lo=N/2-ring,hi=N/2+ring;
        switch(offset/side) {
            case 0:return lo*N+lo+offset;
            case 1:return (lo+offset-side)*N+hi;
            case 2:return hi*N+hi-(offset-2*side);
            default:return (hi-offset+3*side)*N+lo;
        }
    }
    bool Covered(const float* pos) const noexcept {
        if(cursor>0) {
            const int i=next.Index(pos[0],pos[2]);
            if(i>=0) {
                const int radius=(std::max)(std::abs(i%N-N/2),std::abs(i/N-N/2));
                const int size=radius*2+1;
                if(cursor>=size*size)return next.columns[i].roof>pos[1]+.04f;
            }
        }
        if(!ready)return false;
        const int i=active.Index(pos[0],pos[2]);
        return i>=0 && active.columns[i].roof>pos[1]+.04f;
    }
    float RunoffAt(const float* pos,float eave) const noexcept {
        if(!ready || !(eave>.01f))return 0;
        const int index=active.Index(pos[0],pos[2]);
        if(index<0)return 0;
        const int cx=index%N,cz=index/N;
        float level=0;
        for(int k=(std::max)(1,cz-5);k<=(std::min)(N-2,cz+5);++k)
            for(int i=(std::max)(1,cx-5);i<=(std::min)(N-2,cx+5);++i) {
                const int id=k*N+i;
                if(active.RunoffNeighbour(id)<0)continue;
                const float dx=pos[0]-active.X(id),dz=pos[2]-active.Z(id);
                const float dy=pos[1]-active.columns[id].floor;
                const float gain=eave*Unit(1.f-(dx*dx+dz*dz+dy*dy)*.021f);
                level=(std::max)(level,gain);
            }
        return level;
    }
};

template<int N>
inline void RainAt(const Window<N>* windows,unsigned count,const float* pos,float eave,
                   float& rain,float& drips) noexcept {
    drips=0;
    if(!pos || !std::isfinite(pos[0]+pos[1]+pos[2])){rain=0;return;}
    if(!(rain>0 || eave>.01f))return;
    float best=1.e9f;bool covered=false;
    for(unsigned j=0;j<count;++j) {
        const auto& window=windows[j];
        if(!window.ready && !window.cursor)continue;
        const auto& grid=window.ready ? window.active : window.next;
        if(grid.Index(pos[0],pos[2])<0)continue;
        const float dx=grid.origin[0]-pos[0],dy=grid.origin[1]-pos[1],dz=grid.origin[2]-pos[2];
        const float d=dx*dx+4.f*dy*dy+dz*dz;
        if(d<best){best=d;covered=window.Covered(pos);}
        drips=(std::max)(drips,window.RunoffAt(pos,eave));
    }
    if(covered)rain=0;
}

// The sampled deck can be closer than the sea. Use a puddle only if it is
// on this collision layer, never on a roof or road above the current contact.
inline bool LiquidAt(const Surface& here,bool floor,float floorY,float bodyY,float radius,
                     bool hasSea,float seaY,float& height) noexcept {
    if(floor && !std::isfinite(floorY))return false;
    const bool pond=here.Wet() && std::isfinite(here.floor) && floor &&
        std::fabs(floorY-here.floor)<.24f && here.water>floorY+.002f;
    if(!pond && (!hasSea || !std::isfinite(seaY) || (floor && seaY<=floorY+.01f)))return false;
    const float level=pond ? here.water : seaY;
    if(!(level<bodyY+radius))return false;
    height=level;return true;
}
struct Emission {
    float dust=0,water=0,mist=0;
};
inline Emission Response(float film,bool liquid,bool hot=false) noexcept {
    if(liquid)return {0,1,hot ? 1.f : .28f};
    const float f=Unit(film);
    const float thin=atmosphere::Smooth(.20f,.97f,f);
    return {DryDust(f),.32f*thin,(hot ? .50f : .08f)*thin};
}
// Distance rather than frame count determines alternating footsteps.
inline bool Stride(float& distance,float metres,float radius,bool landing) noexcept {
    const float spacing=std::clamp(radius*2.1f,.78f,5.f);
    if(landing){distance=0;return true;}
    distance+=(std::max)(0.f,metres);
    if(!(distance>=spacing))return false;
    distance=std::fmod(distance,spacing);
    return true;
}

// Keep the two strongest impacts *at each tile*, so a distant step
// cannot erase a shell's expanding ring on the other side of the map.
struct Waves {
    struct Pulse {float x=0,z=0,y=0,age=10,strength=0;};
    std::array<Pulse,16> entries{};
    void MoveOrigin(const float* off) noexcept {
        for(auto& e:entries){e.x+=off[0];e.y+=off[1];e.z+=off[2];}
    }
    void Advance(float dt) noexcept {
        if(dt>0.f)for(auto& e:entries)if(e.age<2.f)e.age+=dt;
    }
    void Add(const float* at,float strength) noexcept {
        if(!(strength>0.f) || !std::isfinite(at[0]+at[1]+at[2]+strength))return;
        const float gain=Unit(strength);
        Pulse* slot=nullptr;
        float least=2.f;
        for(auto& e:entries) {
            const float dx=at[0]-e.x,dz=at[2]-e.z;
            if(e.age<.11f && std::fabs(at[1]-e.y)<.25f && dx*dx+dz*dz<.8f) {
                if(gain<=e.strength)return;
                slot=&e;least=0;break;
            }
            const float score=e.strength*Unit(1.f-.5f*e.age);
            if(score<least){slot=&e;least=score;}
        }
        if(slot && gain>=least)*slot={at[0],at[2],at[1],0.f,gain};
    }
    void At(const float* pos,float* primary,float* secondary) const noexcept {
        const Pulse* first=nullptr;const Pulse* second=nullptr;
        float high=0.f,low=0.f;
        for(const auto& e:entries) {
            if(e.age>=2.f || std::fabs(e.y-pos[1])>.33f)continue;
            const float dx=e.x-pos[0],dz=e.z-pos[2],d2=dx*dx+dz*dz;
            const float radius=e.age*3.4f;
            if(d2>(radius+2.5f)*(radius+2.5f) || (radius>2.5f && d2<(radius-2.5f)*(radius-2.5f)))continue;
            const float score=e.strength*Unit(1.f-.5f*e.age)/(1.f+std::fabs(d2-radius*radius));
            if(score>high){second=first;low=high;first=&e;high=score;}
            else if(score>low){second=&e;low=score;}
        }
        auto copy=[](float* v,const Pulse* p) {
            if(!p){std::fill_n(v,4,0.f);return;}
            v[0]=p->x;v[1]=p->z;v[2]=p->age;v[3]=p->strength;
        };
        copy(primary,first);copy(secondary,second);
    }
};

// Snapshot sampled by game-thread contact handlers. Any stale or missing
// survey keeps the direct terrain / sea query as the authoritative source.
Surface SurfaceAt(float x,float y,float z) noexcept;
void Touch(const float* at,float strength) noexcept;
} // namespace crew::gpufx::water
