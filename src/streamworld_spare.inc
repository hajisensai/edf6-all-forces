// Included under streamworld.cpp's lock. The isolated support probe
// never replaces a live tile, moves an actor, or changes the edit table.
namespace reservefloor {
namespace ms=mapspawn;
namespace hf=sw::spare;
struct Tile {
    sw::BlockKey key{};
    ms::Shared body{};
    hf::Binding binding{};
    float elevation=0;
    int encoding=0;
    std::uint16_t centre=0;
    bool retired=false;
};
struct Run {
    Tile a,b;
    ULONGLONG since=0;
    unsigned epoch=0,phase=0;
    bool finished=false;
} run;

bool Code() noexcept {
    for(const auto& s:hf::code)if(!Matches(s.entry,s.head,sizeof s.head))return false;
    return true;
}
void LetGo(void* p) noexcept {
    if(p)reinterpret_cast<void(__fastcall*)(void*)>(image+hf::kRelease)(p);
}
bool Handle(const ms::Shared& handle) noexcept {
    return handle.ptr && Readable(handle.ptr,0x20) && handle.ctrl && Readable(handle.ctrl,16,true) && ms::Alive(handle.ctrl);
}
// Return a fresh 257x257 COMPOSITE shape. The geometry ctor copies its
// input hkArray. Seed the tree with the full u16 range before restoring
// the two real samples and refitting, so later craters cannot saturate it.
unsigned char* Shape(const std::vector<std::uint16_t>& q,std::uint16_t*& storage) {
    struct Input {const std::uint16_t* data;int count;std::uint32_t capacity;};
    static_assert(sizeof(Input)==16);
    if(q.size()!=hf::kSamplesTotal)return nullptr;
    const Input input{q.data(),static_cast<int>(q.size()),0x80000000u|hf::kSamplesTotal};
    using Allocate=unsigned char*(__fastcall*)(int);
    using Geometry=unsigned char*(__fastcall*)(void*,int,int,float,float,const Input*,const Input*);
    using MakeShape=void*(__fastcall*)(unsigned char**,void*,const float*,unsigned,void*);
    auto* p=reinterpret_cast<Allocate>(image+hf::kAllocate)(0x50);
    if(!p)return nullptr;
    auto* geom=reinterpret_cast<Geometry>(image+hf::kGeometry)(p,sw::kSamples,sw::kSamples,sw::kHeightScale,sw::kHeightOffset,&input,nullptr);
    if(geom!=p || !Readable(geom,0x50) || At<const void*>(geom,0)!=image+kFieldGeomVtbl ||
       At<int>(geom,kGeomStorageSize)!=static_cast<int>(q.size()) || At<int>(geom,kGeomResX)!=sw::kSamples ||
       At<int>(geom,kGeomResZ)!=sw::kSamples || At<float>(geom,kGeomScale)!=sw::kHeightScale ||
       At<float>(geom,kGeomOffset)!=sw::kHeightOffset) {
        LetGo(geom);return nullptr;
    }
    auto* const samples=At<std::uint16_t*>(geom,kGeomStorage);
    if(!samples || samples==q.data() || !Readable(samples,q.size()*2,true) || std::memcmp(samples,q.data(),q.size()*2)) {
        LetGo(geom);return nullptr;
    }
    samples[0]=0;samples[q.size()-1]=65535;
    alignas(16) const float scale[4]={float(sw::kCell),1.f,float(sw::kCell),1.f};
    unsigned char* shape=nullptr;
    reinterpret_cast<MakeShape>(image+hf::kHeightShape)(&shape,geom,scale,3,nullptr);
    // 0xDFBF80 took its own geometry reference. Never retain a pointer
    // into the input vector or the source tile.
    LetGo(geom);
    if(!shape || !Readable(shape,0xC0) || At<const void*>(shape,0)!=image+hf::kShapeVtbl ||
       shape[0x18]!=13 || shape[0x19]!=3 || At<const void*>(shape,kShapeGeom)!=geom ||
       !At<const void*>(shape,0x50) || At<int>(shape,kShapeIntSizeX)!=sw::kCells ||
       At<int>(shape,kShapeIntSizeX+4)!=sw::kCells || At<float>(shape,kShapeIntToFloat)!=scale[0] ||
       At<float>(shape,kShapeIntToFloat+4)!=scale[1] || At<float>(shape,kShapeIntToFloat+8)!=scale[2]) {
        LetGo(shape);return nullptr;
    }
    samples[0]=q.front();samples[q.size()-1]=q.back();
    reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(shape,0,0,sw::kCells,sw::kCells);
    storage=samples;
    return shape;
}

// Use the source terrain body's strong material and motion-property
// handles (0x11B0580, +0xD0/+0xE0). The descriptor and the resulting
// world body hold independent references, as in 0x17D2A0/0x11AC750.
bool Create(Tile& t,sw::BlockKey key,int encoding=0) {
    if(t.body.ctrl || !Code() || KeyLive(key) || !sw::InWindow(CurrentWindow(),key))return false;
    auto* const world=Holder();
    if(!world)return false;
    const Block* source=nullptr;
    const unsigned char* native=nullptr;
    for(const Block& b:blocks)if(b.live && b.resolved) {
        std::uint32_t id=0;
        if(!BodyLive(b.body,world,&id) || id!=b.bodyId)continue;
        const auto* raw=HkBody(world,id);
        if(raw && (At<std::uint32_t>(raw,kBodyFlags)&1u) && (At<std::uint32_t>(raw,0x8C)&31u)==17u) {
            source=&b;native=raw;break;
        }
    }
    if(!source || !native){Log("SWRESERVE no eligible static pool donor");return false;}
    const auto mat=At<ms::Shared>(source->body,0xD0),motion=At<ms::Shared>(source->body,0xE0);
    const auto material=At<std::uint16_t>(native,0x8A);
    const auto filter=At<std::uint32_t>(native,0x8C);
    const auto quality=native[0x89];
    auto* const sys=At<unsigned char*>(image,kHavokGlobal);
    Log("SWRESERVE donor id=%u material=%u quality=%u filter=%u world=%d mat_handle=%d motion_handle=%d",
        source->bodyId,material,quality,filter,sys && At<const void*>(source->body,kGameBodyOwner)==sys+0x10 ? 1 : 0,
        Handle(mat) ? 1 : 0,Handle(motion) ? 1 : 0);
    if(!sys || At<const void*>(source->body,kGameBodyOwner)!=sys+0x10 || !Handle(mat) || !Handle(motion) ||
       material==0xffff || At<std::uint16_t>(mat.ptr,0x18)!=material || quality==0xff)return false;
    std::vector<std::uint16_t> q;
    const auto faults=sw::site::Earth::Failures();
    hf::Grid(*edits,key,origin.y,q);
    if(faults!=sw::site::Earth::Failures() || !hf::ChooseFrame(q,encoding)) {
        Log("SWRESERVE grid unavailable x=%d z=%d encoding=%d",key.x,key.z,encoding);
        return false;
    }
    Flush();
    std::uint16_t* samples=nullptr;
    Log("SWRESERVE geometry x=%d z=%d samples=%zu",key.x,key.z,q.size());
    auto* const shape=Shape(q,samples);
    if(!shape){Log("SWRESERVE height shape failed its readback");return false;}
    Log("SWRESERVE shape type=%u dispatch=%u cols=%d rows=%d",shape[0x18],shape[0x19],
        At<int>(shape,kShapeIntSizeX),At<int>(shape,kShapeIntSizeX+4));
    t.key=key;t.encoding=encoding;
    t.elevation=static_cast<float>(sw::kBodyY+edits->BlockLift(key)+double(encoding)*sw::kHeightScale);
    t.centre=q[128*sw::kSamples+128];
    alignas(16) unsigned char info[0x400]{};
    reinterpret_cast<void*(__fastcall*)(void*)>(image+hf::kInfo)(info);
    Put<void*>(info,0x10,shape);         // the shape factory's reference belongs to hknpBodyCinfo
    reinterpret_cast<void(__fastcall*)(void*)>(image+hf::kRetain)(shape);
    Put<void*>(info,0x1A0,shape);        // the descriptor's other reference
    Put<std::uint32_t>(info,0x20,filter);Put<std::uint16_t>(info,0x24,0xffff);
    info[0x26]=quality;info[0x38]=0;      // fixed
    const float at[4]={float(sw::BlockOriginX(key)-origin.x),t.elevation,float(sw::BlockOriginZ(key)-origin.z),1.f};
    const float unit[4]={0.f,0.f,0.f,1.f};
    std::memcpy(info+0x40,at,16);std::memcpy(info+0x50,unit,16);
    Put<float>(info,0x80,150.f);
    InterlockedIncrement(ms::Uses(mat.ctrl));InterlockedIncrement(ms::Uses(motion.ctrl));
    std::memcpy(info+0x180,&mat,sizeof mat);std::memcpy(info+0x190,&motion,sizeof motion);
    using MakeBody=ms::Shared*(__fastcall*)(void*,ms::Shared*,void*);
    reinterpret_cast<MakeBody>(image+hf::kBody)(sys+0x10,&t.body,info);
    LetGo(At<void*>(info,0x1A0));
    ms::DropStrong(motion.ctrl);ms::DropStrong(mat.ctrl);
    LetGo(At<void*>(info,0xC8));
    reinterpret_cast<void(__fastcall*)(void*)>(image+hf::kStringDtor)(info+0xC0);
    reinterpret_cast<void(__fastcall*)(void*)>(image+hf::kInfoDtor)(info+0x10);
    if(!t.body.ptr || !t.body.ctrl)return false;
    const auto id=ms::BodyId(t.body.ptr);
    t.binding={world,shape,samples,id,filter,material,quality};
    Log("SWRESERVE made x=%d z=%d body=%u source=%u material=%u quality=%u filter=%u distinct=%d",
        key.x,key.z,id,source->bodyId,material,quality,filter,samples!=source->storage ? 1 : 0);
    return id!=source->bodyId && samples!=source->storage;
}

bool Valid(const Tile& t,bool requireAdded=true) noexcept {
    const auto* const world=Holder();
    if(!world || world!=t.binding.world || !t.body.ptr || !t.body.ctrl || !ms::Alive(t.body.ctrl))return false;
    auto* const handle=static_cast<unsigned char*>(t.body.ptr);
    if(!Readable(handle,0x108) || At<std::uint32_t>(handle,kGameBodyId)!=t.binding.id)return false;
    const auto* owner=At<const unsigned char*>(handle,kGameBodyOwner);
    if(!owner || !Readable(owner+kOwnerHolder,8) || At<const void*>(owner,kOwnerHolder)!=world)return false;
    const auto* const raw=HkBody(world,t.binding.id);
    if(!raw || !(At<std::uint32_t>(raw,kBodyFlags)&1u) || (requireAdded && !raw[0x88]))return false;
    auto* const shape=At<unsigned char*>(raw,kBodyShape);
    if(!shape || shape!=t.binding.shape || !Readable(shape,0xC0) || At<const void*>(shape,0)!=image+hf::kShapeVtbl)return false;
    const auto* const geom=At<const unsigned char*>(shape,kShapeGeom);
    if(!geom || !Readable(geom,0x50) || At<const void*>(geom,0)!=image+kFieldGeomVtbl ||
       At<int>(geom,kGeomStorageSize)!=int(hf::kSamplesTotal))return false;
    return t.binding.Matches({world,shape,At<const void*>(geom,kGeomStorage),At<std::uint32_t>(raw,kBodyId),
                              At<std::uint32_t>(raw,0x8C),At<std::uint16_t>(raw,0x8A),raw[0x89]});
}
bool Release(Tile& t) noexcept {
    if(!t.body.ctrl)return true;
    if(!Valid(t,false)) {
        Log("SWRESERVE refusing stale body release id=%u",t.binding.id);
        return false;
    }
    Flush();
    const auto owner=t.body;
    t.body={};t.retired=true;
    ms::DropStrong(owner.ctrl);
    return true;
}
void Clear() noexcept {
    Release(run.a);Release(run.b);
    run={};
}
bool Ray(const Tile& t,float& error) noexcept {
    if(!Valid(t) || KeyLive(t.key))return false;
    const float x=float(sw::BlockCentreX(t.key)-origin.x),z=float(sw::BlockCentreZ(t.key)-origin.z);
    const float y=t.elevation+sw::Dequantize(t.centre);
    const float high[3]={x,y+8.f,z},low[3]={x,y-8.f,z};
    float found[3];
    const auto id=RayBody(high,low,found);
    if(id!=t.binding.id)return false;
    error=std::abs(y-found[1]);
    return error<=.02f;
}
bool Gone(const Tile& t) noexcept {
    if(!t.retired || Holder()!=t.binding.world)return false;
    const auto* raw=HkBody(Holder(),t.binding.id);
    if(raw && At<std::uint32_t>(raw,kBodyId)==t.binding.id)return false;
    const float x=float(sw::BlockCentreX(t.key)-origin.x),z=float(sw::BlockCentreZ(t.key)-origin.z);
    const float y=t.elevation+sw::Dequantize(t.centre);
    const float high[3]={x,y+8.f,z},low[3]={x,y-8.f,z};
    float found[3];
    return RayBody(high,low,found)!=t.binding.id;
}
bool Begin() noexcept {
    Clear();
    if(InSession() || !Cfg().debug || !OnlineHostOnly())return false;
    run.since=GameMs();run.epoch=originEpoch;
    try {
        if(!Create(run.a,{12,-35}) || !Create(run.b,{13,-35}) || run.a.binding.shape==run.b.binding.shape ||
           run.a.binding.samples==run.b.binding.samples || run.a.binding.id==run.b.binding.id) {
            Clear();return false;
        }
    } catch(...) {Clear();return false;}
    run.phase=1;
    return true;
}
bool Step() noexcept {
    if(run.finished)return true;
    if(!run.phase || InSession() || !OnlineHostOnly())return false;
    const auto now=GameMs();
    float a=0,b=0;
    if(run.phase==1) {
        if(!Ray(run.a,a) || !Ray(run.b,b)) {
            if(now-run.since<=3000)return true;
            Log("SWRESERVE contact timeout a=%d b=%d added_a=%d added_b=%d gap_a=%.5f gap_b=%.5f",
                Valid(run.a,false),Valid(run.b,false),HavokBodyAdded(run.a.binding.id),HavokBodyAdded(run.b.binding.id),a,b);
            return false;
        }
        Log("SWRESERVE ready epoch=%u first=%u second=%u gap_a=%.5f gap_b=%.5f",originEpoch,run.a.binding.id,run.b.binding.id,a,b);
        // Modify one private height sample only. Its neighbour and the
        // ordinary floor must retain their own storage and shape.
        if(run.a.centre<32 || !Valid(run.a) || !Readable(run.a.binding.samples,hf::kSamplesTotal*2,true))return false;
        Flush();
        auto* storage=static_cast<std::uint16_t*>(const_cast<void*>(run.a.binding.samples));
        run.a.centre=static_cast<std::uint16_t>(run.a.centre-32);
        storage[128*sw::kSamples+128]=run.a.centre;
        reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(const_cast<void*>(run.a.binding.shape),127,127,129,129);
        reinterpret_cast<RebuildFn>(image+kRebuildBody)(Holder()+kWriteIface,run.a.binding.id,0);
        run.phase=2;run.since=now;
    } else if(run.phase==2) {
        if(!Ray(run.a,a) || !Ray(run.b,b))return now-run.since<=2000;
        if(originEpoch==run.epoch)return true;
        Log("SWRESERVE shifted epoch=%u first=%u second=%u gap_a=%.5f gap_b=%.5f",originEpoch,run.a.binding.id,run.b.binding.id,a,b);
        if(!Release(run.a))return false;
        run.phase=3;run.since=now;
    } else if(run.phase==3) {
        if(!Gone(run.a))return now-run.since<=2000;
        if(!Ray(run.b,b) || !Release(run.b))return false;
        run.phase=4;run.since=now;
    } else if(run.phase==4) {
        if(!Gone(run.b))return now-run.since<=2000;
        Log("SWRESERVE done epoch=%u first=%u second=%u retired=2",originEpoch,run.a.binding.id,run.b.binding.id);
        run.finished=true;
    }
    return true;
}
} // namespace reservefloor
