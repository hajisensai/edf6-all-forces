// EDWG v1 (tools/worlddem_fetch.py), optional for offline EarthRange.
// Sparse 1 arc-second NW-inclusive nodes. Each compressed 225 x 225 tile
// is independently checked with its table CRC and zlib checksum.
// No TIFF, network client, full-size image, or native handle lives here.
class WorldDem {
    static constexpr int side=225,density=3600,nx=360*16,ny=180*16;
    static constexpr int band=16,unit=65536;
    static constexpr unsigned header=64,entry=24,perPage=256;
    static constexpr unsigned pageBytes=entry*perPage;
    static constexpr unsigned maxRaw=side*side*2;
    static_assert(side*16==density && 2*band<side);
    struct Page {unsigned first,last,crc;};
    struct PageData {
        unsigned index=~0u;
        std::array<unsigned char,pageBytes> bytes{};
    };
    struct Tile {
        int key=-1;
        std::uint64_t stamp=0;
        std::vector<std::uint16_t> q;
    };
    struct Patch {
        std::uint64_t owner;
        int x,y;
        unsigned valid,missing;
        std::uint16_t q[4];
    };
    Reader read_;
    unsigned count_=0,indexCrc_=0;
    std::vector<Page> pages_;
    // Sparse longitude rows make the global miss path a couple of
    // integer tests. They also bound a whole collision block without
    // guessing its vertical range from a handful of elevation samples.
    static_assert(nx%64==0);
    using CoverageRow=std::array<std::uint64_t,nx/64>;
    std::array<std::unique_ptr<CoverageRow>,ny> coverage_{};
    mutable std::array<PageData,8> directory_{};
    mutable std::array<Tile,12> tiles_{};
    mutable std::mutex lock_;
    mutable std::uint64_t stamp_=0;
    mutable std::atomic<unsigned> loaded_{0},bad_{0};
    inline static std::atomic<std::uint64_t> next_{0};
    std::uint64_t serial_=0;

    static std::uint64_t U64(const unsigned char* p) noexcept {
        return detail::GetU32(p)|(std::uint64_t(detail::GetU32(p+4))<<32);
    }
    static unsigned Key(const unsigned char* p) noexcept {
        return detail::GetU32(p+4)*nx+detail::GetU32(p);
    }
    bool Present(unsigned bx,unsigned by) const noexcept {
        const auto& row=coverage_[by];
        return row && ((*row)[bx>>6]&(1ull<<(bx&63)))!=0;
    }
    unsigned PageSize(unsigned page) const noexcept {
        return (std::min)(count_-page*perPage,perPage)*entry;
    }
    // Scan the directory in bounded buffers. The activation path never
    // decodes terrain outside the requested coordinate's interpolation
    // stencil. Even a very large archive retains only a page summary.
    bool Index(std::uint64_t size,const unsigned char* h) {
        using detail::GetU32;
        count_=GetU32(h+20);
        const auto notes=GetU32(h+28);
        if(!count_ || count_>unsigned(nx*ny) || !notes || notes>(8u<<20))return false;
        std::uint64_t end=header+std::uint64_t(count_)*entry+notes;
        if(end>size)return false;
        unsigned previous=0,crc=0xffffffffu;
        pages_.reserve((count_+perPage-1)/perPage);
        for(unsigned page=0;page*perPage<count_;++page) {
            auto& slot=directory_[page%directory_.size()];
            auto* data=slot.bytes.data();
            const auto bytes=PageSize(page);
            if(!read_(header+std::uint64_t(page)*pageBytes,bytes,data))return false;
            for(unsigned i=0;i<bytes;i+=entry) {
                const auto* item=data+i;
                const auto len=GetU32(item+16);
                if(GetU32(item)>=nx || GetU32(item+4)>=ny || U64(item+8)!=end ||
                   !len || len>2u*maxRaw || len>size-end)return false;
                const auto key=Key(item);
                if((page || i) && key<=previous)return false;
                const auto column=key%nx;
                auto& row=coverage_[key/nx];
                if(!row)row=std::make_unique<CoverageRow>();
                (*row)[column>>6]|=1ull<<(column&63);
                previous=key;end+=len;
            }
            crc=Crc32Part(crc,data,bytes);
            pages_.push_back({Key(data),previous,Crc32(data,bytes)});
            slot.index=page;
        }
        if(end!=size || ~crc!=GetU32(h+48))return false;
        indexCrc_=~crc;
        std::array<unsigned char,pageBytes> note{};
        crc=0xffffffffu;
        for(unsigned pos=0;pos<notes;) {
            const unsigned n=(std::min)(notes-pos,pageBytes);
            if(!read_(header+std::uint64_t(count_)*entry+pos,n,note.data()))return false;
            crc=Crc32Part(crc,note.data(),n);pos+=n;
        }
        return ~crc==GetU32(h+52);
    }
    // true and no samples means the geographic tile was never supplied.
    // false means a bad page, payload or node: reject that tile as a unit.
    bool Decode(unsigned key,std::vector<std::uint16_t>& out) const {
        const auto it=std::lower_bound(pages_.begin(),pages_.end(),key,
                                      [](const Page& page,unsigned value){return page.last<value;});
        if(it==pages_.end() || key<it->first)return true;
        const auto page=unsigned(it-pages_.begin());
        auto& slot=directory_[page%directory_.size()];
        auto* data=slot.bytes.data();
        const auto bytes=PageSize(page);
        if(slot.index!=page) {
            slot.index=~0u;
            if(!read_(header+std::uint64_t(page)*pageBytes,bytes,data) || Crc32(data,bytes)!=it->crc)return false;
            slot.index=page;
        }
        unsigned lo=0,hi=bytes/entry;
        while(lo<hi) {
            const unsigned mid=lo+(hi-lo)/2;
            const auto* p=data+mid*entry;
            const auto value=Key(p);
            if(key!=value) {
                if(value<key)lo=mid+1;else hi=mid;
                continue;
            }
            std::vector<unsigned char> packed(detail::GetU32(p+16));
            if(!read_(U64(p+8),packed.size(),packed.data()) ||
               Crc32(packed.data(),packed.size())!=detail::GetU32(p+20))return false;
            std::vector<std::uint16_t> nodes(side*side);
            auto* raw=reinterpret_cast<unsigned char*>(nodes.data());
            if(!Inflate(packed.data(),packed.size(),raw,maxRaw))return false;
            for(unsigned j=0;j<nodes.size();++j) {
                const unsigned q=raw[2*j]|unsigned(raw[2*j+1])<<8;
                if(q>42000u)return false; // source contract: -500..10000 m, no nodata
                nodes[j]=std::uint16_t(q);
            }
            out.swap(nodes);
            loaded_.fetch_add(1,std::memory_order_relaxed);
            return true;
        }
        return true;
    }
    const std::uint16_t* Nodes(int bx,int by,bool io,bool& pending) const {
        if(by<0 || by>=ny)return nullptr;
        bx=(bx+nx)%nx;
        if(!Present(unsigned(bx),unsigned(by)))return nullptr;
        const int key=by*nx+bx;
        auto* pick=&tiles_[0];
        for(auto& t:tiles_) {
            if(t.key==key){pick=&t;break;}
            if(t.stamp<pick->stamp)pick=&t;
        }
        if(pick->key!=key) {
            if(!io){pending=true;return nullptr;}
            std::vector<std::uint16_t> rows;
            if(!Decode(unsigned(key),rows))bad_.fetch_add(1,std::memory_order_relaxed);
            pick->q.swap(rows);pick->key=key;
        }
        pick->stamp=++stamp_;
        return pick->q.empty() ? nullptr : pick->q.data();
    }
    bool Fill(Patch& patch,bool io) const {
        const int bx=patch.x/side,by=patch.y/side,i=patch.x%side,j=patch.y%side;
        const int dx=i<band ? -1 : i>=side-band ? 1 : 0;
        const int dy=j<band ? -1 : j>=side-band ? 1 : 0;
        std::unique_lock<std::mutex> hold(lock_,std::defer_lock);
        if(io)hold.lock();else if(!hold.try_lock())return false;
        bool pending=false;
        const auto* a=Nodes(bx,by,io,pending);
        if(!a)return !pending;
        // Look ahead through the whole feather. A corrupt neighbour is
        // discovered before its boundary rather than at the first step
        // into it. At most four of the twelve LRU slots are pinned here.
        const auto* b=dx ? Nodes(bx+dx,by,io,pending) : nullptr;
        const auto* c=dy ? Nodes(bx,by+dy,io,pending) : nullptr;
        const auto* d=dx && dy ? Nodes(bx+dx,by+dy,io,pending) : nullptr;
        if(pending)return false;
        patch.missing=unsigned(dx && !b)|(unsigned(dy && !c)<<1)|(unsigned(dx && dy && !d)<<2);
        for(int k=0;k<4;++k) {
            const int u=i+(k&1),v=j+(k>>1);
            const auto* src=v<side ? (u<side ? a : b) : (u<side ? c : d);
            if(src){patch.q[k]=src[(v%side)*side+u%side];patch.valid|=1u<<k;}
        }
        return true;
    }
public:
    struct Reading {
        std::int64_t height=0,weight=0; // 16.16 m and 0..65536
        bool covered=false;
        std::int64_t Blend(std::int64_t coarse) const noexcept {
            return (height*weight+coarse*(unit-weight))>>16;
        }
    };
    static std::shared_ptr<const WorldDem> Open(const Reader& read,std::uint64_t size) {
        using detail::GetU32;
        unsigned char h[header]{};
        if(!read || size<header || !read(0,header,h) || std::memcmp(h,"EDWG",4) || GetU32(h+4)!=1 ||
           GetU32(h+8)!=side || GetU32(h+12)!=density || GetU32(h+16)!=4 ||
           GetU32(h+24)!=entry || U64(h+32)!=header || U64(h+40)!=size ||
           GetU32(h+56)!=500 || GetU32(h+60)!=0)return {};
        auto dem=std::make_shared<WorldDem>();
        dem->read_=read;
        if(!dem->Index(size,h))return {};
        dem->serial_=next_.fetch_add(1,std::memory_order_relaxed)+1;
        return dem;
    }
    static std::shared_ptr<const WorldDem> Rejected() {
        auto dem=std::make_shared<WorldDem>();dem->bad_=1;return dem;
    }
    bool Ready() const noexcept {return serial_!=0;}
    unsigned IndexCrc() const noexcept {return indexCrc_;}
    unsigned Tiles() const noexcept {return count_;}
    unsigned Loaded() const noexcept {return loaded_.load(std::memory_order_relaxed);}
    unsigned Bad() const noexcept {return bad_.load(std::memory_order_relaxed);}
    bool IntersectsBlock(double lat,double lon) const noexcept {
        if(!serial_ || !(std::abs(lat)<=90. && std::abs(lon)<=180.))return false;
        // The rotated Earth grid never stretches a 1024 m block beyond
        // its 724.1 m half-diagonal. 0.007 degrees includes a further
        // 1 arc-second interpolation halo. Longitudes wrap, rows don't.
        constexpr double arc=.007,rad=3.14159265358979323846/180.;
        const int first=(std::max)(0,int(std::floor((90.-lat-arc)*16.)));
        const int last=(std::min)(ny-1,int(std::floor((90.-lat+arc)*16.)));
        for(int by=first;by<=last;++by) {
            if(!coverage_[by])continue;
            if(std::abs(lat)+arc>=90.)return true;
            const double width=arc/std::cos((std::abs(lat)+arc)*rad);
            if(width>=180.)return true;
            const int west=int(std::floor((180.+lon-width)*16.)),east=int(std::floor((180.+lon+width)*16.));
            for(int i=west;i<=east;++i)if(Present(unsigned((i+nx)%nx),unsigned(by)))return true;
        }
        return false;
    }
    Reading Sample(double lat,double lon,bool io=true) const noexcept {
        if(!serial_ || !(std::abs(lat)<90. && std::abs(lon)<=180.))return {};
        constexpr auto width=std::int64_t(nx)*side*unit;
        const auto a=std::int64_t((lon+180.)*(density*double(unit))+.5)%width;
        const auto b=std::int64_t((90.-lat)*(density*double(unit))+.5);
        const int x=int(a>>16),y=int(b>>16);
        if(y>=ny*side || !Present(unsigned(x/side),unsigned(y/side)))return {};
        static thread_local Patch recent[64]{};
        auto& p=recent[(x+13*y)&63];
        if(p.owner!=serial_ || p.x!=x || p.y!=y) {
            Patch next{serial_,x,y,0,0,{}};
            try {if(!Fill(next,io))return {};}
            catch(...) {if(io)bad_.fetch_add(1,std::memory_order_relaxed);return {};}
            p=next;
        }
        if(!p.valid)return {};
        const auto fx=a&65535,fy=b&65535;
        std::int64_t h=0;
        if(p.valid==15u) {
            const auto top=p.q[0]*(unit-fx)+p.q[1]*fx,bot=p.q[2]*(unit-fx)+p.q[3]*fx;
            h=(top*(unit-fy)+bot*fy+(1<<17))>>18;
        } else {
            // The last interval before a hole can lack one or more
            // corners. Renormalise the actual samples. Never inject a
            // fabricated sea-level node next to a steep mountain.
            std::int64_t sum=0,norm=0;
            for(int k=0;k<4;++k)if(p.valid&(1u<<k)) {
                const auto w=(k&1 ? fx : unit-fx)*(k&2 ? fy : unit-fy);
                sum+=w*p.q[k];norm+=w;
            }
            h=(sum*16384+norm/2)/norm;
        }
        std::int64_t w=unit;
        if(p.missing) {
            constexpr auto span=std::int64_t(side)*unit;
            const auto u=a%span,v=b%span;
            const auto wx=FeatherWeight((std::min)(u,span-u),band*unit);
            const auto wy=FeatherWeight((std::min)(v,span-v),band*unit);
            if(p.missing&3u)w=((p.missing&1u ? wx : unit)*(p.missing&2u ? wy : unit))>>16;
            else w=unit-(((unit-wx)*(unit-wy))>>16);
        }
        return {h-500ll*unit,w,true};
    }
};
