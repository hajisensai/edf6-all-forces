// Included by terrain_destruct.cpp. Observe the *existing* model build
// and holder callbacks only while the map loads. Independently bounded
// inputs and output; nothing here triggers a load or a GPU transfer.
namespace raycache {
namespace geo=gpufx::worldgeo;
using Piece=geo::IndexedPiece;
struct Pending {
    std::vector<Piece> pieces;
    std::wstring key;
    std::size_t vertices=0,indices=0;
    unsigned serial=0,working=0;
    bool invalid=false,binding=false;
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
    std::vector<GroundMesh> terrain;
    std::size_t vertices=0,indices=0,submitted=0,holders=0;
    std::size_t copiedVertices=0,copiedIndices=0,copiedMeshes=0,firstHolderMeshes=0;
    unsigned serial=0,working=0,skippedGround=0,oversized=0,stageSkips=0,burstSkips=0,fineOnly=0;
    unsigned namesSeen=0,retired=0,invalid=0,capSkips=0,waits=0;
    double copyMs=0,spentMs=0,lastName=-1,firstRequest=-1;
    bool closed=false,render=false;
    explicit Builder(std::uint64_t stamp,bool rays):shapes(std::make_shared<geo::Shapes>()),render(rays) {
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

void Begin(std::uint64_t stamp,bool render=true) noexcept {
    const std::lock_guard<std::mutex> guard(change);
    capturing=false;
    const auto old=std::atomic_load(&published);
    if(old && old->late)old->late->retired.store(true,std::memory_order_release);
    try {
        auto start=stamp ? std::make_shared<Builder>(stamp,render) : nullptr;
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
    if(!lock.owns_lock() || build->closed)return {};
    const double now=NowMs();
    if(build->firstRequest<0)build->firstRequest=now;
    // A first visible building can precede the archive's warm pass. Let
    // that pass finish, without blocking simulation or waiting forever
    // on streamed scenes that never create local model holders.
    if(build->working || (now-build->firstRequest<1500.0 &&
       (!build->namesSeen || now-build->lastName<100.0))) {
        ++build->waits;
        return {};
    }
    const std::unique_lock<std::mutex> guard(change,std::try_to_lock);
    if(!guard.owns_lock() || build!=std::atomic_load(&collecting))return {};
    build->closed=true;
    capturing=false;
    if(build->render && (build->capSkips || build->burstSkips) &&
       build->vertices<geo::kMaxVertices && build->indices<geo::kMaxIndices && build->submitted<16384) {
        try {
            auto late=std::make_shared<geo::DeferredSurfaces>();
            late->roomVertices=geo::kMaxVertices-build->vertices;
            late->roomIndices=geo::kMaxIndices-build->indices;
            late->roomPieces=16384-build->submitted;
            build->shapes->late=std::move(late);
        } catch(...) {} // the primary immutable binding is always available
    }
    std::shared_ptr<const geo::Shapes> immutable=build->shapes;
    std::atomic_store(&published,immutable);
    std::atomic_store(&collecting,std::shared_ptr<Builder>{});
    if(Cfg().debug) {
        Log("GPUFX DXR map surfaces: %zu named, %zu vertices, %zu indices, %zu meshes, %.3f ms decoded, %zu physical models, fineOnly=%u",
            immutable->names.size(),build->vertices,build->indices,build->submitted,build->spentMs,immutable->physical.size(),build->fineOnly);
        Log("GPUFX DXR map load: %zu/%zu meshes before first holder/total (%.2f ms copied), holders %zu/%u, pending %zu, retired %u, skipped terrain/size/stage/burst/cap/bad %u/%u/%u/%u/%u/%u, snapshot retries %u",
            build->firstHolderMeshes,build->copiedMeshes,build->copyMs,build->holders,build->namesSeen,
            build->pending.size(),build->retired,build->skippedGround,build->oversized,build->stageSkips,
            build->burstSkips,build->capSkips,build->invalid,build->waits);
    }
    return immutable;
}
void Drop(const void* res) noexcept {
    if(auto* active=geo::streamedLoad){active->Gone(res);return;}
    if(!capturing.load(std::memory_order_acquire))return;
    const auto build=std::atomic_load(&collecting);
    if(!build)return;
    std::lock_guard<std::mutex> lock(build->lock);
    if(build->pending.erase(res))++build->retired;
}
// Called under build.lock. Finish from either callback if the final CPU
// copy overlaps holder creation, always using our own data outside the
// lock. The resource serial rejects a concurrent teardown/address reuse.
void Bind(Builder& build,const void* res,std::unique_lock<std::mutex>& lock) {
    const auto it=build.pending.find(res);
    if(it==build.pending.end())return;
    auto& item=it->second;
    if(item.working || item.key.empty() || item.binding)return;
    ++build.holders;
    if(item.invalid || item.pieces.empty()){build.pending.erase(it);return;}
    bool render=build.render;
    if(render && geo::LargeBurst(build.holders-1,build.vertices+item.vertices,build.indices+item.indices,item.vertices,item.indices)) {
        ++build.burstSkips;render=false;
    }
    if(render && (build.copyMs+build.spentMs>=65.0 || item.pieces.size()>16384-build.submitted ||
       item.vertices>geo::kMaxVertices-build.vertices || item.indices>geo::kMaxIndices-build.indices)) {
        ++build.capSkips;render=false;
    }
    if(render) {
        build.vertices+=item.vertices;build.indices+=item.indices;build.submitted+=item.pieces.size();
    }
    auto pieces=std::move(item.pieces);
    const auto serial=item.serial;
    item.binding=true;++build.working;
    lock.unlock();
    const double start=NowMs();
    geo::Surface surface;
    try {
        geo::FineFaces fine;
        if(render)for(const auto& p:pieces)if(!surface.Add(p.vertices,p.indices.data(),p.indices.size(),p.strip,&fine)) {
            surface.invalid=true;break;
        }
        surface.Finish(&fine);
    } catch(...) {surface.invalid=true;}
    const double delta=NowMs()-start;
    lock.lock();
    --build.working;build.spentMs+=delta;
    const auto current=build.pending.find(res);
    if(current==build.pending.end() || current->second.serial!=serial || build.closed)return;
    if(!current->second.invalid && build.shapes->physical.size()<geo::kResources) {
        auto inserted=build.shapes->physical.try_emplace(current->second.key,std::move(pieces));
        if(!inserted.second)inserted.first->second.clear(); // ambiguous binding
    }
    if(surface.invalid || current->second.invalid)++build.invalid;
    else if(!surface.faces.empty() && build.shapes->names.size()<geo::kResources) {
        auto& names=build.shapes->names;
        const auto inserted=names.try_emplace(current->second.key,std::move(surface));
        if(!inserted.second)inserted.first->second.invalid=true; // ambiguous resource name
        else if(inserted.first->second.FineOnly())++build.fineOnly;
    }
    build.pending.erase(current);
}
void Name(const void* res,const wchar_t* name) noexcept {
    if(auto* active=geo::streamedLoad) {
        wchar_t key[128]{};
        if(active->Reading()) {
            if(!res || !name)++active->nullHolder;
            else if(geo::ListName(name,key))active->Hold(res,key);
            else ++active->badName;
        }
        return;
    }
    if(!capturing.load(std::memory_order_acquire))return;
    try {
        const auto build=std::atomic_load(&collecting);
        if(!build || !res || !name)return;
        wchar_t key[128]{};
        if(!geo::ListName(name,key))return;
        std::unique_lock<std::mutex> lock(build->lock);
        if(build->closed)return;
        if(!build->namesSeen)build->firstHolderMeshes=build->copiedMeshes;
        ++build->namesSeen;build->lastName=NowMs();
        const auto it=build->pending.find(res);
        if(it==build->pending.end() || !it->second.key.empty())return;
        it->second.key=key;
        Bind(*build,res,lock);
    } catch(...) {}
}
// This is the same header and element contract CopyBlock checks for
// deformable terrain. The raw pointers are read solely within this call.
bool Copy(const unsigned char* hdr,std::uint32_t nv,std::uint32_t ni,Piece& out) {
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
    out.vertices.resize(nv);
    if(position.format==mdb::kHalf4) {
        for(unsigned i=0;i<nv;++i) {
            float v[4]{};
            if(!mdb::Read(vb+i*stride,position,v))return false;
            out.vertices[i]=geo::Point(v);
        }
    } else {
        static_assert(sizeof(geo::Vec3)==12);
        for(unsigned i=0;i<nv;++i)std::memcpy(&out.vertices[i],vb+i*stride+position.offset,12);
    }
    out.indices.resize(ni);
    std::memcpy(out.indices.data(),ib,ni*std::size_t(2));
    out.strip=hdr[0]!=0;
    return true;
}
void Capture(const void* res,const unsigned char* hdr) noexcept {
    if(auto* active=geo::streamedLoad) {
        if(active->Reading()) {
            if(!res || !Readable(hdr,kMdbHeader)){active->FailedHeader(res);return;}
            const auto nv=Rd<std::uint32_t>(hdr,0x14),ni=Rd<std::uint32_t>(hdr,0x20);
            active->Mesh(res,nv,ni,hdr[2]<=1,[&](Piece& out){return Copy(hdr,nv,ni,out);});
        }
        return;
    }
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
            if(!build->pending.count(res) && build->pending.size()+build->shapes->physical.size()>=geo::kResources) {
                ++build->stageSkips;return;
            }
            auto& item=build->pending[res];
            if(item.invalid)return;
            // Multi-weight skinning does not describe a rigid building.
            if(terrain || hdr[2]>1 || item.binding || !nv || ni<3 ||
               nv>geo::kResourceVertices-item.vertices || ni>geo::kResourceIndices-item.indices) {
                if(terrain)++build->skippedGround;
                else ++build->oversized;
                item.invalid=true;item.pieces.clear();return;
            }
            if(build->copiedMeshes>=geo::kStageMeshes ||
               nv>geo::kStageVertices-build->copiedVertices || ni>geo::kStageIndices-build->copiedIndices) {
                ++build->stageSkips;item.invalid=true;item.pieces.clear();return;
            }
            if(!item.serial)item.serial=++build->serial;
            serial=item.serial;
            item.vertices+=nv;item.indices+=ni;++item.working;++build->working;
            build->copiedVertices+=nv;build->copiedIndices+=ni;++build->copiedMeshes;
        }
        const double begin=NowMs();
        Piece next;
        bool copied=false;
        try {copied=Copy(hdr,nv,ni,next);} catch(...) {}
        const double delta=NowMs()-begin;
        std::unique_lock<std::mutex> lock(build->lock);
        --build->working;build->copyMs+=delta;
        if(build->closed)return;
        const auto it=build->pending.find(res);
        if(it==build->pending.end() || it->second.serial!=serial)return;
        auto& item=it->second;
        --item.working;
        if(!copied){item.invalid=true;++build->invalid;}
        if(!item.invalid) {
            try {item.pieces.push_back(std::move(next));}
            catch(...) {item.invalid=true;}
        }
        if(!item.key.empty())Bind(*build,res,lock);
    } catch(...) {}
}
}  // namespace raycache
