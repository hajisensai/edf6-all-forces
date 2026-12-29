// Included from streamworld_site.h after Earth and HeightTile. This is
// the EDWH directory of actual regional surveys. A free geographic origin
// or a player arriving from the coarse world must be able to use them too.
// Only the offset tables are retained. Decoder state lives with this map.
class DetailAtlas {
    static constexpr int kPicture=512;
    static constexpr double kRad=3.14159265358979323846/180.;
    static constexpr double kRadius=6367449.145823415;
    struct Entry {std::uint64_t offset=0;unsigned size=0;};
    struct Centre {int u,v,id;std::string name;unsigned ordinal;};
    struct Sheet {
        int west=0,north=0,nx=0,ny=0,feather=0;
        double lat=0,lon=0,xi0=0,latRadius=0,lonRadius=0;
        std::array<char,33> name{};
        std::vector<Entry> dem,colour;
        std::vector<Centre> centres;
    };
    struct Slot {
        std::uint64_t key=0,stamp=0;
        std::unique_ptr<HeightTile> height;
        std::vector<std::uint32_t> rgb;
    };
    struct XY {double x=0,y=0;};
    struct Point {
        const Sheet* sheet=nullptr;
        std::size_t index=0;
        int u=0,v=0;  // 1/256 m from NW, positive east and south
        int weight=0;
    };
    Reader read_;
    std::vector<Sheet> sheets_;
    std::array<std::vector<unsigned>,180> latitude_{};
    mutable std::mutex heightLock_,colourLock_;
    mutable std::array<Slot,16> heights_{};
    mutable std::array<Slot,10> colours_{};
    mutable std::uint64_t heightUse_=0,colourUse_=0;
    inline static std::atomic<std::uint64_t> next_{0};
    std::uint64_t serial_=0;
    // The same WGS84 Krueger series as pylib/geoproj.py. Evaluate it
    // only at common 128 m grid corners, never at every 4 m vertex.
    static XY Project(double lat,double delta) noexcept {
        constexpr double eccentricity=.08181919084262149;
        constexpr double terms[]={.0008377318206244698,7.608527773572307e-7,1.1976455033294527e-9,
                                  2.4291706072013587e-12,5.711757677865804e-15,1.4911177312583895e-17};
        const double s=std::sin(lat*kRad),l=delta*kRad;
        const double t=std::sinh(std::atanh(s)-eccentricity*std::atanh(eccentricity*s));
        const double ax=std::atan2(t,std::cos(l)),ay=std::atanh(std::sin(l)/std::sqrt(1.+t*t));
        double xi=ax,eta=ay;
        for(int i=0;i<6;++i) {
            const int j=2*(i+1);
            xi+=terms[i]*std::sin(j*ax)*std::cosh(j*ay);
            eta+=terms[i]*std::cos(j*ax)*std::sinh(j*ay);
        }
        return {kRadius*eta,kRadius*xi};
    }
    XY Local(const Earth& earth,double e,double n,std::size_t index,const Sheet& sheet) const noexcept {
        struct Lattice {std::uint64_t serial;std::size_t index;int i,j;XY xy[4];};
        // Each survey owns a cache row. Adjacent origins and different
        // surveys used to alias in a shared direct map (Fuji: sheets 1/12),
        // causing all four projection corners to be recomputed per vertex.
        static thread_local Lattice memo[32][16]{};
        const int i=int(std::floor(e/128.)),j=int(std::floor(n/128.));
        auto& cell=memo[index&31u][(unsigned(i)+5u*unsigned(j))&15u];
        if(cell.serial!=serial_ || cell.index!=index || cell.i!=i || cell.j!=j) {
            cell.serial=serial_;cell.index=index;cell.i=i;cell.j=j;
            for(int k=0;k<4;++k) {
                double lat=0,lon=0;
                earth.Registered(128.*(i+(k&1)),128.*(j+(k>>1)),lat,lon);
                auto local=Project(lat,std::remainder(lon-sheet.lon,360.));
                local.x-=sheet.west;local.y=sheet.north+sheet.xi0-local.y;
                cell.xy[k]=local;
            }
        }
        const double u=e/128.-i,v=n/128.-j;
        const auto& a=cell.xy[0];const auto& b=cell.xy[1];
        const auto& c=cell.xy[2];const auto& d=cell.xy[3];
        const auto mix=[&](double a0,double a1,double b0,double b1) {
            return (1.-v)*(a0+u*(a1-a0))+v*(b0+u*(b1-b0));
        };
        return {mix(a.x,b.x,c.x,d.x),mix(a.y,b.y,c.y,d.y)};
    }
    // Named maps already have exact coordinates in their own survey.
    // Keep that sheet on top through the same feather used by Grid16.
    Point Primary(int id,double e,double n) const noexcept {
        if(id<0 || std::size_t(id)>=sheets_.size())return {};
        const auto& s=sheets_[id];
        const double x=e-s.west,y=s.north-n;
        if(!(x>0 && x<s.nx*kBlockM && y>0 && y<s.ny*kBlockM))return {};
        const int u=int(x*256.+.5),v=int(y*256.+.5);
        const int edge=(std::min)({u,v,s.nx*kBlockM*256-u,s.ny*kBlockM*256-v});
        return {&s,std::size_t(id),u,v,int(FeatherWeight(edge,256*s.feather))};
    }
    template<class F> void Visit(const Earth& earth,double e,double n,double lat,double lon,F fn,int ignore=-1) const {
        if(!(std::abs(lat)<=90. && std::abs(lon)<=180. && std::abs(e)<1.2e9 && std::abs(n)<1.2e9))return;
        int deepest=0,confidence=0;
        for(const auto index:latitude_[Band(lat)]) {
            if(int(index)==ignore)continue;
            const auto& s=sheets_[index];
            if(std::abs(lat-s.lat)>s.latRadius || std::abs(std::remainder(lon-s.lon,360.))>s.lonRadius)continue;
            const auto q=Local(earth,e,n,index,s);
            if(!(q.x>0 && q.x<s.nx*kBlockM && q.y>0 && q.y<s.ny*kBlockM))continue;
            const int u=int(q.x*256.+.5),v=int(q.y*256.+.5);
            const int edge=(std::min)({u,v,s.nx*kBlockM*256-u,s.ny*kBlockM*256-v});
            if(edge<=0)continue;
            const int band=256*s.feather;
            const int full=int(FeatherWeight(edge,band));
            int weight=full;
            if(deepest) {
                // The Tokyo and Ichihara surveys overlap. Prefer the
                // interior, feathering the handover around their bisector.
                // Do not let the last archive entry overwrite both cores.
                const auto toward=FeatherWeight(edge-deepest+band,2*band);
                const auto held=(std::int64_t(confidence)*(65536-toward))>>16;
                weight=int((std::int64_t(full)*(65536-held))>>16);
            }
            if(edge>deepest){deepest=edge;confidence=full;}
            if(weight)fn(Point{&s,index,u,v,weight});
        }
    }
    static unsigned Band(double lat) noexcept {return unsigned(std::clamp(int(lat+90.),0,179));}
    static std::uint64_t U64(const unsigned char* p) noexcept {
        return detail::GetU32(p)|(std::uint64_t(detail::GetU32(p+4))<<32);
    }
    static std::uint64_t Key(const Point& p,int bx,int by) noexcept {
        return 1+std::uint64_t(bx+by*p.sheet->nx)+p.index*std::uint64_t(kMaxSiteBlocks*kMaxSiteBlocks);
    }
    template<std::size_t N> static Slot& Touch(std::array<Slot,N>& slots,std::uint64_t key,std::uint64_t& use) noexcept {
        Slot* victim=&slots[0];
        for(auto& slot:slots) {
            if(slot.key==key){slot.stamp=++use;return slot;}
            if(slot.stamp<victim->stamp)victim=&slot;
        }
        return *victim;
    }
    bool Stencil(const Point& p,int cx,int cy,std::uint16_t* q) const {
        const auto& s=*p.sheet;
        const int bx=cx/kBlockCells,by=cy/kBlockCells;
        const auto key=Key(p,bx,by);
        std::lock_guard<std::mutex> hold(heightLock_);
        auto& slot=Touch(heights_,key,heightUse_);
        if(slot.key!=key) {
            const auto& entry=s.dem[by*s.nx+bx];
            std::vector<unsigned char> blob(entry.size);
            if(!read_(entry.offset,entry.size,blob.data()))return false;
            slot.height=std::make_unique<HeightTile>(std::move(blob));
            slot.key=key;slot.stamp=++heightUse_;
        }
        const auto* h=slot.height->Nodes();
        if(!h)return false;
        const int first=(cy%kBlockCells)*kChunkNodes+cx%kBlockCells;
        for(int row=0;row<4;++row)std::memcpy(q+row*4,h+first+row*kChunkNodes,sizeof(std::uint16_t)*4);
        return true;
    }
    bool Height(const Point& p,std::int64_t& h) const {
        constexpr int span=256*kNodeM;
        const int cx=p.u/span,cy=p.v/span;
        struct Patch {std::uint64_t source;std::size_t index;int x,y;std::uint16_t q[16];};
        static thread_local Patch memo[64]{};
        auto& patch=memo[(cx+11*cy+int(p.index)*5)&63];
        if(patch.source!=serial_ || patch.index!=p.index || patch.x!=cx || patch.y!=cy) {
            Patch temp{serial_,p.index,cx,cy,{}};
            if(!Stencil(p,cx,cy,temp.q))return false;
            patch=temp;
        }
        // Obtain the same four 4 m nodes as the named site, then fold
        // across the same diagonal in west/north coordinates.
        const int px=p.u%span,py=p.v%span;
        const int x=8+(px>>10),y=8+(py>>10),u=px&1023,v=py&1023;
        const auto at=[&](int i,int j){return Upsample16(patch.q,4,4,x+i,y+j);};
        const auto b=at(1,0),c=at(0,1);
        h=u+v<=1024 ? (at(0,0)*(1024-u-v)+b*u+c*v)>>10 :
                      (at(1,1)*(u+v-1024)+b*(1024-v)+c*(1024-u))>>10;
        return true;
    }
    bool Pixel(const Point& p,int x,int y,const EarthImage& image,bool io,std::uint32_t& out) const {
        const auto& s=*p.sheet;
        x=std::clamp(x,0,s.nx*kPicture-1);y=std::clamp(y,0,s.ny*kPicture-1);
        const int bx=x/kPicture,by=y/kPicture;
        const auto key=Key(p,bx,by);
        auto& slot=Touch(colours_,key,colourUse_);
        if(slot.key!=key) {
            if(!io)return false;
            const auto& item=s.colour[by*s.nx+bx];
            if(!item.size)return false;
            std::vector<unsigned char> jpeg(item.size);
            std::vector<std::uint32_t> colours;
            if(!read_(item.offset,item.size,jpeg.data()) || !image.DecodeSheet(jpeg,colours))colours.clear();
            slot.key=key;slot.stamp=++colourUse_;slot.rgb.swap(colours);
        }
        if(slot.rgb.empty())return false;
        out=slot.rgb[(y%kPicture)*kPicture+x%kPicture];
        return true;
    }
    bool Colour(const Point& p,const EarthImage& image,bool io,std::uint8_t* rgb) const {
        constexpr int cell=10*256;
        const int x=(p.u+cell/2)/cell-1,y=(p.v+cell/2)/cell-1;
        const int fx=p.u-cell/2-x*cell,fy=p.v-cell/2-y*cell;
        struct Patch {std::uint64_t source;std::size_t index;int x,y;std::uint32_t q[4];};
        static thread_local Patch memo[32]{};
        auto& patch=memo[(unsigned(x)+unsigned(y)*7u+unsigned(p.index)*11u)&31u];
        if(patch.source!=serial_ || patch.index!=p.index || patch.x!=x || patch.y!=y) {
            std::unique_lock<std::mutex> hold(colourLock_,std::defer_lock);
            if(io)hold.lock();else if(!hold.try_lock())return false;
            Patch temp{serial_,p.index,x,y,{}};
            for(int j=0;j<4;++j)if(!Pixel(p,x+(j&1),y+(j>>1),image,io,temp.q[j]))return false;
            patch=temp;
        }
        for(int k=0;k<3;++k) {
            const auto c=[&](int i){return std::int64_t((patch.q[i]>>(16-8*k))&255u);};
            const auto a=c(0)*(cell-fx)+c(1)*fx,b=c(2)*(cell-fx)+c(3)*fx;
            const auto value=(a*(cell-fy)+b*fy+cell*cell/2)/(cell*cell);
            rgb[k]=std::uint8_t((rgb[k]*(65536-p.weight)+value*p.weight+32768)>>16);
        }
        return true;
    }
public:
    static std::shared_ptr<const DetailAtlas> Open(const Reader& read,std::uint64_t bytes,const unsigned char* header,
                                                   const EarthImage* image=nullptr) {
        const unsigned count=detail::GetU32(header+8);
        const auto start=U64(header+24),placeStart=U64(header+32),coarse=U64(header+40),credit=U64(header+48);
        const unsigned places=detail::GetU32(header+12),noteSize=detail::GetU32(header+56);
        // EDWH v1 puts each survey's compressed payloads first, then
        // its two tables. The ETOPO payloads follow the last survey.
        // A valid deflate stream from another sheet can otherwise pass
        // its own checksum and silently move a mountain into this one.
        if(!read || count>512 || places>4096 || start<kPackHeader || start>bytes || count*kSiteBytes>bytes-start ||
           placeStart<start+count*kSiteBytes || placeStart>bytes || places*kPlaceBytes>bytes-placeStart ||
           coarse<placeStart+places*kPlaceBytes || coarse>bytes || kCoarseBytes+Earth::indexBytes>bytes-coarse ||
           credit<coarse+kCoarseBytes+Earth::indexBytes || credit>bytes || noteSize>bytes-credit)return {};
        unsigned char first[kIndexBytes]{};
        if(!read(coarse+kCoarseBytes,sizeof first,first))return {};
        const auto limit=U64(first);
        auto cursor=credit+noteSize;
        if(limit<cursor || limit>bytes)return {};
        std::vector<unsigned char> rows(count*kSiteBytes);
        if(count && !read(start,rows.size(),rows.data()))return {};
        auto atlas=std::make_shared<DetailAtlas>();
        atlas->serial_=next_.fetch_add(1,std::memory_order_relaxed)+1;
        atlas->read_=read;
        for(unsigned i=0;i<count;++i) {
            const unsigned char* r=rows.data()+i*kSiteBytes;
            Sheet s;
            std::memcpy(s.name.data(),r,32);
            s.lat=detail::GetF64(r+32);s.lon=detail::GetF64(r+40);
            s.nx=int(detail::GetU32(r+56));s.ny=int(detail::GetU32(r+60));
            s.west=int(detail::GetU32(r+48));const int south=int(detail::GetU32(r+52));
            s.feather=int(detail::GetU32(r+76));
            if(s.nx<=0 || s.ny<=0 || s.nx>kMaxSiteBlocks || s.ny>kMaxSiteBlocks ||
               !(std::abs(s.lat)<89. && std::abs(s.lon)<=180.) ||
               std::abs(double(s.west))>1000000. || std::abs(double(south))>1000000. ||
               detail::GetU32(r+64)!=10 || detail::GetU32(r+68)!=kNodeM || detail::GetU32(r+72)!=kBlockM ||
               s.feather<=0 || s.feather>kMaxSiteBlocks*kBlockM)return {};
            const auto colourIndex=U64(r+88),heightIndex=U64(r+96);
            const unsigned n=unsigned(s.nx*s.ny);
            const auto tableSize=kIndexBytes*n;
            if(colourIndex<cursor || colourIndex>limit || tableSize>limit-colourIndex ||
               heightIndex<colourIndex+tableSize || heightIndex>limit || tableSize>limit-heightIndex)return {};
            const auto index=[&](std::uint64_t off,std::vector<Entry>& records,bool required) {
                std::vector<unsigned char> blob(12*n);
                if(!read(off,blob.size(),blob.data()))return false;
                for(unsigned j=0;j<n;++j) {
                    const auto* p=blob.data()+12*j;
                    const auto at=U64(p);const unsigned len=detail::GetU32(p+8);
                    if((!len && required) || len>1048576 || at>colourIndex || len>colourIndex-at)return false;
                    if(len) {
                        if(at<cursor)return false;
                        cursor=at+len;
                    }
                    records.push_back({at,len});
                }
                return true;
            };
            if(!index(colourIndex,s.colour,false) || !index(heightIndex,s.dem,true))return {};
            cursor=heightIndex+tableSize;
            s.north=south+s.ny*kBlockM;
            s.xi0=Project(s.lat,0).y;
            const auto wide=(std::max)(std::abs(s.west),std::abs(s.west+s.nx*kBlockM));
            const auto tall=(std::max)(std::abs(south),std::abs(s.north));
            // Cover a latitude interval larger than the longest meridional
            // displacement. Include the transverse curvature allowance
            // at high latitudes rather than treating the whole diagonal
            // as both its north and east extent on the ordinary sheets.
            const double diagonal=(double(tall)+wide)/100000.+.02;
            const double cosine=(std::max)(.001,std::cos((std::abs(s.lat)+diagonal)*kRad));
            s.latRadius=(std::min)(diagonal,(double(tall)+wide*(double(wide)/6000000.)/cosine)/100000.+.02);
            s.lonRadius=(std::min)(180.,(double(wide)/100000.+.02)/cosine);
            for(unsigned k=Band(s.lat-s.latRadius);k<=Band(s.lat+s.latRadius);++k)atlas->latitude_[k].push_back(i);
            atlas->sheets_.push_back(std::move(s));
        }
        // EDWH v1 place records are 72 bytes (<32s2dIIdd>). Only bind
        // a measured EDWS surface if both its name and projected grid
        // origin match. Optional cover can never invalidate the DEM.
        const auto* cover=image ? image->Cover() : nullptr;
        if(places) {
            std::vector<unsigned char> records(places*kPlaceBytes);
            if(!read(placeStart,records.size(),records.data()))return {};
            for(unsigned i=0;i<places;++i) {
                const auto* place=records.data()+i*kPlaceBytes;
                const auto index=detail::GetU32(place+48);
                if(index>=count)continue;
                auto& sheet=atlas->sheets_[index];
                const double x=detail::GetF64(place+56),z=detail::GetF64(place+64);
                if(!(x>=sheet.west && x<=sheet.west+sheet.nx*kBlockM &&
                     z<=sheet.north && z>=sheet.north-sheet.ny*kBlockM))continue;
                const int east=4*int(std::floor(x/4.+.5)),north=4*int(std::floor(z/4.+.5));
                const auto* end=static_cast<const unsigned char*>(std::memchr(place,0,32));
                if(!end || end==place)continue;
                std::string name(reinterpret_cast<const char*>(place),std::size_t(end-place));
                if(name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_")!=std::string::npos)continue;
                const auto id=cover ? cover->Bind(place,east,north) : -1;
                sheet.centres.push_back({256*(east-sheet.west),256*(sheet.north-north),id,std::move(name),i});
            }
        }
        return atlas;
    }
    // A non-owning transform for one map build. Canonical world x points
    // west and z north. The same longitude wrapping and 128 m WGS84 grid
    // drive the surface colour, roads, buildings and their collision.
    class Frame {
        friend class DetailAtlas;
        const DetailAtlas* atlas_=nullptr;
        const Earth* earth_=nullptr;
        const Centre* centre_=nullptr;
        std::size_t sheet_=0;
        bool direct_=false;
        double e0_=0,n0_=0;
        double anchorX_=0,anchorZ_=0,localX_=0,localZ_=0;
        double xx_=1,xz_=0,zx_=0,zz_=1;
    public:
        explicit operator bool() const noexcept {return centre_!=nullptr;}
        const std::string& Name() const noexcept {return centre_->name;}
        int CoverId() const noexcept {return centre_->id;}
        unsigned Ordinal() const noexcept {return centre_->ordinal;}
        int East() const noexcept {return atlas_->sheets_[sheet_].west+centre_->u/256;}
        int North() const noexcept {return atlas_->sheets_[sheet_].north-centre_->v/256;}
        bool Matches(const PlaceBinding& place) const noexcept {
            return centre_ && !std::strcmp(place.base,"AF_STREAM_RANGE") && Name()==place.place &&
                   !std::strcmp(atlas_->sheets_[sheet_].name.data(),place.site) &&
                   East()==place.e0 && North()==place.n0;
        }
        std::string MapName() const {
            std::string name="AF_PLACE_";
            for(char c:Name())name+=c>='a' && c<='z' ? char(c-'a'+'A') : c;
            return name;
        }
        double Distance() const noexcept {return (std::max)(std::abs(localX_),std::abs(localZ_));}
        // The Y rotation in the engine: (x,z) becomes
        // (cos(yaw)*x+sin(yaw)*z,-sin(yaw)*x+cos(yaw)*z).
        double Rotation() const noexcept {return std::atan2(xz_-zx_,xx_+zz_);}
        bool PreservesHandedness() const noexcept {return xx_*zz_>xz_*zx_;}
        void ToLocal(double x,double z,double& a,double& b) const noexcept {
            const auto& s=atlas_->sheets_[sheet_];
            const double e=e0_-x,n=n0_+z;
            const auto p=direct_ ? XY{e-s.west,s.north-n} : atlas_->Local(*earth_,e,n,sheet_,s);
            a=centre_->u/256.-p.x;b=centre_->v/256.-p.y;
        }
        bool ToWorld(double a,double b,double& x,double& z) const noexcept {
            if(!centre_ || !(std::abs(a)<=16384. && std::abs(b)<=16384.))return false;
            x=anchorX_+xx_*(a-localX_)+xz_*(b-localZ_);
            z=anchorZ_+zx_*(a-localX_)+zz_*(b-localZ_);
            if(direct_)return true;
            // Refine the inverse in the exact projection used to sample
            // the DEM. A map farther from its origin is not a flat offset.
            for(int i=0;i<4;++i) {
                if(!(std::abs(x)<=1.1e9 && std::abs(z)<=1.1e9))return false;
                double u=0,v=0;
                ToLocal(x,z,u,v);
                const double dx=a-u,dz=b-v;
                if((std::max)(std::abs(dx),std::abs(dz))<.00001)return true;
                x+=xx_*dx+xz_*dz;z+=zx_*dx+zz_*dz;
            }
            if(!(std::abs(x)<=1.1e9 && std::abs(z)<=1.1e9))return false;
            double u=0,v=0;
            ToLocal(x,z,u,v);
            return std::abs(a-u)<.001 && std::abs(b-v)<.001;
        }
    };
    Frame Nearest(const Earth& earth,double wx,double wz,double e0,double n0,int primary,
                  double reach,bool needCover) const noexcept {
        Frame best;
        if(!(std::abs(wx)<=1.1e9 && std::abs(wz)<=1.1e9 && reach>0.))return best;
        const double e=e0-wx,n=n0+wz;
        double lat=0,lon=0;
        earth.Registered(e,n,lat,lon);
        const auto consider=[&](const Point& p) {
            for(const auto& c:p.sheet->centres) {
                if(needCover && c.id<0)continue;
                const double distance=(std::max)(std::abs(c.u-p.u),std::abs(c.v-p.v))/256.;
                if(distance>=reach)continue;
                reach=distance;best.centre_=&c;best.sheet_=p.index;
            }
        };
        if(primary>=0) {
            const auto p=Primary(primary,e,n);
            if(p.weight)consider(p);
        }
        Visit(earth,e,n,lat,lon,consider,primary);
        if(!best)return {};
        best.atlas_=this;best.earth_=&earth;best.direct_=int(best.sheet_)==primary;
        best.e0_=e0;best.n0_=n0;best.anchorX_=wx;best.anchorZ_=wz;
        best.ToLocal(wx,wz,best.localX_,best.localZ_);
        if(!best.direct_) {
            double ax=0,az=0,bx=0,bz=0,cx=0,cz=0,dx=0,dz=0;
            best.ToLocal(wx-64.,wz,ax,az);best.ToLocal(wx+64.,wz,bx,bz);
            best.ToLocal(wx,wz-64.,cx,cz);best.ToLocal(wx,wz+64.,dx,dz);
            const double a=(bx-ax)/128.,b=(dx-cx)/128.,c=(bz-az)/128.,d=(dz-cz)/128.;
            const double det=a*d-b*c;
            if(!(std::abs(det)>.001))return {};
            best.xx_=d/det;best.xz_=-b/det;best.zx_=-c/det;best.zz_=a/det;
        }
        return best;
    }
    std::int64_t BackgroundWeight(const Earth& earth,double e,double n,double lat,double lon) const noexcept {
        std::int64_t weight=65536;
        Visit(earth,e,n,lat,lon,[&](const Point& p){weight=(weight*(65536-p.weight))>>16;});
        return weight;
    }
    std::int64_t Blend(const Earth& earth,double e,double n,double lat,double lon,std::int64_t coarse,int ignore=-1) const noexcept {
        try {
            Visit(earth,e,n,lat,lon,[&](const Point& p){
                std::int64_t precise=0;
                if(!Height(p,precise)){Earth::Refuse();return;}
                coarse=(precise*p.weight+coarse*(65536-p.weight))>>16;
            },ignore);
        } catch(...) {Earth::Refuse();}
        return coarse;
    }
    bool Paint(const Earth& earth,const EarthImage& image,double e,double n,double lat,double lon,
               std::uint8_t* rgb,bool io,int* measured=nullptr,int primary=-1) const noexcept {
        bool painted=false;
        const Centre* best=nullptr;
        int x=0,z=0,nearest=6144*256+1;
        if(measured)*measured=-1;
        try {
            const auto apply=[&](const Point& p){
                painted=Colour(p,image,io,rgb) || painted;
                if(p.weight<32768)return;
                for(const auto& centre:p.sheet->centres) {
                    if(centre.id<0)continue;
                    const int dx=centre.u-p.u,dz=centre.v-p.v;
                    const int distance=(std::max)(std::abs(dx),std::abs(dz));
                    if(distance<nearest){best=&centre;nearest=distance;x=dx;z=dz;}
                }
            };
            const auto local=Primary(primary,e,n);
            if(local.weight<65536)Visit(earth,e,n,lat,lon,apply,primary);
            if(local.weight)apply(local);
            std::uint8_t kind=0;
            if(best && image.Cover() && image.Cover()->ClassAt(best->id,x,z,io,kind) && measured)*measured=kind;
        } catch(...) {return false;}
        return painted;
    }
};
