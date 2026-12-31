// Synthetic materials, using verified native handler addresses when EDF.dll is supplied.
#include "scene_draw/material_key.h"
#include <cstdio>
#include <cstring>
#include <deque>
#include <vector>
using namespace crew::scenedraw;
namespace mat=crew::material;
namespace {
int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#x);}}while(0)
using Byte=unsigned char;
// Zeroed blocks that never move.
struct Memory {
    std::deque<std::vector<std::uint64_t>> blocks;
    Byte* Block(std::size_t bytes) {blocks.emplace_back(bytes/8+1);return reinterpret_cast<Byte*>(blocks.back().data());}
};
template<class T> void Put(Byte* p,std::size_t at,T v) {std::memcpy(p+at,&v,sizeof(v));}
const Byte* base=reinterpret_cast<const Byte*>(0x10000);
struct Material {
    Memory memory;
    Byte* holder=memory.Block(0x120);
    Byte* pass=memory.Block(32);
    Byte* list=memory.Block(16*8);
    Byte* row=nullptr;
    std::uint64_t used=0;
    Byte* constants=nullptr;            // the CPU copy of b2
    Byte* view=nullptr;                 // the first texture's object
    Byte* textures=nullptr;             // the texture group
    Byte* constantBuffer=nullptr;
    Byte* Command(unsigned handler,unsigned stage,std::uint64_t index,std::uint64_t first,std::uint64_t count) {
        Byte* cmd=memory.Block(48);Byte* table=memory.Block(16);
        Put(table,8,base+handler);Put(cmd,0,table);Put(cmd,8,stage);Put(cmd,16,index);Put(cmd,24,first);Put(cmd,32,count);
        Put(list,used++*16,cmd);Put(pass,24,used);
        return cmd;
    }
    explicit Material(std::uintptr_t unique) {
        Byte* techniques=memory.Block(32*3);Byte* outer=memory.Block(16);
        Put(holder,0x110,outer);Put(outer,8,techniques);
        row=techniques+32;
        Put(row,8,pass);Put(row,24,std::uint64_t{1});Put(pass,8,list);
        // shaders: 1 the vertex, 2 the pixel
        Byte* program=memory.Block(0xC0);Byte* table=memory.Block(0xB8*4);
        Put(holder,0,program);Put(program,0xB8,table);
        for(unsigned i=1;i<3;++i) {
            Byte* shader=memory.Block(16);Byte* ptr=memory.Block(8);
            Put(table,0x10+0xB8*i,shader);Put(shader,8,ptr);Put(ptr,0,std::uint64_t{0x1000}+i);
        }
        Byte* vsps=Command(mat::kVsPs,0,2,0,0);
        Put(vsps,8,std::uint64_t{1});
        // b2 on the pixel stage, its own buffer
        Byte* groups=memory.Block(16);Byte* group=memory.Block(0x50);Byte* buffer=memory.Block(0x20);
        constants=memory.Block(64);constantBuffer=buffer;
        Put(holder,0x38,groups);Put(groups,8,group);Put(group,8,buffer);Put(group,0x20,buffer);Put(group,0x30,constants);
        Put(buffer,0,unique);Put(buffer,0x18,64u);
        for(unsigned i=0;i<16;++i)Put(constants,i*4,static_cast<float>(i));
        Command(mat::kConstant,4,1,2,1);
        // two textures and a sampler
        Byte* texGroups=memory.Block(8);textures=memory.Block(24);Byte* entries=memory.Block(64);
        Put(holder,0xB8,texGroups);Put(texGroups,0,textures);Put(textures,16,entries);
        for(unsigned i=0;i<2;++i) {
            Byte* object=memory.Block(24);
            if(!i)view=object;
            Put(entries,16+32*i,object);Put(object,16,std::uint64_t{0x2000}+i);
        }
        Command(mat::kResource,4,0,0,2);
        Byte* sampGroups=memory.Block(8);Byte* samplers=memory.Block(16);Byte* states=memory.Block(24);Byte* state=memory.Block(8);
        Put(holder,0x78,sampGroups);Put(sampGroups,0,samplers);Put(samplers,8,states);Put(states,8,state);Put(state,0,std::uint64_t{0x3000});
        Command(mat::kSampler,4,0,0,1);
    }
    KeyResult Key(MaterialKey& k) const {return KeyOf(base,holder,1,k);}
};
void Shadows() {
    Material m(0xAAA0);
    MeshDraw draw;
    Bindings bound;
    CHECK(KeyOf(base,m.holder,1,draw.material,&bound)==KeyResult::ok && bound.count==4);
    Byte* ctx=m.memory.Block(0x2800);
    Put(ctx,0x990,draw.material.vertex);Put(ctx,0x9B0,draw.material.pixel);
    Put(ctx,0x1F68,0x2000ull);Put(ctx,0x1F70,0x2001ull);
    Put(ctx,0xBC8,0x3000ull);Put(ctx,0xE98,0xAAA0ull);
    std::uint64_t wrong=0;
    CheckBindings(ctx,draw,bound,wrong);CHECK(wrong==0);
    Put(ctx,0x1F70,0x9999ull);CheckBindings(ctx,draw,bound,wrong);CHECK(wrong==1);
    Put(ctx,0x1F70,0x2001ull);Put(ctx,0xBC8,0ull);CheckBindings(ctx,draw,bound,wrong);CHECK(wrong==2);
    Put(ctx,0xBC8,0x3000ull);Put(ctx,0xE98,0xBBB0ull);CheckBindings(ctx,draw,bound,wrong);CHECK(wrong==3);
    const std::vector<unsigned> used={0x1F68,0x1F70,0xBC8,0xE98,0x1F78,0xBD0,0xEA8};
    const auto hash=[&]{return bound.Extra(kHashSeed,ctx,used);};
    const auto original=hash();
    Put(ctx,0xE98,0xAAA0ull);Put(ctx,0x1F80,0x1234ull);CHECK(hash()==original);
    for(unsigned at:{0x1F78u,0xBD0u,0xEA8u}) {
        Put(ctx,at,1ull);CHECK(hash()!=original);Put(ctx,at,0ull);
    }
    m.Command(mat::kSampler,4,0,15,2);
    CHECK(KeyOf(base,m.holder,1,draw.material,&bound)==KeyResult::range);
}
}  // namespace
int wmain(int argc,wchar_t** argv) {
    if(argc>1 && *argv[1]) {
        base=reinterpret_cast<const Byte*>(LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
        CHECK(base!=nullptr);
        if(!base)return 1;
        const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+edf::At<unsigned>(base,0x3C));
        CHECK(pe->FileHeader.TimeDateStamp==0x678CCB46 && pe->OptionalHeader.SizeOfImage==0x22CE000);
        if(failures)return 1;
        CHECK(mat::Matches(base));
    }
    Shadows();
    MaterialKey a,b;
    Material one(0xAAA0),two(0xBBB0);
    CHECK(one.Key(a)==KeyResult::ok);CHECK(two.Key(b)==KeyResult::ok);
    CHECK(a.vertex==reinterpret_cast<const void*>(0x1001) && a.pixel==reinterpret_cast<const void*>(0x1002));
    CHECK(a.constantBytes==64);
    CHECK(a.exact==b.exact && a.loose==b.loose);          // another object's buffer, the same values
    Put(two.constants,12,99.f);
    CHECK(two.Key(b)==KeyResult::ok);CHECK(a.exact!=b.exact);CHECK(a.loose==b.loose);
    CHECK(a.noPointers!=b.noPointers);
    Put(two.constants,12,3.f);Put(two.view,16,std::uint64_t{0x2222});
    CHECK(two.Key(b)==KeyResult::ok);CHECK(a.exact!=b.exact && a.loose!=b.loose);
    Put(two.view,16,std::uint64_t{0x2000});
    CHECK(two.Key(b)==KeyResult::ok);CHECK(a.exact==b.exact);
    Put(two.textures,0,1);CHECK(two.Key(b)==KeyResult::handler);Put(two.textures,0,0);
    Put(two.row,24,std::uint64_t{2});CHECK(two.Key(b)==KeyResult::passes);Put(two.row,24,std::uint64_t{1});
    two.Command(0x1234,4,0,0,1);CHECK(two.Key(b)==KeyResult::handler);
    // a block the material does not fill (b0, or no CPU copy) counts by its buffer
    Material three(0xAAA0),four(0xBBB0);
    three.Command(mat::kConstant,0,1,0,1);four.Command(mat::kConstant,0,1,0,1);
    CHECK(three.Key(a)==KeyResult::ok && four.Key(b)==KeyResult::ok && a.exact!=b.exact && a.loose!=b.loose);
    CHECK(a.noPointers==b.noPointers);
    Put(four.constantBuffer,0,std::uint64_t{0xAAA0});
    CHECK(four.Key(b)==KeyResult::ok && a.exact==b.exact);
    // a mesh: two objects' own mesh records of one shape merge, another index buffer does not
    Material five(0xAAA0),six(0xBBB0);
    Memory memory;
    Byte* shape=memory.Block(0x70);Byte* streams=memory.Block(0xE0);Byte* flags=memory.Block(0x28);Byte* layout=memory.Block(8);
    Put(shape,8,std::uint8_t{4});Put(shape,0x18,300u);Put(shape,0x20,std::int64_t{1});Put(shape,0x30,std::int64_t{1});
    Put(shape,0x40,std::int64_t{-1});Put(shape,0x58,streams);Put(shape,0x60,4u);Put(shape,0x68,flags);
    Put(layout,0,std::uint64_t{0x4000});Put(streams,0x50,layout);Put(streams,0x80,layout);
    Put(streams,0x20,std::uint64_t{0x5000});Put(streams,0x48,std::uint64_t{0x6000});
    const auto mesh=[&](Material& m) {
        Byte* r=memory.Block(16);Byte* material=memory.Block(8);Put(r,0,shape);Put(r,8,material);Put(material,0,m.holder);return r;
    };
    Byte* const left=mesh(five);Byte* const right=mesh(six);
    MeshDraw x,y;KeyResult why{};
    CHECK(ReadMesh(base,left,1,false,x,why)==MeshResult::ok);CHECK(ReadMesh(base,right,1,false,y,why)==MeshResult::ok);
    CHECK(x.exact==y.exact && x.loose==y.loose && x.skinned && x.count==300 && x.topology==4);
    CHECK(x.holder==five.holder && x.layout==reinterpret_cast<const void*>(0x4000));
    CHECK(ReadMesh(base,left,0,false,y,why)==MeshResult::ok);
    CHECK(ReadMesh(base,left,2,false,y,why)==MeshResult::absent);CHECK(ReadMesh(base,left,1,true,y,why)==MeshResult::absent);
    Put(shape,0x40,std::int64_t{1});Put(streams,0xB0,layout);
    Bindings bindings;
    MeshDraw firstLate,secondLate;
    CHECK(ReadMesh(base,left,1,true,firstLate,why,&bindings)==MeshResult::ok && bindings.count==4);
    CHECK(ReadMesh(base,right,2,true,secondLate,why)==MeshResult::ok && firstLate.exact==secondLate.exact &&
          firstLate.noPointers==secondLate.noPointers);
    Put(shape,0x40,std::int64_t{-1});
    CHECK(ReadMesh(base,left,3,false,y,why)==MeshResult::absent);Put(flags,0x21,std::uint8_t{1});
    CHECK(ReadMesh(base,left,3,false,y,why)==MeshResult::ok);
    Put(streams,0x48,std::uint64_t{0x6001});
    CHECK(ReadMesh(base,right,1,false,y,why)==MeshResult::ok && x.exact!=y.exact);
    six.Command(0x1234,4,0,0,1);
    CHECK(ReadMesh(base,right,1,false,y,why)==MeshResult::material && why==KeyResult::handler);
    std::printf("checks=%d failures=%d\n",checks,failures);
    return failures ? 1 : 0;
}
