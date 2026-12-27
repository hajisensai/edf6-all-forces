// AngelScript entry points for Steam 678CCB46. Preserve both rain ABIs and gameplay.
using RainFn=void(*)(void*,float,float,float,int,float,float);
using InternalRainFn=void(*)(void*,float,float,float,float,float,float,float,float,float,int,float,float,float);
using FadeFn=void(*)(void*,int,float,float,float,float,float);
RainFn stockRain=nullptr;
InternalRainFn stockInternalRain=nullptr;
FadeFn stockFade=nullptr;
// Script callbacks, contact processing and Tick can be on different threads.
// Keep only the registered target's identity and a copy of its last world position.
history::Sequence sequence{};
SRWLOCK sequenceLock=SRWLOCK_INIT;
struct SequenceLock {
    SequenceLock() noexcept {AcquireSRWLockExclusive(&sequenceLock);}
    ~SequenceLock() noexcept {ReleaseSRWLockExclusive(&sequenceLock);}
};
using TalkFn=void(*)(void*,const void*,const void*,const void*,unsigned,float);
using ShowFn=void(*)(void*,float,float);
TalkFn stockTalk=nullptr;
ShowFn stockShow=nullptr;
bool historyInstalled=false;

// Factor_ObjectDestroy locks the script object's weak reference here. Use the
// result during that native strong reference's lifetime. No retained game pointers.
void* ObserveDestroyTarget(void* wrapper,void* output) {
    const auto resolve=reinterpret_cast<void*(*)(void*,void*)>(image+0x19E420);
    void* result=resolve(wrapper,output);
    const auto* obj=*static_cast<const unsigned char**>(output);
    if(obj && WeakPartObject(obj) && Readable(obj+edf::kPosition,12)){
        SequenceLock guard;
        sequence.Track(reinterpret_cast<std::uintptr_t>(obj)+0x1108,reinterpret_cast<const float*>(obj+edf::kPosition));
    }
    return result;
}
// GrandMotherParts_Weak slot 17 asks for the weak locator's world matrix
// before inverting it for the hit test. Prefer that over the part's pivot.
void* ObserveLocator(void* locator,float* matrix) {
    const auto original=reinterpret_cast<void*(*)(void*,float*)>(image+0x6BB5A0);
    void* result=original(locator,matrix);
    SequenceLock guard;
    sequence.Position(reinterpret_cast<std::uintptr_t>(locator),matrix+12);
    return result;
}
void HistoryTalk(void* script,const void* actor,const void* cue,const void* extra,unsigned flags,float wait) {
    // The native MSVC wstring is passed by reference. Nine code units exceed its inline capacity.
    if(historyInstalled && optEnabled.load() && cue && Readable(cue,32)){
        const auto* data=static_cast<const unsigned char*>(cue);
        std::size_t size=0,capacity=0;
        std::memcpy(&size,data+16,8);std::memcpy(&capacity,data+24,8);
        if(size==9 && capacity>=size){
            const wchar_t* id=nullptr;std::memcpy(&id,data,sizeof(id));
            if(id && Readable(id,18)){
                bool started=false;
                {SequenceLock guard;started=sequence.Cue(id,size);}
                if(started)Log("GPUFX history cue: ring ending");
            }
        }
    }
    stockTalk(script,actor,cue,extra,flags,wait);
}
void HistoryShow(void* window,float vertical,float seconds) {
    bool started=false;
    {
        SequenceLock guard;
        const bool waiting=sequence.frame.handOff<0;
        sequence.Show(vertical,seconds);
        started=waiting && sequence.frame.handOff==0;
    }
    if(started)Log("GPUFX history story: handing off to WhiteOutMessage");
    stockShow(window,vertical,seconds);
}

void ObserveRain(int count,float alpha) noexcept {
    WeatherSync::rain=count>0 && alpha>0 ? static_cast<unsigned>(std::fmin(100.0f,alpha*100.0f)) : 0;
}
void Rain(void* script,float rainFade,float reflection,float speed,int count,float fall,float alpha) {
    ObserveRain(count,alpha);
    stockRain(script,rainFade,reflection,speed,count,fall,alpha);
}
void InternalRain(void* script,float a,float b,float c,float d,float e,float f,float g,float h,float i,int count,float j,float k,float alpha) {
    ObserveRain(count,alpha);
    stockInternalRain(script,a,b,c,d,e,f,g,h,i,count,j,k,alpha);
}
void EnvFade(void* tool,int type,float x,float y,float z,float w,float duration) {
    if(historyInstalled && optEnabled.load() && installed.load()){
        bool matched=false;
        {
            SequenceLock guard;
            matched=sequence.Fade(reinterpret_cast<std::uintptr_t>(tool),type,x,y,z,w,duration);
        }
        if(matched){
            if(type==13)Log("GPUFX history wave: fog sequence complete");
            return;
        }
    }
    stockFade(tool,type,x,y,z,w,duration);
}
void InstallAtmosphere() noexcept {
    constexpr unsigned char rain[]={0x40,0x55,0x48,0x8d,0x6c,0x24,0xc1,0x48,0x81,0xec,0,1,0,0};
    constexpr unsigned char internal[]={0x40,0x55,0x48,0x8d,0x6c,0x24,0xf9,0x48,0x81,0xec,0,1,0,0};
    constexpr unsigned char fadePrefix[]={0x40,0x53,0x48,0x83,0xec,0x30,0xf3,0x0f,0x10,0x44,0x24,0x60,0x8b,0xda};
    stockRain=reinterpret_cast<RainFn>(HookPrefix(0x1b9bd0,reinterpret_cast<const void*>(&Rain),rain));
    stockInternalRain=reinterpret_cast<InternalRainFn>(HookPrefix(0x1bdad0,reinterpret_cast<const void*>(&InternalRain),internal));
    stockFade=reinterpret_cast<FadeFn>(HookPrefix(0x1a5fb0,reinterpret_cast<const void*>(&EnvFade),fadePrefix));
    constexpr unsigned char talk[]={0x40,0x53,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0x80,0,0,0};
    constexpr unsigned char show[]={0x48,0x89,0x5c,0x24,8,0x57,0x48,0x83,0xec,0x30,0x48,0x8b,0x41,0x20,0x83,0xa0,0xb0,2,0,0,0xfe};
    bool changed=false;
    const bool target=RedirectCall(image+0x1A26EC,image+0x19E420,reinterpret_cast<void*>(&ObserveDestroyTarget),changed);
    const bool position=RedirectCall(image+0x37C7D5,image+0x6BB5A0,reinterpret_cast<void*>(&ObserveLocator),changed);
    stockTalk=reinterpret_cast<TalkFn>(HookPrefix(0x1BB8A0,reinterpret_cast<const void*>(&HistoryTalk),talk));
    stockShow=reinterpret_cast<ShowFn>(HookPrefix(0x1CD130,reinterpret_cast<const void*>(&HistoryShow),show));
    historyInstalled=target && position && stockTalk && stockShow && stockFade;
    Log("GPUFX history transition ready=%d target=%d locator=%d cue=%d story=%d",historyInstalled,target,position,stockTalk!=nullptr,stockShow!=nullptr);
    Log("GPUFX rain=%d internal rain=%d time gate=%d",stockRain!=nullptr,stockInternalRain!=nullptr,stockFade!=nullptr);
}

struct SkyFrame {
    float time=0,shower=0;
    history::Frame rewind{};
    void Draw(const float* view,std::vector<ShapePrim>& out) const {
        if(shower<=0 && rewind.age<0)return;
        float inv[16];
        if(!shapes::Invert4(view,inv))return;
        const float* eye=inv+12;
        if(shower>0)atmosphere::Shower(time,[&](float x,float y,float z,float tx,float ty,float tz,float width,float alpha){
            const float a[]={eye[0]+x,eye[1]+y,eye[2]+z},b[]={eye[0]+tx,eye[1]+ty,eye[2]+tz};
            constexpr float hot[]={1,0.94f,0.78f},ember[]={1,0.27f,0.052f};
            const float k=alpha*atmosphere::Smooth(0,1,shower);
            shapes::EmitCapsule(a,b,width,0.32f,ember,hot,4*k,1,1,k,out);
            shapes::EmitCapsule(a,b,width*3.2f,0.1f,ember,hot,0.22f*k,1,1,k,out);
            shapes::GlowSphere head{};
            std::memcpy(head.center,a,sizeof(a));head.radius=width*5;
            shapes::EmitGlow(head,time,k,out);
        });
        if(rewind.age>=0){
            auto wave=shapes::Blank(ShapeType::history,rewind.origin,0,1);
            wave.p[0]=rewind.age;wave.p[1]=rewind.transition;wave.p[2]=rewind.handOff;
            out.push_back(wave);
        }
    }
};
SkyFrame sky,publishedSky;
struct WetGrid {
    static constexpr int N=25;
    using Terrain=water::Basin<N>;
    water::Window<N> windows[2];
    water::Stores stores{};
    water::Waves waves{};
    water::WindWaves drift{};
    unsigned count=0;
    float rain=0;
    std::vector<ShapePrim> tiles;

    // Also move the last published snapshot: a shifted frame may be
    // presented before the next simulation step rebuilds the tiles.
    void MoveTiles(std::vector<ShapePrim>& frame,const float* off) const noexcept {
        for(auto& tile:frame) {
            AddOffset(tile.pos,off);
            if(tile.type!=static_cast<std::uint32_t>(ShapeType::liquid))continue;
            for(auto* wave:{tile.color,tile.core})if(wave[3]>0.f) {
                wave[0]+=off[0];wave[1]+=off[2];
            }
            tile.p[3]=drift.phase[0];tile.soft=drift.phase[1];
        }
    }
    // The world shifted while one of the surveys could still be half done.
    void MoveOrigin(const float* off) noexcept {
        for(auto& window:windows)window.MoveOrigin(off);
        waves.MoveOrigin(off);
        drift.Offset(off[0],off[2]);
        MoveTiles(tiles,off);
    }
    void Disturb(const float* at,float strength) noexcept {
        for(unsigned i=0;i<count;++i)if(windows[i].ready && windows[i].active.Index(at[0],at[2])>=0) {
            waves.Add(at,strength);return;
        }
    }
    water::Surface Surface(float x,float y,float z) const noexcept {
        water::Surface result{};result.film=stores.film;
        float best=1.e9f;
        for(unsigned j=0;j<count;++j)if(windows[j].ready) {
            const auto& grid=windows[j].active;
            const int cell=grid.Index(x,z);
            if(cell<0)continue;
            const auto s=grid.At(cell,stores);
            const float surface=s.Wet() ? s.water : s.floor;
            const float delta=std::fabs(surface-y);
            if(delta<best && delta<.55f) {
                result=s;best=delta;
            }
        }
        return result;
    }
    bool PondAt(float x,float y,float z,float& surface) const noexcept {
        for(unsigned i=0;i<count;++i)if(windows[i].ready) {
            const auto& grid=windows[i].active;
            const auto s=grid.At(grid.Index(x,z),stores);
            // Discard a pond below a bridge. Sea tests keep their own
            // native queries and account for the event's vertical reach.
            if(s.Wet() && s.floor<=s.water && std::fabs(s.floor-y)<.25f &&
               s.water>=y-.01f) {
                surface=s.water;return true;
            }
        }
        return false;
    }
    void RainSound(const float* pos,float& amount,float& drips) const noexcept {
        water::RainAt(windows,count,pos,stores.eave,amount,drips);
    }

    static water::Column Probe(float x,float y,float z,bool wet) noexcept {
        water::Column c{};
        float seaY=0.f;
        if(SeaAt(x,z,&seaY)==Sea::water && std::isfinite(seaY))c.sea=seaY;
        if(!wet)return c;
        // Start at head height rather than 60 m in the sky. A downward
        // ray from the sky would find a bridge deck instead of its floor.
        const float top[]{x,y+1.5f,z},bottom[]{x,y-30.f,z};
        float hit[3]{};
        if(MapGroundRay(top,bottom,hit)>=0 && std::isfinite(hit[1]))c.floor=hit[1];
        const float upper=std::isfinite(c.floor) && !(c.sea>c.floor) ? c.floor : c.sea;
        if(std::isfinite(upper)) {
            const float start[]{x,upper+.08f,z},end[]{x,upper+150.f,z};
            if(MapFixedRay(start,end,hit)>=0.f && std::isfinite(hit[1]))c.roof=hit[1];
        }
        return c;
    }
    void DrawDrip(const Terrain& terrain,int i,int below,float dt) {
        const float h=terrain.columns[i].roof-terrain.columns[below].floor;
        const float x=.4f*terrain.X(i)+.6f*terrain.X(below),z=.4f*terrain.Z(i)+.6f*terrain.Z(below);
        const auto seed=atmosphere::HashU32(static_cast<std::uint32_t>(i));
        const float fall=std::sqrt(2.f*h/9.81f);
        const float period=fall+.12f+.36f*atmosphere::Hash01(seed);
        const float t=std::fmod(sky.time+period*atmosphere::Hash01(seed+1),period);
        const float floor=terrain.columns[below].floor;
        if(t>=fall) {
            if(t-fall<dt) {
                const float at[]{x,floor,z};
                Disturb(at,stores.eave*.075f);
            }
            return;
        }
        const float* wind=pool->Wind();
        auto point=[&](float time,float* p){
            const float drift=.06f*time*time;
            p[0]=x+wind[0]*drift;p[1]=floor+h-4.905f*time*time;p[2]=z+wind[2]*drift;
        };
        float a[3],b[3];point(t,a);point((std::max)(0.f,t-.018f),b);
        if(t<.025f)return;
        constexpr float tint[]{.35f,.48f,.59f},glint[]{.65f,.78f,.86f};
        shapes::EmitCapsule(a,b,.007f,.24f,tint,glint,.34f*stores.eave,.3f,.035f,1.f,tiles);
    }
    void Tick(float dt) {
        if(!(dt>0.f))return;
        waves.Advance(dt);
        const float* wind=pool->Wind();
        drift.Step(dt,wind[0],wind[2]);
        float eyes[2][3]{};
        if(!MapRayReady() || !ListenerPosition(eyes[0])) {
            count=0;tiles.clear();for(auto& w:windows)w.Clear();return;
        }
        count=1;
        unsigned char* humans[2]{};
        const int n=LocalPlayers(humans,2);
        for(int j=0;j<n;++j) {
            if(!humans[j] || humans[j]==PlayerHuman() || !Readable(humans[j],edf::kPosition+12))continue;
            std::memcpy(eyes[1],humans[j]+edf::kPosition,12);
            const float dx=eyes[0][0]-eyes[1][0],dy=eyes[0][1]-eyes[1][1],dz=eyes[0][2]-eyes[1][2];
            if(dx*dx+dy*dy+dz*dz>16.f)count=2;
        }
        if(count<2)windows[1].Clear();
        tiles.clear();
        const bool wet=rain>0 || stores.SurveyRain();
        for(unsigned j=0;j<count;++j) {
            auto& window=windows[j];
            window.Survey(dt,eyes[j],wet,(wet ? 8 : 16)/static_cast<int>(count),Probe);
            if(!window.ready)continue;
            const auto& terrain=window.active;
            if(!terrain.hasWater && stores.eave<=.01f)continue;
            int drips=0;
            for(int step=0;step<N*N;++step) {
                const int i=water::Window<N>::IndexOf(step);
                const float px=terrain.X(i),pz=terrain.Z(i);
                const auto surface=terrain.At(i,stores);
                if(!surface.Wet() && !(stores.eave>.01f && drips<18 && std::isfinite(surface.roof)))continue;
                if(j && windows[0].ready) {
                    const auto& first=windows[0].active;
                    const int old=first.Index(px,pz);
                    if(old>=0 && std::fabs(first.origin[1]-terrain.origin[1])<2.f) {
                        const auto previous=first.At(old,stores);
                        if(previous.Wet() || !surface.Wet())continue;
                    }
                }
                if(stores.eave>.01f && drips<18 && std::isfinite(surface.roof)) {
                    const int below=terrain.RunoffNeighbour(i);
                    if(below>=0){DrawDrip(terrain,i,below,dt);++drips;}
                }
                if(!surface.Wet())continue;
                const bool pond=surface.water>surface.floor && !(terrain.columns[i].sea>surface.floor);
                const float opacity=pond ? atmosphere::Smooth(.002f,.022f,surface.water-surface.floor) : 1.f;
                float pos[]{px,surface.water+.012f,pz};
                auto tile=shapes::Blank(ShapeType::liquid,pos,drift.phase[1],opacity);
                tile.u[0]=tile.v[2]=Terrain::pitch*.5f;
                tile.p[0]=pond ? 1.f : 0.f;tile.p[1]=sky.time;tile.p[2]=surface.exposed ? rain : 0.f;
                tile.p[3]=drift.phase[0];
                waves.At(pos,tile.color,tile.core);
                tiles.push_back(tile);
            }
        }
    }
};
std::unique_ptr<WetGrid> waterGrid;
std::vector<ShapePrim> publishedWater,renderWater;
void TickAtmosphere(float dt) {
    if(!waterGrid)waterGrid=std::make_unique<WetGrid>();
    sky.time+=dt;
    if(meteorPublished.exchange(false))sky.shower=7;
    sky.shower=std::fmax(0.0f,sky.shower-dt);
    WeatherSync::shower=sky.shower>0 ? 1u : 0u;
    {SequenceLock guard;sequence.Advance(dt);sky.rewind=sequence.frame;}
    waterGrid->Tick(dt);
}
