// The loader has already published an immutable EarthRange snapshot.
// Bind at most one installed building survey at any location. Keep its
// original template bytes, storeys, collision, debris and near/far groups.
// Loading a .PROPS by distance alone would put an unrelated catalogue at
// the origin. Require its matching .STREAM and verified .PACKS as well.
constexpr double kEarthPropsReach=4096.;
std::shared_ptr<sp::LiveTable> ReadEarthProps(const std::wstring& folder,const sw::site::SiteTerrain& earth,
                                             double x,double z,std::vector<std::string>& packs) {
    if(!earth.earthOnly || !earth.earth || !earth.details)return {};
    const auto frame=earth.details->Nearest(*earth.earth,x,z,earth.e0,earth.n0,-1,kEarthPropsReach,false);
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
    if(!PlaceWhole(folder,name.c_str(),verified))return {};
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
