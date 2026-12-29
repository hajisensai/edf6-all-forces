// A stock building's own bodies as its Preload has them, and the look a body of ours takes over from them (voxel_havok.cpp's; apart from
// it so that it can be asked of memory laid out as the game's: tests/voxel_stock_look_test.cpp). Every offset is out of the code that
// writes or walks it (docs/voxel-havok-re.md, the table). Nothing is taken on trust: what does not hold is said, with what was there.
#pragma once
#include "collision_group_logic.h"
#include "edf_layout.h"
#include "memory.h"
#include "voxel_collision.h"
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace crew::voxel::stock {
using Byte=unsigned char;

constexpr std::size_t kStructureTable=0x176B818,kObjectPreload=0x190,kObjectSpan=0x198;
constexpr std::size_t kPartTable=0x310,kPartCount=0x320,kPartStride=0x120,kPartFirst=0x98,kPartRest=0xA8,kNodeWrapper=0x90,kPreloadSpan=0x328;
constexpr std::size_t kMostParts=8192;
constexpr std::size_t kWrapperBody=0xF0,kWrapperContext=0x100,kContextWorld=0x58;
constexpr std::size_t kWorldBodies=0x38,kWorldCount=0x40,kBodyStride=0xB0,kBodyId=0x50,kBodyFlags=0x54,kBodyMaterial=0x8A,kBodyFilter=0x8C;

inline std::string Text(const char* format,...) {
    char line[256];
    va_list a;
    va_start(a,format);
    vsnprintf(line,sizeof line,format,a);
    va_end(a);
    return line;
}
inline long long Rva(const void* p) noexcept { return static_cast<const Byte*>(p)-image; }

// The live body of this very id (its high byte tells it from a later one in the same place); null: there is none.
inline const Byte* BodyOf(const Byte* world,std::uint32_t id) noexcept {
    const std::uint32_t index=id&0xFFFFFFu;
    if(world==nullptr || index>=At<std::uint32_t>(world,kWorldCount))return nullptr;
    const Byte* const b=At<const Byte*>(world,kWorldBodies)+std::size_t{index}*kBodyStride;
    return (At<std::uint32_t>(b,kBodyFlags)&3u)!=0 && At<std::uint32_t>(b,kBodyId)==id ? b : nullptr;
}
// A wrapper of a body of this world that is there: empty. Else what it is.
inline std::string NoBody(const Byte* wrapper,const Byte* world) {
    if(!Readable(wrapper,0x108))return Text("wrapper=%p unreadable",static_cast<const void*>(wrapper));
    const std::uint32_t id=At<std::uint32_t>(wrapper,kWrapperBody);
    const Byte* const context=At<const Byte*>(wrapper,kWrapperContext);
    if(!Readable(context,0x60))return Text("wrapper=%p id=%#x context=%p unreadable",static_cast<const void*>(wrapper),id,static_cast<const void*>(context));
    const Byte* const its=At<const Byte*>(context,kContextWorld);
    if(its!=world)return Text("wrapper=%p id=%#x world=%p not %p",static_cast<const void*>(wrapper),id,static_cast<const void*>(its),static_cast<const void*>(world));
    return BodyOf(world,id)!=nullptr ? std::string{} : Text("wrapper=%p id=%#x of no live body",static_cast<const void*>(wrapper),id);
}
inline bool IsStructure(const void* owner) noexcept { return owner!=nullptr && Readable(owner,kObjectSpan) && At<const Byte*>(owner,0)==image+kStructureTable; }

// ---- Which of a building's parts are the grid's (voxel_origin.h StockParts) ----
// A record of the Preload's table is a part's by its descriptor, one of the mapo entry's list (map_spawn.h PartEntry: a record's place in
// the table is not the part's). The root's has none: what it holds is what was not made to break off, the grid's all of it.
constexpr std::size_t kPreloadEntry=0x18,kPreloadRoot=0x300,kPartDescriptor=0x110,kPartItem=0x118;
constexpr std::int32_t kMostEntryParts=4096;
inline const Byte* EntryParts(const Byte* preload,std::int32_t* count) noexcept {        // each an offset from its own place; null: not to be read
    const Byte* const entry=At<const Byte*>(preload,kPreloadEntry);
    if(!Readable(entry,12))return nullptr;
    const std::int32_t list=At<std::int32_t>(entry,4);
    *count=At<std::int32_t>(entry,8);
    return list!=0 && *count>0 && *count<=kMostEntryParts && Readable(entry+list,static_cast<std::size_t>(*count)*4) ? entry+list : nullptr;
}
inline const Byte* DescriptorOf(const Byte* parts,std::uint32_t part) noexcept { const Byte* const at=parts+4*std::size_t{part};return at+At<std::int32_t>(at,0); }
class Mine {
public:
    // `parts` null: every record. False: the entry cannot be read, or has no such part.
    bool Read(const Byte* preload,const StockParts* parts) {
        all_=parts==nullptr;
        root_=At<const Byte*>(preload,kPreloadRoot);
        if(all_)return true;
        std::int32_t count=0;
        const Byte* const list=EntryParts(preload,&count);
        if(list==nullptr)return false;
        for(const std::uint32_t p:parts->own) {
            if(p>=static_cast<std::uint32_t>(count))return false;
            own_.push_back(DescriptorOf(list,p));
        }
        std::sort(own_.begin(),own_.end());
        return true;
    }
    bool operator()(const Byte* record) const noexcept {
        const Byte* const is=At<const Byte*>(record,kPartDescriptor);
        return all_ || record==root_ || is==nullptr || std::binary_search(own_.begin(),own_.end(),is);
    }
private:
    bool all_=true;
    const Byte* root_=nullptr;
    std::vector<const Byte*> own_;
};
// The entry's other list, of the signs that stick out of its walls (+0x18: {where, from here, how many}; 0x156E40 makes records of both
// alike). Each has a body of its own whatever the modes are. Null: it has none.
inline const Byte* EntrySigns(const Byte* preload,std::int32_t* count) noexcept {
    const Byte* const entry=At<const Byte*>(preload,kPreloadEntry);
    if(!Readable(entry,0x1C))return nullptr;
    const std::int32_t other=At<std::int32_t>(entry,0x18);
    if(other==0 || !Readable(entry+other,8))return nullptr;
    const std::int32_t list=At<std::int32_t>(entry+other,0);
    *count=At<std::int32_t>(entry+other,4);
    return list!=0 && *count>0 && *count<=kMostEntryParts && Readable(entry+other+list,static_cast<std::size_t>(*count)*4) ? entry+other+list : nullptr;
}
// The descriptors of all of it by the numbers voxel_stock.h Rest has: the parts in their order, the signs after them.
inline std::vector<const Byte*> Numbered(const Byte* preload) {
    std::vector<const Byte*> out;
    std::int32_t count=0;
    if(const Byte* const list=EntryParts(preload,&count))for(std::int32_t k=0;k<count;++k)out.push_back(DescriptorOf(list,static_cast<std::uint32_t>(k)));
    if(out.empty())return out;
    if(const Byte* const list=EntrySigns(preload,&count))for(std::int32_t k=0;k<count;++k)out.push_back(DescriptorOf(list,static_cast<std::uint32_t>(k)));
    return out;
}
// The record a part has; null: none, it cannot come off by itself.
inline Byte* RecordOf(const Byte* preload,std::uint32_t part) {
    const std::vector<const Byte*> all=Numbered(preload);
    if(part>=all.size())return nullptr;
    const Byte* const is=all[part];
    const std::size_t n=At<std::size_t>(preload,kPartCount);
    Byte* const records=At<Byte*>(preload,kPartTable);
    if(n>kMostParts || !Readable(records,n*kPartStride))return nullptr;
    for(std::size_t i=0;i<n;++i)if(At<const Byte*>(records+i*kPartStride,kPartDescriptor)==is)return records+i*kPartStride;
    return nullptr;
}
// And back: the part a record is of; -1: the root's, or none of the entry's.
inline int PartOf(const Byte* preload,const Byte* record) {
    const std::vector<const Byte*> all=Numbered(preload);
    const Byte* const is=At<const Byte*>(record,kPartDescriptor);
    const auto at=is==nullptr ? all.end() : std::find(all.begin(),all.end(),is);
    return at==all.end() ? -1 : static_cast<int>(at-all.begin());
}
// Whether a record's body is in the world. The game's own word (0x17E7A0) looks at the place in the list alone (the id's low 24 bits): of
// one let go of it says yes again as soon as another body has got its place, and a release would then be of that other.
template<class F> bool Stands(const Byte* record,F&& in) {
    if(!in(record))return false;
    const Byte* const wrapper=At<const Byte*>(record,kPartFirst);
    if(!Readable(wrapper,0x108))return false;
    const Byte* const context=At<const Byte*>(wrapper,kWrapperContext);
    return Readable(context,0x60) && BodyOf(At<const Byte*>(context,kContextWorld),At<std::uint32_t>(wrapper,kWrapperBody))!=nullptr;
}
template<class F> std::vector<Byte*> Standing(const Byte* preload,F&& in) {
    std::vector<Byte*> out;
    const std::size_t n=At<std::size_t>(preload,kPartCount);
    Byte* const records=At<Byte*>(preload,kPartTable);
    if(n<=kMostParts && Readable(records,n*kPartStride))for(std::size_t i=0;i<n;++i)if(Stands(records+i*kPartStride,in))out.push_back(records+i*kPartStride);
    return out;
}
// Which of the Preload's three draw groups (voxel_render.cpp kPreloadRenders) a record's item is in: 0x1594E0.
inline int GroupOf(const Byte* record) noexcept {
    const Byte* const is=At<const Byte*>(record,kPartDescriptor);
    return is==nullptr || !Readable(is,1) ? 0 : *is==1 ? 2 : *is==3 ? 1 : 0;
}
// The items of a building that stay the stock's to draw, ascending. False: its parts cannot be told apart.
struct Item { int group=0;std::uint32_t item=0;bool operator<(const Item& o) const noexcept { return group!=o.group ? group<o.group : item<o.item; } };
inline bool OthersItems(const Byte* preload,const StockParts* parts,std::vector<Item>* out) {
    out->clear();
    if(parts==nullptr || parts->rest.empty())return true;
    Mine mine;
    if(!Readable(preload,kPreloadSpan) || !mine.Read(preload,parts))return false;
    const std::size_t n=At<std::size_t>(preload,kPartCount);
    const Byte* const records=At<const Byte*>(preload,kPartTable);
    if(n==0 || n>kMostParts || !Readable(records,n*kPartStride))return false;
    for(std::size_t i=0;i<n;++i) {
        const Byte* const r=records+i*kPartStride;
        const std::int32_t item=At<std::int32_t>(r,kPartItem);
        if(!mine(r) && item>=0)out->push_back({GroupOf(r),static_cast<std::uint32_t>(item)});
    }
    std::sort(out->begin(),out->end());
    return true;
}

// The wrappers of all its bodies that are there, of the grid's parts (`mine`; null: of all). False, and why: its parts cannot be gone through. `odd`: those left out.
inline bool Bodies(const void* owner,const StockParts* mine,const Byte* world,std::vector<Byte*>* out,std::string* why,std::string* odd=nullptr) {
    const auto no=[&](std::string s) { if(why)*why=std::move(s);return false; };
    if(world==nullptr)return no("there is no physics world");
    if(!IsStructure(owner))
        return no(Text("object=%p is no Structure: table=%#llx",owner,owner!=nullptr && Readable(owner,8) ? Rva(At<const Byte*>(owner,0)) : 0ll));
    const Byte* const preload=At<const Byte*>(owner,kObjectPreload);
    if(!Readable(preload,kPreloadSpan))return no(Text("its Preload %p cannot be read",static_cast<const void*>(preload)));
    const std::size_t count=At<std::size_t>(preload,kPartCount);
    const Byte* const parts=At<const Byte*>(preload,kPartTable);
    if(count==0 || count>kMostParts || !Readable(parts,count*kPartStride))
        return no(Text("its Preload (table=%#llx) has parts=%p count=%zu",Rva(At<const Byte*>(preload,0)),static_cast<const void*>(parts),count));
    Mine ours;
    if(!ours.Read(preload,mine))return no("which of its parts are the grid's cannot be told: its mapo entry is not as the voxels were made of");
    const auto add=[&](Byte* wrapper) {
        if(wrapper==nullptr)return;                      // 0x17C9F0 leaves it so in a part without a body
        const std::string fault=NoBody(wrapper,world);
        if(!fault.empty()){if(odd)*odd+=" "+fault;}
        else if(std::find(out->begin(),out->end(),wrapper)==out->end())out->push_back(wrapper);
    };
    for(std::size_t i=0;i<count;++i) {
        const Byte* const part=parts+i*kPartStride;
        if(!ours(part))continue;
        add(At<Byte*>(part,kPartFirst));
        const Byte* const head=At<const Byte*>(part,kPartRest);
        if(!Readable(head,16))return no(Text("part %zu: its list %p cannot be read",i,static_cast<const void*>(head)));
        unsigned n=0;
        for(const Byte* node=At<const Byte*>(head,0);node!=head;node=At<const Byte*>(node,0)) {
            if(++n>4096 || !Readable(node,kNodeWrapper+8))return no(Text("part %zu: its list breaks off at %p after %u",i,static_cast<const void*>(node),n));
            add(At<Byte*>(node,kNodeWrapper));
        }
    }
    return true;
}

// The layers 0x157580 gives a building's body: by the kind of its def (`Preload +0x28`), 0xF, or 0x11 for the ground's kind (3); 0x10
// for one with a part of type 1 in it, which meets just what 0xF does. Not 0x14: a car, a lamp, a tree; no building stands in for one.
constexpr bool WallLayer(std::uint32_t layer) noexcept { return layer==0xFu || layer==0x10u || layer==0x11u; }

// What the first of its bodies that is a wall looks like. False, and why: its bodies, each with its filter.
inline bool Look(void* owner,const std::shared_ptr<const StockParts>& parts,const Byte* world,BodyLook* out,std::string* why) {
    std::vector<Byte*> bodies;
    std::string odd;
    if(!Bodies(owner,parts.get(),world,&bodies,why,&odd))return false;
    std::string met;
    for(const Byte* const wrapper:bodies) {
        const Byte* const b=BodyOf(world,At<std::uint32_t>(wrapper,kWrapperBody));
        const std::uint32_t filter=At<std::uint32_t>(b,kBodyFilter);
        if(WallLayer(collisiongroup::Layer(filter))){*out={filter,At<std::uint16_t>(b,kBodyMaterial),owner,parts};return true;}
        met+=Text(" body=%#x filter=%#x",At<std::uint32_t>(b,kBodyId),filter);
    }
    if(why)*why=Text("%zu bodies, none in a wall's layer:",bodies.size())+met.substr(0,300)+(odd.empty() ? "" : "; left out:"+odd.substr(0,300));
    return false;
}

// ---- Off and on again ----
// What the game asks of a wrapper: whether its body is in the world or on its way in (0x17E720), in (0x11B0940, met from the next
// physics step on), out (0x11B1710). The first answers in al alone: with "no" the rest of rax is a table's address, and read any wider
// every body is always in. So no building of the first four live rounds was ever put back.
struct Calls {
    bool(__fastcall* in)(const void*)=nullptr;
    void(__fastcall* putIn)(void*)=nullptr;
    void(__fastcall* takeOut)(void*)=nullptr;
};
inline std::uint32_t IdOf(const Byte* wrapper) noexcept { return At<std::uint32_t>(wrapper,kWrapperBody); }

// Those of `bodies` that are in the world: out of it, and their ids. Asked again afterwards; false, and why: none was in, or one stays.
inline bool TakeOff(const std::vector<Byte*>& bodies,const Calls& game,std::vector<std::uint32_t>* ids,std::string* why) {
    std::vector<Byte*> in;
    for(Byte* const b:bodies)if(game.in(b)){in.push_back(b);ids->push_back(IdOf(b));}
    std::sort(ids->begin(),ids->end());
    if(in.empty()){*why=Text("none of its %zu bodies is in the world",bodies.size());return false;}
    for(Byte* const b:in)game.takeOut(b);
    std::string left;
    for(Byte* const b:in)if(game.in(b))left+=Text(" %#x",IdOf(b));
    if(left.empty())return true;
    for(Byte* const b:in)if(!game.in(b))game.putIn(b);
    *why="still in the world:"+left;
    return false;
}
// The bodies of these ids in the world again. False, and why: one is not. `gone`: ids that no body of its has any more (the game let
// go of the part); nobody can put those back, and nothing waits for them.
inline bool PutBack(const std::vector<Byte*>& bodies,const std::vector<std::uint32_t>& ids,const Calls& game,std::string* why,std::string* gone) {
    std::string out;
    std::size_t met=0;
    for(Byte* const b:bodies) {
        if(!std::binary_search(ids.begin(),ids.end(),IdOf(b)))continue;
        ++met;
        if(!game.in(b))game.putIn(b);
        if(!game.in(b))out+=Text(" %#x",IdOf(b));
    }
    if(met<ids.size())for(const std::uint32_t id:ids)
        if(std::none_of(bodies.begin(),bodies.end(),[&](const Byte* b){return IdOf(b)==id;}))*gone+=Text(" %#x",id);
    if(!out.empty())*why="not to be put back:"+out;
    return out.empty();
}

}  // namespace crew::voxel::stock
