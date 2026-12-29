// Optional EDWS v1 layer, made by tools/earth_local_osm.py. Uses the
// configured float32 origin and the CRC of the EDWG tile directory.
// All input is local. No OS handles and no mutable state in the renderer.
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

// Check all four resources of every pack. A list containing an index
// alone must not cause a partial table to be published.
template<class Files> inline bool LocalFilesMatch(const Files& files,const Surface& surface) {
    constexpr char prefix[]="EDF6BLD_EARTHLOCAL_";
    if(!surface.localProps || !surface.localBytes)return false;
    bool rows=false,layer=false;
    std::unordered_map<std::string,unsigned> parts;
    for(const auto& item:files) {
        if(!item.size)return false;
        if(item.name=="AF_PLACE_EARTHLOCAL.EDWS") {
            if(layer || item.crc!=surface.localCrc || item.size!=surface.localBytes)return false;
            layer=true;
        } else if(item.name=="AF_PLACE_EARTHLOCAL.PROPS") {
            if(rows || item.size>(1u<<28))return false;
            rows=true;
        } else {
            const auto& s=item.name;
            if(s.find(prefix)!=0)return false;
            std::size_t pos=sizeof(prefix)-1;
            if(s.compare(pos,4,"far_")==0)pos+=4;
            for(int field=0;field<2;++field) {
                if(pos<s.size() && s[pos]=='m')++pos;
                const auto first=pos;
                while(pos<s.size() && s[pos]>='0' && s[pos]<='9')++pos;
                if(pos==first || (field==0 && (pos>=s.size() || s[pos++]!='_')))return false;
            }
            while(pos<s.size() && s[pos]>='a' && s[pos]<='d')++pos;
            const auto ext=s.substr(pos);
            const unsigned bit=ext==".IDX" ? 1 : ext==".MAC" ? 2 : ext==".MAD" ? 4 : ext==".RAB" ? 8 : 0;
            auto& group=parts[s.substr(0,pos)];
            if(!bit || (group&bit))return false;
            group|=bit;
        }
    }
    return rows && layer && !parts.empty() &&
           std::all_of(parts.begin(),parts.end(),[](const auto& p){return p.second==15;});
}

constexpr std::size_t kLocalLimit=32u<<20;
inline std::shared_ptr<const Surface> EarthLocalBytes(const unsigned char* bytes,std::size_t n,
                                                     double lat,double lon,const site::WorldDem* dem) {
    if(!bytes || !dem || !dem->Ready() || dem->Bad() || n<kHeadBytes+kPlaceBytes || n>kLocalLimit ||
       !(std::abs(lat)<90. && std::abs(lon)<=180.) || streamworld::detail::GetU32(bytes+8)!=1 ||
       detail::U64(bytes+16)!=kHeadBytes || detail::U64(bytes+kHeadBytes+56)!=kHeadBytes+kPlaceBytes)return {};
    const auto& reader=[bytes,n](std::uint64_t pos,std::size_t count,unsigned char* dst) {
        if(pos>n || count>n-pos)return false;
        std::memcpy(dst,bytes+pos,count);return true;
    };
    // Bind exact binary coordinates rather than rounded display names.
    const auto bits=[](double deg) noexcept {
        float v=static_cast<float>(deg);
        if(v==0.f)v=0.f;
        std::int32_t result=0;
        std::memcpy(&result,&v,sizeof result);
        return result;
    };
    char tag[32]={};
    const auto content=bytes[kHeadBytes+14];
    if(content!='B' && content!='S')return {};
    std::snprintf(tag,sizeof tag,"OSM1_%08X_%c",dem->IndexCrc(),int(content));
    // Verify the whole directory before allocating any decoded shapes.
    constexpr std::size_t blobs=kNearBlocks*kNearBlocks+1;
    constexpr std::size_t table=kHeadBytes+kPlaceBytes;
    const auto notes=detail::U64(bytes+24),length=detail::U64(bytes+32);
    if(notes!=table+blobs*kEntryBytes || notes>n || !length || length>n-notes)return {};
    std::uint64_t end=notes+length,decoded=0;
    for(std::size_t i=0;i<blobs;++i) {
        const auto* e=bytes+table+i*kEntryBytes;
        const auto size=streamworld::detail::GetU32(e+8),raw=streamworld::detail::GetU32(e+12);
        if(detail::U64(e)!=end || !size || size>n-end || !raw || raw>(4u<<20))return {};
        end+=size;decoded+=raw;
    }
    if(end!=n || decoded>(32u<<20))return {};
    const auto result=Load(reader,n,tag,bits(lat),bits(lon),site::Crc32(bytes,n),n);
    return result.surface;
}
inline void LocalLook(const Surface& overlay,double x,double z,int* cls) noexcept {
    if(!(std::abs(x)<kBlock*kNearBlocks/2 && std::abs(z)<kBlock*kNearBlocks/2))return;
    const auto k=BlockOf(x,z);
    const auto* block=overlay.At(k);
    if(!block)return;
    const int i=int((x-BlockOriginX(k))/kNode+.5),j=int((z-BlockOriginZ(k))/kNode+.5);
    const auto kind=block->cls[std::size_t(j)*kNodes+i];
    if(kind==kWater)*cls=kWater;
    else if(kind==kPaint)*cls=kAsphalt; // measured bridge crossing
    else if(kind==kAsphalt && *cls!=kWater)*cls=kAsphalt;
    else if(kind==kBuilt && *cls!=kWater && *cls!=kAsphalt && *cls!=kPaint)*cls=kBuilt;
}
