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
// The kit's kilograms by the formula alone.
float Kit(std::initializer_list<Weapon> kit,float stock) {
    float sum=0.0f;
    for(const Weapon& w:kit)sum+=crewmass::KitKg(crewmass::RowOf(stock),w.rounds,w.damage,w.backpack);
    return sum;
}
// 0x5A3F90's branch with weapons, on a person just made (its lists are empty): the backpack records, then each weapon
// appended. Nothing is emptied.
void Equip(Soldier& s,std::initializer_list<Weapon> kit) {
    Put<void*>(s.bytes,0x1950,s.list);
    unsigned packs=0,i=0;
    for(const Weapon& w:kit){if(w.backpack)Put<unsigned>(s.records[packs++],0,i);++i;}
    Put<void*>(s.bytes,0x1A00,s.records);Put<std::uint64_t>(s.bytes,0x1A10,packs);
    for(const Weapon& w:kit)
        reinterpret_cast<AddWeaponFn>(image+kAddWeapon)(s.bytes,&w,nullptr);
}
// ...and its branch without: the lists emptied, no weapon made.
void Unarmed(Soldier& s) {
    Put<void*>(s.bytes,0x1950,s.list);
    Put<std::uint64_t>(s.bytes,0x1960,0);Put<std::uint64_t>(s.bytes,0x1A10,0);
}
// The mass of a new person with the kit.
float Made(unsigned id,float stock,std::initializer_list<Weapon> kit) {
    Soldier s;MakeBody(s,id,stock);Equip(s,kit);
    return world->Mass(id);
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
        Check(mass==crewmass::EffectiveMass(c.stock,Kit(c.kit,c.stock)),"every weapon counted once, from the stock mass");
        Check(mass>c.stock && kg>=c.least && kg<=c.most,"the weapons are in the collision mass");
        Check(Close(kg,coefficient*mass),"the kilograms are the class's share of that one mass");
        Check(w.MotionMass(c.id)==mass && lastMode==0,"the motion the solver uses goes with the table");
        // Another machine's copy of the same soldier: another body, the same kit.
        Soldier other;MakeBody(other,0x03000008,c.stock);Equip(other,c.kit);
        Check(w.Mass(other.id)==mass,"every machine works out the same mass");
    }

    // A changed kit is a new person: the one before does not count, the same kit gives exactly the same mass.
    const float light=Made(0x04000009,5000.0f,{kPa11,kEmerald});
    Check(Made(0x05000009,5000.0f,{kRaven,kEmerald})>light,"a heavier rifle, a heavier soldier");
    Check(Made(0x06000009,5000.0f,{kPa11,kEmerald})==light,"the first kit again: exactly the first mass");
    const float alone=Made(0x07000009,5000.0f,{kPa11});
    Check(alone>5000.0f && alone<light,"every weapon counts");

    // A backpack weapon weighs less than the same thing in the hands; a healing one as a harmful one.
    Weapon inHand=kThermite;inHand.backpack=false;
    const float packed=Made(0x08000009,5000.0f,{kPa11,kThermite});
    Check(packed>alone && packed<Made(0x09000009,5000.0f,{kPa11,inHand}),"a backpack item is lighter than a gun of the same numbers");
    Check(Made(0x0A000009,5000.0f,{kPa11,kHealer})>alone,"a healing item weighs too");
    Check(Made(0x0B000009,5000.0f,{kPa11,kDash})==alone,"an accessory weighs nothing");

    // 0x5A3F90's branch without weapons: the lists emptied, nothing made.
    {
        const int before=writes;
        Soldier bare;MakeBody(bare,0x0C000009,5000.0f);Unarmed(bare);
        Check(w.Mass(bare.id)==5000.0f && writes==before && Close(SoldierKg(bare.bytes),80.0f),"no weapons: the stock mass, the person alone");
    }

    // Boarding takes the body out of the world and leaving puts it back; its destruction ends it.
    {
        Soldier rider;MakeBody(rider,0x0D000009,500000.0f);Equip(rider,{kHammer,kShield});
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
    MakeBody(fencer,0x0600000A,500000.0f);Equip(fencer,{kHammer});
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
    Check(w.Mass(again.id)==crewmass::EffectiveMass(1000.0f,Kit({kRapier},1000.0f)),"...and its weapons on that");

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
