// A stock building's bodies (src/voxel_stock_look.h) over memory laid out as the game's own code leaves it: the layer 0x157580 asks for
// by the def's kind (0x157BBF, 0x157C4C, 0x1584BC, 0x157BFF), a part as 0x17C9F0 begins it, its bodies as 0x17F3C0 walks them, a
// wrapper as 0x17E720 follows it.
#include "building_split_whole.h"
#include "building_retry.h"
#include "voxel_stock_look.h"
#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

using crew::Put;
using Byte=unsigned char;
unsigned char* crew::image=nullptr;

namespace {
using namespace crew::voxel;
int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

struct Game {
    alignas(16) Byte world[0x60]{},bodies[16*0xB0]{},context[0x60]{},object[0x200]{},preload[0x340]{},parts[3*0x120]{};
    struct Node { Byte b[0xA0]{}; };                     // a std::list's: 0x1812D85B0(0xa0) in 0x17C9F0
    Node heads[3],nodes[3];
    Byte wrappers[12][0x110]{};
    std::uint32_t n=0;
    Game(std::uint32_t firstFilter,int count=2) {
        Put<const Byte*>(world,0x38,bodies);Put<std::uint32_t>(world,0x40,16);
        Put<const Byte*>(context,0x58,world);
        Put<const Byte*>(object,0,crew::image+0x176B818);Put<const Byte*>(object,0x190,preload);
        Put<const Byte*>(preload,0x310,parts);Put<std::uint64_t>(preload,0x320,static_cast<std::uint64_t>(count));
        for(int i=0;i<3;++i) {
            Put<const Byte*>(heads[i].b,0,heads[i].b);Put<const Byte*>(heads[i].b,8,heads[i].b);
            Put<const Byte*>(parts+i*0x120,0xA8,heads[i].b);
        }
        Put<const Byte*>(parts,0x98,Wrapper(firstFilter));
    }
    Byte* Wrapper(std::uint32_t filter) {
        const std::uint32_t id=0x05000000u|(n+3);
        Byte* const b=bodies+(n+3)*0xB0;
        Put<std::uint32_t>(b,0x50,id);Put<std::uint32_t>(b,0x54,1);Put<std::uint32_t>(b,0x8C,filter);Put<std::uint16_t>(b,0x8A,static_cast<std::uint16_t>(40+n));
        Byte* const w=wrappers[n++];
        Put<std::uint32_t>(w,0xF0,id);Put<const Byte*>(w,0x100,context);
        return w;
    }
    void Another(int part,std::uint32_t filter) {        // node +0x10 an entry, its wrapper at entry +0x80
        Node& at=nodes[part];
        Put<const Byte*>(at.b,0,heads[part].b);Put<const Byte*>(at.b,0x90,Wrapper(filter));
        Put<const Byte*>(heads[part].b,0,at.b);
    }
    bool Look(BodyLook* out,std::string* why) { return stock::Look(object,nullptr,world,out,why); }
};
// 0x17E720 as its callers have it: the answer in al, and in the rest of rax the table it looked in. Whether a wrapper's body is in the
// world is a byte of the wrapper's here.
constexpr std::size_t kInHere=0xF8;
using InFn=bool(__fastcall*)(const void*);
InFn InWorld() {
    static const Byte code[]={0x48,0xB8,0x00,0xC4,0x33,0x8B,0x55,0x02,0x00,0x00,   // mov rax,2558B33C400h
                              0x8A,0x81,0xF8,0x00,0x00,0x00,0xC3};                 // mov al,[rcx+0F8h]; ret
    void* const at=VirtualAlloc(nullptr,sizeof code,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
    std::memcpy(at,code,sizeof code);
    DWORD was=0;
    VirtualProtect(at,sizeof code,PAGE_EXECUTE_READ,&was);
    FlushInstructionCache(GetCurrentProcess(),at,sizeof code);
    return reinterpret_cast<InFn>(at);
}
int puts_=0,takes=0;
const void* stuck=nullptr;                               // the wrapper the game does nothing for
void __fastcall PutIn(void* w) { ++puts_;if(w!=stuck)static_cast<Byte*>(w)[kInHere]=1; }
void __fastcall TakeOut(void* w) { ++takes;if(w!=stuck)static_cast<Byte*>(w)[kInHere]=0; }
bool Has(const std::string& s,const char* what) { return s.find(what)!=std::string::npos; }

// The map's second pass on the same Preload. A slot 3 hides a part of this placement;
// only another Structure construction can put it back. No access to a running game.
void Retry() {
    using namespace crew;
    using Word=std::uint16_t;
    buildingretry::Visibility saved;
    alignas(16) Byte p[0x330]{},info[0x100]{},ordinary[17*0x50]{},extra[0x50]{},foundation[0x50]{};
    const auto set=[&](Byte* items,std::size_t i,Word value) { Put<Word>(items,i*0x50+0x24,value); };
    const auto flags=[&](Byte* items,std::size_t i=0) { return At<Word>(items,i*0x50+0x24); };
    const auto place=[&] { return saved.Placed(info,image); };
    Put<const Byte*>(p,0,image);
    Put<const Byte*>(p,8,p+8);Put<const Byte*>(info,0x30,p+8);
    Put<const Byte*>(p,0x18,p+0x18);Put<const Byte*>(info,0x50,p+0x18);
    Put<const Byte*>(p,0x20,p+0x20);Put<const Byte*>(info,0x40,p+0x20);
    Put<unsigned>(p,0x3C,1057);Put<unsigned>(info,0x58,1057);
    Put<const Byte*>(info,0x60,p);
    Put<Byte*>(p,0xC0+0x78,ordinary);Put<std::size_t>(p,0xC0+0x88,17);
    Put<Byte*>(p,0x180+0x78,extra);Put<std::size_t>(p,0x180+0x88,1);
    Put<Byte*>(p,0x240+0x78,foundation);Put<std::size_t>(p,0x240+0x88,1);
    for(unsigned i=0;i<17;++i)set(ordinary,i,0x83);
    set(ordinary,11,0x42);set(extra,0,1);set(foundation,0,1);
    CHECK(!place() && flags(ordinary,11)==0x42);
    for(unsigned i:{10u,12u,13u,14u,15u,16u})set(ordinary,i,0x82);
    set(extra,0,0);set(foundation,0,0x2400);
    // A different placement, descriptor or preloader type cannot amend this one.
    CHECK(!saved.Placed(nullptr,image) && !saved.Placed(info,image+1));
    Put<unsigned>(info,0x58,2853);CHECK(!place());Put<unsigned>(info,0x58,1057);
    Put<const Byte*>(info,0x50,p+0x28);CHECK(!place());Put<const Byte*>(info,0x50,p+0x18);
    Put<const Byte*>(info,0x40,nullptr);CHECK(!place());Put<const Byte*>(info,0x40,p+0x20);
    Put<const Byte*>(info,0x30,nullptr);CHECK(!place());Put<const Byte*>(info,0x30,p+8);
    // A missing or malformed last group must not publish either of the other two.
    Put<Byte*>(p,0x240+0x78,nullptr);CHECK(!place());Put<Byte*>(p,0x240+0x78,foundation);
    Put<std::size_t>(p,0x240+0x88,8193);CHECK(!place());Put<std::size_t>(p,0x240+0x88,1);
    CHECK(flags(ordinary,16)==0x82 && !flags(extra) && flags(foundation)==0x2400);
    saved.NewPreload(1057,extra); // Streamed fragment: different allocation with the same local number.
    CHECK(place()==8 && flags(extra)==1 && flags(foundation)==0x2401);
    for(unsigned i=0;i<17;++i)CHECK(flags(ordinary,i)==(i==11 ? 0x42 : 0x83));
    CHECK(!place());
    // The next retry starts from the same original mask, not from what the last hit left.
    set(ordinary,3,0x24);CHECK(place()==1 && flags(ordinary,3)==0x25);
    // Fresh constructor in the same memory. Never inherit the old permission.
    set(ordinary,3,0x24);saved.NewPreload(1057,p);CHECK(!place() && flags(ordinary,3)==0x24);
    set(ordinary,10,0);CHECK(place()==1 && flags(ordinary,10)==1 && flags(ordinary,3)==0x24);
    // A replacement render table also loses the old permission.
    alignas(16) Byte other[17*0x50]{};
    Put<Byte*>(p,0xC0+0x78,other);CHECK(!place() && !flags(other,10));
    Put<std::size_t>(p,0xC0+0x88,0);Put<Byte*>(p,0xC0+0x78,nullptr);
    CHECK(!place());set(extra,0,0);CHECK(place()==1 && flags(extra)==1);
}
}  // namespace

int main() {
    const auto memory=std::make_unique<Byte[]>(16);
    crew::image=memory.get();
    Retry();
    BodyLook look;
    std::string why;
    {   // A building's def is of kind 1: 0x1060C0, layer 0xF. The third live round asked for 0x11 and found none.
        Game g(0xF);
        CHECK(g.Look(&look,&why) && look.filter==0xF && look.material==40 && look.owner==g.object);
        std::vector<Byte*> all;
        CHECK(stock::Bodies(g.object,nullptr,g.world,&all,&why) && all.size()==1);
        g.Another(1,0xF);all.clear();
        CHECK(stock::Bodies(g.object,nullptr,g.world,&all,&why) && all.size()==2);
    }
    for(const std::uint32_t layer:{0x10u,0x11u}) {       // with a part of type 1 in it; the ground's kind
        Game g(layer);
        CHECK(g.Look(&look,&why) && look.filter==layer);
    }
    {   // The first of its bodies may be another thing's.
        Game g(0x14);g.Another(1,0xF);
        CHECK(g.Look(&look,&why) && look.filter==0xF && look.material==41);
    }
    {   // A small object's: said, each body with its filter.
        Game g(0x14);
        CHECK(!g.Look(&look,&why) && Has(why,"1 bodies") && Has(why,"body=0x5000003 filter=0x14"));
    }
    {   // Of another world, and one that is gone.
        Game g(0xF);
        Put<const Byte*>(g.context,0x58,g.bodies);
        CHECK(!g.Look(&look,&why) && Has(why,"0 bodies") && Has(why,"left out: wrapper=") && Has(why," not "));
        Put<const Byte*>(g.context,0x58,g.world);
        Put<std::uint32_t>(g.bodies+3*0xB0,0x54,0);
        CHECK(!g.Look(&look,&why) && Has(why,"of no live body"));
    }
    {   // What is no Structure, a Preload without parts, no world.
        Game g(0xF);
        Put<const Byte*>(g.object,0,crew::image+0x1234);
        CHECK(!g.Look(&look,&why) && Has(why,"no Structure: table=0x1234"));
        Put<const Byte*>(g.object,0,crew::image+0x176B818);
        Put<std::uint64_t>(g.preload,0x320,0);
        CHECK(!g.Look(&look,&why) && Has(why,"count=0"));
        CHECK(!stock::Look(g.object,nullptr,nullptr,&look,&why) && Has(why,"no physics world"));
    }
    {   // A building of parts: the grid's are the root's and its own; the others' bodies are nobody's to take off.
        Game g(0xF,3);
        g.Another(1,0xF);g.Another(2,0xF);
        struct { std::int32_t head[4],list[3];Byte desc[3][0x40]; } entry{};
        entry.head[1]=16;entry.head[2]=3;
        const int item[3]={0,4,2};
        const Byte mode[3]={2,1,3};
        for(int i=0;i<3;++i) {
            entry.list[i]=static_cast<std::int32_t>(entry.desc[i]-reinterpret_cast<Byte*>(&entry.list[i]));
            entry.desc[i][0]=mode[i];
        }
        // Record 0 is the root; 1 is part 2, and 2 part 1: a record's place is not the part's. Part 0 went into the root.
        Put<const void*>(g.preload,0x18,&entry);Put<const Byte*>(g.preload,0x300,g.parts);
        Put<const Byte*>(g.parts+0x120,0x110,entry.desc[2]);Put<const Byte*>(g.parts+2*0x120,0x110,entry.desc[1]);
        for(int i=0;i<3;++i)Put<std::int32_t>(g.parts+i*0x120,0x118,item[i]);
        StockParts parts;parts.own={0,1};parts.rest.resize(1);parts.rest[0].part=2;
        std::vector<Byte*> all,mine;
        CHECK(stock::Bodies(g.object,nullptr,g.world,&all,&why) && all.size()==3);
        CHECK(stock::Bodies(g.object,&parts,g.world,&mine,&why) && mine==std::vector<Byte*>({all[0],all[2]}));
        CHECK(stock::RecordOf(g.preload,2)==g.parts+0x120 && stock::RecordOf(g.preload,1)==g.parts+2*0x120 && !stock::RecordOf(g.preload,0) && !stock::RecordOf(g.preload,3));
        std::vector<stock::Item> items;
        CHECK(stock::OthersItems(g.preload,&parts,&items) && items.size()==1 && items[0].group==1 && items[0].item==4);       // 0x1594E0: a descriptor that begins with 3
        CHECK(stock::OthersItems(g.preload,nullptr,&items) && items.empty());
        const auto kept=std::make_shared<const StockParts>(parts);
        CHECK(stock::Look(g.object,kept,g.world,&look,&why) && look.parts==kept);
        parts.own={0,3};                                 // of another building
        CHECK(!stock::OthersItems(g.preload,&parts,&items) && !stock::Bodies(g.object,&parts,g.world,&mine,&why) && Has(why,"cannot be told"));
    }
    {   // A building split for its voxels (building_split_whole.h): what its root would have been met by, and what
        // a collapse leaves. The root's record is there and has no body; parts 0 and 1 were the root's, 2 breaks off by itself (type 3).
        Game g(0xF,3);
        struct { std::int32_t head[4],list[3];Byte desc[3][0x40]; } entry{};
        entry.head[1]=16;entry.head[2]=3;
        const std::uint16_t authored[3]={1,0,3};
        for(int i=0;i<3;++i)entry.list[i]=static_cast<std::int32_t>(entry.desc[i]-reinterpret_cast<Byte*>(&entry.list[i]));
        Byte records[4*0x120]{};
        Put<const Byte*>(g.preload,0x310,records);Put<std::uint64_t>(g.preload,0x320,4);
        Put<const void*>(g.preload,0x18,&entry);Put<const Byte*>(g.preload,0x300,records);
        const int partOf[4]={-1,2,0,1};                  // a record's place is not the part's
        Byte* walls[4]{};
        for(int i=0;i<4;++i) {
            Put<const Byte*>(records+i*0x120,0xA8,g.heads[0].b);
            if(partOf[i]<0)continue;
            walls[i]=g.Wrapper(0xF);
            Put<const Byte*>(records+i*0x120,0x98,walls[i]);Put<const Byte*>(records+i*0x120,0x110,entry.desc[partOf[i]]);
        }
        alignas(16) Byte gdi[0x90]{},contact[2*0x30]{};
        const auto touch=[&](std::initializer_list<const Byte*> bodies) {
            std::size_t n=0;
            for(const Byte* const b:bodies)Put<std::uint32_t>(contact,0x30*n+++0x20,b ? crew::At<std::uint32_t>(b,0xF0) : 0xFFFFFFFFu);
            Put<const Byte*>(gdi,0x78,contact);Put<std::uint64_t>(gdi,0x88,n);
        };
        const auto modes=[&](int k) { return authored[k]; };
        const auto root=[&] { return crew::splitwhole::MeetsRoot(g.preload,gdi,modes); };
        touch({walls[2]});CHECK(root());                 // any of what was one with it
        touch({walls[1],walls[3]});CHECK(root());
        touch({walls[1]});CHECK(!root());                // alone what breaks off by itself
        touch({nullptr});CHECK(!root());
        touch({});CHECK(!root());
        // Another body of a part, in its list.
        g.Another(1,0xF);
        Put<const Byte*>(records+3*0x120,0xA8,g.heads[1].b);
        touch({crew::At<const Byte*>(g.nodes[1].b,0x90)});CHECK(root());
        // The script's ball met one wall. The stock lets that one go and asks its root's record, which has nothing: the other two go too.
        for(int i=1;i<4;++i)walls[i][kInHere]=1;
        std::vector<Byte*> drawn={records,records+0x120,records+2*0x120,records+3*0x120};
        const auto in=[&](Byte* r) { const Byte* const w=crew::At<const Byte*>(r,0x98);return w && w[kInHere]; };
        const auto stands=[&](const Byte* r) { return stock::Stands(r,[&](const Byte* x) { const Byte* const w=crew::At<const Byte*>(x,0x98);return w && w[kInHere]; }); };
        const auto seen=[&](Byte* r) { return std::find(drawn.begin(),drawn.end(),r)!=drawn.end(); };
        walls[2][kInHere]=0;drawn.erase(drawn.begin()+2);
        auto left=crew::splitwhole::LeftOf(g.preload,in,seen);
        CHECK(left.size()==2 && left[0].record==records+0x120 && left[0].part==2 && left[0].body && left[1].record==records+3*0x120 && left[1].part==1);
        // Its place in the world's list is another body's by now: nothing of its stands
        const std::uint32_t was=crew::At<std::uint32_t>(walls[1],0xF0);
        Put<std::uint32_t>(g.bodies+(was&0xFFFFFF)*0xB0,0x50,was+0x01000000u);
        drawn.erase(std::remove(drawn.begin(),drawn.end(),records+0x120),drawn.end());
        CHECK(crew::splitwhole::LeftOf(g.preload,stands,seen).size()==1);
        Put<std::uint32_t>(g.bodies+(was&0xFFFFFF)*0xB0,0x50,was);
        CHECK(crew::splitwhole::LeftOf(g.preload,stands,seen).size()==2);
        drawn={records+0x120};            // only drawn: hidden, and no wreck of it
        for(int i=1;i<4;++i)walls[i][kInHere]=0;
        left=crew::splitwhole::LeftOf(g.preload,in,seen);
        CHECK(left.size()==1 && !left[0].body && left[0].part==2);
        drawn.clear();
        CHECK(crew::splitwhole::LeftOf(g.preload,in,seen).empty());
    }
    {   // Off and on again: every one that was in, and no other. Read wider than al, the answer was always yes, and none was ever put back.
        const stock::Calls game{InWorld(),&PutIn,&TakeOut};
        Game g(0xF,3);
        g.Another(0,0xF);g.Another(1,0xF);g.Another(2,0xF);
        std::vector<Byte*> all;
        CHECK(stock::Bodies(g.object,nullptr,g.world,&all,&why) && all.size()==4);
        for(Byte* const b:all)b[kInHere]=1;
        all[2][kInHere]=0;                               // taken off by somebody else before
        std::vector<std::uint32_t> ids;
        CHECK(stock::TakeOff(all,game,&ids,&why) && takes==3 && ids.size()==3 && !all[0][kInHere] && !all[1][kInHere] && !all[3][kInHere]);
        std::string gone;
        CHECK(stock::PutBack(all,ids,game,&why,&gone) && puts_==3 && gone.empty() && all[0][kInHere] && all[1][kInHere] && !all[2][kInHere] && all[3][kInHere]);
        CHECK(stock::PutBack(all,ids,game,&why,&gone) && puts_==3);       // once
        // One the game will not put back: said by its id, and it is not over. The others are back.
        ids.clear();
        CHECK(stock::TakeOff(all,game,&ids,&why));
        stuck=all[1];why.clear();
        CHECK(!stock::PutBack(all,ids,game,&why,&gone) && Has(why,"not to be put back: 0x5000004") && all[0][kInHere] && all[3][kInHere]);
        stuck=nullptr;
        CHECK(stock::PutBack(all,ids,game,&why,&gone) && all[1][kInHere]);
        // One whose part went meanwhile: said, and nothing to wait for.
        ids.clear();
        CHECK(stock::TakeOff(all,game,&ids,&why));
        all.erase(all.begin());
        CHECK(stock::PutBack(all,ids,game,&why,&gone) && gone==" 0x5000003" && all[0][kInHere]);
        // One that does not go: the others are there again.
        ids.clear();stuck=all[0];why.clear();
        all[2][kInHere]=1;
        CHECK(!stock::TakeOff(all,game,&ids,&why) && Has(why,"still in the world:") && all[2][kInHere]);
        stuck=nullptr;
        for(Byte* const b:all)b[kInHere]=0;
        ids.clear();
        CHECK(!stock::TakeOff(all,game,&ids,&why) && Has(why,"none of its 3 bodies"));
    }
    // What comes down lies on it, and what a building stops a block that has settled stops: the walls' layer is the building's.
    static_assert(kStandingLayer==0xF && stock::WallLayer(kStandingLayer) && !stock::WallLayer(kFallenLayer));
    std::printf("voxel_stock_look: %d failed\n",failures);
    return failures ? 1 : 0;
}
