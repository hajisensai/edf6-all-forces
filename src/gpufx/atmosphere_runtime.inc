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
    static constexpr float pitch=1.35f;
    float x=0,z=0,ground[N*N]{},sea[N*N]{},level[N*N]{};
    int cursor=0;
    float refresh=0;
    bool raining=false;
    std::vector<ShapePrim> tiles;
    // An impact launches one coherent wave through adjacent tiles. Keep the latest
    // two contacts, including splashes whose centres fall outside a tile.
    struct Wave {float x=0,z=0,age=10,strength=0;};
    Wave waves[2]{};
    void Disturb(const float* at,float strength) noexcept {
        if(tiles.empty())return;
        if(waves[0].age<0.07f && waves[0].strength>=strength)return;
        waves[1]=waves[0];waves[0]={at[0],at[2],0,strength};
    }
    // The local origin moved: a half finished scan carries on (what it did not find stays NaN).
    void MoveOrigin(const float* off) noexcept {
        x+=off[0];z+=off[2];
        for(int i=0;i<N*N;++i){ground[i]+=off[1];sea[i]+=off[1];level[i]+=off[1];}
        for(auto& tile:tiles)AddOffset(tile.pos,off);
        for(Wave& wave:waves){wave.x+=off[0];wave.z+=off[2];}
    }
    bool PondAt(float px,float pz,float& surface) const noexcept {
        if(!raining)return false;
        for(const auto& t:tiles)if(t.p[0]>0 && std::fabs(t.pos[0]-px)<=pitch/2 && std::fabs(t.pos[2]-pz)<=pitch/2){
            surface=t.pos[1]-0.012f;return true;
        }
        return false;
    }
    void Tick(float dt,float rain) {
        if(dt<=0 || !MapRayReady())return;
        float eye[3];
        if(!ListenerPosition(eye))return;
        if(raining!=(rain>0)){
            raining=rain>0;cursor=0;refresh=0;
            if(!raining)tiles.erase(std::remove_if(tiles.begin(),tiles.end(),
                [](const ShapePrim& t){return t.p[0]>0;}),tiles.end());
        }
        if(!cursor){
            const float nextX=(std::round(eye[0]/pitch)-N/2)*pitch;
            const float nextZ=(std::round(eye[2]/pitch)-N/2)*pitch;
            refresh-=dt;
            if(refresh>0 && std::fabs(nextX-x)<pitch*2 && std::fabs(nextZ-z)<pitch*2)return;
            x=nextX;z=nextZ;
        }
        for(int budget=0;budget<16 && cursor<N*N;++budget,++cursor){
            float px=x+pitch*(cursor%N),pz=z+pitch*(cursor/N);
            sea[cursor]=ground[cursor]=NAN;
            float h=0;
            if(SeaAt(px,pz,&h)==Sea::water)sea[cursor]=h;
            if(rain<=0)continue;
            float top[]={px,eye[1]+60,pz},bottom[]={px,eye[1]-35,pz},hit[3]{};
            if(MapGroundRay(top,bottom,hit)>=0 && std::fabs(hit[1]-eye[1])<30)ground[cursor]=hit[1];
        }
        if(cursor<N*N)return;
        cursor=0;refresh=rain>0 ? 1.f : 5.f;tiles.clear();
        if(rain>0)atmosphere::PuddleWaterLevel<N>(ground,level,pitch);
        for(int i=0;i<N*N;++i){
            bool pond=rain>0 && level[i]>ground[i] && level[i]-ground[i]<0.5f &&
                      (!std::isfinite(sea[i]) || ground[i]>sea[i]);
            if(!pond && !std::isfinite(sea[i]))continue;
            float pos[]={x+pitch*(i%N),(pond ? level[i] : sea[i])+0.012f,z+pitch*(i/N)};
            auto tile=shapes::Blank(ShapeType::liquid,pos,0.0f,1);
            tile.u[0]=tile.v[2]=pitch*0.5f;
            tile.p[0]=pond ? 1.0f : 0.0f;
            tiles.push_back(tile);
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
    const float rain=0.01f*(std::max)(WeatherSync::rain.load(),WeatherSync::remoteRain.load());
    waterGrid->Tick(dt,rain);
    for(auto& wave:waterGrid->waves)wave.age+=dt;
    for(auto& tile:waterGrid->tiles){
        tile.p[1]=sky.time;tile.p[2]=rain;
        for(int j=0;j<2;++j){
            const auto& wave=waterGrid->waves[j];
            float* target=j ? tile.core : tile.color;
            target[0]=wave.x;target[1]=wave.z;target[2]=wave.age;target[3]=wave.age<2 ? wave.strength : 0;
        }
    }
}
