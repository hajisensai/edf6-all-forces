// The game thread's side of the snapshot reader. A recording can have
// changed without a step (a deletion, a new LOD or a weapon attachment).
// Build a fresh address table for *every* epoch, even at the same tick.
#include "picture_poses.h"
#include "picture_poses_logic.h"
#include "snapshot_capture.h"
#include "snapshot_feed.h"
#include "frame_rate_view.h"
#include "scene_object.h"
#include "config.h"
#include "layout.h"
#include "render_record.h"
#include "plugin_log.h"

namespace crew::picture {
namespace {
using Bytes=const unsigned char*;
namespace feed=snapshot::feed;
constexpr std::size_t kTick=0xCE0;
constexpr std::size_t kArms=0x1950,kArmCount=0x1960,kWeaponModel=0xF30,kModelInstance=0xA0;

struct Window {
    poses::Table table;
    std::vector<snapshot::RecordedPose> heard;
    std::vector<poses::Observation> input;
    std::vector<PoseTarget> targets;
    edf::HashIndex<const void*> bodies,rig,byOutput,byInstance;
    std::uint32_t epoch=0;
    bool recording=false;

    // Never dereference an identity carried across a step until the
    // recording confirms its exact owner and live control block.
    bool Listed(Bytes actor,const void* control) const noexcept {
        const auto at=bodies.Find(actor);
        return at>=0 && control && heard[static_cast<std::size_t>(at)].control==control;
    }
    void Arm(Bytes weapon) {
        if(!weapon)return;
        rig.Set(weapon,1);
        // A weapon can have its own owner, or its model can be
        // reported in the rider's recording.
        const auto address=reinterpret_cast<std::uintptr_t>(weapon);
        constexpr auto instance=kWeaponModel+kModelInstance;
        if(address<=UINTPTR_MAX-instance)rig.Set(reinterpret_cast<const void*>(address+instance),1);
    }
    void Soldier(Bytes soldier,const void* control) {
        if(!Listed(soldier,control))return;
        rig.Set(soldier,1);
        const auto* weapons=At<Bytes const*>(soldier,kArms);
        const auto count=At<std::int32_t>(soldier,kArmCount);
        if(weapons && count>0 && count<=16 && Readable(weapons,std::size_t(count)*sizeof(Bytes)))
            for(int i=0;i<count;++i)Arm(weapons[i]);
    }
    void FindRig(const PosePlayer& actor) {
        rig.Clear();bodies.Clear();
        if(!actor.human || !actor.leader)return;
        for(std::size_t i=0;i<heard.size();++i)
            if(heard[i].owner)bodies.Set(heard[i].owner,static_cast<int>(i));
        Soldier(actor.human,actor.humanCtrl);
        const auto vehicle=actor.vehicle;
        if(!Listed(vehicle,actor.vehicleCtrl))return;
        rig.Set(vehicle,1);
        const auto seatCount=At<std::uint64_t>(vehicle,kSeatCount);
        const auto seats=At<Bytes>(vehicle,kSeats);
        if(seats && seatCount<=edf::kMaxSeats && Readable(seats,seatCount*kSeatStride)) {
            for(std::uint64_t i=0;i<seatCount;++i) {
                const auto seat=seats+i*kSeatStride;
                const auto rider=At<Bytes>(seat,kSeatRider);
                if(rider!=actor.human)Soldier(rider,At<Bytes>(seat,kSeatRiderCtrl));
            }
        }
        const auto holders=At<Bytes>(vehicle,kHolders);
        const auto count=At<std::uint64_t>(vehicle,kHolderCount);
        if(holders && count<=64 && Readable(holders,count*kHolderStride)) {
            for(std::uint64_t i=0;i<count;++i) {
                const auto holder=holders+i*kHolderStride;
                const auto weapon=At<Bytes>(holder,kHolderWeapon);
                if(Listed(weapon,At<Bytes>(holder,kHolderCtrl)))Arm(weapon);
            }
        }
    }
    void Bind() {
        table.Discard();byOutput.Clear();byInstance.Clear();epoch=0;
        feed::Close();
        if(!recording || !Now().poses)return;
        recording=false;
        const auto* const system=snapshot::CaptureSystem();
        if(!system || !feed::Open(system,At<std::uint32_t>(system,kTick),FrameRateAlpha()))return;
        const auto& view=feed::View();
        const auto n=view.cur->Rows(snapshot::Section::Roots);
        if(!n)return;
        heard.resize(n);
        if(!snapshot::RecordedPoses(*view.cur,heard.data(),n))return;
        const auto actor=PoseSubject();
        FindRig(actor);
        input.resize(n);targets.resize(n);
        for(std::uint32_t i=0;i<n;++i) {
            const auto& h=heard[i];
            auto role=poses::Rig::Independent;
            if(h.owner && (rig.Find(h.owner)>=0 || rig.Find(h.instance)>=0))
                role=h.instance==actor.leader ? poses::Rig::Leader : poses::Rig::Follower;
            input[i]={h.id,h.part,h.count,h.instance,h.instance,h.output,role};
        }
        const auto current=Epoch();
        if(!table.Bind(view,current,input.data(),input.size()))return;
        for(std::uint32_t i=0;i<n;++i)if(auto* pose=table.TargetOf(current,i)) {
            const auto& h=heard[i];
            targets[i]={h.id,static_cast<std::uint16_t>(h.part),0,h.count,pose};
            byOutput.Set(pose,static_cast<int>(i));byInstance.Set(h.instance,static_cast<int>(i));
        }
        epoch=current;
    }
    void Discard() noexcept {
        table.Discard();
        heard.clear();input.clear();targets.clear();
        byOutput.Clear();byInstance.Clear();bodies.Clear();rig.Clear();
        epoch=0;recording=false;
        feed::Close();
    }
} window;

struct Totals {
    std::uint64_t bound=0,rows=0,rewritten=0,blended=0,asCur=0,wrong=0,faults=0;
    ULONGLONG start=0;
    void Add(const poses::Counts& c) noexcept {
        bound+=c.bound;rows+=c.rows;rewritten+=c.rewritten;blended+=c.blended;
        asCur+=c.bound-c.blended;wrong+=c.wrong;faults+=c.faults;
        const auto now=GetTickCount64();
        if(!start)start=now;
        if(now-start<5000)return;
        Log("PICTURE check poses bound=%llu of %llu rewritten=%llu blended=%llu asCur=%llu wrong=%llu faults=%llu",
            bound,rows,rewritten,blended,asCur,wrong,faults);
        *this={};start=now;
    }
} totals;

void BindCaught() noexcept {
    try { window.Bind(); }
    catch(const std::bad_alloc&) {window.Discard();Refuse("pose storage");}
}
bool installed=false;
}

bool InstallPoses() noexcept {
    if(installed)return true;
    if(Cfg().snapshotProbe || !snapshot::Listen(false) || !feed::Install())return false;
    if(!AtWindow(&BindPoses))return false;
    renderrecord::Set(renderrecord::Slot::kSnapshot,&BeginPoses);
    installed=true;
    return true;
}
void BeginPoses() noexcept {
    window.recording=false;
    if(!feed::Select(PosesLatched(),Cfg().snapshotProbe!=0))return;
    snapshot::BeginRecord();
    window.recording=true;
}
void BindPoses(bool) noexcept {
    __try { BindCaught(); }
    __except(EXCEPTION_EXECUTE_HANDLER) {window.Discard();Refuse("pose binding");}
}
void DrawPoses(float alpha) noexcept {
    if(!window.epoch || !Now().poses)return;
    __try { window.table.Draw(Epoch(),alpha); }
    __except(EXCEPTION_EXECUTE_HANDLER) {Refuse("pose write");}
}
bool OwnsPoses() noexcept {return window.epoch || bool(feed::View());}
void RestorePoses() noexcept {
    if(window.epoch) {
        const bool check=Cfg().debug!=0;
        __try { window.table.Restore(Epoch(),check); }
        __except(EXCEPTION_EXECUTE_HANDLER) {Refuse("pose restore");}
        if(check)totals.Add(window.table.Stats());
    }
    window.Discard();
}
void ResetPoses() noexcept {
    window.Discard();feed::Reset();totals={};
}
const PoseTarget* TargetOf(const void* pose) noexcept {
    if(!pose || !window.epoch || window.epoch!=Epoch())return nullptr;
    const auto i=window.byOutput.Find(pose);
    return i>=0 ? &window.targets[static_cast<std::size_t>(i)] : nullptr;
}
bool RecordedBone(const void* inst,std::uint32_t bone,float* matrix) noexcept {
    if(!inst || !window.epoch || window.epoch!=Epoch())return false;
    const auto i=window.byInstance.Find(inst);
    return i>=0 && window.table.CopyRecorded(window.epoch,static_cast<std::uint32_t>(i),bone,matrix);
}
}  // namespace crew::picture
