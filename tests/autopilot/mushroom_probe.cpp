#include "mushroom_probe.h"
#include "../../src/edf41classes.h"
#include "edf/layout.h"
#include "edf/patch.h"
#include "edf/step_objects.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace autopilot {
namespace {
namespace actor=crew::edf41c;
constexpr std::size_t kSystem=0x20B2958,kAntTable=0x17BB798,kSend=0x1DA480;
constexpr unsigned char kSendSig[]={0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x01,0x48,0x8B,0xF9};
constexpr char kName[]="AF_MushroomEnemy";
struct Snapshot {
    unsigned char* items[16]{}; // The three district waves contain two actors each.
    unsigned count=0;
    unsigned char* player=nullptr;
};

bool IsPlayerZero(const unsigned char* obj,const unsigned char* image) noexcept {
    if(!obj || (obj[stepobj::kObjectFlags]&stepobj::kRemoved))return false;
    const auto* table=edf::At<const unsigned char*>(obj,0);
    // The four stock primary vtables and local pad index from players_probe.cpp.
    if(table!=image+0x17CDF28 && table!=image+0x17D0FF8 && table!=image+0x17CF100 && table!=image+0x17CF5B8)return false;
    return !obj[edf::kDead] && obj[edf::kHumanPlayer] && edf::At<void*>(obj,edf::kHumanPad) &&
           edf::At<int>(obj,0x338)==0 && !(obj[edf::kRiderNet+edf::kNetFlags]&1);
}

bool IsMushroom(const unsigned char* obj,const unsigned char* image) noexcept {
    if(!obj || (obj[stepobj::kObjectFlags]&stepobj::kRemoved))return false;
    const auto* table=edf::At<const unsigned char*>(obj,0);
    const auto* ant=image+kAntTable;
    if(!table || table==ant || !edf::Readable(table-sizeof(void*),sizeof(void*)) ||
       edf::At<const void*>(table-sizeof(void*),0)!=edf::At<const void*>(ant-sizeof(void*),0))return false;
    // CloneObject publishes &Clone::block[1], with the stock RTTI in block[0]. Several
    // classes can share it. Match the factory clone's own tag before reading any actor fields.
    const auto* clone=reinterpret_cast<const actor::Clone*>(table-sizeof(void*)-offsetof(actor::Clone,block));
    return edf::Readable(clone,sizeof(*clone)) && clone->vtable==kAntTable && edf::Readable(clone->tag,sizeof(kName)) &&
           !std::memcmp(clone->tag,kName,sizeof(kName)) && !obj[edf::kDead];
}

bool Gather(const unsigned char* sys,std::size_t list,Snapshot& out,const unsigned char* image) noexcept {
    const auto head=edf::At<const unsigned char*>(sys,list);
    const auto size=edf::At<std::uint64_t>(sys,list+8);
    if(!head || size>1000000)return false;
    auto node=edf::At<const unsigned char*>(head,0);
    for(std::uint64_t i=0;i<size;++i) {
        if(!node || node==head)return false;
        auto* obj=edf::At<unsigned char*>(node,stepobj::kNodeObject);
        if(IsPlayerZero(obj,image))out.player=obj;
        if(IsMushroom(obj,image) && std::find(out.items,out.items+out.count,obj)==out.items+out.count) {
            if(out.count==_countof(out.items))return false;
            out.items[out.count++]=obj;
        }
        node=edf::At<const unsigned char*>(node,0);
    }
    return node==head;
}

bool Capture(unsigned char* image,Snapshot& out) noexcept {
    auto* sys=edf::At<unsigned char*>(image,kSystem);
    if(!sys)return false;
    auto* lock=reinterpret_cast<CRITICAL_SECTION*>(sys+stepobj::kLock);
    if(!TryEnterCriticalSection(lock))return false;
    bool ok=false;
    __try {
        ok=Gather(sys,stepobj::kObjects,out,image) && Gather(sys,stepobj::kAdded,out,image);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    LeaveCriticalSection(lock);
    return ok;
}

void Damage(unsigned char* image,unsigned char* obj,float damage) noexcept {
    // Same writable GameDamageInfo and live SendMessage used by commander.cpp. Native
    // handlers decide death, drops and the mission's enemy count.
    alignas(16) unsigned char gdi[0x90]{};
    alignas(16) float hit[12]{};
    std::memcpy(hit,obj+edf::kPosition,3*sizeof(float));
    hit[3]=1.0f;hit[5]=1.0f;
    std::memcpy(gdi+0x30,hit,4*sizeof(float));
    edf::Put<int>(gdi,0x24,-1);
    edf::Put<float>(gdi,0x50,damage);
    edf::Put<unsigned short>(gdi,0x60,0x40);
    edf::Put<void*>(gdi,0x78,hit);
    reinterpret_cast<bool(__fastcall*)(void*,std::uint32_t,void*)>(image+kSend)(obj,crew::kMsgDamage,gdi);
}

void Aim(const Snapshot& out,LogFn log) noexcept {
    if(!out.player || !out.count){log("MUSHROOM QA aim: local player or target absent");return;}
    // Use the first enemy's native lock point as edf41classes.cpp AimPoint does.
    auto* target=out.items[0];
    auto list=edf::At<const void*>(target,0x368);
    const void* point=list && edf::At<std::size_t>(target,0x378)>0 && edf::Readable(list,8) ? edf::At<const void*>(list,0) : nullptr;
    if(!point || !edf::Readable(point,0x20)){log("MUSHROOM QA aim: target has no lock point");return;}
    const float dx=edf::At<float>(point,0x10)-edf::At<float>(out.player,edf::kPosition);
    const float dy=edf::At<float>(point,0x14)-edf::At<float>(out.player,edf::kPosition+4)-1.5f;
    const float dz=edf::At<float>(point,0x18)-edf::At<float>(out.player,edf::kPosition+8);
    if(!std::isfinite(dx+dy+dz) || dx*dx+dz*dz<0.00001f)return;
    // HumanBase's input target (npcai.cpp Look), same pitch/yaw convention as npc::AimDelta.
    // No trigger or damage event: the driver still fires the soldier's equipped weapon.
    const float pitch=-std::atan2(dy,std::hypot(dx,dz)),yaw=std::atan2(dx,dz);
    edf::Put<float>(out.player,0x1230,pitch);
    edf::Put<float>(out.player,0x1234,yaw);
    log("MUSHROOM QA aim owner=%p pitch=%.3f yaw=%.3f",target,pitch,yaw);
}
}

void MushroomSample(unsigned char* image,LogFn log,MushroomAction action) noexcept {
    const char* name=action==MushroomAction::aim ? "aim" : action==MushroomAction::protect ? "protect" : action==MushroomAction::kill ? "kill" :
                     action==MushroomAction::hit ? "hit" : "status";
    Snapshot out;
    if(!Capture(image,out)){log("MUSHROOM QA %s: scene unavailable; retry",name);return;}
    if(action==MushroomAction::aim){Aim(out,log);return;}
    if(action==MushroomAction::protect) {
        if(!IsPlayerZero(out.player,image)){log("MUSHROOM QA protect: live local soldier not found; retry");return;}
        // ApplyDamage clamps current HP to the actor's mission-local maximum.
        // Both fields belong to this spawned soldier; its loadout and save are separate.
        const float before=edf::At<float>(out.player,actor::kDurabilityAt);
        const float maximum=(std::max)(200000.0f,edf::At<float>(out.player,actor::kMaxDurabilityAt));
        edf::Put<float>(out.player,actor::kMaxDurabilityAt,maximum);
        edf::Put<float>(out.player,actor::kDurabilityAt,maximum);
        log("MUSHROOM QA protect player=%p before=%.2f hp=%.2f",out.player,before,edf::At<float>(out.player,actor::kDurabilityAt));
        return;
    }
    if(action!=MushroomAction::status && !edf::Matches(image,kSend,kSendSig,sizeof(kSendSig))) {
        log("MUSHROOM QA native damage signature differs");
        return;
    }
    __try {
        for(unsigned i=0;i<out.count;++i) {
            auto* obj=out.items[i];
            if(!IsMushroom(obj,image))continue;
            const float hp=edf::At<float>(obj,actor::kDurabilityAt),max=edf::At<float>(obj,actor::kMaxDurabilityAt);
            const auto* pos=reinterpret_cast<const float*>(obj+edf::kPosition);
            log("MUSHROOM QA %s owner=%p hp=%.2f/%.2f pos=%.2f,%.2f,%.2f",name,obj,hp,max,pos[0],pos[1],pos[2]);
            if(action==MushroomAction::status || !std::isfinite(hp) || hp<=0.0f)continue;
            const float damage=action==MushroomAction::kill ? hp*1000.0f : (std::min)(1.0f,hp*0.05f);
            if(!std::isfinite(damage))continue;
            Damage(image,obj,damage);
            log("MUSHROOM QA damage owner=%p before=%.2f after=%.2f dead=%d",obj,hp,edf::At<float>(obj,actor::kDurabilityAt),obj[edf::kDead]);
        }
        log("MUSHROOM QA %s targets=%u",name,out.count);
    } __except(EXCEPTION_EXECUTE_HANDLER){log("MUSHROOM QA %s native read or damage faulted",name);}
}
}
