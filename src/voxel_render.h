// Voxel buildings: the surface in the game's own passes (docs/plan-2026-12-22-voxel-buildings.md §5.4). Implementation:
// voxel_render.cpp.
//
// The map renderer draws every placement of a model at once: 0x175BF0(jobs' scratch, group, pass, ctx, ...) walks the
// group's units (+0x10, next at unit +0x10), each unit's slot 1 (0x1701D0) writes its pose (two float4 a bone), and
// 0x10FF620 draws each mesh with DrawIndexedInstanced, once per pass: the colour pass, the occluder depth, the shadow maps.
// So a taken-over building is drawn where the stock draws it, with the stock's shaders, constants, targets and states:
//  1. unit slot 1 chained: for a unit of a taken-over building the stock call runs, its pose is noted, and the pose
//     written goes 100 km down (the stock instance draws nothing; the group's list is not touched);
//  2. the calls 0x175039 / 0x175F44 -> 0x175BF0 chained: after the stock's, each noted unit's bodies are drawn again
//     through 0x175BF0 with a list of one unit of ours; inside it,
//  3. the call 0x175E60 -> 0x10FF620 redirected: under such a scope each mesh's prepare / pass / flush runs as the
//     stock's, with the body's vertex and index buffer in place of the mesh's (put back after: the context's cache of what
//     is bound stays right), and the inside is drawn with the fracture model's material.
// So depth, shadows, fog, post, the outline and the thermal view come by themselves, and no shared model is changed.
//
// Threads: GroupRenderer's jobs run on several render workers at once, each with its own context (0x174F90 takes the
// worker's index): Draw state here is read-only for them (a table published once a frame, immutable) and the scope is
// thread-local. Surface::Start and Step run before them, on the immediate context (gpufx's world-begin seam: RunBuilds),
// spread over as many frames as a version takes; a body's Flip is seen by all passes of a frame or none (the table holds the
// bodies' SurfaceDraws, not Surfaces).
#pragma once
#include "voxel_collision.h"
#include "voxel_surface.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace crew::voxel {

// One body as the frame's draws see it.
struct DrawBody {
    BuildingKey building=0;
    BodyId body=kStanding;
    std::shared_ptr<const SurfaceDraws> draws;  // Surface::Shown() when the table was made; keeps its buffers
    // Where the body is, in the building's own frame: a grid point p is drawn at rotation * p + offset there (identity: where
    // the stock put it). Out of world poses (voxel_collision.h Pose): rotation = conj(Q)*q, offset = conj(Q)*(p - P), Q and P the
    // building's placement. The placement itself is read from the draw: the room's origin may move without a new table.
    float rotation[4]{0,0,0,1};
    float offset[3]{};
};
// One taken-over building: the render object whose units are replaced (its placement's, not its model's).
struct DrawBuilding {
    BuildingKey building=0;
    const void* renderObject=nullptr;           // the placement's (Preload +0xC0)
    std::vector<DrawBody> bodies;
    Pose at{};                                  // where the building stands when the table is given (StockModelOf)
    std::shared_ptr<const StockParts> parts;    // StockModelOf's
};
using DrawTable=std::vector<DrawBuilding>;

// At load: the sites checked byte for byte, all redirected or none (false: no building is ever taken over).
bool InstallRender() noexcept;
// The voxel renderer owns the one stock mesh entry. Its optional observer
// wraps only the ordinary path, never custom fracture geometry. Registration
// occurs during module setup, before InstallRender or any render worker.
using InstanceDraw=void(__fastcall*)(unsigned char*,unsigned char*,std::uint32_t,std::uint32_t,std::uint8_t,void*);
using DrainInstances=void(*)() noexcept;
bool RegisterInstanceDraw(InstanceDraw draw,DrainInstances drain) noexcept;
bool InstanceDrawReady() noexcept;
enum class UnitWriter { foreign,original,fractured };
UnitWriter InspectUnitWriter(const void* table,const void* writer,const unsigned char* unit) noexcept;
bool RenderReady() noexcept;
// Another number: the game draws on another device, and every Surface made till then takes no more jobs and is drawn no more. Any thread.
std::uint32_t RenderDevice() noexcept;
// Game thread, once a frame: what the frame that is being recorded draws from now on. The old table lives on until the
// draws that hold it are over. A building is the stock's, whole, while its standing body has no draws or its model is not
// read. Before a placement is taken away its building goes out of the table, one published table earlier at the least.
// False: one of it waits for the map's own lists, which another thread is adding to: to be given again in the next tick. One that was
// drawn by us stays so meanwhile, by what it was; a second of that is said in the log.
bool PublishDraws(std::shared_ptr<const DrawTable> table) noexcept;

// The stock model of a placement read back (vertices, indices, layouts, the objects' transforms): asked on the game thread,
// copied on the render thread (CopyResource, then a Map that does not wait), given back when it is here, two to four frames
// later. Kept by model for the mission: the second building of a model costs nothing. Never stands for a lock: `waiting` instead.
// `stands`: the building's placement now, by whoever placed it. The game keeps none that can be read: the render object's own (+0x98)
// points at the maker's stack (docs/voxel-render-re.md). `parts`: null, all of it; else its own parts alone, and those alone are left out
// of the picture while ours is drawn: the others stay the stock's.
Readback StockModelOf(const void* renderObject,const Pose& stands,const std::shared_ptr<const StockParts>& parts,std::shared_ptr<const std::vector<StockMesh>>* out) noexcept;
// The fracture material's model (Mods/MAP/VOXEL_FRACTURE, tools/make_voxel_fracture.py), by its member's whole name: the index has
// it so, and the cache lookup (0x18DD30) compares it so.
inline constexpr wchar_t kFractureModel[]=L"voxel_fracture.mdb";
// Its layout, once its pack is open. False: not there; no building is taken over.
bool FractureLayout(VertexLayout* out) noexcept;

// Render thread, before the frame's passes (gpufx's WorldBegin seam): Surface::Retire with the frame's number, then the work
// queued by QueueBuild in its order, `budgetMs` a frame (Surface::Step: processor and reckoned GPU time together). A big
// first hit is spread over the frames it needs; a body is flipped when its version is done, so nobody sees part of one.
struct BuildJob {
    std::shared_ptr<Surface> surface;
    SurfaceJob job;                             // its shape: a snapshot, never the grid the game thread goes on with
};
void QueueBuild(BuildJob&& job) noexcept;       // the worker
// What was drawn since the last call, of the frames that had a building of ours in them: the self-check's (voxel_selfcheck.h). Game thread.
struct DrawSum { std::uint32_t frames=0,hidden=0,redrawn=0,ranges=0,unserved=0,crowded=0,faults=0,waiting=0; };       // waiting: the last frame's
DrawSum DrawnSince() noexcept;
double DrawCpuMs() noexcept;                    // the processor's time our draws, builds and seam took since the last call, all threads together. Any thread
double DrawWallMs() noexcept;                   // the same by the clock: what they waited for, a lock or the driver, is in it
std::uint64_t RenderFrame() noexcept;           // the frame the VOXEL DRAW rows count: what is published now is drawn from the next on. Any thread
void RunBuilds(ID3D11DeviceContext* immediate,float budgetMs) noexcept;
// The placement's cull box grown to hold its fallen bodies (0x11B30C0, as terrain_destruct.cpp GrowCullBox): without it a
// body that slid out of the building's own box would vanish with it. A box on the world's axes, local m, the current origin;
// it only grows. Game thread.
void GrowCull(const void* renderObject,const float low[3],const float high[3]) noexcept;
void ResetRender() noexcept;                    // the mission's end, after the draws are waited out

}  // namespace crew::voxel
