// Colour only. An EDWM base map is optional: it cannot change a height,
// a road, a scripted spawn or the bytes of the high-resolution site atlas.
// The level-6 NASA Blue Marble tiles have 240 cell centres per degree.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace crew::streamworld::site {
// The raster has no pole sample: its outermost row is half a cell
// from the pole, and all longitudes meet beyond it. Join the row to
// the one common value at the date-line seam. The smoothstep has no
// slope at the apex and leaves every measured cell centre unchanged.
inline unsigned PoleWeight(double lat,double density) noexcept {
    const double u=1.-(90.-std::abs(lat))*(2.*density);
    return u>0. ? unsigned(u*u*(3.-2.*u)*65536.+.5) : 0u;
}
// Optional measured land cover paired with the photo reader. Binding is
// done once per EDWH place, before any material queries are issued.
struct EarthRoad {
    std::uint8_t kind=0,flags=0;
    double width=0;
    std::vector<std::array<std::int16_t,2>> pts; // 1/16 m, block frame
};
struct EarthCover {
    virtual ~EarthCover()=default;
    virtual int Bind(const unsigned char name[32],int east,int north) const noexcept=0;
    virtual bool ClassAt(int id,int x256,int z256,bool allowIO,std::uint8_t& result) const noexcept=0;
    virtual bool Roads(int id,int bx,int bz,std::vector<EarthRoad>& roads) const=0;
};
class EarthImage {
public:
    // A terrain build may cross dozens of JPEGs near a pole. Balance
    // the codec's first thread setup at batch end, and all subsequent
    // ones immediately. A batch hitting only cached tiles does no setup.
    // Never retain the codec, apartment or a callback after the build.
    class DecodeBatch {
    public:
        using Release=void(*)() noexcept;
        DecodeBatch() noexcept {++depth_;}
        DecodeBatch(const DecodeBatch&)=delete;
        DecodeBatch& operator=(const DecodeBatch&)=delete;
        ~DecodeBatch() {
            if(--depth_==0 && pending_) {
                const auto finish=pending_;
                pending_=nullptr;
                finish();
            }
        }
        static void Balance(Release finish) noexcept {
            if(depth_ && !pending_)pending_=finish;
            else finish();
        }
    private:
        inline static thread_local unsigned depth_=0;
        inline static thread_local Release pending_=nullptr;
    };
    using LandClass=std::function<int(double,double,bool)>;
    using Read=std::function<bool(std::uint64_t,std::size_t,unsigned char*)>;
    using Decode=bool(*)(const unsigned char*,std::size_t,unsigned,unsigned,unsigned,unsigned,std::vector<std::uint32_t>&);
    static constexpr unsigned kSide=1350,kCols=64,kRows=32,kPixels=kSide*kCols,kLines=kSide*kRows;
    static constexpr unsigned kFirst=1+2+8+32+128+512,kAll=kFirst+kCols*kRows;
    static constexpr unsigned kHeader=16,kTable=kAll*12;
    static std::shared_ptr<const EarthImage> Open(const Read& read,std::uint64_t bytes,Decode decode,
                                                  std::shared_ptr<const EarthCover> cover={},LandClass land={}) {
        unsigned char head[kHeader]{};
        if(!read || !decode || bytes<kHeader+kTable || !read(0,kHeader,head) ||
           std::memcmp(head,"EDWM",4) || U32(head+4)!=1 || U32(head+8)!=kSide || U32(head+12)!=7)return {};
        auto result=std::make_shared<EarthImage>();
        std::vector<unsigned char> table(kTable);
        if(!read(kHeader,kTable,table.data()))return {};
        std::uint64_t end=kHeader+kTable;
        for(unsigned i=0;i<kAll;++i) {
            const auto* p=table.data()+i*12;
            const auto offs=U32(p)|(std::uint64_t(U32(p+4))<<32);
            const unsigned len=U32(p+8);
            if(offs<end || offs>bytes || len>bytes-offs || !len || len>8u*1024*1024)return {};
            end=offs+len;
            if(i>=kFirst)result->tiles_[i-kFirst]={offs,len};
        }
        result->read_=read;result->decode_=decode;result->cover_=std::move(cover);
        result->land_=std::move(land);
        result->serial_=next_.fetch_add(1,std::memory_order_relaxed)+1;
        return result;
    }
    // A missing base pyramid does not invalidate the independent
    // regional JPEG decoder, measured land classes or vector roads.
    static std::shared_ptr<const EarthImage> LocalLayers(Decode decode,std::shared_ptr<const EarthCover> cover,
                                                          LandClass land) {
        auto result=std::make_shared<EarthImage>();
        result->decode_=decode;result->cover_=std::move(cover);result->land_=std::move(land);
        return result;
    }
    bool HasGlobal() const noexcept {return serial_!=0;}
    bool Sample(double lat,double lon,std::uint8_t rgb[3],bool allowIO=true) const noexcept {
        if(!serial_ || !rgb || !(std::abs(lat)<=90. && std::abs(lon)<=180.))return false;
        const auto w=PoleWeight(lat,240.);
        if(!w)return Raster(lat,lon,rgb,allowIO);
        if(w==65536u)return Raster(lat,-180.,rgb,allowIO);
        std::uint8_t edge[3]{},pole[3]{};
        if(!Raster(lat,lon,edge,allowIO) || !Raster(lat,-180.,pole,allowIO))return false;
        for(int k=0;k<3;++k)rgb[k]=std::uint8_t((edge[k]*(65536u-w)+pole[k]*w+32768u)>>16);
        return true;
    }
private:
    bool Raster(double lat,double lon,std::uint8_t rgb[3],bool allowIO) const noexcept {
        double u=(lon+180.)*240.-.5;
        if(u<0)u+=kPixels;
        const double v=std::clamp((90.-lat)*240.-.5,0.,double(kLines-1));
        const unsigned x=static_cast<unsigned>(u),y=static_cast<unsigned>(v);
        struct Patch {std::uint64_t serial;unsigned x,y;std::uint32_t q[4];};
        // Repeated points of one block typically touch fewer than 16
        // image cells. Cache values, never pointers to an old map.
        static thread_local Patch local[64]{};
        auto& patch=local[(x+11*y)&63];
        if(patch.serial!=serial_ || patch.x!=x || patch.y!=y) {
            Patch fresh{serial_,x,y,{}};
            try {
                if(!Quad(x,y,fresh.q,allowIO))return false;
            } catch(...) {return false;}
            patch=fresh;
        }
        const auto fx=static_cast<unsigned>((u-x)*65536.),fy=static_cast<unsigned>((v-y)*65536.);
        for(unsigned k=0;k<3;++k) {
            const unsigned shift=16-8*k;
            const auto c=[&](int n){return std::uint64_t((patch.q[n]>>shift)&255u);};
            const auto a=c(0)*(65536-fx)+c(1)*fx,b=c(2)*(65536-fx)+c(3)*fx;
            rgb[k]=static_cast<std::uint8_t>((a*(65536-fy)+b*fy+(1ull<<31))>>32);
        }
        return true;
    }
public:
    bool DecodeSheet(const std::vector<unsigned char>& bytes,std::vector<std::uint32_t>& pixels) const {
        return decode_ && decode_(bytes.data(),bytes.size(),512,512,0,512,pixels) && pixels.size()==512u*512u;
    }
    bool HasWorldCover() const noexcept {return bool(land_);}
    int WorldClass(double lat,double lon,bool io) const noexcept {return land_ ? land_(lat,lon,io) : -1;}
    const EarthCover* Cover() const noexcept {return cover_.get();}
    unsigned Decoded() const noexcept {return decoded_.load(std::memory_order_relaxed);}
private:
    struct Entry {std::uint64_t offset=0;unsigned length=0;};
    struct Slot {
        unsigned id=kAll;
        std::uint64_t stamp=0;
        std::vector<std::uint32_t> pixels;
    };
    std::array<Entry,kCols*kRows> tiles_{};
    // Four whole tiles (~28 MiB). Near a pole even a small patch of
    // terrain can span all 64 longitude tiles. Keep only their inner
    // strips (at most ~32 MiB for a whole polar cap) at native resolution.
    // North and south share slots. No worker or native handle in TLS.
    static constexpr unsigned kPolarRows=96;
    static bool Polar(unsigned y) noexcept {return y<kPolarRows || y>=kLines-kPolarRows;}
    mutable std::array<Slot,4> cache_{};
    mutable std::array<Slot,kCols> caps_{};
    mutable std::mutex lock_;
    mutable std::uint64_t use_=0;
    mutable std::atomic<unsigned> decoded_{0};
    std::uint64_t serial_=0;
    inline static std::atomic<std::uint64_t> next_{0};
    Read read_;
    Decode decode_=nullptr;
    std::shared_ptr<const EarthCover> cover_;
    LandClass land_;
    static std::uint32_t U32(const unsigned char* d) noexcept {
        return d[0]|(std::uint32_t(d[1])<<8)|(std::uint32_t(d[2])<<16)|(std::uint32_t(d[3])<<24);
    }
    const std::uint32_t* Pixel(unsigned x,unsigned y,bool allowIO) const {
        const unsigned id=y/kSide*kCols+x/kSide;
        auto* victim=&cache_[0];
        const unsigned full=(y%kSide)*kSide+x%kSide;
        for(auto& slot:cache_) {
            if(slot.id==id) {
                slot.stamp=++use_;
                return slot.pixels.empty() ? nullptr : slot.pixels.data()+full;
            }
            if(slot.stamp<victim->stamp)victim=&slot;
        }
        const bool pole=Polar(y);
        const unsigned start=pole && y>=kLines-kPolarRows ? (kSide-kPolarRows)*kSide : 0u;
        const unsigned pos=full-start;
        if(pole) {
            victim=&caps_[x/kSide];
            if(victim->id==id)return victim->pixels.empty() ? nullptr : victim->pixels.data()+pos;
        }
        if(!allowIO)return nullptr;
        const auto& e=tiles_[id];
        std::vector<unsigned char> jpeg(e.length);
        std::vector<std::uint32_t> tmp;
        // A broken tile has a cached negative result. Never retry it
        // for every vertex of a 4 m lattice or expose partially decoded data.
        const unsigned rows=pole ? kPolarRows : kSide;
        const bool ok=read_(e.offset,e.length,jpeg.data()) &&
                      decode_(jpeg.data(),jpeg.size(),kSide,kSide,start/kSide,rows,tmp) && tmp.size()==kSide*rows;
        victim->id=id;victim->stamp=++use_;
        if(!ok) {victim->pixels.clear();return nullptr;}
        victim->pixels.swap(tmp);
        decoded_.fetch_add(1,std::memory_order_relaxed);
        return victim->pixels.data()+pos;
    }
    bool Quad(unsigned x,unsigned y,std::uint32_t q[4],bool allowIO) const {
        std::unique_lock<std::mutex> hold(lock_,std::defer_lock);
        if(allowIO)hold.lock();else if(!hold.try_lock())return false;
        const unsigned east=(x+1)%kPixels,south=(std::min)(y+1,kLines-1);
        const auto* p=Pixel(x,y,allowIO);
        if(!p)return false;
        if(x/kSide==east/kSide && y/kSide==south/kSide && Polar(y)==Polar(south)) {
            const unsigned next=south!=y ? kSide : 0;
            q[0]=p[0];q[1]=p[1];q[2]=p[next];q[3]=p[next+1];return true;
        }
        q[0]=*p;
        for(int i=1;i<4;++i) {
            const auto* corner=Pixel(i&1 ? east : x,i&2 ? south : y,allowIO);
            if(!corner)return false;
            q[i]=*corner;
        }
        return true;
    }
};
} // namespace crew::streamworld::site
