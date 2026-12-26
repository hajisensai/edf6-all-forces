// Included by terrain_destruct.cpp. Observe the *existing* model build
// and holder callbacks only while the map loads. Independently bounded
// inputs and output; nothing here triggers a load or a GPU transfer.
namespace raycache {
namespace geo=gpufx::worldgeo;
struct Pending {
    geo::Surface model;
    std::size_t vertices=0,indices=0;
    unsigned serial=0,working=0;
};
struct GroundMesh {
    std::uint32_t vertices,indices,stride;
    bool operator<(const GroundMesh& b) const noexcept {
        if(vertices!=b.vertices)return vertices<b.vertices;
        if(indices!=b.indices)return indices<b.indices;
        return stride<b.stride;
    }
};
struct Builder {
    std::mutex lock;
    std::shared_ptr<geo::Shapes> shapes;
    std::unordered_map<const void*,Pending> pending;
    // If a model's first mesh missed a speculative budget, its later
    // pieces cannot become a seemingly complete model after a holder.
    std::unordered_set<const void*> incomplete;
    std::vector<GroundMesh> terrain;
    std::size_t vertices=0,indices=0,submitted=0,holders=0;
    unsigned serial=0,working=0,skippedGround=0,oversized=0,deferred=0,burstSkips=0;
    double spentMs=0;
    bool closed=false,seenHolder=false;
    explicit Builder(std::uint64_t stamp):shapes(std::make_shared<geo::Shapes>()) {
        shapes->stamp=stamp;
        const auto map=CurrentDestruct();
        if(!map || map->hash!=stamp)return;
        // Only reject large known ground meshes. Shared counts for small
        // repeated quads (doors and windows) are not discriminating.
        for(const auto& mesh:map->meshes)if(mesh.verts>=2048)
            terrain.push_back({mesh.verts,mesh.indices,mesh.stride});
        std::sort(terrain.begin(),terrain.end());
    }
};
std::shared_ptr<Builder> collecting;
std::shared_ptr<const geo::Shapes> published;
std::atomic<bool> capturing{false};
std::mutex change;

void Begin(std::uint64_t stamp) noexcept {
    const std::lock_guard<std::mutex> guard(change);
    capturing=false;
    try {
        auto start=stamp ? std::make_shared<Builder>(stamp) : nullptr;
        std::atomic_store(&collecting,start);
        std::atomic_store(&published,std::shared_ptr<const geo::Shapes>{});
        capturing=!!start;
    } catch(...) {
        std::atomic_store(&collecting,std::shared_ptr<Builder>{});
        std::atomic_store(&published,std::shared_ptr<const geo::Shapes>{});
    }
}
std::shared_ptr<const geo::Shapes> Snapshot(std::uint64_t stamp) {
    if(!stamp)return {};
    const auto snapshot=std::atomic_load(&published);
    if(snapshot && snapshot->stamp==stamp)return snapshot;
    const auto build=std::atomic_load(&collecting);
    if(!build || build->shapes->stamp!=stamp)return {};
    // No waiting for a loading worker if a view already needs a snapshot.
    std::unique_lock<std::mutex> lock(build->lock,std::try_to_lock);
    if(!lock.owns_lock() || build->closed || build->working)return {};
    const std::unique_lock<std::mutex> guard(change,std::try_to_lock);
    if(!guard.owns_lock() || build!=std::atomic_load(&collecting))return {};
    build->closed=true;
    capturing=false;
    std::shared_ptr<const geo::Shapes> immutable=build->shapes;
    std::atomic_store(&published,immutable);
    std::atomic_store(&collecting,std::shared_ptr<Builder>{});
    if(Cfg().debug)Log("GPUFX DXR map surfaces: %zu named, %zu vertices, %zu indices, %zu meshes, %.3f ms decoded, %u terrain and %u oversized resources skipped, %u pre-map meshes deferred, %u large models skipped during bursts",
                       immutable->names.size(),build->vertices,build->indices,build->submitted,build->spentMs,
                       build->skippedGround,build->oversized,build->deferred,build->burstSkips);
    return immutable;
}
void Drop(const void* res) noexcept {
    if(!capturing.load(std::memory_order_acquire))return;
    const auto build=std::atomic_load(&collecting);
    if(!build)return;
    std::lock_guard<std::mutex> lock(build->lock);
    build->pending.erase(res);
    build->incomplete.erase(res);
}
void Name(const void* res,const wchar_t* name) noexcept {
    if(!capturing.load(std::memory_order_acquire))return;
    try {
        const auto build=std::atomic_load(&collecting);
        if(!build || !res || !name)return;
        wchar_t key[128]{};
        if(!geo::ListName(name,key))return;
        std::lock_guard<std::mutex> lock(build->lock);
        if(build->closed)return;
        // This callback belongs to the map's holder constructor even
        // when the first model was too large or its mesh was deferred.
        build->seenHolder=true;
        if(build->incomplete.erase(res))return;
        const auto it=build->pending.find(res);
        if(it==build->pending.end())return;
        ++build->holders;
        auto& item=it->second;
        if(!item.working && !item.model.invalid && !item.model.faces.empty() && build->shapes->names.size()<geo::kResources) {
            item.model.Finish();
            auto& names=build->shapes->names;
            const auto inserted=names.try_emplace(key,std::move(item.model));
            if(!inserted.second)inserted.first->second.invalid=true; // ambiguous resource name
        }
        build->pending.erase(it);
    } catch(...) {}
}
// This is the same header and element contract CopyBlock checks for
// deformable terrain. The raw pointers are read solely within this call.
bool Decode(const unsigned char* hdr,std::uint32_t nv,std::uint32_t ni,geo::Surface& out) {
    namespace mdb=terraindig::mdb;
    const auto stride=Rd<std::uint16_t>(hdr,0x10),count=Rd<std::uint16_t>(hdr,0x12);
    if(!stride || stride>1024 || !count || count>32 || hdr[0]>1)return false;
    const auto* layout=hdr+Rd<std::int32_t>(hdr,0x0c);
    const auto* vb=hdr+Rd<std::int32_t>(hdr,0x1c);
    const auto* ib=hdr+Rd<std::int32_t>(hdr,0x24);
    if(!Readable(layout,std::size_t(count)*16) || !Readable(vb,std::size_t(nv)*stride) ||
       !Readable(ib,std::size_t(ni)*2))return false;
    mdb::Elem position{};
    for(unsigned i=0;i<count;++i) {
        const auto* elem=layout+16*i;
        if(Rd<std::uint32_t>(elem,8))continue;
        const char* name=reinterpret_cast<const char*>(elem+Rd<std::int32_t>(elem,0xc));
        if(!Readable(name,9) || name[8] || mdb::RoleOf(name)!=mdb::kPosition)continue;
        position={Rd<std::uint32_t>(elem,0),Rd<std::uint32_t>(elem,4),mdb::kPosition};
        break;
    }
    if((position.format!=mdb::kFloat3 && position.format!=mdb::kFloat4 && position.format!=mdb::kHalf4) ||
       position.offset>=stride || mdb::Size(position.format)>stride-position.offset)return false;
    std::vector<geo::Vec3> vertices(nv);
    for(unsigned i=0;i<nv;++i) {
        float v[4]{};
        if(!mdb::Read(vb+i*stride,position,v))return false;
        vertices[i]=geo::Point(v);
    }
    std::vector<std::uint16_t> indices(ni);
    std::memcpy(indices.data(),ib,ni*std::size_t(2));
    return out.Add(vertices,indices.data(),ni,hdr[0]!=0);
}
void Capture(const void* res,const unsigned char* hdr) noexcept {
    if(!capturing.load(std::memory_order_acquire))return;
    try {
        const auto build=std::atomic_load(&collecting);
        if(!build || !res || !Readable(hdr,kMdbHeader))return;
        const auto nv=Rd<std::uint32_t>(hdr,0x14),ni=Rd<std::uint32_t>(hdr,0x20);
        const GroundMesh mesh{nv,ni,Rd<std::uint16_t>(hdr,0x10)};
        const bool terrain=nv>=2048 && std::binary_search(build->terrain.begin(),build->terrain.end(),mesh);
        unsigned serial=0;
        {
            std::lock_guard<std::mutex> lock(build->lock);
            if(build->closed)return;
            if(build->incomplete.count(res))return;
            // An early asset burst on the mission's workers can exhaust
            // the entire budget before the first named model (NW_RINKAI02).
            // Keep the first small resource but bound all unnamed work.
            if(!build->seenHolder && (build->vertices+nv>geo::kAnonymousVertices ||
                build->indices+ni>geo::kAnonymousIndices || build->pending.size()>=geo::kAnonymousSlots ||
                build->spentMs>=8.0 || build->submitted>=512)) {
                const auto old=build->pending.find(res);
                if(old!=build->pending.end())old->second.model.invalid=true;
                else if(build->incomplete.size()<geo::kResources)build->incomplete.insert(res);
                ++build->deferred;
                return;
            }
            if(!build->pending.count(res) && build->pending.size()+build->shapes->names.size()>=geo::kResources)return;
            auto& item=build->pending[res];
            if(item.model.invalid)return;
            if(terrain || !nv || ni<3 || nv>geo::kResourceVertices-item.vertices || ni>geo::kResourceIndices-item.indices) {
                if(terrain)++build->skippedGround;
                else ++build->oversized;
                item.model.invalid=true;
                return;
            }
            if(geo::LargeBurst(build->holders,build->vertices+nv,build->indices+ni,item.vertices+nv,item.indices+ni)) {
                ++build->burstSkips;
                item.model.invalid=true;
                return;
            }
            // Never publish a prefix of a model as if the complete mesh
            // had been validated. Other smaller resources may still fit.
            if(build->spentMs>=65.0 || build->submitted>=16384 || nv>geo::kMaxVertices-build->vertices ||
               ni>geo::kMaxIndices-build->indices) {
                item.model.invalid=true;
                return;
            }
            if(!item.serial)item.serial=++build->serial;
            serial=item.serial;
            item.vertices+=nv;item.indices+=ni;++item.working;++build->working;
            build->vertices+=nv;build->indices+=ni;++build->submitted;
        }
        const double begin=NowMs();
        geo::Surface next;
        try {next.invalid=!Decode(hdr,nv,ni,next);}
        catch(...) {next.invalid=true;}
        const double delta=NowMs()-begin;
        std::lock_guard<std::mutex> lock(build->lock);
        --build->working;
        if(build->closed)return;
        build->spentMs+=delta;
        const auto it=build->pending.find(res);
        if(it==build->pending.end() || it->second.serial!=serial)return; // retired or recycled while decoding
        auto& item=it->second;
        --item.working;
        if(!item.model.invalid) {
            try {item.model.Include(next);}
            catch(...) {item.model.invalid=true;}
        }
    } catch(...) {}
}
}  // namespace raycache
