// The step's end read into the snapshot: every scene object's animated models, bone for bone, and the cameras.
// Simulation thread, between two steps; the workers read, nothing of the game is written (but the weak count each
// numbered object's control block is held by: ObjectIds). snapshot_capture.cpp says where the models are found.
#pragma once
#include "snapshot.h"

namespace crew::snapshot {
struct Captured {
    unsigned objects=0,models=0,bones=0,fresh=0,cut=0;
    unsigned odd=0;                    // bones whose fourth column is not 0,0,0,1: BoneRow cannot hold it
    std::int64_t read=0,numbered=0,copied=0;   // QPC at the end of each part
};
// The recording's own list of models (native_bone_update.cpp SyncPose) heard: it teaches where a class keeps its models
// and is what Compare checks against. False: the recording's loop is not ours, nothing to hear.
bool Listen(bool on) noexcept;
// One step into Main(). False: nothing published (a fault, no memory, no slot).
bool Capture(std::int64_t moment,Captured& out) noexcept;
// Scene over, stage over: the numbers and their weak counts let go, the snapshots cleared.
void Forget() noexcept;

struct Compared {
    bool ran=false;                    // the recording drew the captured step: compared
    bool moved=false;                  // the world's origin moved in between: not comparable
    unsigned models=0,bones=0;         // compared
    unsigned wrong=0;                  // bones that differ
    unsigned boarding=0;               // models the plugin's boarding pose was laid over in the recording: not compared
    unsigned missing=0;                // models recorded and not captured, their place known before
    unsigned learnt=0;                 // not captured because this recording was the first to show where they are
    unsigned extra=0;                  // captured and not recorded (deleted since, or not drawn)
};
// Transient, only on the owner's thread between the end of the copy
// loop and the end fence. These addresses never enter SnapshotBuffer.
struct RecordedPose {
    const unsigned char *owner=nullptr,*control=nullptr,*instance=nullptr;
    float* output=nullptr;
    ObjId id{};
    std::uint32_t part=0,count=0;
};
// The capture's identity and the model's actual recording must agree.
// Nonparticipants leave an empty row. False invalidates the whole table.
const unsigned char* CaptureSystem() noexcept; // real simulation owner, never a shadow System
bool RecordedPoses(const Snapshot& captured,RecordedPose* rows,std::size_t n) noexcept;
void BeginRecord() noexcept;           // before the recording: its list starts empty
// At the recording's first projection: its poses against the snapshot. Uses Main()'s reader: the picture thread parked.
void Compare(Compared& out) noexcept;
void LogFindings(const char* stage) noexcept;   // the classes that differed or were missed, then forgotten
}  // namespace crew::snapshot
