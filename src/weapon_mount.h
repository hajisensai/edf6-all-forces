// Native weapon-to-seat articulation: actual holder/model bone ancestry, never a vehicle-name guess.
#pragma once
#include "edf_layout.h"
#include "layout.h"
#include "memory.h"
#include "edf/weapon.h"
#include <cmath>
#include <cstring>

namespace crew::weaponmount {
constexpr std::size_t kVehicleModel=0xEE0,kWeaponModel=0xFD0,kRecords=0x10,kCount=0x20,kStride=0x110;
constexpr std::size_t kOwnIndex=0xC,kParent=0x10,kInherits=8,kHolderBone=0x18;
struct Freedom { bool known=false,yaw=false,pitch=false; };

inline int BoneIndex(const unsigned char* instance,const void* bone) noexcept {
    if(!Readable(instance,kCount+4))return -1;
    const auto records=At<const unsigned char*>(instance,kRecords);
    const int count=At<int>(instance,kCount);
    if(count<=0 || count>256 || !Readable(records,static_cast<std::size_t>(count)*kStride))return -1;
    const auto ptr=reinterpret_cast<std::uintptr_t>(bone),base=reinterpret_cast<std::uintptr_t>(records);
    if(ptr<base || (ptr-base)%kStride || (ptr-base)/kStride>=static_cast<std::size_t>(count))return -1;
    const int i=static_cast<int>((ptr-base)/kStride);
    return At<int>(records+i*kStride,kOwnIndex)==i ? i : -1;
}

inline int Chain(const unsigned char* instance,int index,int* chain,bool inherited=false) noexcept {
    const auto records=At<const unsigned char*>(instance,kRecords);
    const int count=At<int>(instance,kCount);int n=0;
    while(index>=0 && index<count && n<count) {
        for(int i=0;i<n;++i)if(chain[i]==index)return 0;
        const auto record=records+index*kStride;
        if(At<int>(record,kOwnIndex)!=index || (inherited && index!=0 && !record[kInherits]))return 0;
        chain[n++]=index;const int parent=At<int>(record,kParent);
        if(parent==-1)return inherited && index!=0 ? 0 : n;
        index=parent;
    }
    return 0;
}

// The place in `chain` (a bone and its ancestors, nearest first: Chain) of the root-most bone the seat aim axis `axis`
// turns (its entries: +0 the bone, +4 / +8 the rotation range), -1 for none. The root-most: its origin is fixed on
// whatever does not turn with the axis, and every bone under it turns round it.
inline int AxisBone(const unsigned char* axis,const int* chain,int length) noexcept {
    if(!Readable(axis,0x40))return -1;
    const float low=At<float>(axis,0),high=At<float>(axis,4);
    if(!std::isfinite(low+high) || high-low<0.001f)return -1;
    const auto entries=At<const unsigned char*>(axis,0x28);const auto n=At<std::uint64_t>(axis,0x38);
    if(!n || n>256 || !Readable(entries,n*0x38))return -1;
    int found=-1;
    for(std::uint64_t i=0;i<n;++i) {
        const auto entry=entries+i*0x38;const float a=At<float>(entry,4),b=At<float>(entry,8);
        if(!std::isfinite(a+b) || std::fabs(b-a)<0.001f)continue;
        for(int k=found+1;k<length;++k)if(At<int>(entry,0)==chain[k])found=k;
    }
    return found;
}
inline bool AxisControls(const unsigned char* axis,const int* chain,int length) noexcept {
    return AxisBone(axis,chain,length)>=0;
}

// Where the seat's aim axis `axis` (0 yaw, 1 pitch) turns the weapon in `holder` about: the world origin (bone world rows
// +0xB0, translation +0xE0, as turretcam.cpp TurretPivot reads the turret's camera bone) of the root-most bone of the
// holder's mount bone ancestry that axis turns. 1 with `pivot` set; 0 for a mount the axis does not turn (fixed to the
// hull, or a mount without that axis); -1 when the mount's ancestry or the pivot cannot be read. (The weapon's own
// matrix, weapon+0x150, is not it: 0x633DD0 copies the holder's attach bone there, the muzzle's offset is from that.)
constexpr std::size_t kBoneOrigin=0xE0;
// Local to one gun read. Both axes depend on the very same attachment
// chain. Do not retain native record addresses past this stack frame.
struct Attachment {
    const unsigned char* records;
    int depth,ancestors[256];
    bool Read(const unsigned char* vehicle,const unsigned char* holder) noexcept {
        if(!vehicle || !Readable(holder,kHolderBone+8))return false;
        const auto model=vehicle+kVehicleModel;
        const int bone=BoneIndex(model,At<const void*>(holder,kHolderBone));
        if(bone<0)return false;
        records=At<const unsigned char*>(model,kRecords);
        depth=Chain(model,bone,ancestors);
        return depth>0;
    }
    int Pivot(const unsigned char* seat,int axis,float* out) const noexcept {
        const int k=AxisBone(seat+kSeatAim+kAimAxes+static_cast<std::size_t>(axis)*kAxisStride,ancestors,depth);
        if(k<0)return 0;
        std::memcpy(out,records+ancestors[k]*kStride+kBoneOrigin,12);
        return std::isfinite(out[0]+out[1]+out[2]) ? 1 : -1;
    }
};
inline int AxisPivot(const unsigned char* vehicle,const unsigned char* seat,const unsigned char* holder,int axis,float* pivot) noexcept {
    __try {
        Attachment chain;
        if(!seat || axis<0 || axis>1 || !chain.Read(vehicle,holder))return -1;
        return chain.Pivot(seat,axis,pivot);
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}
struct Pivots {int pitch=-1,yaw=-1;};
inline Pivots GunPivots(const unsigned char* vehicle,const unsigned char* seat,const unsigned char* holder,
                        float* pitch,bool needYaw) noexcept {
    Pivots out;
    __try {
        Attachment chain;
        if(!seat || !chain.Read(vehicle,holder))return out;
        out.pitch=chain.Pivot(seat,1,pitch);
        if(needYaw) {
            float origin[3];
            out.yaw=chain.Pivot(seat,0,origin);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        // Keep an already verified pitch if the yaw mapping faulted.
        // When the first read failed the independent yaw path still gets
        // the same guarded attempt as two separate AxisPivot calls.
        if(needYaw && out.pitch==-1) {
            float origin[3];
            out.yaw=AxisPivot(vehicle,seat,holder,0,origin);
        }
    }
    return out;
}
inline int YawPivot(const unsigned char* vehicle,const unsigned char* seat,const unsigned char* holder,float* pivot) noexcept {
    return AxisPivot(vehicle,seat,holder,0,pivot);
}

inline Freedom Of(const unsigned char* vehicle,const unsigned char* seat,const unsigned char* holder) noexcept {
    __try {
        if(!vehicle || !seat || !Readable(holder,kHolderBone+8) || !Readable(vehicle+kVehicleModel,kCount+4))return {};
        const auto attached=At<const unsigned char*>(holder,kHolderBone);
        const int bone=BoneIndex(vehicle+kVehicleModel,attached);int ancestors[256];
        if(bone<0)return {};
        const int depth=Chain(vehicle+kVehicleModel,bone,ancestors);if(!depth)return {};
        const auto weapon=At<const unsigned char*>(holder,kHolderWeapon);
        if(!Readable(weapon,edf::kMuzzleCount+8))return {};
        const auto muzzles=At<const unsigned char*>(weapon,edf::kMuzzles);const auto n=At<std::uint64_t>(weapon,edf::kMuzzleCount);
        if(!n || n>64 || !Readable(muzzles,n*edf::kMuzzleStride))return {};
        for(std::uint64_t i=0;i<n;++i) {
            const auto muzzle=muzzles+i*edf::kMuzzleStride;
            if(At<int>(muzzle,edf::kMuzzleMode)==edf::kModeWeaponRows)continue;
            if(At<int>(muzzle,edf::kMuzzleMode)!=1)return {};
            // Mode 1's bone belongs to the weapon model, not the vehicle model. Verify the native SetWorld bridge.
            if(!Readable(weapon+kWeaponModel,kCount+4) || At<const void*>(weapon,0xE88)!=attached || !At<const void*>(weapon,0xF40))return {};
            const int own=BoneIndex(weapon+kWeaponModel,At<const void*>(muzzle,0));int path[256];
            if(own<0 || !Chain(weapon+kWeaponModel,own,path,true))return {};
        }
        const auto axes=seat+kSeatAim+kAimAxes;
        return {true,AxisControls(axes,ancestors,depth),AxisControls(axes+kAxisStride,ancestors,depth)};
    } __except(EXCEPTION_EXECUTE_HANDLER){return {};}
}
inline Freedom OfWeapon(const unsigned char* v,const unsigned char* seat,const unsigned char* weapon) noexcept {
    __try {
        if(!v || !seat || !weapon || !Readable(seat,kSeatWeaponCount+8))return {};
        const auto holders=At<const unsigned char* const*>(seat,kSeatWeapons);const auto n=At<std::uint64_t>(seat,kSeatWeaponCount);
        if(!n || n>16 || !Readable(holders,n*8))return {};
        for(std::uint64_t i=0;i<n;++i)if(Readable(holders[i],kHolderBone+8) && At<const void*>(holders[i],kHolderWeapon)==weapon)
            return Of(v,seat,holders[i]);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return {};
}
} // namespace crew::weaponmount
