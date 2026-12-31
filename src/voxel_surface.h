// Voxel buildings: the surface (docs/plan-2026-12-22-voxel-buildings.md §5). Two halves:
//  - the plan (pure, voxel_surface_plan.cpp, the worker): which faces of which chunk are drawn, which pieces of the model's
//    walls, how many quads each is. Exact, and from the cells alone: nothing is read back from the GPU;
//  - the buffers (voxel_surface.cpp, D3D11, render thread): compute shaders turn the plan's records into vertices, the ragged
//    edges and the bent steel with them.
// What is drawn of a damaged building:
//  - the shell: the stock model's own triangles with the stock vertex format, so the walls keep model, texture and material.
//    A triangle that nothing near is broken of is drawn whole from the stock's own vertex buffer. One that a hole touches is
//    drawn in pieces;
//  - the inside: the faces between a solid cell and an empty one that a hole lets one see into (SurfaceMemory), and
//    rubble's against the outside (a heap before the building has no model's wall to show it). Level faces are joined into
//    rectangles, those round a break are four quads each and move.
//
// One set of points for both. The outer cells' faces are laid onto the model: each takes the wall (a plane of the model's)
// it stands for, each lattice corner the place where its faces' walls meet (SkinCorner). So a wall that runs across the
// lattice at any angle, whose cells are a flight of steps, is covered by its faces' images without gap or overlap; the
// wall's triangles are cut along those images, and the broken faces end on the very same points. The ragged edge moves these
// points along the wall, for the wall and the broken face alike.
//
// No drawn point is further than kMostApart cells from a solid cell's box, nor a box face in a hole further than that from
// what is drawn (the acceptance's 0.35 m at 0.5 m cells). The second half holds where the model's wall runs within 0.5 cells
// of the outer cells' outer faces: a source that lets it run deeper is that much off already with no hole in it.
#pragma once
#include "voxel_core.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_set>
#include <vector>

struct ID3D11Buffer;
struct ID3D11Device;
struct ID3D11DeviceContext;

namespace crew::voxel {

constexpr float kMostApart=0.7f;                // cells

// ---- The plan (pure) ----
// A vertex layout the compute shaders write: a stock mesh's own (read from its input layout elements) or the fracture
// material's. Offsets in bytes, -1: the layout has none. Formats: the MDB codes docs/notes/mdb-format.md lists.
struct VertexLayout {
    std::int32_t stride=0;
    std::int32_t position=-1,normal=-1,tangent=-1,binormal=-1,uv=-1,colour=-1;
    std::uint8_t positionFormat=0,normalFormat=0,tangentFormat=0,binormalFormat=0,uvFormat=0,colourFormat=0;
    // The stock buildings' occlusion and dirt maps have coordinates of their own (TEXCOORD 1 and 2), cut like the first. Their
    // vertices are skinned to one bone: BLENDWEIGHT is copied from the stock vertex for the shell and 1,0,0,0 for the inside;
    // BLENDINDICES (0 for the inside) needs no entry here.
    std::int32_t uv1=-1,uv2=-1,weight=-1;
    std::uint8_t uv1Format=0,uv2Format=0,weightFormat=0;
};
// What the shaders cannot write (an unknown format, no position, a stride past 128 or not a multiple of 4): the building is
// not taken over (it stays the stock's, logged once a model).
bool Writable(const VertexLayout& layout) noexcept;
struct StockMesh;
// The box round a model's vertices, m, in the building's frame. False: there is none, or one cannot be read.
bool MeshBounds(const std::vector<StockMesh>& meshes,float low[3],float high[3]) noexcept;

// A stock mesh read back once (the first hit of a building of this model), as the game holds it.
struct StockMesh {
    std::uint32_t mesh=0;                       // its number in the model (the draw hook's order)
    VertexLayout layout{};
    std::vector<unsigned char> vertices;
    std::vector<std::uint32_t> indices;         // a triangle list (a strip is unrolled by the reader)
    float toBuilding[12]{};                     // its object's transform to the building's frame, row vectors: three rows of the
                                                // turn, then the translation: p' = p.x*[0..2] + p.y*[3..5] + p.z*[6..8] + [9..11]
};
// A piece of a stock triangle as it is drawn: four points (the last twice: a triangle), two triangles 0 1 2 and 0 2 3.
struct ShellPiece {
    std::uint32_t triangle[3]{};                // the stock vertices
    std::uint32_t face=0;                       // bits 0-11 the cell in its chunk (x, z, y), 12-14 the direction, 15: it moves;
                                                // 24-31 StockMesh::mesh
    float weights[8]{};                         // (a, b) of each point: its weights of the triangle's first two vertices
    std::uint32_t at[4]{};                      // when it moves: the point's place on the cell's face, u | v << 16, 1/65535
};
static_assert(sizeof(ShellPiece)==64,"the HLSL's structured stride");
// Where a corner of the outer cells lies on the model. An open-addressed table, its size a power of two.
struct SkinCorner {
    std::uint32_t corner=~0u;                   // x + (size.x+1) * (z + (size.z+1) * y); ~0u: a free slot
    std::uint32_t xy=0;                         // from the corner to the wall, 1/4096 cell, i16 each
    std::uint32_t zn=0;                         // z the same; high half: the wall's normal, octahedral, i8 each
    std::uint32_t second=0;                     // a second wall's normal (a building's edge), i8 each; bits 16-17: how many walls (3: it
                                                // may not move); 18: the mesh at `24-31` has half positions, round as it does
};
static_assert(sizeof(SkinCorner)==16,"the HLSL's structured stride");
struct ShellTriangle { double at[3][3]{};std::uint32_t corners[3]{}; };   // cells of the grid; the stock vertices
struct ShellFace { std::uint32_t cell=0,plane=0,first=0;std::uint16_t count=0;std::uint8_t dir=0; };  // its triangles: refs[first ..]
struct LoosePiece { ShellPiece piece;std::uint32_t triangle=0,support=0; };
// The model over the cells. The pieces are cut when the plan asks for them: near a hole four to a face, elsewhere as large
// as a chunk allows. What no outer face stands for (a railing, a sign, a sill, the wall under the ground) is cut by the cells
// once, never moves, and goes when `support`, the cell it hangs on, does.
struct Shell {
    std::vector<std::uint32_t> triangles;       // mesh << 24 | number: every stock triangle this shell draws; ascending
    std::vector<ShellTriangle> shape;           // as many
    std::vector<std::uint8_t> parted;           // as many: some of it is not this shell's (TakeShell): never drawn whole
    std::vector<ShellFace> faces;               // by chunk: [faceFirst[c], faceFirst[c+1])
    std::vector<std::uint32_t> faceFirst,refs;
    std::vector<LoosePiece> loose;              // by chunk
    std::vector<std::uint32_t> looseFirst;
    std::vector<std::uint32_t> spanFirst,span;  // the chunks triangle t has a part in: span[spanFirst[t] .. spanFirst[t+1])
    std::vector<SkinCorner> skin;
    float stray=0;                              // m: the farthest anything it draws is from the cells it is drawn for (a block's: TakeShell)
};
// What is drawn may be no farther than this from the cells it is of, m: checked of every block's shell when it is taken and by the graphics
// card of every vertex it moves (Surface::TakeStray). Past it something went wrong that anybody would see.
constexpr float kStrayMost=1.5f;
bool CutShell(const Grid& real,const std::vector<StockMesh>& meshes,Shell* out);
// A fallen body's share of `from` (the shell of `standing`, the grid it was taken out of; its own cells may be empty by now):
// what hangs on the body's cells. `body`: voxel_core.h Extract's result (the same cells, its origin whole cells away).
// A loose piece farther than kStrayMost from the cell it hangs on stays behind: in the air beside a block it belongs to nothing.
// False: nothing of it (a body from the inside: no shell).
bool TakeShell(const Shell& from,const Grid& standing,const Grid& body,Shell* out);

// A face of the inside, or a rectangle of level ones: what the shader makes quads of. A whole cell's is the cell's side; of a cell with a
// form (voxel_types.h Forms) it is a side of that form's own matter, given by its points: what is seen is what the collision is made of.
struct InsideFace {
    std::uint32_t what=0;                       // bits 0-3 x, 4-7 z, 8-11 y of its low cell in the chunk, 12-14 the direction,
                                                // 15: a break (its next cell is one), 16: it moves (four quads),
                                                // 17-20 cells along u less one, 21-24 along v, 25-26 its steel bars, 27: a form's,
                                                // one quad whether it moves or not
    std::uint32_t quad=0;                       // its first quad among the chunk's
    std::int16_t at[4][3]{};                    // a form's: 1/256 m from the chunk's corner, seen from where they go round to the left
};
static_assert(sizeof(InsideFace)==32,"the HLSL's structured stride");
struct ChunkDraw {
    ChunkId chunk=0;
    std::uint32_t insideFaces=0;                // quads: 4 vertices, 6 indices each
    std::uint32_t shellPieces=0;                // the same
    std::uint32_t firstFace=0,faces=0;          // SurfacePlan::faces
    std::uint32_t firstPiece=0;                 // SurfacePlan::pieces, ordered by mesh
};
// A chunk's cells with one apron cell each side, as the shaders read them: 18^3 bytes, x fastest, then z, then y; past the
// grid Void::outside.
constexpr std::int32_t kApron=kChunk+2;
constexpr std::size_t kFieldWords=(static_cast<std::size_t>(kApron)*kApron*kApron+3)/4;
struct SurfacePlan {
    std::uint32_t version=0;                    // the Grid's
    std::vector<ChunkDraw> chunks;              // the dirty ones; a chunk with nothing left has zeros
    std::vector<InsideFace> faces;
    std::vector<ShellPiece> pieces;
    std::vector<std::uint32_t> fields;          // kFieldWords a chunk
    std::vector<std::uint32_t> broken;          // numbers of Shell::triangles drawn in pieces from now on; new ones only
    std::uint32_t insideQuads=0;                // of the whole body, after this plan
};
// The air a form leaves in its cell, looked at in eight steps a side: up to seven airs that do not meet there.
struct FormAir {
    static constexpr int kSteps=8,kMost=7;
    std::uint8_t of[kSteps*kSteps*kSteps]{};    // x fastest, then z, then y: which air, or kMatter
    static constexpr std::uint8_t kMatter=0xff;
    std::uint64_t side[kMost][6]{};             // by direction: where it reaches that side of the cell
    int count=0;
};
// PlanSurface's own memory from one version of a body to the next: empty the first time, then as it was left.
struct SurfaceMemory {
    std::vector<std::uint8_t> seen;             // by cell: 0x80 an empty one whose faces are drawn; else the airs of its form that
                                                // are seen (FormAir), a bit each. Never taken back
    std::vector<std::uint8_t> open;             // the same: what lies open to the outside: the model shows what is there
    std::vector<std::uint8_t> bare;             // by whole cell, where any has some: its sides (a bit each) to such air that the
                                                // model has nothing at: the form left out what nobody saw from outside.
                                                // 0x40: a cell with a form, whose own sides are in:
    std::unordered_set<std::uint64_t> bareSides; // cell << 16 | which of its form's sides (Sides3)
    std::vector<std::int32_t> form;             // by cell: of a grid that names forms, which; -1 whole, -2 one with nothing in it
    std::vector<std::int32_t> airOf;            // by form: airs' number, or -1: not asked for yet
    std::vector<FormAir> airs;
    std::vector<std::uint8_t> broken;           // by the shell's triangle: drawn in pieces
    std::vector<std::uint32_t> quads;           // by chunk: its inside's
    std::uint32_t total=0;
    Grid shown;                                 // the cells as they are seen, where that is not as they are
};
// `faces`: Dirty::faces. What a hole lets one see: every empty cell a carved one (or rubble) reaches through empty cells side
// by side; no ray from outside meets a face of another, nor does one from where somebody who went in can stand. No ceiling on
// it: whatever could wait for lack of room is in somebody's sight, and it would be drawn a hit later anyway (what a building
// shot to pieces takes: the plan's §9). A corner's place depends on the eight cells round it, so
// chunks that only touch a changed one at an edge or a corner are planned too.
void PlanSurface(const Grid& grid,const Shell* shell,const std::vector<ChunkId>& faces,SurfaceMemory* memory,SurfacePlan* out);

// A chunk as the shaders read it: one of a list, a Build's chunks go in one Dispatch (one after another they would wait for
// each other, D3D11 orders the writes to a buffer).
struct alignas(16) ChunkConstants {
    std::int32_t chunk[3];std::uint32_t first;              // its first record (InsideFace or ShellPiece) in the list
    std::int32_t cell[3];std::uint32_t count;               // cell: 1/256 m; how many records
    std::int32_t origin[3];std::uint32_t vertex;            // 1/256 m; its first vertex in the buffer
    std::uint32_t fieldAt;                                  // first word of its cells in the fields
    std::uint32_t unused[3];
};
static_assert(sizeof(ChunkConstants)==64,"the HLSL's Chunk");

// ---- The buffers ----
constexpr std::uint32_t kInsideMesh=~0u;        // drawn with the fracture material (voxel_render.h)
struct DrawRange {
    std::uint32_t mesh=0;                       // StockMesh::mesh, or kInsideMesh
    std::uint32_t firstIndex=0,indexCount=0;
    std::int32_t baseVertex=0;
    std::uint32_t stride=0;
    ID3D11Buffer* vertices=nullptr;             // this body's, or the stock mesh's own (whole triangles)
    ID3D11Buffer* indices=nullptr;              // 32-bit
};
// One shown version, for as long as anybody holds it. Immutable. It keeps its buffers alive, and Surface writes no buffer that
// one of these names: so a draw recorded with it draws this version, whatever was built, flipped or destroyed since.
//  - Taken (Surface::Shown) and let go on any thread;
//  - hold it until the command lists that were recorded with it have been executed, not only recorded: the frame's DrawTable
//    does (voxel_render.h). A bare ID3D11Buffer* out of it is good for exactly as long.
class SurfaceDraws {
public:
    virtual ~SurfaceDraws()=default;
    std::uint32_t Version() const noexcept { return version_; }
    const std::vector<DrawRange>& Ranges() const noexcept { return ranges_; }    // by mesh; none of a mesh nothing is left of
protected:
    std::uint32_t version_=0;
    std::vector<DrawRange> ranges_;
};

// One version's work. The surface keeps what it points to until it is done with it: snapshots, never written again.
struct SurfaceJob {
    std::shared_ptr<const Grid> shape;
    std::shared_ptr<const Shell> shell;         // null: a body without a wall
    std::shared_ptr<const std::vector<StockMesh>> meshes;   // read once, by the first job
    VertexLayout inside{};
    std::shared_ptr<const SurfacePlan> plan;
};

struct SurfaceStats {
    std::uint32_t chunks=0,triangles=0;std::uint64_t bytes=0;   // the last version's
    float gpuMs=-1.0f;                          // the last timed step's
    float stray=0;                              // m: the farthest a vertex of any version came from its cells, as far as is known
    float stepMs=0;                             // the longest step's processor time of the last version
    std::uint32_t steps=0;                      // it took
};

// One body's surface. Its vertices lie in pages of a megabyte (the last of a mesh's a quarter), many chunks to one; a page is
// written by the job that made it and never again. A version shares with the one before every page nothing changed in, so a
// hit costs the pages it touches, not the building. Threads and order:
//  - InitDevice, Start, Step, Build, Retire: the render thread, with the immediate context, inside an isolated context state
//    (as gpufx's Renderer): Step leaves no binding of its own, and restores none;
//  - Start gives it the next version's job; Step works on it until it says done; then Flip shows it. One job at a time: Start
//    returns false while another is under way. Versions are given in order, none left out, a failed one not again: what it
//    held is made up by the next. Several may be built before a Flip, which shows the newest;
//  - Flip, Shown, the versions, Stats: any thread, at any time, during a Step too;
//  - ~Surface: any thread. Its buffers and those a snapshot was the last to name go to a list; Retire(frame) releases them on
//    the render thread, kRetireFrames frames after. Call it once a frame, with the frame's number, wherever in it; calling it
//    twice for one frame, or skipping frames, does no harm. A number lower than the last starts the count anew.
// A failure (a buffer refused, a removed device) leaves what is shown as it was. The collision goes on: what is there stays.
constexpr int kRetireFrames=4;
enum class SurfaceStep : std::uint8_t { idle, going, done, failed };
class Surface {
public:
    Surface() noexcept;
    ~Surface();
    Surface(const Surface&)=delete;
    Surface& operator=(const Surface&)=delete;
    // The device's shaders (compiled with the plugin, cs_5_0: a millisecond). False: Failure() says why.
    static bool InitDevice(ID3D11Device* device) noexcept;
    static const char* Failure() noexcept;
    static void Retire(std::uint64_t frame) noexcept;
    // The farthest a vertex came from its cells in any surface, m, if that is past kStrayMost and was not told yet; else 0. Any thread.
    static float TakeStray() noexcept;

    // The first job is the whole building. False: one under way, or not a plan of this body's.
    bool Start(SurfaceJob job) noexcept;
    // Works for about `budgetMs` (the processor's time here and the graphics card's this gives rise to, the latter reckoned
    // from what earlier steps took), at least one unit: a page made or copied into, or one chunk. Nothing half done is ever shown.
    SurfaceStep Step(ID3D11DeviceContext* context,float budgetMs) noexcept;
    // The graphics card's time of the last timed step taken in, when it is done with it (Stats().gpuMs): never waited for, so whoever wants
    // it asks again the frames after, as the last step's is known only then. True: none is outstanding.
    bool Clocked(ID3D11DeviceContext* context) noexcept;
    bool Build(ID3D11DeviceContext* context,SurfaceJob job) noexcept;     // Start and every Step at once
    bool Busy() const noexcept;                      // a job under way
    std::uint32_t BuiltVersion() const noexcept;     // the newest built, shown or not (0: none)
    std::uint32_t FailedVersion() const noexcept;    // of the newest job that was refused or failed (0: none)
    void Flip() noexcept;                            // the newest built is shown (nothing built: nothing)
    std::uint32_t ShownVersion() const noexcept;
    std::shared_ptr<const SurfaceDraws> Shown() const noexcept;           // null: nothing shown yet
    SurfaceStats Stats() const noexcept;
private:
    struct State;
    bool Begin(SurfaceJob&& job) noexcept;
    std::unique_ptr<State> state_;
};

}  // namespace crew::voxel
