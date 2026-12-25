// EDF4.1's maps with 4.1's matte leaves (src/edf41_leaf.h says which shader and why; docs/notes/edf41-leaf-shade.md).
//
// The programs belong to the MapMgr, made anew for every mission (0x1146C2 in its constructor): *(MapMgr+0x38) is the map's draw
// utility, +0xA0 the device wrapper the game made the programs with, +0xA8 their owner, whose +8 is the context the shaders are made in
// and whose +0x28 is the first program. The game loads a program with 0x15D6C0(program, table record, context+0x580, device):
// it makes the shaders under the record's name, or takes the ones already made under it, and gives back what the program held before.
// So when a mission asks for a 4.1 map, the leaf program is loaded again with the same call from a record of another name:
// the stock shaders stay as they are under theirs, and the next mission starts with the stock program by itself.
#include "edf41.h"
#include "edf41_leaf.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include "edf/patch.h"

namespace crew {
namespace {
constexpr std::size_t kMapMgr=0x20B2990,kUtilityAt=0x38,kDeviceAt=0xA0,kProgramsAt=0xA8,kContextAt=8,kShadersAt=0x580,kLeafAt=0x28;
constexpr std::size_t kTable=0x178BAA0,kLoad=0x15D6C0,kLoadLoop=0x15D580;
// 0x15D580: mov r8,[r15+8]; add r8,580h; mov rcx,[rsi+8]; add rcx,28h; add rcx,rbx; mov r9,r13; mov rdx,rbp; call 0x15D6C0
const unsigned char kLoadLoopSig[]={0x4D,0x8B,0x47,0x08,0x49,0x81,0xC0,0x80,0x05,0x00,0x00,0x48,0x8B,0x4E,0x08,0x48,0x83,0xC1,0x28,
                                    0x48,0x03,0xCB,0x4D,0x8B,0xCD,0x48,0x8B,0xD5,0xE8,0x1F,0x01,0x00,0x00};
struct Record { const wchar_t* name;const void* elements;std::uint64_t count;const void* sgo; };
static_assert(sizeof(Record)==0x20);
using LoadFn=void(__fastcall*)(void* program,const Record* record,void* shaders,void* device);

alignas(16) unsigned char matteSgo[edf41leaf::kLeafSgoSize];
Record matte{};               // sgo null: not built
const void* matteOn=nullptr;  // the draw utility whose leaves were made matte

const Record& Stock() noexcept { return *reinterpret_cast<const Record*>(image+kTable); }
bool Build() noexcept {
    if(matte.sgo)return true;
    if(!edf::Matches(image,kLoadLoop,kLoadLoopSig,sizeof kLoadLoopSig) || Stock().sgo!=image+edf41leaf::kLeafSgo ||
       !edf41leaf::BuildMatte(image,matteSgo))return false;
    matte=Stock();
    matte.name=L":XGL_DUTIL:g_map_effect_particle_lighting_edf41";
    matte.sgo=matteSgo;
    return true;
}
}  // namespace

void Edf41LeafMapLoading(const wchar_t* name) noexcept {
    const bool want=edf41leaf::Is41Map(name);
    auto* mgr=At<unsigned char*>(image,kMapMgr);
    auto* utility=mgr ? At<unsigned char*>(mgr,kUtilityAt) : nullptr;
    if(!want && (!utility || matteOn!=utility))return;   // a stock map in a mission that never had a 4.1 one: nothing touched
    if(!Build()){Log("EDF41LEAF map %ls: unexpected EDF.dll code, leaves stay as EDF6's",name);return;}
    auto* programs=utility ? At<unsigned char*>(utility,kProgramsAt) : nullptr;
    auto* context=programs ? At<unsigned char*>(programs,kContextAt) : nullptr;
    void* device=utility ? At<void*>(utility,kDeviceAt) : nullptr;
    if(!context || !device){Log("EDF41LEAF map %ls: no map draw utility, leaves stay as EDF6's",name);return;}
    reinterpret_cast<LoadFn>(image+kLoad)(programs+kLeafAt,want ? &matte : &Stock(),context+kShadersAt,device);
    matteOn=want ? utility : nullptr;
    Log("EDF41LEAF map %ls: leaves %s",name,want ? "matte (EDF4.1's)" : "EDF6's again");
}
}  // namespace crew
