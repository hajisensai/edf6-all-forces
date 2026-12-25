// Each barrel's own recoil on its own shot (barrel_recoil.h): the counters of the barrels the plugin fires in turn
// (stores.h TwinPairOf) and of the sample guns (gun_punch.h), the bone each one's barrel is, the kick written into that
// bone's local at the vehicle's last pose step (the 603's: vulcan_rotor.cpp Build; the 505's: Build505 here), before
// 0x1100B90 builds the worlds from the locals. Game thread.
#include "objref.h"
#include "edf_layout.h"
#include "config.h"
#include "scene.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "barrel_recoil.h"
#include "body506.h"
#include "gun_punch_weapon.h"
#include "layout.h"
#include "memory.h"
#include "plugin_log.h"
#include "stores.h"
#include "edf/patch.h"
#include "edf/weapon.h"

namespace crew {
namespace {
constexpr std::size_t kWeaponReceived=0x1544,kWeaponPlayed=0xBD0;   // the shots heard from the operator's machine / played
constexpr std::size_t kWeaponInterval=0x36C;                      // FireInterval, frames
constexpr std::size_t kBoneLocal=kBoneLocal506;                   // a bone record's local rows (its world at +0xB0)
constexpr int kVehicles=64,kBarrels=8,kBones=4;
constexpr ULONGLONG kStaleMs=2000;
// The 505's pose (slot 45, 0x61AD70), its last step: lea rdx,[rbx+60h]; lea rcx,[rbx+0EE0h]; call 0x1100B90.
constexpr unsigned kBuild505=0x61AE58,kBuildWorld=0x1100B90;
const unsigned char kBuild505Code[]={0x48,0x8D,0x53,0x60,0x48,0x8D,0x8B,0xE0,0x0E,0x00,0x00,0xE8,0x33,0x5D,0xAE,0x00};
// The bones the 603 and the 505 aim by (0x661810 turns them): never a barrel.
constexpr const wchar_t* kAimBones[]={L"body",L"cannon_main",L"cannon",L"cannon_l",L"cannon_r"};
constexpr int kAims=sizeof(kAimBones)/sizeof(kAimBones[0]);
constexpr float kOneBarrel=0.03f;   // m: muzzles further apart across one bone are two barrels
bool installed=false;
struct Barrel { recoil::Counters prior{};std::uint64_t shotFrame=0;bool shot=false; };
struct Vehicle {
    ObjRef ref{};ULONGLONG seen=0;std::uint64_t frame=0;Barrel barrel[kBarrels]{};recoil::Bone bone[kBones]{};
    const void* bones=nullptr;unsigned char* aim[kAims]{};unsigned char* leaf[2]{};float bind[2][16]{};bool leaves=false;
    bool out=false;   // a leaf stands back of its bind
};
Vehicle vehicles[kVehicles]{};

Vehicle* Of(const unsigned char* v,ULONGLONG now) noexcept {
    for(auto& x:vehicles)if(x.ref.Is(v))return &x;
    for(auto& x:vehicles)if(!x.ref || x.ref.obj==v || !x.ref.Is(x.ref.obj) || now-x.seen>kStaleMs){x=Vehicle{};x.ref=ObjRef::Of(v);return &x;}
    return nullptr;
}
// The calibre of a sample gun; 0 for any other, and with the setting off.
float CalibreOfWeapon(const unsigned char* weapon) noexcept {
    if(!Cfg().gunBarrelRecoil || !Readable(weapon,kWeaponReceived+4))return 0.0f;
    std::size_t n=0;
    const wchar_t* const file=WeaponFile(weapon,&n);
    return file ? punch::CalibreOn(weapon,{file,n},At<float>(weapon,kWeaponSpeed)) : 0.0f;
}
void Skeleton(const unsigned char* v,Vehicle& x) noexcept {
    const unsigned char* const inst=v+kModelInst506;
    const void* const bones=At<const void*>(inst,kInstBones506);
    if(bones==x.bones)return;
    x.bones=bones;
    for(int i=0;i<kAims;++i)x.aim[i]=BoneRecord506(inst,kAimBones[i]);
    x.leaves=true;
    for(int i=0;i<2;++i) {
        x.leaf[i]=BoneRecord506(inst,recoil::kBarrelBones[i]);
        x.leaves=x.leaves && x.leaf[i] && Readable(x.leaf[i],kBoneLocal+64,true) && BoneBind506(inst,x.leaf[i],x.bind[i]);
    }
}
float Across(const unsigned char* muzzle) noexcept { return At<float>(muzzle,edf::kMuzzleLocal+12*4); }
// The barrel of a sample gun whose muzzle hangs on `record`; `leaf` its place in x.leaf, -1 the muzzle's own bone.
// nullptr: that bone is more than this barrel, and the model has no barrels of their own.
unsigned char* BarrelBone(const unsigned char* holders,std::uint64_t count,const Vehicle& x,const unsigned char* muzzle,
                          unsigned char* record,int& leaf) noexcept {
    leaf=-1;
    if(x.leaves) {
        const float at=Across(muzzle);
        leaf=std::fabs(at-x.bind[0][12])<=std::fabs(at-x.bind[1][12]) ? 0 : 1;
        return x.leaf[leaf];
    }
    for(const auto* a:x.aim)if(a==record)return nullptr;
    for(std::uint64_t i=0;i<count;++i) {
        const unsigned char* const other=At<const unsigned char*>(holders+i*kHolderStride,kHolderWeapon);
        if(!(CalibreOfWeapon(other)>0.0f))continue;
        const unsigned char* const m=edf::MuzzleAt(other,0);
        if(m && At<unsigned char*>(m,0)==record && std::fabs(Across(m)-Across(muzzle))>kOneBarrel)return nullptr;
    }
    return record;
}
struct Kick { unsigned char* record=nullptr;float back=0.0f;int leaf=-1;bool sample=false,recent=false; };

// The plugin's own barrels back in battery: nothing else writes them, so a kick cut short (the vehicle dead, the setting
// off, the guns gone) would leave them back.
void InBattery(const unsigned char* v) noexcept {
    for(auto& x:vehicles) {
        if(!x.out || !x.ref.Is(v))continue;
        x.out=false;
        Skeleton(v,x);
        if(x.leaves)for(int i=0;i<2;++i){std::memcpy(x.leaf[i]+kBoneLocal,x.bind[i],64);Put<std::int32_t>(x.leaf[i],8,1);}
    }
}

void __fastcall Build505(void* inst,const void* matrix) {
    if(inst)BarrelRecoilPose(static_cast<unsigned char*>(inst)-kModelInst506);
    reinterpret_cast<void(__fastcall*)(void*,const void*)>(image+kBuildWorld)(inst,matrix);   // exactly once
}
}  // namespace

void BarrelRecoilPose(unsigned char* v) noexcept {
    __try {
        if(!v || !Readable(v,kHolderCount+8))return;
        if(!Cfg().enabled || v[kDead]){InBattery(v);return;}
        const auto holders=At<const unsigned char*>(v,kHolders);
        const auto count=At<std::uint64_t>(v,kHolderCount);
        if(!holders || !count || count>16 || !Readable(holders,count*kHolderStride))return;
        // Only a vehicle with twin barrels (the registry's: GroundVehicle.alternate) or a sample gun has anything to do.
        float mm[16]{};bool twin[16]{};bool any=false,sampled=false;
        for(std::uint64_t i=0;i<count;++i) {
            const auto weapon=At<const unsigned char*>(holders+i*kHolderStride,kHolderWeapon);
            twin[i]=TwinPairOf(weapon)!=0;mm[i]=CalibreOfWeapon(weapon);
            sampled=sampled || mm[i]>0.0f;any=any || twin[i] || sampled;
        }
        if(!sampled)InBattery(v);
        if(!any)return;
        const ULONGLONG now=GameMs();
        const std::uint64_t frame=GameFrame();
        Vehicle* const x=Of(v,now);
        if(!x)return;
        x->seen=now;
        if(sampled)Skeleton(v,*x);
        const bool step=x->frame!=frame;   // a second pose in one frame neither re-reads the counters nor re-kicks
        x->frame=frame;
        Kick kicks[kBones]{};int nb=0;
        int k=0;
        for(std::uint64_t i=0;i<count && k<kBarrels;++i) {
            const unsigned char* const weapon=At<const unsigned char*>(holders+i*kHolderStride,kHolderWeapon);
            const bool sample=mm[i]>0.0f;
            if(!Readable(weapon,kWeaponReceived+4) || (!twin[i] && !sample))continue;
            Barrel& b=x->barrel[k++];
            if(step) {
                const recoil::Counters c{weapon,At<std::int32_t>(weapon,kWeaponAmmo),At<std::int32_t>(weapon,kWeaponReceived),
                                         At<std::int32_t>(weapon,kWeaponPlayed)};
                if(recoil::Shot(b.prior,c)){b.shot=true;b.shotFrame=frame;}
                if(b.prior.weapon!=c.weapon)b.shot=false;   // another weapon in this slot: its own history from now
                b.prior=c;
            }
            const bool shot=b.shot && frame>=b.shotFrame;
            const std::uint64_t since=shot ? frame-b.shotFrame : 0;
            const float off=!shot ? 0.0f : !sample ? recoil::Offset(since) :
                recoil::Offset(recoil::RunOf(mm[i],At<std::int32_t>(weapon,kWeaponInterval)),since);
            // The bone this barrel is: both belts of one side share it, the larger kick wins.
            const unsigned char* const muzzle=edf::MuzzleAt(weapon,0);
            unsigned char* record=muzzle ? At<unsigned char*>(muzzle,0) : nullptr;
            int leaf=-1;
            if(record && sample) {
                record=BarrelBone(holders,count,*x,muzzle,record,leaf);
                static bool logged=false;
                if(!record && !logged){logged=true;Log("BARREL a sample gun's muzzle hangs on more than its barrel (%.0f mm): not run back",mm[i]);}
            }
            if(!record || !Readable(record,kBoneLocal+64,true))continue;
            int at=-1;
            for(int j=0;j<nb;++j)if(kicks[j].record==record)at=j;
            if(at<0 && nb<kBones){at=nb++;kicks[at].record=record;kicks[at].leaf=leaf;kicks[at].sample=sample;}
            if(at<0)continue;
            if(off>kicks[at].back)kicks[at].back=off;
            if(shot && since<=recoil::kNativeFire)kicks[at].recent=true;
        }
        for(int j=0;j<nb;++j) {
            const Kick& kick=kicks[j];
            float out[16];
            if(kick.leaf>=0) {
                // A barrel of the plugin's own: no animation has it, its bind and this file's kick are all it is.
                if(!recoil::Back(x->bind[kick.leaf],kick.back,out))continue;
                std::memcpy(kick.record+kBoneLocal,out,64);
                Put<std::int32_t>(kick.record,8,1);
                x->out=x->out || kick.back>0.0f;
                continue;
            }
            recoil::Bone* bone=nullptr;
            for(auto& y:x->bone)if(y.record==kick.record){bone=&y;break;}
            if(!bone)for(auto& y:x->bone)if(!y.record){bone=&y;*bone=recoil::Bone{};bone->record=kick.record;break;}
            if(!bone)continue;
            float current[16],base[16];
            std::memcpy(current,kick.record+kBoneLocal,64);
            std::memcpy(base,recoil::Base(*bone,current),64);
            float back=kick.back;
            if(kick.sample) {
                // Where the barrel rests: as its animation leaves it well after a shot.
                if(!kick.recent || !bone->rested){std::memcpy(bone->rest,base,64);bone->rested=true;}
                back=recoil::Extra(back,recoil::Behind(bone->rest,base));
            }
            if(!(back>0.0f)) {
                // At rest: the base back if this file's kick is still the local (no animation rewrote it), else leave it.
                if(bone->known && std::memcmp(current,bone->written,64)==0)std::memcpy(kick.record+kBoneLocal,base,64);
                bone->known=false;continue;
            }
            if(!recoil::Back(base,back,out)){bone->known=false;continue;}
            std::memcpy(kick.record+kBoneLocal,out,64);
            Put<std::int32_t>(kick.record,8,1);   // the local owns this bone this frame (0x1100010 reads it before local x parent)
            std::memcpy(bone->written,out,64);std::memcpy(bone->base,base,64);bone->known=true;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void ResetBarrelRecoil() noexcept {
    for(auto& x:vehicles)x=Vehicle{};
}

bool InstallBarrelRecoil() noexcept {
    if(installed)return true;
    if(!edf::Matches(image,kBuild505-11,kBuild505Code,sizeof(kBuild505Code))) {
        Log("BARREL the 505's world build (0x%X) is not as read: the Blacker's barrel keeps its own animation",kBuild505);
        return false;
    }
    bool changed=false;
    installed=RedirectCall(image+kBuild505,image+kBuildWorld,reinterpret_cast<void*>(&Build505),changed);
    Log("BARREL the Blacker's barrel by calibre: hook=%d",installed);
    return installed;
}
}  // namespace crew
