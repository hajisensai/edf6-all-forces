// Included by streamworld_surface.h, after the EDWS layout. The named
// mission loads its own authored water and roads; a geographic origin
// can encounter any such place. Read only the 8 m classification block
// at the query. Retain the small road section for the visible terrain
// worker only. Never read the place's 769 x 769 colour grids.
class EarthCoverFile final : public site::EarthCover {
    static constexpr int blocks=kNearBlocks*kNearBlocks;
    static constexpr unsigned grid=kNodes*kNodes;
    static constexpr unsigned prefix=2*grid+3*kTintNodes*kTintNodes+2;
    static constexpr int extent=-kNearFirst*1024*256;
    struct Entry {std::uint64_t offset;unsigned bytes,raw,crc;};
    struct Place {
        unsigned char name[32];
        int east,north;
        Entry entries[blocks];
    };
    struct Slot {
        int key=-1;
        std::uint64_t stamp=0;
        std::vector<unsigned char> cells,roads;
    };
    Reader read_;
    std::vector<Place> places_;
    mutable std::mutex mutex_;
    mutable std::uint64_t used_=0;
    mutable std::array<Slot,32> cache_{};
    bool Decode(const Entry& entry,Slot& slot) const {
        std::vector<unsigned char> zipped(entry.bytes),raw(entry.raw);
        if(!read_(entry.offset,zipped.size(),zipped.data()) ||
           !site::Inflate(zipped.data(),zipped.size(),raw.data(),raw.size()) ||
           site::Crc32(raw.data(),raw.size())!=entry.crc)return false;
        for(unsigned i=0;i<grid;++i)if(raw[i]>=kClasses || raw[grid+i]>120)return false;
        slot.cells.assign(raw.begin(),raw.begin()+grid);
        if(raw.size()-prefix<=65536)slot.roads.assign(raw.begin()+prefix-2,raw.end());
        return true;
    }
    // Call only under mutex_. Negative entries have the same eviction
    // policy as good entries and cannot reuse another archive's vectors.
    const Slot* Read(int id,int index,bool allowIO) const {
        const int key=id*blocks+index;
        Slot* pick=&cache_[0];
        for(auto& slot:cache_) {
            if(slot.key==key){pick=&slot;break;}
            if(slot.stamp<pick->stamp)pick=&slot;
        }
        if(pick->key!=key) {
            if(!allowIO)return nullptr;
            Slot fresh;
            if(!Decode(places_[id].entries[index],fresh))fresh={};
            fresh.key=key;
            *pick=std::move(fresh);
        }
        pick->stamp=++used_;
        return pick->cells.empty() ? nullptr : pick;
    }
public:
    static std::shared_ptr<const EarthCoverFile> Open(const Reader& read,std::uint64_t bytes) {
        using streamworld::detail::GetU32;
        unsigned char head[kHeadBytes]{};
        if(!read || bytes<kHeadBytes || !read(0,sizeof head,head) || std::memcmp(head,"EDWS",4) ||
           GetU32(head+4)!=kPackVersion || detail::U64(head+40)!=bytes)return {};
        const unsigned count=GetU32(head+8);
        const auto start=detail::U64(head+16),credit=detail::U64(head+24),text=detail::U64(head+32);
        if(!count || count>512 || start<kHeadBytes || start>bytes || count*kPlaceBytes>bytes-start ||
           credit>bytes || text>bytes-credit)return {};
        std::vector<unsigned char> rows(count*kPlaceBytes);
        if(!read(start,rows.size(),rows.data()))return {};
        std::vector<unsigned char> table((blocks+1)*kEntryBytes);
        auto out=std::make_shared<EarthCoverFile>();
        out->places_.resize(count);
        out->read_=read;
        auto tableEnd=start+rows.size(),dataEnd=credit+text;
        for(unsigned i=0;i<count;++i) {
            const auto* rec=rows.data()+i*kPlaceBytes;
            const auto pos=detail::U64(rec+56);
            if(pos<tableEnd || pos>credit || table.size()>credit-pos || !read(pos,table.size(),table.data()) ||
               !std::memchr(rec,0,32) || !rec[0] || int(GetU32(rec+40))!=kNearFirst || int(GetU32(rec+44))!=kNearFirst ||
               GetU32(rec+48)!=kNearBlocks || GetU32(rec+52)!=kFarNodes)return {};
            auto& place=out->places_[i];
            std::memcpy(place.name,rec,32);
            place.east=int(GetU32(rec+32));place.north=int(GetU32(rec+36));
            tableEnd=pos+table.size();
            auto hash=site::Fnv(14695981039346656037ull,rec,kPlaceBytes-16);
            for(int j=0;j<=blocks;++j) {
                const auto* p=table.data()+j*kEntryBytes;
                Entry entry{detail::U64(p),GetU32(p+8),GetU32(p+12),GetU32(p+16)};
                if(entry.offset<dataEnd || !entry.bytes || entry.bytes>(1u<<24) || entry.offset>bytes ||
                   entry.bytes>bytes-entry.offset || entry.raw>(1u<<24) ||
                   (j==blocks ? entry.raw!=4u*kFarNodes*kFarNodes : entry.raw<prefix))return {};
                if(j<blocks)place.entries[j]=entry;
                hash=site::Fnv(hash,p+12,8);
                dataEnd=entry.offset+entry.bytes;
            }
            if(hash!=detail::U64(rec+64))return {};
        }
        return out;
    }
    int Bind(const unsigned char name[32],int east,int north) const noexcept override {
        for(std::size_t i=0;i<places_.size();++i) {
            const auto& p=places_[i];
            if(p.east==east && p.north==north && !std::memcmp(name,p.name,32))return int(i);
        }
        return -1;
    }
    bool ClassAt(int id,int x256,int z256,bool allowIO,std::uint8_t& result) const noexcept override {
        if(id<0 || std::size_t(id)>=places_.size() || x256< -extent || x256>extent || z256< -extent || z256>extent)return false;
        // Nearest sample in the continuous site grid, assigning a shared
        // edge always to the same block even after the local origin moves.
        constexpr int cells=kNodes-1;
        const int x=(x256+extent+128*kNode)/(256*kNode),z=(z256+extent+128*kNode)/(256*kNode);
        const int bx=(std::min)(x/cells,kNearBlocks-1),bz=(std::min)(z/cells,kNearBlocks-1);
        const int index=bz*kNearBlocks+bx;
        const int offset=(z-bz*cells)*kNodes+x-bx*cells;
        try {
            std::unique_lock<std::mutex> hold(mutex_,std::defer_lock);
            if(allowIO)hold.lock();else if(!hold.try_lock())return false;
            const auto* pick=Read(id,index,allowIO);
            if(!pick)return false;
            result=pick->cells[offset];
            return true;
        } catch(...) {return false;}
    }
    bool Roads(int id,int bx,int bz,std::vector<Road>& out) const override {
        out.clear();
        if(id<0 || std::size_t(id)>=places_.size() ||
           bx<kNearFirst || bz<kNearFirst || bx>=kNearFirst+kNearBlocks || bz>=kNearFirst+kNearBlocks)return false;
        const int index=(bz-kNearFirst)*kNearBlocks+bx-kNearFirst;
        std::vector<unsigned char> bytes;
        {
            std::lock_guard<std::mutex> hold(mutex_);
            const auto* slot=Read(id,index,true);
            if(!slot)return false;
            if(!slot->roads.empty())bytes=slot->roads;
            else {
                // An unusually large vector section stays outside the
                // bounded LRU. Re-read this block without discarding it.
                const auto& entry=places_[id].entries[index];
                std::vector<unsigned char> zipped(entry.bytes),raw(entry.raw);
                if(!read_(entry.offset,zipped.size(),zipped.data()) ||
                   !site::Inflate(zipped.data(),zipped.size(),raw.data(),raw.size()) ||
                   site::Crc32(raw.data(),raw.size())!=entry.crc)return false;
                bytes.assign(raw.begin()+prefix-2,raw.end());
            }
        }
        if(detail::Roads(bytes.data(),bytes.size(),out))return true;
        out.clear();
        return false;
    }
};
