// src/soldier_mass.cpp installed over a stand-in EDF.dll: the code it checks and patches at its real places (the body's
// creation, the weapon load, the game's SetMass behind the world's write table), a Havok world of a few bodies, and
// soldiers whose bodies and weapons are made through the patched code. The weapons' part boxes (metres) and numbers are the
// game's own (Root.cpk WEAPON).
#include "../src/soldier_mass.cpp"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace crew {
unsigned char* image=nullptr;
int logged=0;
void Log(const char*,...) noexcept { ++logged; }
}
using namespace crew;
namespace {
int checks=0,failed=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failed;std::printf("FAILED %s\n",what);}
}
bool Close(float a,float b,float part=1e-5f) { return std::fabs(a-b)<=part*std::fabs(b); }

// ---- the physics ----
constexpr unsigned kBodies=16;
struct World {
    unsigned char context[0x60]{},world[0x200]{},bodies[kBodies][0xB0]{},masses[kBodies][8]{},motions[kBodies][0x80]{};
    World() {
        Put<void*>(context,0x58,world);
        Put<const void*>(world,0x18,image+0x18BC740);
        Put<void*>(world,0x38,bodies);Put<unsigned>(world,0x40,kBodies);
        Put<void*>(world,0x90,masses);Put<void*>(world,0x178,motions);Put<unsigned>(world,0x180,kBodies);
    }
    float Mass(unsigned id) const { return At<float>(masses[id&0xFFFFFF],0); }
    float MotionMass(unsigned id) const { return At<float>(motions[id&0xFFFFFF],0x44); }   // the stand-in's: what the solver has
};
World* world=nullptr;
unsigned nextId=0;          // the id the next body made gets
constexpr unsigned kOwnMotion=~1u;
unsigned nextMotion=kOwnMotion;   // ...and its motion's number (kOwnMotion: one of its own)
int writes=0,lastMode=-1;
unsigned lastId=0;
// 0xE4FF50 as the game's: the table, and for a dynamic body its motion.
void __fastcall StockSetMass(void* write,unsigned id,float mass,int mode) {
    ++writes;lastMode=mode;lastId=id;
    Check(write==world->world+0x18,"SetMass is given the world's write interface");
    const unsigned i=id&0xFFFFFF;
    Put<float>(world->masses[i],0,mass);
    if(mode==2)return;
    const unsigned motion=At<unsigned>(world->bodies[i],0x80);
    Check(motion<kBodies,"no body without a motion is given a motion's mass");
    if(motion<kBodies)Put<float>(world->motions[motion],0x44,mass);
}
struct Body { unsigned char bytes[0x110]{}; };
std::vector<std::unique_ptr<Body>> madeBodies;
void* __fastcall StockMakeBody(void* walk,void* where,const void* cinfo) {
    const unsigned id=nextId,i=id&0xFFFFFF;
    const float mass=At<float>(cinfo,0x34);
    Check(where==world->context,"the body's creation gets the game's own arguments");
    Put<unsigned>(world->bodies[i],0x50,id);Put<unsigned>(world->bodies[i],0x54,2);
    Put<unsigned char>(world->bodies[i],0x88,1);
    const bool own=nextMotion==kOwnMotion;
    Put<unsigned>(world->bodies[i],0x80,own ? i : nextMotion);
    Put<float>(world->masses[i],0,mass);
    Put<unsigned>(world->motions[i],0x48,own ? id : 0xFFFFFFu);Put<unsigned>(world->motions[i],0x4C,0);Put<float>(world->motions[i],0x44,mass);
    madeBodies.push_back(std::make_unique<Body>());
    auto* b=madeBodies.back()->bytes;
    Put<void*>(b,0x100,world->context);Put<unsigned>(b,0xF0,id);
    Put<void*>(walk,0x08,b);
    return walk;
}

// 0xDAE1B0 as the game's (boarding): out of the world, its motion out of the solver, all else as it was.
void Remove(unsigned id) {
    const unsigned i=id&0xFFFFFF;
    Put<unsigned char>(world->bodies[i],0x88,0);
    Put<unsigned>(world->motions[i],0x4C,0x7FFFFFFF);
}
// 0xE41C90 as the game's: the index in the id broken, the serial kept.
void Destroy(unsigned id) {
    const unsigned i=id&0xFFFFFF;
    Remove(id);
    Put<unsigned>(world->bodies[i],0x50,id|0xFFFFFF);Put<unsigned>(world->bodies[i],0x54,0);
}

// ---- the soldiers ----
struct Size { float x,y,z; };
enum class Kind { gun, thrown, sword };   // sword: a Weapon_Sub with a series of swings
struct Weapon { const char* name; std::vector<Size> parts; Kind kind=Kind::gun; int rounds=1; float damage=0.0f; float stars=5.0f; };
struct Gun { unsigned char bytes[0x1700]{}; std::vector<unsigned char> bones; };
struct Soldier {
    unsigned char bytes[0x1D00]{};
    void* list[16]{};
    std::vector<std::unique_ptr<Gun>> guns;
    unsigned id=0;
};
// 0x58F360 as the game's: the weapon made and appended. The path here is the stand-in's weapon.
bool unreadable=false;
void* __fastcall StockAddWeapon(void* human,const void* path,const void*) {
    auto* s=static_cast<Soldier*>(human);
    const auto* w=static_cast<const Weapon*>(path);
    s->guns.push_back(std::make_unique<Gun>());
    auto* g=s->guns.back()->bytes;
    auto& bones=s->guns.back()->bones;
    // A bone without a box first (the root), then the parts.
    if(!w->parts.empty()) {
        bones.resize((w->parts.size()+1)*0x110);
        for(std::size_t i=0;i<=w->parts.size();++i) {
            auto* const b=bones.data()+i*0x110;
            const Size size=i ? w->parts[i-1] : Size{50.0f,50.0f,50.0f};
            b[8]=1;b[9]=i ? 1 : 0;
            Put<float>(b,0xF0,size.x/2);Put<float>(b,0xF4,size.y/2);Put<float>(b,0xF8,size.z/2);
        }
        Put<void*>(g,0xFD0+0x10,bones.data());Put<int>(g,0xFD0+0x20,static_cast<int>(w->parts.size()+1));
    }
    Put<const void*>(g,0,image+(w->kind==Kind::gun ? 0x17E4FB0 : 0x17E5440));
    Put<std::uint64_t>(g,0x1650,w->kind==Kind::sword ? 3 : 1);
    Put<int>(g,0x248,w->rounds);Put<float>(g,0x89C,w->damage*w->stars);
    const auto n=At<std::uint64_t>(s->bytes,0x1960);
    s->list[n]=unreadable ? reinterpret_cast<void*>(0x10) : g;
    Put<std::uint64_t>(s->bytes,0x1960,n+1);
    return g;
}
void Jump(std::size_t rva,const void* to) {
    const unsigned char code[6]={0xFF,0x25,0,0,0,0};
    std::memcpy(image+rva,code,6);std::memcpy(image+rva+6,&to,8);
}
void WriteGame() {
    // The body's creation: a function round the game's call site (rcx the walk controller, rdx the world, r8 the cinfo).
    const unsigned char before[]={0x55,0x53,0x48,0x83,0xEC,0x28,0x49,0x8D,0xA8,0x40,0xFD,0xFF,0xFF,0x48,0x8B,0xD9};   // rbp = r8 - 2C0h, rbx = rcx
    const unsigned char after[]={0x48,0x83,0xC4,0x28,0x5B,0x5D,0xC3};
    std::memcpy(image+kMakeBodyCtx-sizeof(before),before,sizeof(before));
    std::memcpy(image+kMakeBodyCtx,kMakeBodyCode,sizeof(kMakeBodyCode));
    std::memcpy(image+kMakeBodyCtx+sizeof(kMakeBodyCode),after,sizeof(after));
    Jump(kMakeBody,reinterpret_cast<const void*>(&StockMakeBody));
    // The weapon load: its real opening, undone, then the stand-in.
    std::memcpy(image+kAddWeapon,kAddWeaponCode,sizeof(kAddWeaponCode));
    const unsigned char undo[]={0x48,0x81,0xC4,0x30,0x01,0x00,0x00,0x41,0x5F,0x41,0x5E,0x41,0x5D,0x41,0x5C,0x5F,0x5E,0x5D};
    std::memcpy(image+kAddWeapon+sizeof(kAddWeaponCode),undo,sizeof(undo));
    Jump(kAddWeapon+sizeof(kAddWeaponCode)+sizeof(undo),reinterpret_cast<const void*>(&StockAddWeapon));
    std::memcpy(image+kSetMass,kSetMassCode,sizeof(kSetMassCode));
    Jump(kSetMassWrite,reinterpret_cast<const void*>(&StockSetMass));
    Put<const void*>(image,kWriteVtable+31*8,image+kSetMassWrite);
}
void MakeBody(Soldier& s,unsigned id,float stock) {
    unsigned char cinfo[0x40]{};
    Put<float>(cinfo,0x34,stock);
    nextId=id;s.id=id;
    reinterpret_cast<void*(__fastcall*)(void*,void*,void*)>(image+kMakeBodyCtx-16)(s.bytes+0x680,world->context,cinfo);
}
// The kit's kilograms by the rule alone: 5.73 kg for each square metre of its parts' boxes, a thing to throw by the piece.
float Kg(const Weapon& w) {
    float area=0.0f;
    for(const Size& p:w.parts)area+=2.0f*(p.x*p.y+p.y*p.z+p.z*p.x);
    return 5.73f*area*static_cast<float>(w.kind==Kind::thrown ? w.rounds : 1);
}
float Kit(std::initializer_list<Weapon> kit) {
    float sum=0.0f;
    for(const Weapon& w:kit)sum+=Kg(w);
    return sum;
}
// 0x5A3F90's branch with weapons, on a person just made (its lists are empty): each weapon appended. Nothing is emptied.
void Equip(Soldier& s,std::initializer_list<Weapon> kit) {
    Put<void*>(s.bytes,0x1950,s.list);
    for(const Weapon& w:kit)
        reinterpret_cast<AddWeaponFn>(image+kAddWeapon)(s.bytes,&w,nullptr);
}
// ...and its branch without: the lists emptied, no weapon made.
void Unarmed(Soldier& s) {
    Put<void*>(s.bytes,0x1950,s.list);
    Put<std::uint64_t>(s.bytes,0x1960,0);
}
// The mass of a new person with the kit.
float Made(unsigned id,float stock,std::initializer_list<Weapon> kit) {
    Soldier s;MakeBody(s,id,stock);Equip(s,kit);
    return world->Mass(id);
}

const Weapon kPa11{"PA-11",{{0.058f,0.255f,0.996f},{0.031f,0.164f,0.088f}},Kind::gun,120,25.0f},
    kKff{"KFF 50",{{0.159f,0.307f,1.442f},{0.058f,0.028f,0.235f},{0.037f,0.077f,0.16f}},Kind::gun,5,400.0f},
    kGoliath{"Goliath D1",{{0.268f,0.343f,1.504f}},Kind::gun,1,900.0f},
    kEmerald{"ME1 Emerald",{{0.125f,0.492f,0.983f},{0.11f,0.007f,0.11f},{0.11f,0.007f,0.11f}},Kind::gun,2,150.0f},
    kTortoise{"Air Tortoise ME",{{0.173f,0.408f,1.725f},{0.398f,0.398f,1.966f}},Kind::gun,4,3000.0f},
    kGrenades{"MG11",{{0.132f,0.188f,0.114f}},Kind::thrown,3,120.0f},
    kSentries{"ZE-Gun 10",{{0.5f,0.305f,0.283f},{0.236f,0.499f,0.802f},{0.278f,0.413f,0.313f},{0.278f,0.413f,0.313f},{0.278f,0.413f,0.313f},
        {0.278f,0.413f,0.313f},{0.163f,0.157f,0.027f},{0.163f,0.157f,0.027f},{0.163f,0.157f,0.027f},{0.163f,0.157f,0.027f},{0.18f,0.171f,0.163f},
        {0.16f,0.16f,0.691f},{0.079f,0.143f,0.125f},{0.115f,0.093f,0.428f},{0.115f,0.074f,0.428f},{0.115f,0.149f,0.128f},{0.115f,0.093f,0.428f},
        {0.115f,0.074f,0.428f},{0.115f,0.149f,0.128f},{0.115f,0.093f,0.428f},{0.115f,0.074f,0.428f},{0.115f,0.149f,0.128f},{0.115f,0.093f,0.428f},
        {0.115f,0.074f,0.428f},{0.115f,0.149f,0.128f}},Kind::thrown,11,60.0f},
    kRapier{"Rapier",{{0.156f,0.285f,1.03f}},Kind::gun,60,20.0f},kLance{"Power Lance",{{0.201f,0.283f,1.418f}},Kind::gun,1,210.0f},
    kSaber{"Handy Saber",{{0.048f,0.248f,0.071f}},Kind::sword,400,10.0f},kCore{"Plasma Core",{},Kind::gun,0},
    kLimpet{"Limpet Gun",{{0.138f,0.345f,0.826f},{0.132f,0.126f,0.484f},{0.052f,0.141f,0.236f}},Kind::gun,20,60.0f},
    kDesignator{"AH Cruise Missiles",{{0.114f,0.226f,0.337f},{0.044f,0.006f,0.133f},{0.013f,0.048f,0.13f},{0.013f,0.048f,0.13f}},Kind::gun,1,8000.0f},
    kShield{"Deflection Shield",{{0.292f,0.581f,1.427f},{0.066f,0.25f,1.158f},{0.066f,0.25f,1.158f}},Kind::gun,1600},
    kGatling{"FG7 Hand Gatling",{{0.378f,0.742f,0.865f},{0.181f,0.181f,0.959f},{0.04f,1.445f,0.15f},{0.04f,1.243f,0.571f},{0.159f,1.325f,0.075f}},Kind::gun,600,20.0f},
    kSpear{"Blasthole Spear",{{0.236f,0.526f,1.585f},{0.106f,0.171f,0.469f},{0.08f,0.08f,0.452f}},Kind::gun,10,500.0f},
    kCannon{"NC101 Hand Cannon",{{0.308f,0.598f,1.534f},{0.062f,0.186f,0.169f},{0.167f,0.13f,1.486f},{0.138f,0.221f,0.555f}},Kind::gun,6,700.0f},
    kPlanet{"Planet Cannon",{{0.942f,0.73f,2.748f},{0.223f,0.228f,2.172f},{0.418f,0.363f,0.709f}},Kind::gun,24,10000.0f},
    kDash{"Dash Cell",{},Kind::gun,0};

void Refused(const char* what,std::size_t rva) {
    const unsigned char was=image[rva];
    image[rva]^=0x55;
    Check(!InstallSoldierMass(),what);
    image[rva]=was;
    Check(std::memcmp(image+kMakeBodyCtx,kMakeBodyCode,sizeof(kMakeBodyCode))==0 &&
          std::memcmp(image+kAddWeapon,kAddWeaponCode,sizeof(kAddWeaponCode))==0,"a refused install patches nothing");
}

void Run() {
    WriteGame();
    World w;world=&w;
    Refused("another body creation is refused",kMakeBodyCtx+3);
    Refused("another weapon load is refused",kAddWeapon+20);
    Refused("another SetMass is refused",kSetMass+5);
    Refused("another write table is refused",kWriteVtable+31*8);
    {
        Soldier s;MakeBody(s,0x01000001,5000.0f);Equip(s,{kPa11});
        Check(w.Mass(s.id)==5000.0f && writes==0,"not installed: the game's own mass");
        Check(Close(SoldierKg(s.bytes),80.0f),"not installed: the person alone");
    }
    Check(InstallSoldierMass(),"installed over the game's code");

    // Every class: the mass the solver has is the game's with the kit in it, the kilograms are read off that mass.
    struct Case { const char* name; unsigned id; float stock,person; std::initializer_list<Weapon> kit; float least,most; };
    const Case cases[]={
        {"Ranger",0x02000001,5000.0f,80.0f,{kPa11,kEmerald,kGrenades},93.0f,95.0f},
        {"Ranger, launchers",0x02000002,5000.0f,80.0f,{kTortoise,kTortoise,kGrenades},143.0f,148.0f},
        {"Ranger, 11 sentry guns",0x02000008,5000.0f,80.0f,{kTortoise,kTortoise,kSentries},620.0f,640.0f},
        {"Air Raider",0x02000003,5000.0f,80.0f,{kLimpet,kDesignator,kDesignator},89.0f,93.0f},
        {"Wing Diver",0x02000004,1000.0f,70.0f,{kRapier,kLance,kSaber,kCore},83.0f,86.0f},
        {"Fencer",0x02000005,500000.0f,250.0f,{kShield,kGatling,kShield,kSpear,kDash,kDash},345.0f,360.0f},
        {"Fencer, the heaviest",0x02000006,500000.0f,250.0f,{kPlanet,kPlanet,kPlanet,kPlanet,kDash,kDash},565.0f,580.0f},
        {"security guard",0x02000007,1.0e8f,100.0f,{kPa11},103.9f,104.1f},
    };
    for(const Case& c:cases) {
        Soldier s;
        MakeBody(s,c.id,c.stock);
        Check(w.Mass(c.id)==c.stock && Close(SoldierKg(s.bytes),c.person),"a body as made: the person");
        Equip(s,c.kit);
        const float mass=w.Mass(c.id),kg=SoldierKg(s.bytes),coefficient=c.person/c.stock;
        std::printf("%-22s %11.0f -> %11.0f   %6.1f kg\n",c.name,c.stock,mass,kg);
        Check(Close(mass,crewmass::EffectiveMass(c.stock,Kit(c.kit))),"every weapon counted once, from the stock mass");
        Check(mass>c.stock && kg>=c.least && kg<=c.most,"the weapons are in the collision mass");
        Check(Close(kg,coefficient*mass),"the kilograms are the class's share of that one mass");
        Check(w.MotionMass(c.id)==mass && lastMode==0,"the motion the solver uses goes with the table");
        // Another machine's copy of the same soldier: another body, the same kit.
        Soldier other;MakeBody(other,0x03000008,c.stock);Equip(other,c.kit);
        Check(w.Mass(other.id)==mass,"every machine works out the same mass");
    }

    // A changed kit is a new person: the one before does not count, the same kit gives exactly the same mass.
    const float light=Made(0x04000009,5000.0f,{kPa11,kEmerald});
    Check(Made(0x05000009,5000.0f,{kKff,kEmerald})>light,"a heavier rifle, a heavier soldier");
    Check(Made(0x06000009,5000.0f,{kPa11,kEmerald})==light,"the first kit again: exactly the first mass");
    const float alone=Made(0x07000009,5000.0f,{kPa11});
    Check(alone>5000.0f && alone<light,"every weapon counts");

    // The gun's numbers have no say in it: its damage (a healing one's too), its magazine, its stars. Its model has.
    Check(Close(Kg(kPa11),4.0f,0.01f) && Close((alone-5000.0f)*80.0f/5000.0f,4.0f,0.01f),"the rifle the one figure is set by: 4 kg");
    for(const int rounds:{0,1,120,100000})for(const float damage:{-1200.0f,0.0f,25.0f,300000.0f})for(const float stars:{0.0f,5.0f,10.0f}) {
        Weapon other=kPa11;other.rounds=rounds;other.damage=damage;other.stars=stars;
        Check(Made(0x08000009,5000.0f,{other})==alone,"the same model with other damage, magazine and stars: the same weight");
    }
    Weapon bigger=kPa11;
    for(Size& p:bigger.parts){p.x*=1.5f;p.y*=1.5f;p.z*=1.5f;}
    Check(Close(Made(0x09000009,5000.0f,{bigger})-5000.0f,2.25f*(alone-5000.0f),1e-3f),"half as large again: heavier by its surface");
    Check(Made(0x0A000009,5000.0f,{kPa11})==alone,"the smaller one again: exactly as before");
    Check(Kg(kDesignator)<Kg(kPa11) && Kg(kPa11)<Kg(kKff) && Kg(kKff)<Kg(kGoliath) && Kg(kGoliath)<Kg(kShield) && Kg(kShield)<Kg(kPlanet),
          "designator, rifle, sniper rifle, rocket launcher, a Fencer's shield, its greatest cannon");

    // Things to throw weigh by the piece, a sword and a gun do not, whatever their rounds.
    const float three=Made(0x0B000009,5000.0f,{kGrenades})-5000.0f;
    Weapon one=kGrenades;one.rounds=1;
    Check(three>0.0f && Close(three,3.0f*(Made(0x0C000009,5000.0f,{one})-5000.0f),2e-3f),"three grenades: three times one");
    Weapon longer=kSaber;longer.rounds=1;
    Check(Made(0x0D000009,5000.0f,{kSaber})==Made(0x0E000009,5000.0f,{longer}),"a sword's rounds are time: one sword");
    const int modelLines=logged;
    Check(Made(0x0F000009,5000.0f,{kPa11,kDash})==alone && Made(0x10000009,5000.0f,{kDash})==5000.0f,"an accessory has no model and weighs nothing");
    Check(logged<=modelLines+1,"...told once");

    // 0x5A3F90's branch without weapons: the lists emptied, nothing made.
    {
        const int before=writes;
        Soldier bare;MakeBody(bare,0x11000009,5000.0f);Unarmed(bare);
        Check(w.Mass(bare.id)==5000.0f && writes==before && Close(SoldierKg(bare.bytes),80.0f),"no weapons: the stock mass, the person alone");
    }

    // Boarding takes the body out of the world and leaving puts it back; its destruction ends it.
    {
        Soldier rider;MakeBody(rider,0x12000009,500000.0f);Equip(rider,{kSpear,kShield});
        const float standing=SoldierKg(rider.bytes);
        Remove(rider.id);
        Check(standing>250.0f && SoldierKg(rider.bytes)==standing,"seated: the weight it had standing");
        Put<unsigned char>(w.bodies[9],0x88,1);
        Check(SoldierKg(rider.bytes)==standing,"standing again: the same");
        Destroy(rider.id);
        Check(SoldierKg(rider.bytes)==0.0f,"a destroyed body weighs nothing");
    }

    // The index taken over by another class's body: with another serial, and with the very same id (the serial come round).
    Soldier s;
    MakeBody(s,0x0500000A,5000.0f);Equip(s,{kPa11});
    Destroy(s.id);
    Soldier fencer;
    MakeBody(fencer,0x0600000A,500000.0f);Equip(fencer,{kSpear});
    Check(w.Mass(fencer.id)>500000.0f && w.Mass(fencer.id)<600000.0f,"an index taken over: the new body's class and stock mass");
    Check(SoldierKg(s.bytes)==0.0f,"a body that is gone is not read as another's");
    const int now=writes;
    Refresh(s.bytes);
    Check(writes==now,"nor written");
    Destroy(fencer.id);
    Soldier again;
    MakeBody(again,0x0500000A,1000.0f);
    Check(Close(SoldierKg(again.bytes),70.0f),"the same id once more: the new body's stock mass");
    Equip(again,{kRapier});
    Check(Close(w.Mass(again.id),crewmass::EffectiveMass(1000.0f,Kit({kRapier}))),"...and its weapons on that");

    // Without a motion of its own, or with a number past the world's motions: the table only (the game looks it up unchecked).
    for(const unsigned motion:{0x7FFFFFFFu,kBodies,0x00400000u,0xFFFFFFFFu}) {
        nextMotion=motion;
        Soldier still;MakeBody(still,0x0700000B,5000.0f);
        nextMotion=kOwnMotion;
        lastMode=-1;
        Equip(still,{kPa11});
        Check(lastMode==2 && w.Mass(still.id)==alone,"no motion of its own: the table alone");
    }

    const int lines=logged;
    unreadable=true;
    const float first=Made(0x0800000C,5000.0f,{kPa11}),second=Made(0x0900000C,5000.0f,{kPa11});
    unreadable=false;
    Check(first==5000.0f && second==5000.0f && logged==lines+1,"a weapon not to be read counts nothing and is told once");
    Weapon broken=kPa11;broken.parts[0].x=INFINITY;
    Check(Made(0x0A00000C,5000.0f,{broken})==5000.0f,"nor does a model with a broken box");

    Soldier civilian;
    MakeBody(civilian,0x0A00000D,100.0f);
    Check(Close(SoldierKg(civilian.bytes),75.0f),"a civilian: the person");
    unsigned char nobody[0x700]{};
    Check(SoldierKg(nobody)==0.0f && SoldierKg(nullptr)==0.0f,"no body, no weight");
    Refresh(nobody);

    // No kit the game has takes a class into the next one's row.
    for(const auto& r:crewmass::kRows)if(std::isfinite(r.below)) {
        // The game's heaviest kit of each: a Ranger's two launchers and 11 sentry guns 555 kg, a Fencer's four cannons 322, a Wing Diver's 65.
        const float most=crewmass::EffectiveMass(r.stock,r.stock<500.0f ? 0.0f : r.stock<3000.0f ? 65.0f : 555.0f);
        Check(&crewmass::RowOf(most)==&r,"the row read off the loaded mass is the class's too");
    }
}
}  // namespace

int main() {
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x20B3000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    if(!image)return 2;
    Run();
    std::printf("soldier_mass_test: %d checks, %d failed\n",checks,failed);
    return failed ? 1 : 0;
}
