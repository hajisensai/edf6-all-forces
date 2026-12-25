// What the game itself puts into the scene's two Havok worlds once they are built, read back from the worlds
// (docs/re/bigworld-re.md §5): no Windows, no game (tests/world_fit_test.cpp).
//
// The scene's reset 0x1193400 builds both worlds (0x11AD340) and then calls its listeners; the application's 0x704F20 is one of
// them, and only it, once a reset, puts in
//   - the group filter, in both (0x106260: world +0x4D8 = *(*(image+0x20B2970)+8)). None there: every ray, query and contact
//     takes everything, no layer table and no group;
//   - the debris impacts' event, in the first (0x11C580: 0xDAB920(world, 0x1B, 0xFFFFFF), the callback 0x1351C0);
//   - three contact modifiers, in the first (0xDD3E00 on *(world+0x4B0): 0x20000 and 0x10000 the back faces', 0x40000 the masses').
// A world made anew behind its back has none of them: what the mission's first frame says (BIGWORLD world filter=.. events=..
// modifiers=.. layers=..) and the tests judge.
#pragma once
#include <cstddef>
#include <cstdint>

namespace crew::worldfit {
constexpr std::size_t kWorldFilter=0x4D8,kWorldModifiers=0x4B0,kWorldEvents=0x980;
constexpr std::size_t kFilterWrapper=0x20B2970,kWrapperFilter=8,kFilterRows=0x24;   // the filter's layer table: 32 rows
constexpr int kLayers=32,kModifiers=3;
constexpr std::uint16_t kDebrisEvent=0x1B;
constexpr std::size_t kDebrisCallback=0x1351C0;
// The events' dispatcher: entries of 0x10 bytes at *(+0x40) {next u16, event u16, the signal +8}, the ones of any body from the
// u16 +0x60; a signal's slots a list (the low two bits of a link are flags): {vtable, next, owner, function}. havok_props.cpp widens
// the links to u32: the first is at +0x64 then, an entry's next at +4, and the u16 ones are never written. Which of the two a
// dispatcher is comes from the code that reads it, 0xE76126 (havok_props_logic.h kSites; all of them are rewritten or none).
constexpr std::size_t kEventEntries=0x40,kEntrySize=0x10,kEntrySignal=8,kSlotNext=8,kSlotCall=0x18,kEventCode=0xE76126;
struct Links { unsigned char code[4]; std::size_t any,next,bytes; std::uint32_t none; };
constexpr Links kLinks[]={{{0x0F,0xB7,0x41,0x60},0x60,0,2,0xFFFFu},{{0x8B,0x41,0x64,0x90},0x64,4,4,0xFFFFFFFFu}};
// The modifiers: a table of 0x108 bytes a callback kind {flags u32, count u32, then 0x10 each: flag u32, object +8}.
constexpr std::size_t kModifierTable=0x108,kModifierRows=8,kModifierRow=0x10;
constexpr int kModifierKinds=18,kModifierMost=16,kMostLinks=4096;
struct Modifier { std::uint32_t flag; std::size_t vtable; };
constexpr Modifier kStock[kModifiers]={{0x20000u,0x17E8938},{0x10000u,0x17E89E8},{0x40000u,0x17E8C18}};

struct Fit {
    int filter=0;      // 1: both worlds have the game's group filter
    int layers=0;      // its layer table's rows as EDF.dll's constructor makes them, of 32
    int events=0;      // 1: the debris impacts' event is asked for; -1: the dispatcher's code is neither one read here
    int modifiers=0;   // the stock modifiers there, of 3
    constexpr bool Whole() const noexcept { return filter==1 && layers==kLayers && events==1 && modifiers==kModifiers; }
};

namespace detail {
template<class T,class Read>
T Get(Read& read,std::uintptr_t at) noexcept {   // 0 where it cannot be read
    T v{};
    return at && read(at,&v,sizeof v) ? v : T{};
}
}  // namespace detail

// `read(address, out, bytes)`: false when it cannot be; `rows`: the constructor's layer table (edf41_hitlayer.h kEdf6Table).
template<class Read>
Fit FitOf(std::uintptr_t image,const std::uintptr_t (&worlds)[2],const std::uint32_t (&rows)[kLayers],Read read) noexcept {
    using detail::Get;
    Fit f;
    if(!image || !worlds[0] || !worlds[1])return f;
    const auto wrapper=Get<std::uintptr_t>(read,image+kFilterWrapper);
    const auto filter=wrapper ? Get<std::uintptr_t>(read,wrapper+kWrapperFilter) : 0;
    f.filter=filter && Get<std::uintptr_t>(read,worlds[0]+kWorldFilter)==filter && Get<std::uintptr_t>(read,worlds[1]+kWorldFilter)==filter ? 1 : 0;
    if(f.filter)
        for(int k=0;k<kLayers;++k) {
            std::uint32_t row=0;
            f.layers+=read(filter+kFilterRows+4*static_cast<std::size_t>(k),&row,sizeof row) && row==rows[k] ? 1 : 0;
        }
    if(const auto events=Get<std::uintptr_t>(read,worlds[0]+kWorldEvents)) {
        const auto entries=Get<std::uintptr_t>(read,events+kEventEntries);
        const auto code=Get<std::uint32_t>(read,image+kEventCode);
        const Links* links=nullptr;
        for(const Links& l:kLinks) {
            std::uint32_t is=0;
            for(int k=3;k>=0;--k)is=is<<8 | l.code[k];
            if(is==code)links=&l;
        }
        if(!links)f.events=-1;
        const auto link=[&](std::uintptr_t from) {   // the entry linked to from there
            std::uint32_t v=0;
            return read(from,&v,links->bytes) ? v : links->none;   // little-endian: a u16 in the low half
        };
        std::uint32_t at=links && entries ? link(events+links->any) : 0;
        for(int i=0;links && entries && at!=links->none && i<kMostLinks && !f.events;++i) {
            const auto entry=entries+std::size_t{at}*kEntrySize;
            if(Get<std::uint16_t>(read,entry+2)==kDebrisEvent) {
                auto slot=Get<std::uintptr_t>(read,entry+kEntrySignal)&~std::uintptr_t{3};
                for(int k=0;slot && k<kMostLinks && !f.events;++k) {
                    f.events=Get<std::uintptr_t>(read,slot+kSlotCall)==image+kDebrisCallback ? 1 : 0;
                    slot=Get<std::uintptr_t>(read,slot+kSlotNext)&~std::uintptr_t{3};
                }
            }
            at=link(entry+links->next);
        }
    }
    if(const auto modifiers=Get<std::uintptr_t>(read,worlds[0]+kWorldModifiers))
        for(const Modifier& m:kStock) {
            bool there=false;
            for(int kind=0;kind<kModifierKinds && !there;++kind) {
                const auto table=modifiers+static_cast<std::size_t>(kind)*kModifierTable;
                const auto count=Get<std::uint32_t>(read,table+4);
                for(std::uint32_t i=0;i<count && i<static_cast<std::uint32_t>(kModifierMost) && !there;++i) {
                    const auto row=table+kModifierRows+std::size_t{i}*kModifierRow;
                    if(Get<std::uint32_t>(read,row)!=m.flag)continue;
                    const auto object=Get<std::uintptr_t>(read,row+8);
                    there=object && Get<std::uintptr_t>(read,object)==image+m.vtable;
                }
            }
            f.modifiers+=there ? 1 : 0;
        }
    return f;
}
}  // namespace crew::worldfit
