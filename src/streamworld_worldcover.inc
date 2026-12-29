// Included by streamworld_surface.h. EDWC v1 (tools/worldcover_cache.py)
// contains selected native ESA WorldCover v200 GeoTIFF Deflate tiles.
// Pixel numbers refer to the global longitude/latitude grid, including
// gaps. Each 3 degree TIFF starts a new 1024-pixel tile grid. Its final
// 160 real columns/rows never alias the next file's padding.
class WorldCover {
    static constexpr unsigned side=1024,degree=12000,sheet=36000,record=24;
    static constexpr unsigned patchSide=32;
    static_assert(sheet%patchSide==0 && side%patchSide==0);
    struct Slot {
        std::uint64_t key=~0ull,stamp=0;
        std::vector<unsigned char> cells;
    };
    struct Patch {
        std::uint64_t owner;
        unsigned x,y;
        unsigned char cells[patchSide*patchSide];
    };
    Reader read_;
    std::vector<unsigned char> index_;
    mutable std::array<Slot,8> cache_{};
    mutable std::uint64_t used_=0;
    mutable std::mutex mutex_;
    inline static std::atomic<std::uint64_t> next_{0};
    std::uint64_t id_=0;

    static unsigned First(unsigned pixel) noexcept {return pixel-(pixel%sheet)%side;}
    const unsigned char* Entry(std::uint64_t key) const noexcept {
        std::size_t lo=0,hi=index_.size()/record;
        while(lo<hi) {
            const auto mid=lo+(hi-lo)/2;
            const auto* p=index_.data()+mid*record;
            const auto k=detail::U64(p);
            if(key==k)return p;
            if(key<k)hi=mid;
            else lo=mid+1;
        }
        return nullptr;
    }
    bool Fill(unsigned x,unsigned y,bool io,Patch& patch) const {
        const unsigned left=First(x),top=First(y);
        const auto key=(std::uint64_t(top)<<32)|left;
        const auto* p=Entry(key);
        if(!p) {
            // A missing area is immutable. Avoid repeated index searches
            // on the many points of a block beyond the source coverage.
            std::memset(patch.cells,0,sizeof patch.cells);
            return true;
        }
        std::unique_lock<std::mutex> hold(mutex_,std::defer_lock);
        if(io)hold.lock();else if(!hold.try_lock())return false;
        Slot* pick=&cache_[0];
        for(auto& slot:cache_) {
            if(slot.key==key){pick=&slot;break;}
            if(slot.stamp<pick->stamp)pick=&slot;
        }
        if(pick->key!=key) {
            if(!io)return false;
            std::vector<unsigned char> zipped(streamworld::detail::GetU32(p+16)),raw(side*side);
            if(!read_(detail::U64(p+8),zipped.size(),zipped.data()) ||
               site::Crc32(zipped.data(),zipped.size())!=streamworld::detail::GetU32(p+20) ||
               !site::Inflate(zipped.data(),zipped.size(),raw.data(),raw.size()))raw.clear();
            pick->cells.swap(raw);pick->key=key;
        }
        pick->stamp=++used_;
        if(pick->cells.empty())std::memset(patch.cells,0,sizeof patch.cells);
        else for(unsigned j=0;j<patchSide;++j)
            std::memcpy(patch.cells+j*patchSide,pick->cells.data()+(y-top+j)*side+(x-left),patchSide);
        return true;
    }
public:
    static std::shared_ptr<const WorldCover> Open(const Reader& read,std::uint64_t bytes) {
        using streamworld::detail::GetU32;
        unsigned char head[64]{};
        if(!read || bytes<sizeof head || !read(0,sizeof head,head) || std::memcmp(head,"EDWC",4) ||
           GetU32(head+4)!=1 || GetU32(head+8)!=side || GetU32(head+12)!=degree || GetU32(head+16)!=sheet ||
           GetU32(head+24)!=record || detail::U64(head+32)!=sizeof head || detail::U64(head+40)!=bytes ||
           GetU32(head+56)!=2021 || GetU32(head+60)!=200)return {};
        const unsigned n=GetU32(head+20),credit=GetU32(head+28);
        constexpr unsigned per=(sheet+side-1)/side;
        if(!n || n>120u*60u*per*per || !credit || credit>(1u<<23) || sizeof head+n*record+credit>bytes)return {};
        auto out=std::make_shared<WorldCover>();
        out->index_.resize(n*record);
        auto& table=out->index_;
        std::vector<unsigned char> note(credit);
        if(!read(sizeof head,table.size(),table.data()) ||
           !read(sizeof head+table.size(),note.size(),note.data()) ||
           site::Crc32(table.data(),table.size())!=GetU32(head+48) ||
           site::Crc32(note.data(),note.size())!=GetU32(head+52))return {};
        std::uint64_t previous=0,end=sizeof head+table.size()+note.size();
        for(unsigned i=0;i<n;++i) {
            const auto* p=table.data()+i*record;
            const unsigned x=GetU32(p),y=GetU32(p+4),len=GetU32(p+16);
            const auto key=detail::U64(p),start=detail::U64(p+8);
            if(x>=360*degree || y>=180*degree || First(x)!=x || First(y)!=y || (i && previous>=key) ||
               !len || len>2*side*side || start!=end || len>bytes-end)return {};
            previous=key;end+=len;
        }
        if(end!=bytes)return {};
        out->read_=read;
        out->id_=next_.fetch_add(1,std::memory_order_relaxed)+1;
        return out;
    }
    // Nearest categorical sample at the same geographic point as the
    // photo. A missing or unrecognised class defers to that photo.
    int ClassAt(double lat,double lon,bool io) const noexcept {
        if(!id_ || !(std::abs(lat)<=90. && std::abs(lon)<=180.))return -1;
        if(std::abs(lat)==90.)lon=-180.;
        const unsigned x=unsigned((lon+180.)*degree)%(360*degree);
        const unsigned y=(std::min)(unsigned((90.-lat)*degree),180*degree-1);
        const unsigned i=x/patchSide,j=y/patchSide;
        static thread_local Patch patches[8]{};
        auto& p=patches[(i+3*j)&7];
        if(p.owner!=id_ || p.x!=i || p.y!=j) {
            try {if(!Fill(i*patchSide,j*patchSide,io,p))return -1;}
            catch(...) {return -1;}
            p.owner=id_;p.x=i;p.y=j;
        }
        switch(p.cells[y%patchSide*patchSide+x%patchSide]) {
        case 10:return kTree; case 20:return kShrub; case 30:return kGrass;
        case 40:return kCrop; case 50:return kBuilt; case 60:return kBare;
        case 70:return kSnow; case 80:return kWater; case 90:case 95:return kWetland;
        case 100:return kMoss;
        default:return -1;
        }
    }
};
