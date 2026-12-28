// The loader has already published an immutable EarthRange snapshot.
// Bind at most one installed building survey at any location. Keep its
// original template bytes, storeys, collision, debris and near/far groups.
// Loading a .PROPS by distance alone would put an unrelated catalogue at
// the origin. Require its matching .STREAM and verified .PACKS as well.
using SurveySpot=sw::site::SurveySpot;
// Local OSM is already in the rotated EarthRange metre grid. Keep the
// same source row and survey ordinal through every unload and return.
// SiteTerrain refuses this layer if EDWH occupies all 4096 ordinals.
struct LocalSurvey {
    explicit operator bool() const noexcept {return true;}
    bool PreservesHandedness() const noexcept {return true;}
    double Rotation() const noexcept {return 0.;}
    unsigned Ordinal() const noexcept {return 4095;}
    bool ToWorld(double a,double b,double& x,double& z) const noexcept {
        if(!(std::abs(a)<6144. && std::abs(b)<6144.))return false;
        x=a;z=b;return true;
    }
};
bool IsLocalSurvey(const sw::site::SiteTerrain& world,double x,double z) noexcept {
    return world.local && world.local->localProps &&
           std::abs(x)<sw::site::kEarthPropsReach && std::abs(z)<sw::site::kEarthPropsReach;
}
std::shared_ptr<sp::LiveTable> ReadLocalProps(const std::wstring& folder,const sw::surface::Surface& local,
                                             std::vector<std::string>& packs,const std::atomic<bool>* cancel) {
    constexpr auto name=L"AF_PLACE_EARTHLOCAL";
    const auto file=folder+name;
    std::vector<sw::packs::File> files;
    if(!sw::packs::ReadList(file+L".PACKS",files))return {};
    bool rows=false,layer=false;
    for(const auto& f:files) {
        if(f.name=="AF_PLACE_EARTHLOCAL.EDWS")layer=f.crc==local.localCrc && f.size==local.localBytes;
        else if(f.name=="AF_PLACE_EARTHLOCAL.PROPS")rows=true;
        else if(f.name.find("EDF6BLD_EARTHLOCAL_")!=0)return {};
    }
    std::vector<std::string> verified;
    if(!rows || !layer || !PlaceWhole(folder,name,verified,cancel) || verified.empty())return {};
    bool there=false;
    auto result=ReadTable(file+L".PROPS",&there);
    if(!there || !result || !result->Reproject(LocalSurvey{}))return {};
    for(std::size_t i=0;i<result->Props();++i)
        if(std::strncmp(result->Template(result->PropAt(i).tpl).Name(),"bd_",3))return {};
    packs.swap(verified);
    Log("SWPROP Earth survey=AF_PLACE_EARTHLOCAL buildings=%zu props=%zu fars=%zu blocks=%zu spill=%.3f distance=0.0",
        result->Props(),result->Props(),result->Fars(),result->Buckets().size(),result->Spill());
    return result;
}
SurveySpot EarthSurvey(const sw::site::SiteTerrain& earth,double x,double z) noexcept {
    if(!earth.earthOnly || !earth.earth || !earth.details)return {};
    if(IsLocalSurvey(earth,x,z))return {LocalSurvey{}.Ordinal()+1,0.,0.};
    const auto frame=earth.details->Nearest(*earth.earth,x,z,earth.e0,earth.n0,-1,sw::site::kEarthPropsReach,false);
    double cx=0,cz=0;
    if(!frame || !frame.PreservesHandedness() || !frame.ToWorld(0,0,cx,cz))return {};
    return {frame.Ordinal()+1,cx,cz};
}
std::shared_ptr<sp::LiveTable> ReadEarthProps(const std::wstring& folder,const sw::site::SiteTerrain& earth,
                                             double x,double z,std::vector<std::string>& packs,
                                             const std::atomic<bool>* cancel=nullptr) {
    if(!earth.earthOnly || !earth.earth || !earth.details)return {};
    if(IsLocalSurvey(earth,x,z))return ReadLocalProps(folder,*earth.local,packs,cancel);
    const auto frame=earth.details->Nearest(*earth.earth,x,z,earth.e0,earth.n0,-1,sw::site::kEarthPropsReach,false);
    if(!frame || !frame.PreservesHandedness())return {};
    const auto id=frame.MapName();
    const std::wstring name(id.begin(),id.end());
    const auto file=folder+name;
    FILE* stream=nullptr;
    if(_wfopen_s(&stream,(file+L".STREAM").c_str(),L"rb") || !stream)return {};
    unsigned char raw[sw::kStreamHeader+sw::kPlaceBindingBytes+1]{};
    const auto size=std::fread(raw,1,sizeof raw,stream);
    const bool readOk=std::ferror(stream)==0;
    std::fclose(stream);
    sw::StreamFile place;
    const char* why=nullptr;
    std::vector<sw::packs::File> files;
    if(!readOk || !sw::ParseStream(raw,size,place,&why) || place.kind!=sw::kStreamPlace || !frame.Matches(place.place) ||
       !sw::packs::ReadList(file+L".PACKS",files) ||
       std::none_of(files.begin(),files.end(),[&](const auto& f){return f.name==id+".PROPS";})) {
        Log("SWPROP Earth %s: no matching installed survey binding",id.c_str());
        return {};
    }
    std::vector<std::string> verified;
    if(!PlaceWhole(folder,name.c_str(),verified,cancel))return {};
    bool there=false;
    auto result=ReadTable(file+L".PROPS",&there);
    if(!result || !result->Reproject(frame)) {
        Log("SWPROP Earth %s: cannot project the installed table",id.c_str());
        return {};
    }
    std::size_t buildings=0;
    for(std::size_t i=0;i<result->Props();++i)
        if(!std::strncmp(result->Template(result->PropAt(i).tpl).Name(),"bd_",3))++buildings;
    packs.swap(verified);
    Log("SWPROP Earth survey=%s buildings=%zu props=%zu fars=%zu blocks=%zu spill=%.3f distance=%.1f",
        id.c_str(),buildings,result->Props(),result->Fars(),result->Buckets().size(),result->Spill(),frame.Distance());
    return result;
}

// Same ordering and bindings for initial preload and region handover.
// A worker gets a private pack index. Only the game thread exchanges
// this data with the active native catalogue.
struct SurveyModels {
    decltype(needs) names;
    decltype(packsOf) byTemplate;
    decltype(meshPack) meshes;
    decltype(singleViews) views;
    void Exchange() noexcept {
        needs.swap(names);packsOf.swap(byTemplate);meshPack.swap(meshes);singleViews.swap(views);
    }
    bool Build(const sp::LiveTable& source,mappacks::PreparedPlace* staging,
               bool geometry,bool render,const std::atomic<bool>* cancel) {
        const auto number=[&](mappacks::Kind kind,const wchar_t* name) {
            return staging ? mappacks::PackNumber(*staging,kind,name) : mappacks::PackNumber(kind,name);
        };
        names.resize(source.Templates());byTemplate.resize(source.Templates());
        meshes.assign(source.Templates(),-1);views.resize(source.Templates());
        for(std::size_t i=0;i<source.Templates();++i) {
            if(cancel && cancel->load(std::memory_order_acquire))return false;
            const auto& t=source.Template(i);
            views[i]=sp::SingleStoreyView(t);
            // Every slab in one structural building belongs to the same
            // checked pack. Never request additional archives or debris.
            if(geometry && (source.Structure(i) || views[i])) {
                for(std::uint32_t k=0;k<t.parts;++k) {
                    const auto u16=sp::WideString(t.PartName(k,sp::kNameMdb));
                    const auto* key=reinterpret_cast<const wchar_t*>(u16.c_str());
                    const int id=number(mappacks::Kind::kModel,key);
                    if(id<0 || (k && meshes[i]!=id)){meshes[i]=-1;break;}
                    meshes[i]=id;
                    if(staging)mappacks::WantGeometry(*staging,id,key,render);
                    else mappacks::WantGeometry(id,key,render);
                }
            }
            sp::TemplateNeeds(t,names[i]);
            for(const sp::NeedName& n:names[i]) {
                const int p=number(n.collision ? mappacks::Kind::kCollision : mappacks::Kind::kModel,
                                   reinterpret_cast<const wchar_t*>(n.name.c_str()));
                auto& list=byTemplate[i];
                if(p>=0 && std::find(list.begin(),list.end(),p)==list.end())list.push_back(p);
            }
        }
        return true;
    }
};
struct EarthRead {
    std::shared_ptr<const sw::site::SiteTerrain> world;
    std::wstring folder;
    SurveySpot requested;
    double x=0,z=0;
    std::shared_ptr<sp::LiveTable> rows;
    std::shared_ptr<const sp::OpenGround> open;
    std::vector<std::string> packs;
    std::shared_ptr<mappacks::PreparedPlace> index;
    SurveyModels models;
    bool geometry=false,render=false;
    double indexMs=0;
    std::atomic<bool> ready{false},cancel{false};
};
// A successful exchange leaves only CPU data in this object. Destruction
// of thousands of strings, hash nodes and template arrays also belongs
// off the game thread. Never hand native scene resources to this worker.
DWORD WINAPI DropEarthWorker(void* arg) noexcept {
    delete static_cast<std::shared_ptr<EarthRead>*>(arg);
    return 0;
}
void DropEarth(std::shared_ptr<EarthRead>& job) noexcept {
    if(!job)return;
    job->cancel.store(true,std::memory_order_release);
    if(!job->ready.load(std::memory_order_acquire)) {
        job.reset(); // reader already owns the remaining reference
        return;
    }
    auto* retiredJob=new(std::nothrow) std::shared_ptr<EarthRead>(std::move(job));
    if(!retiredJob){job.reset();return;}
    const HANDLE thread=threadwatch::MakeWorker(watch,threadwatch::kPlace,&DropEarthWorker,retiredJob);
    if(thread)CloseHandle(thread);else delete retiredJob;
}
struct EarthVisit {
    std::shared_ptr<const sw::site::SiteTerrain> world;
    std::wstring folder;
    SurveySpot active,failed;
    sw::site::SurveyBlocks live,replay;
    std::shared_ptr<EarthRead> next;
    bool draining=false;
    ULONGLONG nextCheck=0,retryAt=0;
    void Reset() noexcept {
        if(next)next->cancel.store(true,std::memory_order_release);
        next.reset();live.count=replay.count=0;draining=false;nextCheck=retryAt=0;failed={};
    }
    ~EarthVisit(){Reset();}
};
std::shared_ptr<EarthVisit> pendingEarth,earthVisit;
DWORD WINAPI ReadEarthWorker(void* arg) noexcept {
    std::unique_ptr<std::shared_ptr<EarthRead>> holder(static_cast<std::shared_ptr<EarthRead>*>(arg));
    auto& r=**holder;
    try {
        if(r.requested && !r.cancel.load(std::memory_order_acquire))
            r.rows=ReadEarthProps(r.folder,*r.world,r.x,r.z,r.packs,&r.cancel);
        if(!r.cancel.load(std::memory_order_acquire) && (!r.requested || r.rows)) {
            const double start=NowMs();
            if(r.rows)r.open=std::make_shared<const sp::OpenGround>(r.rows);
            r.index=mappacks::PreparePlacePacks(r.packs,r.cancel);
            if(r.index && r.rows && !r.models.Build(*r.rows,r.index.get(),r.geometry,r.render,&r.cancel))r.index.reset();
            r.indexMs=NowMs()-start;
        }
    } catch(...) {r.index.reset();}
    r.ready.store(true,std::memory_order_release);
    return 0;
}
void RequestEarth(EarthVisit& visit,SurveySpot wanted,double x,double z) {
    auto job=std::make_shared<EarthRead>();
    job->requested=wanted;
    job->world=visit.world;job->folder=visit.folder;job->x=x;job->z=z;
    job->geometry=Cfg().enabled;job->render=Cfg().gpuFx && Cfg().gpuFxRayTracing;
    auto arg=std::make_unique<std::shared_ptr<EarthRead>>(job);
    const HANDLE thread=threadwatch::MakeWorker(watch,threadwatch::kPlace,&ReadEarthWorker,arg.get());
    if(thread){arg.release();CloseHandle(thread);}
    else job->ready.store(true,std::memory_order_release);
    visit.next=std::move(job);
}
