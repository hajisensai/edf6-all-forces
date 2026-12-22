// src/soldier_mass.cpp installed over a stand-in EDF.dll: the code it checks and patches at its real places (the body's
// creation, the weapon load, the game's SetMass behind the world's write table), a Havok world of a few bodies, and
// soldiers whose bodies and weapons are made through the patched code. The weapons' numbers are the game's own.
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
        Put<void*>(world,0x90,masses);Put<void*>(world,0x178,motions);
    }
    float Mass(unsigned id) const { return At<float>(masses[id&0xFFFFFF],0); }
    float MotionMass(unsigned id) const { return At<float>(motions[id&0xFFFFFF],0x44); }   // the stand-in's: what the solver has
};
World* world=nullptr;
unsigned nextId=0;          // the id the next body made gets
bool nextStill=false;       // ...without a motion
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
    Put<unsigned>(world->bodies[i],0x80,nextStill ? 0x7FFFFFFFu : i);
    Put<float>(world->masses[i],0,mass);
    Put<unsigned>(world->motions[i],0x48,nextStill ? 0xFFFFFFu : id);Put<float>(world->motions[i],0x44,mass);
    madeBodies.push_back(std::make_unique<Body>());
    auto* b=madeBodies.back()->bytes;
    Put<void*>(b,0x100,world->context);Put<unsigned>(b,0xF0,id);
    Put<void*>(walk,0x08,b);
    return walk;
}

// ---- the soldiers ----
struct Weapon { const char* name; int rounds; float damage; bool backpack=false; };
struct Gun { unsigned char bytes[0x900]{}; };
struct Soldier {
    unsigned char bytes[0x1D00]{};
    void* list[16]{};
    std::vector<std::unique_ptr<Gun>> guns;
    unsigned char records[4][0x20]{};
    unsigned id=0;
};
// 0x58F360 as the game's: the weapon made and appended. The path here is the stand-in's weapon.
bool unreadable=false;
void* __fastcall StockAddWeapon(void* human,const void* path,const void*) {
    auto* s=static_cast<Soldier*>(human);
    const auto* w=static_cast<const Weapon*>(path);
    s->guns.push_back(std::make_unique<Gun>());
    auto* g=s->guns.back()->bytes;
    Put<int>(g,0x248,w->rounds);Put<float>(g,0x89C,w->damage);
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
// As 0x5A3F90: the lists emptied, the backpack records, then each weapon loaded.
void Equip(Soldier& s,std::initializer_list<Weapon> kit) {
    Put<void*>(s.bytes,0x1950,s.list);Put<std::uint64_t>(s.bytes,0x1960,0);
    unsigned packs=0,i=0;
    for(const Weapon& w:kit){if(w.backpack)Put<unsigned>(s.records[packs++],0,i);++i;}
    Put<void*>(s.bytes,0x1A00,s.records);Put<std::uint64_t>(s.bytes,0x1A10,packs);
    for(const Weapon& w:kit)
        reinterpret_cast<AddWeaponFn>(image+kAddWeapon)(s.bytes,&w,nullptr);
}

const Weapon kPa11{"PA-11 SLS",120,25.0f},kRaven{"M9 Raven",1000,250.0f},kEmerald{"ME4 Emerald",4,300.0f},kThermite{"M9 Thermite Round",4,15000.0f,true},
    kHealer{"Aerial Reverser M2",3,-1200.0f,true},kRapier{"Rapier Nova",800,42.0f},kLance{"Power Lance",1,210.0f},kCore{"VZ Plasma Core",0,0.0f},
    kHammer{"Jackhammer M3",25,500.0f},kGatling{"Fire Blast Gatling",1500,300.0f},kPlanet{"Planet Buster Cannon",24,10000.0f},
    kShield{"Deflection Shield 5",1600,0.0f},kTower{"Nu Tower Shield",18000,0.0f},kLeviathan{"Lone Leviathan",1,300000.0f},kDash{"Dash Cell 1",0,0.0f},
    kLimpet{"Limpet Chain Gun ZD",24,375.0f},kGuide{"Guide Beacon Gun M2",5,0.0f};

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
        {"Ranger",0x02000001,5000.0f,80.0f,{kPa11,kEmerald},88.0f,95.0f},
        {"Ranger, the heaviest",0x02000002,5000.0f,80.0f,{kRaven,kRaven,kThermite},115.0f,130.0f},
        {"Air Raider",0x02000003,5000.0f,80.0f,{kLimpet,kGuide},86.0f,95.0f},
        {"Wing Diver",0x02000004,1000.0f,70.0f,{kRapier,kLance,kCore},76.0f,85.0f},
        {"Fencer",0x02000005,500000.0f,250.0f,{kHammer,kShield,kGatling,kLeviathan,kDash},380.0f,460.0f},
        {"Fencer, the heaviest",0x02000006,500000.0f,250.0f,{kPlanet,kGatling,kPlanet,kGatling,kDash},480.0f,560.0f},
        {"security guard",0x02000007,1.0e8f,100.0f,{kPa11},104.0f,110.0f},
    };
    for(const Case& c:cases) {
        Soldier s;
        MakeBody(s,c.id,c.stock);
        Check(w.Mass(c.id)==c.stock && Close(SoldierKg(s.bytes),c.person),"a body as made: the person");
        Equip(s,c.kit);
        const float mass=w.Mass(c.id),kg=SoldierKg(s.bytes),coefficient=c.person/c.stock;
        std::printf("%-22s %11.0f -> %11.0f   %6.1f kg\n",c.name,c.stock,mass,kg);
        Check(mass>c.stock && kg>=c.least && kg<=c.most,"the weapons are in the collision mass");
        Check(Close(kg,coefficient*mass),"the kilograms are the class's share of that one mass");
        Check(w.MotionMass(c.id)==mass && lastMode==0,"the motion the solver uses goes with the table");
        // Another machine's copy of the same soldier: another body, the same kit.
        Soldier other;MakeBody(other,0x03000008,c.stock);Equip(other,c.kit);
        Check(w.Mass(other.id)==mass,"every machine works out the same mass");
    }

    Soldier s;
    MakeBody(s,0x04000009,5000.0f);
    Equip(s,{kPa11,kEmerald});
    const float light=w.Mass(s.id);
    Equip(s,{kRaven,kEmerald});
    Check(w.Mass(s.id)>light,"a heavier rifle, a heavier soldier");
    Equip(s,{kPa11,kEmerald});
    Check(w.Mass(s.id)==light,"the first kit again: exactly the first mass");
    const int before=writes;
    for(int i=0;i<100;++i)Refresh(s.bytes);
    Check(w.Mass(s.id)==light && writes==before,"worked out again and again: nothing adds up, nothing is written twice");
    Put<float>(w.masses[9],0,1.0f);Refresh(s.bytes);
    Check(w.Mass(s.id)==light,"a mass the game set back gets the kit again, from the stock mass");
    Put<int>(s.guns[s.guns.size()-2]->bytes,0xBE8,1);Refresh(s.bytes);
    Check(w.Mass(s.id)==light,"rounds fired change nothing: the full magazine counts");

    // A backpack weapon weighs less than the same thing in the hands; a healing one as a harmful one.
    Equip(s,{kPa11,kThermite});
    const float packed=w.Mass(s.id);
    Weapon inHand=kThermite;inHand.backpack=false;
    Equip(s,{kPa11,inHand});
    Check(packed<w.Mass(s.id) && packed>5000.0f,"a backpack item is lighter than a gun of the same numbers");
    Equip(s,{kPa11});
    const float alone=w.Mass(s.id);
    Equip(s,{kPa11,kHealer});
    Check(w.Mass(s.id)>alone,"a healing item weighs too");
    Equip(s,{kPa11,kDash});
    Check(w.Mass(s.id)==alone,"an accessory weighs nothing");

    // The body made again (another id), its index taken by another class's.
    MakeBody(s,0x0500000A,5000.0f);Equip(s,{kPa11});
    Check(w.Mass(s.id)==alone,"a new body starts from its own stock mass");
    Soldier fencer;
    MakeBody(fencer,0x0600000A,500000.0f);Equip(fencer,{kHammer});
    Check(w.Mass(fencer.id)>500000.0f && w.Mass(fencer.id)<600000.0f,"an index taken over: the new body's class and stock mass");
    Check(SoldierKg(s.bytes)==0.0f,"a body that is gone is not read as another's");
    const int now=writes;
    Refresh(s.bytes);
    Check(writes==now,"nor written");

    // Without a motion of its own: the table only (the motion's lookup has no bound check).
    nextStill=true;
    MakeBody(s,0x0700000B,5000.0f);
    nextStill=false;
    Equip(s,{kPa11});
    Check(lastMode==2 && w.Mass(s.id)==alone,"no motion: the table alone");

    const int lines=logged;
    unreadable=true;
    MakeBody(s,0x0800000C,5000.0f);Equip(s,{kPa11});
    MakeBody(s,0x0900000C,5000.0f);Equip(s,{kPa11});
    unreadable=false;
    Check(w.Mass(s.id)==5000.0f && logged==lines+1,"a weapon not to be read counts nothing and is told once");

    Soldier civilian;
    MakeBody(civilian,0x0A00000D,100.0f);
    Check(Close(SoldierKg(civilian.bytes),75.0f),"a civilian: the person");
    unsigned char nobody[0x700]{};
    Check(SoldierKg(nobody)==0.0f && SoldierKg(nullptr)==0.0f,"no body, no weight");
    Refresh(nobody);

    // No kit the game has takes a class into the next one's row.
    for(const auto& r:crewmass::kRows)if(std::isfinite(r.below)) {
        const float most=crewmass::EffectiveMass(r.stock,4.0f*r.kitScale*60.0f);   // four of the game's heaviest (Galactic Saber: 58.9)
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
