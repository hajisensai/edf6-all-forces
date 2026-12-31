#include "scene_draw/terrain.cpp"
#include "render_coverage.cpp"
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace crew {
unsigned char* image=nullptr;
Config config{};
const Config& Cfg() noexcept {return config;}
void Log(const char*,...) noexcept {}
}

namespace {
using namespace crew::scenedraw;
namespace t=crew::scenedraw::terrain;
using crew::image;
using t::Byte;
using t::Index;
using edf::At;
using edf::Put;
int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#x);}}while(0)
unsigned allocations=0,frees=0,lookups=0;
void* Allocate(std::size_t bytes) {++allocations;return std::malloc(bytes);}
void Free(void* ptr) {++frees;std::free(ptr);}
Index CountLookup(Byte* base,Byte* slot,unsigned i) {
    ++lookups;
    return t::Lookup{}(base,slot,i);
}

// Resolve CRT imports on the private mapping without initializing the game.
template<class Fn> bool Import(unsigned rva,Fn fn) {
    DWORD old=0,ignored=0;
    if(!VirtualProtect(image+rva,8,PAGE_READWRITE,&old))return false;
    Put(image,rva,fn);
    return VirtualProtect(image+rva,8,old,&ignored)!=0;
}
void Fingerprints() {
    CHECK(t::Matches(image));
    CHECK(At<Byte*>(image,0x1769600)==image+t::kDraw);
    // Mutate a separate copy, never the executable mapping.
    std::vector<Byte> copy(0x1151400);
    std::memcpy(copy.data(),image,copy.size());
    CHECK(t::Matches(copy.data()));
    for(unsigned rva:{t::kDraw,0x11462E0u,0x113F4B0u,crew::material::kMaterials}) {
        copy[rva]^=1;
        CHECK(!t::Matches(copy.data()));
        copy[rva]^=1;
    }
}

// Capture the values behind stack arguments while they are still valid.
enum Method {VsBuffers=7,PsResources=8,DrawIndexed=12,Layout=17,Vertex=18,Indices=19,Topology=24,
             Targets=33,Blend=35,Depth=36,Raster=43,Update=48};
using Call=std::vector<Index>;
using Trace=std::vector<Call>;
Trace trace;
Index Id(const void* p) {return reinterpret_cast<Index>(p);}
void BindConstants(void*,unsigned first,unsigned count,void** buffers) {
    trace.push_back({VsBuffers,first,count,Id(*buffers)});
}
void BindResources(void*,unsigned first,unsigned count,void** views) {
    trace.push_back({PsResources,first,count,Id(*views)});
}
void DrawIndices(void*,unsigned count,unsigned start,int baseVertex) {
    trace.push_back({DrawIndexed,count,start,static_cast<Index>(baseVertex)});
}
void SetLayout(void*,void* layout) {trace.push_back({Layout,Id(layout)});}
void SetVertex(void*,unsigned first,unsigned count,void** buffers,unsigned* strides,unsigned* offsets) {
    trace.push_back({Vertex,first,count,Id(*buffers),*strides,*offsets});
}
void SetIndices(void*,void* buffer,unsigned format,unsigned offset) {
    trace.push_back({Indices,Id(buffer),format,offset});
}
void SetTopology(void*,unsigned topology) {trace.push_back({Topology,topology});}
void SetTargets(void*,unsigned count,void** targets,void* depth) {
    Call call{Targets,count,Id(depth)};
    for(unsigned i=0;i<count;++i)call.push_back(Id(targets[i]));
    trace.push_back(call);
}
void SetBlend(void*,void* state,const float* factors,unsigned mask) {
    trace.push_back({Blend,Id(state),At<Index>(factors,0),At<Index>(factors,8),mask});
}
void SetDepth(void*,void* state,unsigned ref) {trace.push_back({Depth,Id(state),ref});}
void SetRaster(void*,void* state) {trace.push_back({Raster,Id(state)});}
constexpr Index kMatrix=0x1000;
void Upload(void*,void* dest,unsigned sub,const void* box,const void* src,unsigned pitch,unsigned slice) {
    Call call{Update,Id(dest),sub,Id(box),pitch,slice};
    for(unsigned i=0;i<64;i+=8)call.push_back(At<Index>(src,i));
    trace.push_back(call);
}
unsigned Count(Method method) {
    unsigned total=0;
    for(const auto& call:trace)if(call[0]==method)++total;
    return total;
}
unsigned MaterialUploads() {
    unsigned total=0;
    for(const auto& call:trace)if(call[0]==Update && call[1]!=kMatrix)++total;
    return total;
}

// One bucket is sufficient for native string lookup, including traversal and the absent key.
struct Definition {
    Byte data[0x2C0],entries[5][0x18],nodes[7][0x38],buckets[2][16];
    void Init(int missing) {
        Put(data,0x138,entries[0]);
        for(unsigned i=0;i<5;++i) {
            Put(entries[i],0,Index{i});
            Put(entries[i],8,i==4 ? 0u : 4u);
            Put(entries[i],0x10,i==4 ? 80u : i==2 ? 4u : 12u);
        }
        for(unsigned kind=0;kind<2;++kind) {
            auto* table=data+(kind ? 0x270 : 0x150);
            auto* bucket=buckets[kind];
            Put(table,0x18,bucket);
            for(unsigned i=kind ? 5u : 0u;i<(kind ? 7u : 5u);++i) {
                if(static_cast<int>(i)==missing)continue;
                auto* node=nodes[i];
                auto* prev=At<Byte*>(bucket,8);
                if(!prev)Put(bucket,0,node);
                else Put(prev,0,node);
                Put(bucket,8,node);
                Put(node,8,prev);
                Put(node,0x10,image+t::kNames[i].rva);
                Put(node,0x20,Index{t::kNames[i].length});
                Put(node,0x28,Index{31});
                Put(node,0x30,Index{kind ? i-5 : i});
            }
        }
    }
};

struct Material {
    Byte handle[0x60],mat[0x120],layouts[2][8],groups[5][0x50],buffers[5][8],bytes[5][64];
    Byte resources[2][0x18],slots[2][0x28],old[2][0x10];
    Byte outer[16],rows[2][32],passes[2][32],lists[2][7][16],commands[7][40],tables[7][16];
    Byte* constants[5];
    Byte* views[2];
    void Init(Definition& def,unsigned id) {
        Put(handle,0x10,mat);
        Put(mat,0,def.data);
        Put(mat,0x38,constants);
        Put(mat,0xF8,views);
        Put(mat,0x110,outer);
        Put(outer,8,rows[0]);
        for(unsigned i=0;i<5;++i) {
            constants[i]=groups[i];
            Put(groups[i],8,buffers[i]);
            Put(groups[i],0x20,buffers[i]);
            Put(groups[i],0x30,bytes[i]);
            Put(buffers[i],0,Index{0x2000+id*16+i});
            std::memset(bytes[i],0xCD,64);
        }
        for(unsigned i=0;i<2;++i) {
            views[i]=resources[i];
            Put(resources[i],0x10,slots[i]);
            Put(slots[i],0x10,old[i]);
            Put(old[i],8,7u);
            Put(handle,0x28+i*32,Index{i});
            Put(handle,0x30+i*32,layouts[i]);
            Put(layouts[i],0,Index{0x3000+id*16+i});
            Put(rows[i],8,passes[i]);
            Put(rows[i],24,Index{1});
            Put(passes[i],8,lists[i][0]);
            Put(passes[i],24,Index{7});
        }
        for(unsigned i=0;i<7;++i) {
            const bool constant=i<5;
            Put(tables[i],8,image+(constant ? crew::material::kConstant : crew::material::kBuffer));
            Put(commands[i],0,tables[i]);
            Put(commands[i],8,constant ? 0u : 4u);
            Put(commands[i],16,Index{constant ? i : i-5});
            Put(commands[i],24,Index{2+i});
            Put(commands[i],32,Index{1});
            Put(lists[0][i],0,commands[i]);
            Put(lists[1][6-i],0,commands[i]);
        }
    }
};

struct Fixture {
    Byte object[0x110],leaf[0x190],set[0x80],handles[6][16],chunks[3][0xA0],ib[3][0x30],vb[0x30];
    Byte controls[2][2][16],views[2][2][16];
    Definition defs[9];
    Material materials[2];
    Byte renderer[0x800],world[8],pool[16],record[24],frame[0x50],frameBytes[0x260];
    Byte ctx[0x2800],blend[0x110],depth[0x40],raster[0x30];
    void* methods[49];
    void** device;

    void Context() {
        methods[VsBuffers]=reinterpret_cast<void*>(BindConstants);
        methods[PsResources]=reinterpret_cast<void*>(BindResources);
        methods[DrawIndexed]=reinterpret_cast<void*>(DrawIndices);
        methods[Layout]=reinterpret_cast<void*>(SetLayout);
        methods[Vertex]=reinterpret_cast<void*>(SetVertex);
        methods[Indices]=reinterpret_cast<void*>(SetIndices);
        methods[Topology]=reinterpret_cast<void*>(SetTopology);
        methods[Targets]=reinterpret_cast<void*>(SetTargets);
        methods[Blend]=reinterpret_cast<void*>(SetBlend);
        methods[Depth]=reinterpret_cast<void*>(SetDepth);
        methods[Raster]=reinterpret_cast<void*>(SetRaster);
        methods[Update]=reinterpret_cast<void*>(Upload);
        device=methods;
        Put(ctx,8,&device);
        Put(ctx,0x28,1u);
        Put(ctx,0x30,Index{0x5010});
        Put(ctx,0x70,Index{0x5020});
        // Seed the native state cache with the requested descriptors so no D3D device is needed.
        Byte expected[0x200]{};
        reinterpret_cast<void(*)(Byte*)>(image+0x112CF50)(expected);
        std::memcpy(blend+8,expected+0x7C,0x108);
        Put(depth,8,1u);
        Put(depth,12,1u);
        Put(raster,12,3u);
        Put(ctx,0x300,blend);
        Put(ctx,0x320,raster);
        Put(ctx,0x340,depth);
        for(unsigned offset:{0x310u,0x330u,0x350u,0x358u,0x360u,0x368u})Put(ctx,offset,Index{1});
        Put(image,0x2139A98,renderer);
        Put(renderer,0x588,pool);
        Put(pool,8,record);
        Put(record,16,frame);
        Put(frame,0x30,frameBytes);
        Put(renderer,0x550,world);
        Put(renderer,0x568,world);
        Put(world,0,kMatrix);
    }

    void Init(int missing=-1) {
        std::memset(this,0,sizeof(*this));
        Context();
        Put(image,0x20B2BC8,2u);
        Put(object,0xC8,leaf);
        Put(object,0x78,set);
        Put(set,0x68,handles[0]);
        Put(set,0x78,Index{6});
        Put(leaf,0x160,vb);
        Put(vb,0,Index{0x4000});
        Put(vb,0x24,24u);
        Put(leaf,0x170,chunks[0]);
        Put(leaf,0x180,Index{3});
        for(unsigned i=0;i<16;++i)Put(object,0xD0+4*i,1.f+i);
        for(auto& def:defs)def.Init(missing);
        for(unsigned i=0;i<2;++i) {
            materials[i].Init(defs[i],i);
            Put(handles[4+i],0,materials[i].handle);
        }
        for(unsigned i=0;i<3;++i) {
            const unsigned id=i%2;
            auto* c=chunks[i];
            Put(c,0x28,ib[i]);
            Put(ib[i],0,Index{0x4100+i});
            Put(ib[i],0x24,57u);
            Put(ib[i],0x28,30u+3*i);
            Put(c,0x4C,id);
            for(unsigned j=0;j<3;++j)Put(c,0x30+8*j,Index{0x7000+id*16+j});
            for(unsigned j=0;j<2;++j) {
                auto* src=c+0x50+0x28*j;
                Put(controls[id][j],8,4u);
                Put(views[id][j],8,Index{0x8000+id*16+j});
                Put(src,8,views[id][j]);
                Put(src,0x10,controls[id][j]);
                Put(src,0x20,views[id][j]);
            }
        }
    }
};

Fixture fixture,initial,expected;
void Reset() {
    trace.clear();
    allocations=frees=lookups=0;
}
void Native(unsigned pass) {
    reinterpret_cast<t::DrawFn>(image+t::kDraw)(fixture.object,fixture.ctx,pass,nullptr);
}
void Rewrite(t::View& v,unsigned pass=0) {
    v.Draw(image,1,fixture.object,fixture.ctx,pass,nullptr,CountLookup);
}

// A repeated upload may disappear only if that buffer's last complete payload still matches.
Trace WithoutRedundantUploads(const Trace& calls) {
    Trace result;
    for(const auto& call:calls) {
        if(call[0]==Update && call[1]!=kMatrix) {
            auto it=result.rbegin();
            while(it!=result.rend() && !((*it)[0]==Update && (*it)[1]==call[1]))++it;
            if(it!=result.rend() && *it==call)continue;
        }
        result.push_back(call);
    }
    return result;
}

void Compare(unsigned pass,int missing=-1,bool empty=false) {
    fixture.Init(missing);
    if(empty)Put(fixture.leaf,0x180,Index{0});
    initial=fixture;
    Reset();
    Native(pass);
    expected=fixture;
    const auto calls=WithoutRedundantUploads(trace);
    const bool supported=pass==0 || pass==1 || pass==3;
    const bool drawing=supported && !empty;
    CHECK(allocations==(drawing ? 9u : 0u) && frees==allocations);
    CHECK(Count(DrawIndexed)==(drawing ? 3u : 0u));
    CHECK(Count(Update)==MaterialUploads()+(supported ? 1u : 0u));
    CHECK(MaterialUploads()==(drawing ? (missing>=0 && missing<5 ? 12u : 15u) : 0u));
    if(!supported)CHECK(trace.empty());
    fixture=initial;
    Reset();
    t::View v;
    v.Edge(true);
    Rewrite(v,pass);
    CHECK(allocations==0 && frees==0);
    CHECK(lookups==(drawing ? 14u : 0u));
    CHECK(trace==calls);
    CHECK(!std::memcmp(&fixture,&expected,sizeof(fixture)));
    CHECK(MaterialUploads()==(drawing ? (missing>=0 && missing<5 ? 8u : 10u) : 0u));
    if(!drawing)return;
    CHECK(Count(PsResources)==(missing>=5 ? 3u : 6u));
    for(unsigned i=0;i<2;++i) {
        auto& mat=fixture.materials[i];
        for(unsigned j=0;j<2;++j) {
            const bool absent=missing==static_cast<int>(5+j);
            CHECK(At<unsigned>(fixture.controls[i][j],8)==(absent ? 4u : 5u));
            CHECK(At<unsigned>(mat.old[j],8)==(absent ? 7u : 6u));
        }
        CHECK(At<Index>(mat.bytes[1],4)==(missing==1 ? 0xCDCDCDCDCDCDCDCDull : At<Index>(fixture.chunks[i],0x38)));
        CHECK(mat.bytes[0][12]==0xCD && mat.bytes[2][8]==0xCD);
    }
}

void ObjectSnapshot() {
    fixture.Init();
    initial=fixture;
    Reset();
    t::View v;
    v.Edge(true);
    Rewrite(v);
    const auto calls=trace;
    fixture=initial;
    // Publish a different leaf and transform during the vertex bind, before either matrix upload.
    fixture.methods[Vertex]=reinterpret_cast<void*>(+[](void* ctx,unsigned first,unsigned count,void** buffers,
                                                       unsigned* strides,unsigned* offsets) {
        SetVertex(ctx,first,count,buffers,strides,offsets);
        static Byte emptyLeaf[0x190]{};
        Put(fixture.object,0xC8,emptyLeaf);
        std::memset(fixture.object+0xD0,0,64);
    });
    Reset();
    Rewrite(v);
    CHECK(At<Byte*>(fixture.object,0xC8)!=fixture.leaf);
    CHECK(trace==calls && Count(DrawIndexed)==3);
    for(const auto& mat:fixture.materials)CHECK(!std::memcmp(mat.bytes[4],initial.object+0xD0,64));
}

void DifferentChunks() {
    fixture.Init();
    auto& mat=fixture.materials[0];
    // Reuse the first material, changing all per-chunk constants and both resources.
    auto* third=fixture.chunks[2];
    for(unsigned i=0;i<3;++i)third[0x30+8*i]^=1;
    std::memcpy(third+0x50,fixture.chunks[1]+0x50,0x50);
    Put(third,0x60,Index{0});
    Put(fixture.materials[1].handle,0x30,Index{0});
    Put(fixture.renderer,0x568,Index{0});
    Put(fixture.ctx,0xCD0,Index{1});
    initial=fixture;
    Reset();
    Native(0);
    expected=fixture;
    const auto calls=WithoutRedundantUploads(trace);
    CHECK(MaterialUploads()==15 && Count(Layout)==3);
    fixture=initial;
    Reset();
    t::View v;
    v.Edge(true);
    Rewrite(v);
    CHECK(lookups==14 && MaterialUploads()==13);
    CHECK(trace==calls);
    CHECK(!std::memcmp(&fixture,&expected,sizeof(fixture)));
    CHECK(At<Index>(mat.slots[0],0x10)==0);
    CHECK(At<unsigned>(fixture.controls[0][0],8)==4);
    CHECK(At<unsigned>(fixture.controls[1][1],8)==6);
}

unsigned clears=0;
void Clear(Byte*) {++clears;}
void ResourceIdentity() {
    fixture.Init();
    auto& mat=fixture.materials[0];
    auto* dest=mat.slots[0];
    auto* src=fixture.chunks[0]+0x50;
    auto clear=&Clear;
    Put(dest,0,&clear);
    // A null object keeps the native release out of the device's deferred destruction queue.
    Put(src,8,Index{0});
    Put(src,0x18,fixture.renderer);
    t::Resource(image,mat.mat,0,src);
    t::Resource(image,mat.mat,0,src);
    CHECK(clears==0 && At<unsigned>(fixture.controls[0][0],8)==5);
    Put(src,0x20,Index{0});
    t::Resource(image,mat.mat,0,src);
    CHECK(clears==1 && At<Index>(dest,0x20)==0);
    Put(src,0x18,Index{0});
    t::Resource(image,mat.mat,0,src);
    CHECK(clears==2 && At<Index>(dest,0x18)==0);
    Put(src,8,fixture.views[0][0]);
    t::Resource(image,mat.mat,0,src);
    CHECK(At<Byte*>(dest,8)==fixture.views[0][0]);
    Put(src,0x10,Index{0});
    t::Resource(image,mat.mat,0,src);
    CHECK(At<Index>(dest,0x10)==0 && At<unsigned>(fixture.controls[0][0],8)==4);
}

void Repeat() {
    fixture.Init();
    t::View v;
    v.Edge(true);
    Reset();
    Rewrite(v);
    CHECK(lookups==14 && MaterialUploads()==10);
    initial=fixture;
    Reset();
    Native(0);
    expected=fixture;
    Trace calls;
    for(const auto& call:trace)if(call[0]!=Update || call[1]==kMatrix)calls.push_back(call);
    fixture=initial;
    Reset();
    Rewrite(v);
    CHECK(trace==calls && !std::memcmp(&fixture,&expected,sizeof(fixture)));
    CHECK(lookups==0 && MaterialUploads()==0 && Count(Update)==1);
    CHECK(allocations==0 && frees==0);
    fixture.chunks[1][0x38]^=1;
    Reset();
    Rewrite(v);
    CHECK(lookups==0 && MaterialUploads()==1);
    for(const auto& call:trace)if(call[0]==Update && call[1]!=kMatrix)CHECK(call[1]==0x2011);
    // No material commands: observe the flags before a native handler consumes them.
    for(auto& mat:fixture.materials)Put(mat.passes[0],24,Index{0});
    fixture.chunks[1][0x38]^=1;
    Reset();
    Rewrite(v);
    for(unsigned i=0;i<2;++i)for(unsigned j=0;j<5;++j)
        CHECK(fixture.materials[i].groups[j][0x48]==(i==1 && j==1 ? 1 : 0));
    Rewrite(v);
    CHECK(fixture.materials[1].groups[1][0x48]==1);
    v.Edge(true);
    Rewrite(v);
    v.Edge(false);
    Rewrite(v);
    CHECK(lookups==0);
    for(unsigned i=2;i<9;++i) {
        Put(fixture.materials[1].mat,0,fixture.defs[i].data);
        Reset();
        Rewrite(v);
        CHECK(lookups==7);
        Reset();
        Rewrite(v);
        CHECK(lookups==(i<8 ? 0u : 7u));
    }
    v.Edge(false);
    v.Edge(true);
    Reset();
    Rewrite(v);
    CHECK(lookups==14);
    Reset();
    Rewrite(v);
    CHECK(lookups==0);
}

void Hook() {
    namespace cov=crew::coverage;
    crew::scenedraw::InstallTerrain();
    auto draw=At<t::DrawFn>(image,0x1769600);
    CHECK(draw!=reinterpret_cast<t::DrawFn>(image+t::kDraw));
    fixture.Init();
    CHECK(SetEnvironmentVariableW(L"EDF6_RENDER_COVERAGE",L"6"));
    CHECK(SetEnvironmentVariableW(L"EDF6_RENDER_COVERAGE_DELAY_MS",L"0"));
    CHECK(cov::Install(true));
    CHECK(cov::hooks.installed&cov::logic::Bit(cov::logic::Find(0x10F8CE)));
    auto* context=At<ID3D11DeviceContext*>(fixture.ctx,8);
    int chain=0;
    cov::Tick(true);
    cov::World(context,true);
    cov::Present(&chain,true);
    const auto submit=[&] {
        cov::World(context,true);
        Reset();
        draw(fixture.object,fixture.ctx,1,nullptr);
        const auto& frame=cov::current.frame;
        CHECK(Count(DrawIndexed)==3 && frame.calls==Count(DrawIndexed));
        CHECK(!frame.conflict && !frame.untrusted && frame.used==1);
        const auto& row=frame.rows[0];
        CHECK(row.source==0x10F8CE && row.op==cov::Op::DrawIndexed && row.path==cov::Path::Game11 && row.count==3);
        cov::Present(&chain,true);
    };
    crew::config.sceneTerrain=1;
    submit();
    CHECK(allocations==9 && MaterialUploads()==15);
    NoteViewEdge(nullptr,nullptr,true);
    for(int enabled:{1,0,1}) {
        crew::config.sceneTerrain=enabled;
        submit();
        CHECK(allocations==(enabled ? 0u : 9u));
        CHECK(MaterialUploads()==(enabled ? 0u : 15u));
    }
    NoteViewEdge(nullptr,nullptr,false);
    submit();
    CHECK(allocations==9 && MaterialUploads()==15);
    CHECK(cov::reported==5);
    cov::World(context,true);
    std::thread worker([context]{cov::TerrainDraw(context);});
    worker.join();
    CHECK(cov::otherThread.load()==1 && !cov::current.frame.calls);
    cov::TerrainDraw(nullptr);
    CHECK(cov::current.frame.untrusted==1 && cov::current.frame.rows[0].path==cov::Path::Unknown);
    cov::Present(&chain,true);
    CHECK(!cov::Enabled() && cov::reported==6);
    cov::TerrainDraw(context);
    CHECK(!cov::current.frame.calls && cov::RestoreStopped());
    CHECK(t::Matches(image));
}
}

int main(int argc,char** argv) {
    if(argc<2 || !*argv[1])return 77;
    image=reinterpret_cast<Byte*>(LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
    if(!image){std::printf("EDF.dll mapping failed: %lu\n",GetLastError());return 1;}
    const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+At<unsigned>(image,0x3C));
    CHECK(pe->FileHeader.TimeDateStamp==0x678CCB46 && pe->OptionalHeader.SizeOfImage==0x22CE000);
    if(failures)return 1;
    Fingerprints();
    CHECK(Import(0x1756050,&std::memcmp) && Import(0x1756058,&std::memcpy) &&
          Import(0x17562D0,Free) && Import(0x1756300,Allocate));
    if(failures)return 1;
    for(unsigned pass:{0u,1u,3u,2u,5u})Compare(pass);
    Compare(1,1);
    Compare(0,6);
    Compare(3,-1,true);
    ObjectSnapshot();
    DifferentChunks();
    ResourceIdentity();
    Repeat();
    Hook();
    std::printf("checks=%d failures=%d\n",checks,failures);
    return failures ? 1 : 0;
}
