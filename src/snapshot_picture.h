// One picture frame made from the step's snapshots alone (snapshot.h): pairs the rows of the two steps, culls the roots
// against the camera and three shadow volumes, blends the visible ones' bones and makes sorted, instanced draw packets
// in ordinary memory. No D3D call, no game object read or written. The body of the 160 Hz thread (snapshot_probe.cpp);
// tests/snapshot_picture_test.cpp runs it offline.
//
// Not in the snapshot yet, so stood in for: the static scenery (`scenery` boxes placed round the camera, the culling
// and packets of one such frame) and each model's draw count (kDrawsPerModel). Particles, bullets, the HUD and the
// screen effects are absent: the measured time is a lower bound by those.
#pragma once
#include "snapshot.h"
#include <vector>

namespace crew::snapshot {
struct DrawPacket {
    std::uint32_t key;        // view << 30 | mesh << 16 | depth
    std::uint32_t source;     // scenery: kScenery | box; a model: its root's row
    std::uint32_t pose;       // the first of its bones in Bones()
};
constexpr std::uint32_t kScenery=1u<<31;
struct DrawGroup { std::uint32_t view,mesh,first,count; };   // packets drawn as one instanced draw
struct Instance { float world[12]; std::uint32_t pose,source,pad[2]; };
static_assert(sizeof(Instance)==64);

struct PictureTimes { std::int64_t acquired=0,culled=0,blended=0,packed=0; };   // QPC at the end of each part
struct PictureCounts { std::uint32_t roots=0,visible=0,blended=0,bones=0,packets=0,groups=0; };

class Picture {
public:
    explicit Picture(std::uint32_t scenery=0) : sceneryCount_(scenery) {}
    // False: a worker's piece faulted, the frame is incomplete.
    bool Make(const FrameView& view);
    const PictureCounts& Counts() const noexcept { return counts_; }
    const PictureTimes& Times() const noexcept { return times_; }
    const std::vector<BoneRow>& Bones() const noexcept { return bones_; }
    const std::vector<DrawPacket>& Packets() const noexcept { return packets_; }
    const std::vector<DrawGroup>& Groups() const noexcept { return groups_; }
    const std::vector<Instance>& Instances() const noexcept { return instances_; }
    static constexpr int kViews=4,kDrawsPerModel=2;
private:
    struct Visible { std::uint32_t row,bones,views; const RootRow* old; float distance; };
    struct Volume { float eye[3],right[3],up[3],ahead[3],sideX,sideZ,topY,topZ,reach; };
    struct Box { float centre[3],radius; std::uint32_t mesh; };
    void SetViews(const FrameView& view);
    std::uint32_t Views(const float* centre,float radius,float& distance) const noexcept;
    void PlaceScenery(const float* eye);
    void Sort();
    static void CullRoots(void* self,std::uint32_t begin,std::uint32_t end) noexcept;
    static void CullScenery(void* self,std::uint32_t begin,std::uint32_t end) noexcept;
    static void Blend(void* self,std::uint32_t begin,std::uint32_t end) noexcept;
    static void Write(void* self,std::uint32_t begin,std::uint32_t end) noexcept;

    const std::uint32_t sceneryCount_;
    const RootRow* rows_=nullptr;
    const BoneRow *cur_=nullptr,*prev_=nullptr;
    std::uint32_t curBones_=0,prevBones_=0;
    float alpha_=1.f,shift_[3]{};          // from prev's origin to cur's
    RowIndex index_;
    Volume camera_{};
    bool haveCamera_=false;
    std::vector<Box> scenery_;
    double sceneryOrigin_[3]{};          // origin of the cached boxes, even if a frame was skipped
    std::vector<std::uint8_t> rowViews_,boxViews_;
    std::vector<float> rowDistance_,boxDistance_;
    std::vector<Visible> visible_;
    std::vector<BoneRow> bones_;
    std::vector<DrawPacket> packets_,sorting_;
    std::vector<DrawGroup> groups_;
    std::vector<Instance> instances_;
    PictureCounts counts_{};
    PictureTimes times_{};
};
}  // namespace crew::snapshot
