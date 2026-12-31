// The step's snapshot: what the picture needs of a finished simulation step, as plain values. The simulation thread
// writes one a step, the picture thread reads the last ones; neither ever waits for the other.
//
//  - Sections (Section): arrays of rows, each with one writing module. A section holds values and resource handles,
//    never a pointer to a game object, a stock model or a material. Workers may fill disjoint rows of a reserved one.
//  - Five slots. The reader keeps at most two, the newest stays readable, so the writer always has a free one: it takes
//    the oldest nobody reads. When it finds none (more readers than the contract has), the step is dropped and counted.
//  - A slot's state is one 64-bit word, its publication number and its readers. A reader enters by a compare-exchange
//    on the word it chose by, so it never holds a slot that has been taken back meanwhile. No lock anywhere.
//  - Rows are kept in blocks a slot refers to; ReusePrevious refers to the last snapshot's block again. Only the writer
//    counts, takes and gives back blocks.
//  - Clear (a scene's end, a pause): nothing published before it can be read any more, and the next snapshot is marked
//    cutAll. A view already held stays whole until its reader lets it go.
//
// Interpolation (FrameView): the picture shows present - delay, between the two snapshots around that moment. Rows pair
// by ObjId and part (RowIndex); kNew, kCut or no partner: the row is drawn as it is.
#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <vector>
#include "edf/hash_index.h"

namespace crew::snapshot {
enum class Section : std::uint8_t { Cameras,Roots,Poses,Materials,Effects,Bullets,Environment,Ui,Radar,PluginDraw,Count };
constexpr int kSections=static_cast<int>(Section::Count);
constexpr int kSlots=5;

struct ObjId {
    std::uint32_t slot=0,generation=0;   // generation 0: none. The same address used again has another generation
    bool operator==(const ObjId& o) const noexcept { return slot==o.slot && generation==o.generation; }
    bool operator!=(const ObjId& o) const noexcept { return !(*this==o); }
    explicit operator bool() const noexcept { return generation!=0; }
};

struct SnapshotHeader {
    std::uint64_t tick=0;          // the step's number (System+0xCE0)
    std::int64_t qpc=0;            // the moment the step stands for (StepClock)
    double origin[3]={};           // the world's origin when the rows were written: moved ones differ here, not in the rows
    std::uint32_t cutAll=0;        // nothing is interpolated into this one
    std::uint64_t resourceSeq=0;   // the simulation's resource commands to run before drawing it
};

enum RootFlags : std::uint32_t { kNew=1,kCut=2,kHidden=4,kFirstPerson=8 };
// One model of one object. Poses holds poseCount rows from poseOffset.
struct RootRow {
    ObjId id;
    std::uint32_t flags;
    std::uint16_t part,parts;      // an object's models: 0..parts-1, in consecutive rows
    float rot[4];                  // x y z w
    float pos[3];
    float scale;
    std::uint32_t poseOffset,poseCount,materialRow,meshRow;
    float centre[3],radius;        // the bones' bounding sphere (world), the mesh's reach not included
};
static_assert(sizeof(RootRow)==80);
// A bone's world matrix, the game's rows (right, up, forward, position) without their constant fourth column. World
// space, bit for bit what the stock recording draws: relative to the root it could not be checked against it.
struct BoneRow { float m[12]; };
struct CameraRow { float world[16]; float fov; std::uint32_t view; float zNear,zFar; };
struct EnvironmentRow { float shaderTime; std::uint32_t paused; };

class SnapshotBuffer;

class Snapshot {
public:
    const SnapshotHeader& Header() const noexcept { return header_; }
    std::uint32_t Rows(Section s) const noexcept { return rows_[static_cast<int>(s)].count; }
    // The section's rows; null when it was not written, or was written as another type's.
    template<class T> const T* Data(Section s) const noexcept {
        const auto& r=rows_[static_cast<int>(s)];
        return r.bytes==sizeof(T) ? reinterpret_cast<const T*>(r.block->data) : nullptr;
    }
private:
    friend class SnapshotBuffer;
    struct Block { std::uint8_t* data; std::size_t size; int refs; };
    struct Rows_ { Block* block=nullptr; std::uint32_t count=0,bytes=0; };
    SnapshotHeader header_{};
    Rows_ rows_[kSections]{};
};

struct FrameView {
    const Snapshot* prev=nullptr;
    const Snapshot* cur=nullptr;
    float alpha=1.f;               // 0 at prev, 1 at cur
    std::uint32_t gap=0;           // ticks from prev to cur
    bool starved=false;            // the moment asked for is past the newest snapshot: it is shown as it is
    explicit operator bool() const noexcept { return cur!=nullptr; }
};

struct BufferCounts { std::uint64_t published=0,dropped=0,failed=0,cleared=0; };

class SnapshotBuffer {
public:
    SnapshotBuffer()=default;
    ~SnapshotBuffer();
    SnapshotBuffer(const SnapshotBuffer&)=delete;
    SnapshotBuffer& operator=(const SnapshotBuffer&)=delete;

    // The simulation thread. Begin: a slot to write (false: none free, this step is dropped). Then every section once
    // at most, then Publish or Abandon.
    bool Begin() noexcept;
    // Room for `rows` rows, uninitialised, 64-aligned; null when memory is short (Publish then drops the step). Filled
    // before Publish, not touched after.
    void* Reserve(Section s,std::uint32_t rows,std::uint32_t rowBytes) noexcept;
    // The rows of the last published snapshot, shared. Empty after a Clear.
    void ReusePrevious(Section s) noexcept;
    bool Publish(const SnapshotHeader& header) noexcept;
    void Abandon() noexcept;
    void Clear() noexcept;
    BufferCounts Counts() const noexcept { return counts_; }

    // The picture thread (one). The view stays whole until the next Acquire or Release.
    FrameView Acquire(std::int64_t moment) noexcept;
    // The recording window needs this exact step. A miss must not borrow
    // a previous frame's poses. The same one-reader lease as Acquire.
    FrameView AcquireLast(std::uint64_t tick,float alpha) noexcept;
    void Release() noexcept;
private:
    // state: publication number << 8 | readers. 0: free or being written.
    struct Slot {
        std::atomic<std::uint64_t> state{0};
        std::atomic<std::int64_t> qpc{0};
        std::atomic<bool> cut{false};
        Snapshot data;
    };
    static constexpr std::uint64_t kReader=1,kReaders=0xFF;
    static constexpr int kNumber=8;
    void DropRows(Slot& s) noexcept;
    Snapshot::Block* TakeBlock(int section,std::size_t size) noexcept;
    bool Pin(int slot,std::uint64_t number) noexcept;

    Slot slots_[kSlots];
    std::atomic<std::uint64_t> floor_{0};   // publications up to this one are cleared
    // Writer's.
    std::uint64_t number_=0;
    int writing_=-1,last_=-1;
    bool failed_=false,cut_=true;
    std::vector<Snapshot::Block*> free_[kSections];
    BufferCounts counts_;
    // Reader's.
    int held_[2]={-1,-1};
};

// The writing end as the arch's modules see it: Reserve and ReusePrevious between Begin and Publish.
class SnapshotWriter {
public:
    explicit SnapshotWriter(SnapshotBuffer& b) noexcept : buffer_(b) {}
    void* Reserve(Section s,std::uint32_t rows,std::uint32_t rowBytes) noexcept { return buffer_.Reserve(s,rows,rowBytes); }
    template<class T> T* Reserve(Section s,std::uint32_t rows) noexcept { return static_cast<T*>(buffer_.Reserve(s,rows,sizeof(T))); }
    void ReusePrevious(Section s) noexcept { buffer_.ReusePrevious(s); }
private:
    SnapshotBuffer& buffer_;
};

// The process's snapshots, and the picture's delay behind the present moment (StepClock::Period and a margin).
SnapshotBuffer& Main() noexcept;
void SetDelay(std::int64_t qpc) noexcept;
FrameView AcquireFrameView(std::int64_t presentQpc) noexcept;

// The previous snapshot's row of each object: built once a frame, asked for each row of the current one.
class RowIndex {
public:
    void Build(const Snapshot* prev);
    // The row of the same object and part, or null.
    const RootRow* Find(const RootRow& row) const noexcept {
        if(row.id.slot>=first_.size() || first_[row.id.slot]==0)return nullptr;
        const std::uint32_t at=first_[row.id.slot]-1+row.part;
        if(at>=count_ || rows_[at].id!=row.id || rows_[at].part!=row.part)return nullptr;
        return rows_+at;
    }
private:
    const RootRow* rows_=nullptr;
    std::uint32_t count_=0;
    std::vector<std::uint32_t> first_;   // by slot: the object's first row + 1
};

// Object -> ObjId. An object is its address and its control block; the caller holds a weak count on the block of every
// entry (hold / drop), so the block's address cannot be used again while the entry stands. Simulation thread.
class ObjectIds {
public:
    using Hold=void(*)(void* control) noexcept;
    ObjectIds(Hold hold,Hold drop) noexcept : hold_(hold),drop_(drop) {}
    ~ObjectIds() { Clear(); }
    // The object's number, a new one the first time (`fresh`). Marks it seen in this pass.
    ObjId Take(const void* object,void* control,bool& fresh);
    // Ends a pass: the ones not seen since the last Sweep are let go, their slots are used again under new generations.
    void Sweep() noexcept;
    void Clear() noexcept;
    std::size_t Size() const noexcept { return index_.Size(); }
    std::size_t Slots() const noexcept { return entries_.size(); }
private:
    struct Entry { const void* object=nullptr; void* control=nullptr; std::uint32_t generation=0; std::uint32_t pass=0; };
    void Let(std::uint32_t slot) noexcept;
    std::vector<Entry> entries_;
    std::vector<std::uint32_t> free_;
    edf::HashIndex<const void*> index_;
    std::uint32_t pass_=1;
    Hold hold_,drop_;
};

// The moments steps stand for. They run in bursts (two or three in a slow frame) and late; a smoothed clock gives the
// interpolation even spacing. It follows the real rate (a slow simulation) and starts again after a stall.
class StepClock {
public:
    explicit StepClock(double nominal=0) noexcept : nominal_(nominal),period_(nominal) {}
    std::int64_t Step(std::int64_t now,bool& restarted) noexcept;
    void Reset() noexcept { started_=false; }
    double Period() const noexcept { return period_; }
private:
    double nominal_,period_,at_=0,came_=0;
    bool started_=false;
};
}  // namespace crew::snapshot
