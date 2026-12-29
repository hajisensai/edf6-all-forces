// R1 of the unlimited frame rate (docs/re/unlimited-fps-re.md §4.3.2, "R1"): the hit reaction re-posed a soldier's body
// inside the tick, while the render thread may be drawing it.
//
// The race (H, assembly). System::Update records the frame's draw commands (0x1198FA4 -> 0x11978D0) before its tick loop,
// and the render ring streams them to the render thread as they are recorded (0x51D60 publishes every 0x100 entries), so
// the render thread draws them while the ticks run; it reads a skin's draw pose [inst+0x30] only then (0x11009CB). A
// soldier hit in a tick (a sender's update or message handler calls the target's slot 10 then slot 9 at once, message
// 0x10000000 -> 0x547C30 -> 0x5485F9 -> HumanBase vslot_18 0x5717D0) runs 0x6BA950(h+0x860, [h+0x1420], h+0x60) at
// 0x571E40: the animation set (0x116DFB0 / 0x1165A90 on model+0x330), the root record (0x1100B90), the bounds
// (0x11005E0), then 0x1100F10 copies every bone record's world (rec+0xB0) over inst+0x30 bone by bone. A draw reading
// that body meanwhile skins some bones from the new pose and some from the old: one torn frame.
//
// The fix. The call at 0x571E40 goes to Reposition: 0x6BA950 up to its tail (the same four calls, the same arguments;
// its bytes are checked whole at install), without the copy; the body is kept. After the frame's end fence (the render
// thread has drawn everything recorded; the next recording and the next frame's object deletion have not run) Flush
// makes the copy the tick skipped, so the next recording starts from what the game would have had. A soldier's own
// recording slot 3 (0x59A780 -> 0x6C06A0) copies again anyway when [model+0x31C] bit 0 is set; the fence's copy keeps the
// pose right for anything between (and for a body without the bit). Nothing in the tick reads inst+0x30 (the reads are
// the render thread's), so the simulation sees the same state; nothing is sent (the pose is not networked).
#include "frame_rate_tick_pose.h"
#include "edf_layout.h"
#include "objref.h"
#include "plugin_log.h"
#include "memory.h"
#include <cstdint>

namespace crew {
namespace {
// HumanBase vslot_18 0x5717D0: lea rcx,[rbx+860h]; lea r8,[rbx+60h]; mov edx,[rbx+1420h]; call 0x6BA950
constexpr unsigned kHitPoseCall=0x571E40,kHitPose=0x6BA950;
// FarEventObject / EventHelicopter: the embedded model is at a different offset.
constexpr unsigned kEventArgs=0x5C5125,kEventPoseCall=0x5C51B6;
const unsigned char kEventArgsSig[]={0x48,0x8D,0x8B,0xC0,0x05,0x00,0x00,0x8B,0xD7,0x0F,0x10,0x83,0x90,0x00,0x00,0x00,
                                     0x4C,0x8D,0x44,0x24,0x30};
const unsigned char kEventPoseCallSig[]={0x0F,0x29,0x4C,0x24,0x50,0xE8,0x95,0x57,0x0F,0x00};
const unsigned char kHitPoseCallSig[]={0x48,0x8D,0x8B,0x60,0x08,0x00,0x00,0x4C,0x8D,0x43,0x60,0x8B,0x93,0x20,0x14,0x00,0x00,
                                       0xE8,0x0B,0x8B,0x14,0x00};
// 0x6BA950 whole (to its jmp 0x1100F10): Reposition does the same up to the jump.
const unsigned char kHitPoseSig[]={
    0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xEC,0x20,0x48,0x83,0xB9,
    0x40,0x03,0x00,0x00,0x00,0x49,0x8B,0xF0,0x8B,0xEA,0x48,0x8B,0xF9,0x74,0x22,0xF3,0x0F,0x10,0x0D,0x16,0xC0,0x57,0x01,
    0x48,0x81,0xC1,0x30,0x03,0x00,0x00,0xE8,0x26,0x36,0xAB,0x00,0x8B,0xD5,0x48,0x8D,0x8F,0x30,0x03,0x00,0x00,0xE8,0xF8,
    0xB0,0xAA,0x00,0x48,0x8B,0xD6,0x48,0x8D,0x8F,0xA0,0x00,0x00,0x00,0xE8,0xE9,0x61,0xA4,0x00,0x48,0x8D,0x8F,0xA0,0x00,
    0x00,0x00,0xE8,0x2D,0x5C,0xA4,0x00,0x48,0x8D,0x8F,0xA0,0x00,0x00,0x00,0x48,0x8B,0x5C,0x24,0x30,0x48,0x8B,0x6C,0x24,
    0x38,0x48,0x8B,0x74,0x24,0x40,0x48,0x83,0xC4,0x20,0x5F,0xE9,0x3D,0x65,0xA4,0x00};
// What 0x6BA950 calls: the animation's blend (its float at kBlendValue, 0x6BA976's rip operand), the animation, the root
// record, the bounds, the pose copy.
constexpr unsigned kAnimBlend=0x116DFB0,kAnimSet=0x1165A90,kRootRecord=0x1100B90,kBounds=0x11005E0,kPoseCopy=0x1100F10,
                   kBlendValue=0x1C36994;
constexpr std::size_t kAnim=0x330,kAnimPtr=0x340,kInst=0xA0,kBody=0x860,kEventModel=0x5C0;
constexpr int kMostBodies=64;   // bodies hit in one frame's ticks (each once)

using BlendFn=void(*)(void*,float);
using SetFn=void(*)(void*,int);
using RecordFn=void(*)(void*,const void*);
using InstFn=void(*)(void*);

struct Body { unsigned char* model; WeakRef owner; };
Body bodies[kMostBodies];
int bodyCount=0;
bool hitOn=false,eventOn=false;
unsigned deferred=0,copied=0,gone=0,eventDeferred=0;

void Copy(unsigned char* model) noexcept { reinterpret_cast<InstFn>(image+kPoseCopy)(model+kInst); }

// Both callers apply the same pose. Hold the enclosing scene object's identity until the fence.
template<std::size_t ModelOffset>
void Reposition(unsigned char* model,int animation,const void* matrix) {
    if(At<const void*>(model,kAnimPtr)) {
        reinterpret_cast<BlendFn>(image+kAnimBlend)(model+kAnim,*reinterpret_cast<const float*>(image+kBlendValue));
        reinterpret_cast<SetFn>(image+kAnimSet)(model+kAnim,animation);
    }
    reinterpret_cast<RecordFn>(image+kRootRecord)(model+kInst,matrix);
    reinterpret_cast<InstFn>(image+kBounds)(model+kInst);
    const ObjRef owner=ObjRef::Of(model-ModelOffset);
    for(int i=0;i<bodyCount;++i)
        if(bodies[i].model==model && bodies[i].owner.Ref().ctrl==owner.ctrl)return;
    if(!owner.ctrl || bodyCount>=kMostBodies) {
        Copy(model);   // unowned during construction or no room: the game's own order
        return;
    }
    bodies[bodyCount].model=model;
    bodies[bodyCount++].owner=owner;
    ++deferred;
    if constexpr(ModelOffset==kEventModel)++eventDeferred;
}
}  // namespace

namespace tickpose {
bool Install() noexcept {
    if(hitOn && eventOn)return true;
    if(!Matches(kHitPose,kHitPoseSig,sizeof(kHitPoseSig))) {
        Log("FRAMERATE pose function 0x%X differs: R1 left as the game has it",kHitPose);
        return false;
    }
    bool changed=false;
    if(!hitOn && Matches(kHitPoseCall-(sizeof(kHitPoseCallSig)-5),kHitPoseCallSig,sizeof(kHitPoseCallSig)))
        hitOn=RedirectCall(image+kHitPoseCall,image+kHitPose,reinterpret_cast<void*>(&Reposition<kBody>),changed);
    if(!eventOn && Matches(kEventArgs,kEventArgsSig,sizeof(kEventArgsSig)) &&
       Matches(kEventPoseCall-(sizeof(kEventPoseCallSig)-5),kEventPoseCallSig,sizeof(kEventPoseCallSig)))
        eventOn=RedirectCall(image+kEventPoseCall,image+kHitPose,reinterpret_cast<void*>(&Reposition<kEventModel>),changed);
    if(!hitOn || !eventOn)Log("FRAMERATE R1 pose sites installed: soldier=%d event object=%d",hitOn,eventOn);
    return hitOn && eventOn;
}

void Flush() noexcept {
    for(int i=0;i<bodyCount;++i) {
        __try {
            if(objref::ExistsHeld(bodies[i].owner.Ref())) {
                Copy(bodies[i].model);
                ++copied;
            }
            else ++gone;
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            ++gone;
        }
        bodies[i].owner.Reset();
    }
    bodyCount=0;
}

void TakeCounts(unsigned& deferredOut,unsigned& copiedOut,unsigned& goneOut,unsigned& eventOut) noexcept {
    deferredOut=deferred;copiedOut=copied;goneOut=gone;eventOut=eventDeferred;
    deferred=copied=gone=eventDeferred=0;
}
}  // namespace tickpose
}  // namespace crew
