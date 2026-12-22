// A soldier's collision mass with its weapons in it (soldier_mass.h; the formulas crew_mass.h; docs/stores-re.md §12).
// RVAs into EDF.dll TimeDateStamp 0x678CCB46.
//  - The body: HumanBase's constructor (0x56A5C0) reads human_character_control_mass into its cinfo's +0x34 and makes the
//    walk controller at human+0x680 (0x56AEEC call 0x11B8E10; rcx the controller, rdx the world, r8 the cinfo), the only
//    place a HumanBase's body is made (the function's five other callers make enemies'). The controller's +0x08 is the Body: +0x100 its context (+0x58 the hknp world), +0xF0 its
//    id. The world: +0x18 its write interface, +0x38 the bodies (0xB0 each), +0x90 the masses (8 bytes each), +0x178 the motions.
//  - The weapons: every one a soldier ever carries is made and appended to human+0x1950 by 0x58F360 (the NPCs' in the
//    soldier's constructor 0x5944A9, the players' in 0x5A3F90). 0x5A3F90 makes a new person every time, so a changed kit is a
//    new body: it appends the weapons one by one to that person's lists and empties nothing; only its branch without
//    weapons empties the lists, and that one makes no weapon after (the mass stays the stock one). After each weapon the
//    mass is worked out anew from the body's own stock mass, so nothing adds up twice.
//  - A weapon's weight is its model's (crew_mass.h): the boxes of the bones of the model instance at weapon+0xFD0 (in the
//    AnimationModel at +0xF30). WeaponBase's constructor loads the model and fills the instance before it returns (0x68AE8E ->
//    0x6BB890 -> 0x11002D0, which copies each bone's box, 0x1110FC0), so the model is there when 0x58F360 is done. Half sizes
//    in metres, in the bone's own frame: a folded or turned part keeps its size. An accessory has no model: 0 kg.
//  - Things to throw (Weapon_Sub: grenades, mines, sentry guns, vendors): each round is one more of the thing in the hand, so
//    the model times the rounds carried (+0x248). But a Weapon_Sub with a series of swings (+0x1650, the swords) keeps
//    what it holds, its rounds are time: one. So does a drone's capsule (Weapon_SubDrone: the rounds are the drone's), and a call's
//    designator is what is in the hand, whatever it calls.
//  - Refresh only while the person is being made: afterwards the game changes a weapon's fields as it is used, and the weight is
//    the full kit's.
//  - A seated soldier: boarding (0x57AE3D) takes the body out of the world, not apart. The removal (0xDAE1B0) clears the
//    body's in-world byte and leaves its id, its mass and its motion's number, so SoldierKg reads the same. Only the
//    destruction (0xE41C90) breaks the id.
//  - The write is the game's own SetMass (the wrapper 0x11B1930's slot 31, 0xE4FF50): the mass table, and for a dynamic body its
//    motion's inverse mass and inertia (0xDADAB0) from the same shape distribution as at the body's creation. A body
//    without a motion of its own gets the table only (mode 2; the game's lookup of the motion has no bound check, HasMotion has). It runs where the
//    game makes the body and the weapons: the game thread, outside the physics step.
//  - Nothing else reads this mass: the walk step (0x11B9890), the jump, the flight and the dashes set velocities. It decides
//    who gives way in a contact.
#include "soldier_mass.h"
#include "crew_mass.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include "edf/patch.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

namespace crew {
namespace {
constexpr unsigned kMakeBody=0x11B8E10,kMakeBodyCtx=0x56AEE2,kMakeBodySite=0x56AEEC;
constexpr unsigned kAddWeapon=0x58F360,kSetMass=0x11B1930,kSetMassWrite=0xE4FF50,kWriteVtable=0x18BC740;
constexpr std::size_t kAddWeaponCopied=16,kSlotSetMass=31;
// lea r8,[rbp+2C0h] (the cinfo); mov rcx,rbx (the controller); call 0x11B8E10
const unsigned char kMakeBodyCode[]={0x4C,0x8D,0x85,0xC0,0x02,0x00,0x00,0x48,0x8B,0xCB,0xE8,0x1F,0xDF,0xC4,0x00};
const unsigned char kAddWeaponCode[]={0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,
                                      0x48,0x8D,0x6C,0x24,0xD0,0x48,0x81,0xEC,0x30,0x01,0x00,0x00};
const unsigned char kSetMassCode[]={0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x45,0x33,0xC9,0x8B,0x91,0xF0,0x00,0x00,0x00,
                                    0x0F,0x28,0xD1,0x4C,0x8B,0x40,0x58,0x49,0x8B,0x40,0x18,0x49,0x8D,0x48,0x18,
                                    0x48,0xFF,0xA0,0xF8,0x00,0x00,0x00};   // slot 31 (+0xF8), mode 0
constexpr std::size_t kCinfoMass=0x34;
constexpr std::size_t kHumanBody=0x688,kWalkBody=0x08;   // the controller at human+0x680
constexpr std::size_t kBodyContext=0x100,kContextWorld=0x58,kBodyId=0xF0;
constexpr std::size_t kWorldWrite=0x18,kWorldBodies=0x38,kWorldBodyCount=0x40,kWorldMasses=0x90;
constexpr std::size_t kWorldMotions=0x178,kWorldMotionCount=0x180;   // the motion manager (world+0x168): +0x10 the array, +0x18 its size
constexpr std::size_t kNativeSize=0xB0,kNativeId=0x50,kNativeMotion=0x80,kMassSize=8,kMotionSize=0x80,kMotionBody=0x48;
constexpr unsigned kIndexMask=0x00FFFFFF;
constexpr std::size_t kWeapons=0x1950,kWeaponCount=0x1960;
constexpr std::size_t kWeaponModel=0xFD0,kModelBones=0x10,kModelBoneCount=0x20,kBoneSize=0x110,kBoneBounded=0x09,kBoneHalf=0xF0;
constexpr unsigned kThrownVtable=0x17E5440;   // Weapon_Sub
constexpr std::size_t kThrownRounds=0x248,kThrownSwings=0x1650;
constexpr std::uint64_t kMostWeapons=16;
constexpr int kMostBones=1024;

using MakeBodyFn=void*(__fastcall*)(void* walk,void* world,const void* cinfo);
using AddWeaponFn=void*(__fastcall*)(void* human,const void* path,const void* stars);
using SetMassFn=void(__fastcall*)(void* write,unsigned id,float mass,int mode);
AddWeaponFn addWeaponNext=nullptr;
int told=0;   // the first soldiers' lines

// The mass the game gave each human's body, by the body's index; an entry is this body's only with its whole id (the
// serial in the high byte). A new body overwrites the entry of the one whose index it took. The serial comes round again
// after 256 bodies on one index, but only a human's body is ever looked up, and its own creation wrote its entry last: the
// index is taken for as long as it lives.
struct Stock { unsigned id=~0u; float mass=0.0f; };
std::vector<Stock> stocks;
SRWLOCK stocksLock=SRWLOCK_INIT;

bool Keep(unsigned id,float mass) noexcept {
    const unsigned index=id&kIndexMask;
    bool kept=false;
    AcquireSRWLockExclusive(&stocksLock);
    try {
        if(stocks.size()<=index)stocks.resize(index+1);
        stocks[index]=Stock{id,mass};
        kept=true;
    } catch(const std::bad_alloc&) {}
    ReleaseSRWLockExclusive(&stocksLock);
    return kept;
}
// 0: not known.
float StockOf(unsigned id) noexcept {
    const unsigned index=id&kIndexMask;
    AcquireSRWLockShared(&stocksLock);
    const float mass=index<stocks.size() && stocks[index].id==id ? stocks[index].mass : 0.0f;
    ReleaseSRWLockShared(&stocksLock);
    return mass;
}

struct Physical { unsigned char* world=nullptr; const unsigned char* native=nullptr; unsigned id=0; float mass=0.0f; };
// The body (null: none) in its world's tables. Under __try.
bool Read(const unsigned char* body,Physical* out) noexcept {
    if(!body)return false;
    const auto* const context=At<const unsigned char*>(body,kBodyContext);
    auto* const world=context ? At<unsigned char*>(context,kContextWorld) : nullptr;
    if(!world || At<const unsigned char*>(world,kWorldWrite)!=image+kWriteVtable)return false;
    const unsigned id=At<unsigned>(body,kBodyId),index=id&kIndexMask;
    if(index==kIndexMask || index>=At<unsigned>(world,kWorldBodyCount))return false;
    const auto* const bodies=At<const unsigned char*>(world,kWorldBodies);
    const auto* const masses=At<const unsigned char*>(world,kWorldMasses);
    if(!bodies || !masses || At<unsigned>(bodies+index*kNativeSize,kNativeId)!=id)return false;
    const float mass=At<float>(masses,index*kMassSize);
    if(!(mass>0.0f) || !std::isfinite(mass))return false;
    *out=Physical{world,bodies+index*kNativeSize,id,mass};
    return true;
}
// Its motion is its own (a lone body's names it). Under __try.
bool HasMotion(const Physical& p) noexcept {
    const unsigned motion=At<unsigned>(p.native,kNativeMotion);
    const auto* const motions=At<const unsigned char*>(p.world,kWorldMotions);
    // Past the end: none (the game's mark for that is 0x7FFFFFFF).
    return motions && motion<At<unsigned>(p.world,kWorldMotionCount) && At<unsigned>(motions+motion*kMotionSize,kMotionBody)==p.id;
}

// How many of the thing in its model a weapon carries (above). Under __try.
int Pieces(const unsigned char* weapon) noexcept {
    if(At<const unsigned char*>(weapon,0)!=image+kThrownVtable || At<std::uint64_t>(weapon,kThrownSwings)>1)return 1;
    return At<int>(weapon,kThrownRounds);
}
enum class Weighed { yes, noModel, unreadable };
// One weapon's kilograms, from its model's boxes.
Weighed WeaponKg(const unsigned char* weapon,float* kg) noexcept {
    __try {
        const unsigned char* const model=weapon+kWeaponModel;
        if(!Readable(weapon,kWeaponModel+kModelBoneCount+4))return Weighed::unreadable;
        const auto* const bones=At<const unsigned char*>(model,kModelBones);
        const int count=At<int>(model,kModelBoneCount);
        if(!bones || count==0)return Weighed::noModel;
        if(count<0 || count>kMostBones || !Readable(bones,static_cast<std::size_t>(count)*kBoneSize))return Weighed::unreadable;
        float surface=0.0f;
        for(int i=0;i<count;++i) {
            const unsigned char* const bone=bones+static_cast<std::size_t>(i)*kBoneSize;
            if(!bone[kBoneBounded])continue;
            float half[3];
            std::memcpy(half,bone+kBoneHalf,sizeof(half));
            surface+=crewmass::BoxSurface(half);
        }
        const int pieces=Pieces(weapon);
        if(!(surface>=0.0f) || !std::isfinite(surface) || pieces<0)return Weighed::unreadable;
        *kg=crewmass::KitKg(surface,pieces);
        return Weighed::yes;
    } __except(EXCEPTION_EXECUTE_HANDLER){return Weighed::unreadable;}
}
void TellUnreadable(const void* human,unsigned slot) noexcept {
    static bool once=false;
    if(!once)Log("SOLDIERMASS %p weapon %u not readable: counted as 0 kg",human,slot);
    once=true;
}
void TellNoModel(const void* human,unsigned slot) noexcept {
    static bool once=false;
    if(!once)Log("SOLDIERMASS %p weapon %u has no model (an accessory): 0 kg, as every one without",human,slot);
    once=true;
}
// Everything the soldier carries: every weapon of its list (a Fencer's two sets of two hands, its shields, the backpack
// ones). Under __try.
float CarriedKg(const unsigned char* human) noexcept {
    const auto count=At<std::uint64_t>(human,kWeaponCount);
    if(count==0)return 0.0f;
    const auto* const list=At<const unsigned char* const*>(human,kWeapons);
    if(count>kMostWeapons || !Readable(list,static_cast<std::size_t>(count)*8)){TellUnreadable(human,0);return 0.0f;}
    float sum=0.0f;
    for(unsigned i=0;i<count;++i) {
        float kg=0.0f;
        switch(WeaponKg(list[i],&kg)) {
            case Weighed::yes:sum+=kg;break;
            case Weighed::noModel:TellNoModel(human,i);break;
            case Weighed::unreadable:TellUnreadable(human,i);break;
        }
    }
    return sum;
}

// The soldier's mass worked out from its body's stock one and what it carries now. Only while it is being made (above).
void Refresh(const unsigned char* human) noexcept {
    __try {
        Physical p;
        if(!Read(At<const unsigned char*>(human,kHumanBody),&p))return;
        const float stock=StockOf(p.id);
        if(!(stock>0.0f))return;   // made before the hook was in: the game's mass stays
        const float kit=CarriedKg(human),mass=crewmass::EffectiveMass(stock,kit);
        if(mass==p.mass)return;
        const bool moves=HasMotion(p);
        void** const write=At<void**>(p.world,kWorldWrite);
        reinterpret_cast<SetMassFn>(write[kSlotSetMass])(p.world+kWorldWrite,p.id,mass,moves ? 0 : 2);
        if(told<12) {
            ++told;
            Log("SOLDIERMASS %p (%s) %.0f -> %.0f with %.1f kg of weapons: %.1f kg%s",human,crewmass::RowOf(stock).name,stock,mass,
                kit,crewmass::Kilograms(stock,mass),moves ? "" : " (no motion: the table only)");
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

void NoteBody(const unsigned char* walk,float stock) noexcept {
    __try {
        Physical p;
        if(Read(At<const unsigned char*>(walk,kWalkBody),&p) && stock>0.0f && std::isfinite(stock))Keep(p.id,stock);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
// 0x56AEEC's call. Not noexcept, nor the next: the game's own exceptions pass through.
void* __fastcall MakeBodyHook(void* walk,void* world,const void* cinfo) {
    const float stock=At<float>(cinfo,kCinfoMass);   // on the caller's stack
    void* const made=reinterpret_cast<MakeBodyFn>(image+kMakeBody)(walk,world,cinfo);
    NoteBody(static_cast<const unsigned char*>(walk),stock);
    return made;
}
void* __fastcall AddWeaponHook(void* human,const void* path,const void* stars) {
    void* const result=addWeaponNext(human,path,stars);
    Refresh(static_cast<const unsigned char*>(human));
    return result;
}
}  // namespace

float SoldierKg(const unsigned char* human) noexcept {
    __try {
        Physical p;
        if(!human || !Read(At<const unsigned char*>(human,kHumanBody),&p))return 0.0f;
        const float stock=StockOf(p.id);
        return crewmass::Kilograms(stock>0.0f ? stock : p.mass,p.mass);
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0.0f;}
}

bool InstallSoldierMass() noexcept {
    __try {
        if(!Matches(kMakeBodyCtx,kMakeBodyCode,sizeof(kMakeBodyCode)) || !Matches(kAddWeapon,kAddWeaponCode,sizeof(kAddWeaponCode)) ||
           !Matches(kSetMass,kSetMassCode,sizeof(kSetMassCode)) ||
           At<const unsigned char*>(image,kWriteVtable+kSlotSetMass*8)!=image+kSetMassWrite) {
            Log("SOLDIERMASS REFUSED the code is not what this was written for: the soldiers' masses stay the game's, without their weapons");
            return false;
        }
        // The weapons' first: alone it changes nothing (no stock mass is known), the bodies' after it starts it all.
        const unsigned char* const at=image+kAddWeapon;
        if(!edf::DetourEntry(image+kAddWeapon,at,kAddWeaponCopied,reinterpret_cast<void*>(&AddWeaponHook),reinterpret_cast<void**>(&addWeaponNext))) {
            Log("SOLDIERMASS REFUSED 0x%X not hooked: the soldiers' masses stay the game's",kAddWeapon);
            return false;
        }
        bool changed=false;
        if(!RedirectCall(image+kMakeBodySite,image+kMakeBody,reinterpret_cast<void*>(&MakeBodyHook),changed)) {
            Log("SOLDIERMASS REFUSED call site 0x%X not redirected%s: the soldiers' masses stay the game's",kMakeBodySite,
                changed ? " (half patched)" : "");
            return false;
        }
        Log("SOLDIERMASS installed (bodies 0x%X, weapons 0x%X)",kMakeBodySite,kAddWeapon);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}  // namespace crew
