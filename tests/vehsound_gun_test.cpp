// src/vehsound.cpp as built (the production source), with the game's readers and the voices replaced: a 403's rail gun
// heard as the plugin's own report (Bore::rail: no War Thunder event), counted once a shot in Debug's tally
// (`report_rail`, audio::Note) and its near / far clips played after the sound's travel time; its stock FireSe held while
// ours plays and given back when the group is off; a reload, a frame with no shot and a second look in one frame no
// report; a shot received from another machine (+0x1544) one; two rail guns firing in one frame one report; a far tank
// still heard. What took a running game (a 403 that fires its rail gun near the camera) as a fixture: no game, no
// mission, a few milliseconds.
#include "../src/vehsound.cpp"
#include <cstdarg>
#include <cstdio>
#include <map>
#include <string>
#include <cwchar>

namespace fixture {
bool primer=false;
crew::Config config{};
ULONGLONG now=1000,frame=1;
float listener[3]{};
// The 403: its vtable (CarBase's engine sound at kEngineSlot), its controller, one seat holding its rail gun and a
// second one (the 4-round version) a test may give it; no engine / turret presets (an empty table: nothing to hold).
void* vtable[0x300/8]{};
unsigned char vehicle[0x2000]{},ctrl[0x40]{},seats[2*crew::kSeatStride]{},holders[2*0x48]{},weapon[2][0x1600]{};
unsigned char* holderList[2]{};   // the seat's weapons: pointers to their holders
unsigned char stockCue[crew::kCueBytes]{};   // the FireSe's {bank, cue} as the game made it
std::map<std::string,int> notes;             // Debug's tally: audio::Note's event, a count per call
std::map<int,int> played;                    // the one-shots played (audio::PlayOnce), by clip
const wchar_t* file=nullptr;                 // the weapons' SGO; nullptr: none read
const char* label="CANNON";const char* rtti=".?AVFactory@SolidBullet01Rail@@";float speed=40.0f;   // their round
int wtPlayed=0;float wtLongest=0.0f;
int fails=0,checks=0;
void Check(bool ok,const char* what){++checks;if(!ok){++fails;std::printf("FAIL: %s\n",what);}}
int Note(const char* n){const auto i=notes.find(n);return i==notes.end() ? 0 : i->second;}
int Played(int clip){const auto i=played.find(clip);return i==played.end() ? 0 : i->second;}

// The 403's rail gun as its SGO makes it (vsound_check's numbers): FireInterval 180, AmmoDamage 600, its FireSe at
// volume 1 not looping, a magazine of `ammo`.
void Gun(unsigned char* w,int ammo){
    std::memset(w,0,0x1600);
    edf::Put<std::int32_t>(w,crew::kFireInterval,180);edf::Put<std::int32_t>(w,crew::kFireBurst,1);
    edf::Put<float>(w,crew::kWeaponDamage,600.0f);edf::Put<float>(w,crew::kWeaponBlast,0.0f);
    edf::Put<float>(w,crew::kFirePreset+crew::kPresetVolume,1.0f);edf::Put<float>(w,crew::kFirePreset+crew::kPresetPitch,1.0f);
    std::memcpy(w+crew::kFirePreset+crew::kCues,stockCue,sizeof stockCue);
    edf::Put<std::int32_t>(w,crew::kWeaponAmmo,ammo);edf::Put<std::int32_t>(w,crew::kReloadTime,600);
}
void Reset(float distance,int guns=1){
    crew::sigOk=true;crew::ResetVehicleSound();notes.clear();played.clear();
    config=crew::Config{};config.enabled=true;config.vehicleSound=true;
    now=1000;frame=1;
    for(int i=0;i<8;++i)stockCue[i]=static_cast<unsigned char>(0xA0+i);   // a bank pointer's bytes: not null
    std::memset(vehicle,0,sizeof vehicle);std::memset(seats,0,sizeof seats);std::memset(holders,0,sizeof holders);
    vtable[crew::kEngineSlot]=crew::image+crew::kEngineSound;
    edf::Put<void*>(vehicle,0,vtable);edf::Put<void*>(vehicle,crew::kSelfCtrl,ctrl);
    const float at[3]={distance,0.0f,0.0f};std::memcpy(vehicle+crew::kPosition,at,12);
    edf::Put<float>(vehicle,crew::kMatrix+40,1.0f);   // its nose along +z
    edf::Put<void*>(vehicle,crew::kSeats,seats);edf::Put<std::uint64_t>(vehicle,crew::kSeatCount,1);
    holderList[0]=holders;holderList[1]=holders+0x48;edf::Put<void*>(seats,crew::kSeatWeapons,holderList);edf::Put<std::uint64_t>(seats,crew::kSeatWeaponCount,static_cast<std::uint64_t>(guns));
    for(int i=0;i<2;++i){edf::Put<void*>(holders+i*0x48,crew::kHolderWeapon,weapon[i]);Gun(weapon[i],i ? 4 : 10);}
}
void Step(){++frame;now+=16;crew::VehicleSound(vehicle);}
void Steps(int n){for(int i=0;i<n;++i)Step();}
// A shot as the game's fire makes it (0x6981E0: the wait set to FireInterval; a round gone).
void Fire(unsigned char* w){
    edf::Put<std::int32_t>(w,crew::kWeaponAmmo,edf::At<std::int32_t>(w,crew::kWeaponAmmo)-1);
    edf::Put<float>(w,crew::kCooldown,static_cast<float>(edf::At<std::int32_t>(w,crew::kFireInterval)));
}
// The game's countdown of the wait, a frame.
void Cool(unsigned char* w){
    const float c=edf::At<float>(w,crew::kCooldown);
    edf::Put<float>(w,crew::kCooldown,c>1.0f ? c-1.0f : 0.0f);
}
void Run(int n){for(int i=0;i<n;++i){Cool(weapon[0]);Cool(weapon[1]);Step();}}
bool Held(const unsigned char* w){return edf::At<const void*>(w,crew::kFirePreset+crew::kCues)==nullptr;}
void CheckKeys(){
    for(int i=0;i<crew::kVehicles;++i)
        Check(crew::keys[i]==crew::vehicles[i].ref.obj,"sound key matches the vehicle in its slot");
}
void SoundSlots(){
    Reset(100.0f,0);
    static unsigned char fleet[60][sizeof vehicle]{},controls[60][sizeof ctrl]{};
    for(int i=0;i<60;++i){
        std::memcpy(fleet[i],vehicle,sizeof vehicle);
        edf::Put<void*>(fleet[i],crew::kSelfCtrl,controls[i]);
        crew::VehicleSound(fleet[i]);
    }
    for(int i=0;i<60;++i)
        Check(crew::EntryFor(fleet[i],false)==(i<48 ? &crew::vehicles[i] : nullptr),"only the first 48 vehicles get slots in order");
    CheckKeys();

    // Refresh the survivors right at the expiry boundary so only the missing ten age out.
    ++frame;now+=crew::kStaleMs;
    for(int i=10;i<60;++i)crew::VehicleSound(fleet[i]);
    Check(crew::EntryFor(fleet[48],false)==nullptr,"a slot at the expiry boundary is still occupied");
    ++frame;++now;
    for(int i=10;i<48;++i)crew::VehicleSound(fleet[i]);
    for(int i=0;i<10;++i)Check(!crew::vehicles[i].ref && !crew::keys[i],"the first ten expired slots lose their keys");
    CheckKeys();
    for(int i=48;i<60;++i)crew::VehicleSound(fleet[i]);
    for(int i=10;i<48;++i)Check(crew::EntryFor(fleet[i],false)==&crew::vehicles[i],"a survivor keeps its slot");
    for(int i=48;i<60;++i)
        Check(crew::EntryFor(fleet[i],false)==(i<58 ? &crew::vehicles[i-48] : nullptr),"late arrivals take the ten vacated slots in order");
    CheckKeys();

    Reset(100.0f,0);Step();
    edf::Put<void*>(vehicle,crew::kSelfCtrl,controls[0]);Step();
    Check(crew::vehicles[0].ref.ctrl==ctrl && crew::vehicles[1].ref.Is(vehicle) &&
          crew::EntryFor(vehicle,false)==&crew::vehicles[1],"a reused address with a different control block gets a new slot");
    CheckKeys();
    now+=crew::kStaleMs;++frame;crew::VehicleSound(vehicle);
    Check(!crew::vehicles[0].ref && !crew::keys[0] && crew::EntryFor(vehicle,false)==&crew::vehicles[1],
          "only the old identity expires at a reused address");
    CheckKeys();
    config.vehicleSound=false;Step();
    Check(!crew::vehicles[1].ref && !crew::keys[1] && !crew::EntryFor(vehicle,false),"VehicleSound=0 releases the slot and key");
    CheckKeys();
}
}  // namespace fixture

unsigned char* crew::image=reinterpret_cast<unsigned char*>(0x180000000ull);   // never read: the vtable's slot compared
namespace crew {
const Config& Cfg() noexcept{return fixture::config;}
ULONGLONG GameMs() noexcept{return fixture::now;}
ULONGLONG GameFrame() noexcept{return fixture::frame;}
bool WeaponStatusOk() noexcept{return true;}
bool SoundListening() noexcept{return true;}
bool ListenerAt(float* pos) noexcept{pos[0]=pos[1]=pos[2]=0.0f;return true;}
const char* VehicleClassName(const void*) noexcept{return "403_Tank";}
PluginBody BodyOf(const void*) noexcept{return PluginBody::none;}
bool ZwRingGunWeapon(const unsigned char*,const unsigned char*) noexcept{return false;}   // no V9 here
bool IsHelicopter(const void*) noexcept{return false;}
bool IsPrimerVehicle(const void*) noexcept{return fixture::primer;}
bool IsPlayerJet(const void*) noexcept{return false;}
bool IsSub(const void*) noexcept{return false;}
bool ReadRound(const unsigned char*,RoundModel* out) noexcept{
    *out=RoundModel{};out->kind=RoundKind::arc;out->label=fixture::label;out->rtti=fixture::rtti;
    out->speed=fixture::speed;out->alive=60;
    return true;
}
const wchar_t* WeaponFile(const unsigned char*,std::size_t* length) noexcept{*length=fixture::file ? std::wcslen(fixture::file) : 0;return fixture::file;}
bool SoundAt(const float* pos,const float*,SoundPlace* out) noexcept{
    float d[3];for(int i=0;i<3;++i)d[i]=pos[i]-fixture::listener[i];
    *out=SoundPlace{};out->distance=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);out->left=out->right=0.7f;out->doppler=1.0f;out->front=1.0f;
    return true;
}
void Log(const char* fmt,...) noexcept{va_list a;va_start(a,fmt);std::vprintf(fmt,a);va_end(a);std::printf("\n");}
}  // namespace crew
namespace crew::audio {
bool ClipsReady() noexcept{return true;}
int OpenLoop(int) noexcept{return -1;}
int OpenWtLoop(int) noexcept{return -1;}
int LoopsOpen() noexcept{return 0;}
void SetLoop(int,const Heard&) noexcept{}
void CloseLoop(int) noexcept{}
void PlayOnce(int clip,const Heard& h) noexcept{if(h.gain>0.0f)++fixture::played[clip];}
bool WtThere(int) noexcept{return true;}
void PlayWt(int,int,const Heard& h) noexcept{++fixture::wtPlayed;fixture::wtLongest=std::fmax(fixture::wtLongest,h.play);}
void Note(const char* event,int layers,float,const Heard&) noexcept{fixture::notes[event]+=layers;}
}  // namespace crew::audio

int main(){
    using namespace fixture;
    namespace vmix=crew::vmix;namespace audio=crew::audio;
    SoundSlots();
    primer=true;
    Reset(100.0f);Step();Fire(weapon[0]);Run(30);
    Check(crew::vehicles[0].guns==0 && !Held(weapon[0]) && Note("report_rail")==0,
          "a creature holder draining fuel must not emit a gun report or suppress stock cues");
    primer=false;
    // The profile the fixture's gun is read as: the rail gun's (vehmix.h ProfileOf), a report with no War Thunder event.
    Reset(100.0f);Step();
    Check(crew::vehicles[0].guns==1 && crew::vehicles[0].gun[0].bore==vmix::Bore::rail,"the 403's gun is told a rail gun");
    Check(crew::EventOf(vmix::Bore::rail)==nullptr,"a rail gun has no War Thunder event: the plugin's own report");
    Check(Held(weapon[0]),"its stock FireSe held while ours plays (no two at once)");
    Run(30);
    Check(Note("report_rail")==0 && Played(audio::kClipRailShot)==0,"no shot: no report");

    // Three shots, each its interval apart: three reports, each its near and far clips after the travel time.
    for(int s=0;s<3;++s){Fire(weapon[0]);Run(181);}
    Check(Note("report_rail")==3,"three rail gun shots: report_rail counted three times");
    Check(Note("report_other")==0,"...and never as another calibre's");
    Check(Played(audio::kClipRailShot)==3 && Played(audio::kClipRailFar)==3,"each shot's near and far clips played (100 m: both heard)");
    Check(Note("reload_insert")==0,"no loader's step heard past kReloadHear (80 m)");

    // A second look in one frame (VehicleSound per seat's input, the same frame): no second report.
    Fire(weapon[0]);Cool(weapon[0]);Step();crew::VehicleSound(vehicle);crew::VehicleSound(vehicle);Run(181);
    Check(Note("report_rail")==4,"a vehicle looked at more than once a frame reports a shot once");

    // A reload (rounds up) is no shot; the magazine's long wait neither.
    edf::Put<std::int32_t>(weapon[0],crew::kWeaponAmmo,10);Run(5);
    Check(Note("report_rail")==4,"a reload: no report");

    // Online: the shot count received from the operator's machine (+0x1544) above the copy's own (+0xBD0).
    edf::Put<std::int32_t>(weapon[0],crew::kWeaponShots,1);Run(2);
    Check(Note("report_rail")==5,"a shot received from another machine: a report");
    edf::Put<std::int32_t>(weapon[0],crew::kWeaponFired,1);Run(181);
    Check(Note("report_rail")==5,"...once, the copy's own count caught up");

    // The sound travels: played only after distance / 340 m/s.
    Fire(weapon[0]);Cool(weapon[0]);Step();
    const int nearBefore=Played(audio::kClipRailShot);
    Check(Note("report_rail")==6 && nearBefore==5,"the report noted at the shot, its clip not played yet (100 m: 294 ms)");
    Run(10);Check(Played(audio::kClipRailShot)==5,"...nor 160 ms later");
    Run(15);Check(Played(audio::kClipRailShot)==6,"...played once the sound has come (400 ms)");

    // Near: the capacitors' charge (the loader's step, 90 frames before ready) heard within kReloadHear.
    Reset(20.0f);Step();Fire(weapon[0]);Run(181);
    Check(Note("report_rail")==1 && Played(audio::kClipRailCharge)==1 && Played(audio::kClipRailReady)==1,
          "near (20 m): the shot's report, the capacitors' charge and the ready click before it is ready again");

    // Two rail guns in one frame (the 4-round version beside it): one report a calibre a frame.
    Reset(100.0f,2);Step();
    Check(crew::vehicles[0].guns==2 && crew::vehicles[0].gun[1].bore==vmix::Bore::rail,"the second gun told a rail gun too");
    Fire(weapon[0]);Fire(weapon[1]);Run(181);
    Check(Note("report_rail")==1,"two rail guns firing in one frame: one report");

    // Far off (2 km): still the report (its far clip).
    Reset(2000.0f);Step();Fire(weapon[0]);Run(400);
    Check(Note("report_rail")==1 && Played(audio::kClipRailFar)==1,"a 403 2 km off: its report heard (the far clip)");

    // The main guns' volume 0: the stock FireSe given back, nothing of ours.
    Reset(100.0f);Step();config.vehicleGunVolume=0.0f;Step();
    Check(!Held(weapon[0]) && std::memcmp(weapon[0]+crew::kFirePreset+crew::kCues,stockCue,sizeof stockCue)==0,
          "VehicleGunVolume=0: the stock FireSe given back as it was");
    Fire(weapon[0]);Run(181);
    Check(Note("report_rail")==0,"...and no report of ours");

    // VehicleSound=0: everything given back.
    Reset(100.0f);Step();config.vehicleSound=false;Step();
    Check(!Held(weapon[0]),"VehicleSound=0: the stock FireSe given back");

    // The sample guns (gun_punch.h). The Blacker's APFSDS version, a rail round to the game: the 120 mm's layers.
    file=L"V_505TANK_CANNON01S.SGO";speed=18.0f;
    Reset(100.0f);Step();
    Check(crew::vehicles[0].gun[0].bore==vmix::Bore::rail,"the same gun on another vehicle: as it was");
    static const void* blacker=crew::image+crew::punch::kVt505;
    Reset(100.0f);edf::Put<void*>(weapon[0],crew::punch::kOwner,&blacker);Step();Fire(weapon[0]);Run(181);
    Check(crew::vehicles[0].gun[0].bore==vmix::Bore::tank && Note("122mm_d25t_ai")>0 && Note("report_rail")==0,
          "the Blacker's 01S: a powder gun's report, not a rail gun's");
    // The GDF-005: two barrels every 6 frames, its shells the game's grenades.
    const auto pair=[&](const wchar_t* name,float distance){
        file=name;label="GREN";rtti="";speed=17.5f;
        Reset(distance,2);wtPlayed=0;wtLongest=0.0f;
        for(auto& w:weapon){edf::Put<std::int32_t>(w,crew::kFireInterval,6);edf::Put<std::int32_t>(w,crew::kWeaponAmmo,100);
                            edf::Put<float>(w,crew::kWeaponDamage,30.0f);edf::Put<float>(w,crew::kWeaponBlast,3.0f);}
        Step();
    };
    pair(L"EDF6VC_GDF005_L.SGO",20.0f);
    Check(crew::vehicles[0].guns==2 && crew::vehicles[0].gun[0].bore==vmix::Bore::autocannon && crew::vehicles[0].gun[0].calibre>30.0f,
          "the GDF-005: autocannons of their calibre");
    for(int s=0;s<10;++s){Fire(weapon[0]);Fire(weapon[1]);Run(6);}
    const crew::wtevent::Event round=crew::wtevent::Autocannon(crew::vehicles[0].burstCalibre,0.1f);
    crew::wtevent::Heard heard[crew::wtevent::kMostLayers];
    const int layers=crew::wtevent::Hear(round,20.0f,heard);
    Check(layers>=5 && Note("autocannon_round")==10*layers,"ten salvos of the two barrels: ten reports, not twenty");
    Check(Played(audio::kClipGrenadeShot)==0 && Played(audio::kClipAutocannon)==0,"...none of the synthesised shots under them");
    Check(wtLongest>0.0f && wtLongest<0.2f,"...each cut to about the gun's interval");
    Check(Note("autocannon_tail")==0,"no echo while it fires");
    Run(60);
    Check(Note("autocannon_tail")>0 && Note("autocannon_tail")<=3 && crew::vehicles[0].burst.rounds==0,"one echo once it stops");
    Check(Played(audio::kClipCaseSmall)==10,"a case a report");
    // Any other gun of the same numbers: as before, a synthesised thump a barrel.
    pair(L"EDF6VC_GEPARD_L.SGO",20.0f);
    for(int s=0;s<10;++s){Fire(weapon[0]);Fire(weapon[1]);Run(6);}
    Run(60);
    Check(crew::vehicles[0].gun[0].bore==vmix::Bore::grenade && crew::vehicles[0].gun[0].calibre==0.0f &&
          Played(audio::kClipGrenadeShot)==20 && wtPlayed==0,"a gun outside the sample: twenty thumps as before, no layer");

    std::printf("vehsound_gun: %d of %d checks passed\n",checks-fails,checks);
    return fails ? 1 : 0;
}
