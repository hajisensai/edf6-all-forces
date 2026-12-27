// The loader has already published an immutable EarthRange snapshot.
// Bind at most one installed building survey at any location. Keep its
// original template bytes, storeys, collision, debris and near/far groups.
// Loading a .PROPS by distance alone would put an unrelated catalogue at
// the origin. Require its matching .STREAM and verified .PACKS as well.
using SurveySpot=sw::site::SurveySpot;
SurveySpot EarthSurvey(const sw::site::SiteTerrain& earth,double x,double z) noexcept {
    if(!earth.earthOnly || !earth.earth || !earth.details)return {};
    const auto frame=earth.details->Nearest(*earth.earth,x,z,earth.e0,earth.n0,-1,sw::site::kEarthPropsReach,false);
    double cx=0,cz=0;
    if(!frame || !frame.PreservesHandedness() || !frame.ToWorld(0,0,cx,cz))return {};
    return {frame.Ordinal()+1,cx,cz};
}
std::shared_ptr<sp::LiveTable> ReadEarthProps(const std::wstring& folder,const sw::site::SiteTerrain& earth,
                                             double x,double z,std::vector<std::string>& packs,
                                             const std::atomic<bool>* cancel=nullptr) {
    if(!earth.earthOnly || !earth.earth || !earth.details)return {};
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

// The worker owns the map snapshot and immutable read result only. It
// never touches game objects, a live table, leases or the state ledger.
struct EarthRead {
    std::shared_ptr<const sw::site::SiteTerrain> world;
    std::wstring folder;
    SurveySpot requested;
    double x=0,z=0;
    std::shared_ptr<sp::LiveTable> rows;
    std::shared_ptr<const sp::OpenGround> open;
    std::vector<std::string> packs;
    std::atomic<bool> ready{false},cancel{false};
};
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
        if(!r.cancel.load(std::memory_order_acquire))
            r.rows=ReadEarthProps(r.folder,*r.world,r.x,r.z,r.packs,&r.cancel);
        if(r.rows && !r.cancel.load(std::memory_order_acquire))r.open=std::make_shared<const sp::OpenGround>(r.rows);
    } catch(...) {r.rows.reset();}
    r.ready.store(true,std::memory_order_release);
    return 0;
}
void RequestEarth(EarthVisit& visit,SurveySpot wanted,double x,double z) {
    auto job=std::make_shared<EarthRead>();
    job->requested=wanted;
    if(!wanted)job->ready.store(true,std::memory_order_release);
    else {
        job->world=visit.world;job->folder=visit.folder;job->x=x;job->z=z;
        auto arg=std::make_unique<std::shared_ptr<EarthRead>>(job);
        const HANDLE thread=threadwatch::MakeWorker(watch,threadwatch::kPlace,&ReadEarthWorker,arg.get());
        if(thread){arg.release();CloseHandle(thread);}
        else job->ready.store(true,std::memory_order_release);
    }
    visit.next=std::move(job);
}
