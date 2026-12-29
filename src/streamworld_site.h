// A real place's ground out of the hi-res pack (EDWH v1: docs/notes/streamworld-data.md section 4, pylib/hires_format.py): no Windows,
// no game, standard library only. The reference is pylib/hires_format.py SiteGround; tests/test_streamworld_site.py compares the
// two bit for bit through tools/streamworld_site_check.cpp inside the regional fit. The optional global extension
// uses a rotated sphere and libm outside that fit. The EDWH cells themselves use integer interpolation.
//  - Inflate: raw zlib streams (RFC 1950 / 1951), the output's size known, Adler-32 checked;
//  - LoadSite: one site's height blocks and the coarse chunks round it, through a (offset, size) reader: the 240 MB file is
//    never read whole. Refused, with the reason, when anything is not what the place's STREAM was made for (the data hash);
//  - SiteTerrain: the ground (streamworld_logic.h Terrain) in the world frame: the place at (0, 0), x = -(east - e0),
//    z = north - n0, 4 m samples by the integer Catmull-Rom of the 32 m nodes, eased to the coarse world over the rectangle's rim.
#pragma once
#include "streamworld_logic.h"
#include "streamworld_earth_image.h"

#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>

namespace crew::streamworld::surface { class Surface; }
namespace crew::streamworld::site {

// ---------------------------------------------------------------------------------------------------- bytes
// `state`: 0xFFFFFFFF before the first piece; the CRC is its complement after the last.
inline std::uint32_t Crc32Part(std::uint32_t c,const unsigned char* p,std::size_t n) noexcept {
    static const std::array<std::uint32_t,256> table=[] {
        std::array<std::uint32_t,256> t{};
        for(std::uint32_t i=0;i<256;++i) {
            std::uint32_t c=i;
            for(int k=0;k<8;++k)c=c&1 ? 0xEDB88320u^(c>>1) : c>>1;
            t[i]=c;
        }
        return t;
    }();
    for(std::size_t i=0;i<n;++i)c=table[(c^p[i])&0xFF]^(c>>8);
    return c;
}
inline std::uint32_t Crc32(const unsigned char* p,std::size_t n) noexcept { return ~Crc32Part(0xFFFFFFFFu,p,n); }
inline std::uint64_t Fnv(std::uint64_t v,const void* p,std::size_t n) noexcept {
    for(std::size_t i=0;i<n;++i){v^=static_cast<const unsigned char*>(p)[i];v*=1099511628211ull;}
    return v;
}

// RFC 1951, one canonical-Huffman table: symbols by code length.
class Inflater {
public:
    Inflater(const unsigned char* p,std::size_t n,unsigned char* out,std::size_t size) noexcept : p_(p),n_(n),out_(out),size_(size) {}
    // The whole deflate stream; false when malformed or not exactly `size` bytes.
    bool Run() noexcept {
        for(bool last=false;!last;) {
            last=Bits(1)!=0;
            const unsigned type=Bits(2);
            if(bad_)return false;
            if(type==0) {
                bits_=0;have_=0;
                if(n_-at_<4)return false;
                const unsigned len=p_[at_]|p_[at_+1]<<8,inv=p_[at_+2]|p_[at_+3]<<8;
                at_+=4;
                if((len^0xFFFFu)!=inv || n_-at_<len || size_-made_<len)return false;
                std::memcpy(out_+made_,p_+at_,len);at_+=len;made_+=len;
            } else if(type==1) {
                std::uint8_t l[320];
                for(int i=0;i<288;++i)l[i]=static_cast<std::uint8_t>(i<144 ? 8 : i<256 ? 9 : i<280 ? 7 : 8);
                for(int i=288;i<320;++i)l[i]=5;
                if(!Build(lit_,l,288) || !Build(dist_,l+288,32) || !Codes())return false;
            } else if(type==2) {
                if(!Tables() || !Codes())return false;
            } else return false;
        }
        return made_==size_;
    }
    std::size_t Used() const noexcept { return at_; }   // whole bytes taken (the bits left of the last one are its padding)
private:
    struct Huff { std::uint16_t count[16]={},symbol[288]={}; };
    unsigned Bits(int need) noexcept {
        while(have_<need) {
            if(at_>=n_){bad_=true;return 0;}
            bits_|=static_cast<std::uint32_t>(p_[at_++])<<have_;have_+=8;
        }
        const unsigned v=bits_&((1u<<need)-1u);
        bits_>>=need;have_-=need;
        return v;
    }
    static bool Build(Huff& h,const std::uint8_t* len,int n) noexcept {
        h=Huff{};
        for(int i=0;i<n;++i)++h.count[len[i]];
        h.count[0]=0;
        int left=1;
        for(int l=1;l<16;++l){left=(left<<1)-h.count[l];if(left<0)return false;}   // over-subscribed
        std::uint16_t at[16]={};
        for(int l=1;l<15;++l)at[l+1]=static_cast<std::uint16_t>(at[l]+h.count[l]);
        for(int i=0;i<n;++i)if(len[i])h.symbol[at[len[i]]++]=static_cast<std::uint16_t>(i);
        return true;
    }
    int Decode(const Huff& h) noexcept {
        int code=0,first=0,index=0;
        for(int l=1;l<16;++l) {
            code|=static_cast<int>(Bits(1));
            if(bad_)return -1;
            const int count=h.count[l];
            if(code-count<first)return h.symbol[index+(code-first)];
            index+=count;first=(first+count)<<1;code<<=1;
        }
        return -1;
    }
    bool Tables() noexcept {
        static constexpr std::uint8_t kOrder[19]={16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
        const int nl=static_cast<int>(Bits(5))+257,nd=static_cast<int>(Bits(5))+1,nc=static_cast<int>(Bits(4))+4;
        std::uint8_t l[320]={};
        if(bad_ || nl>286 || nd>30)return false;
        for(int i=0;i<nc;++i)l[kOrder[i]]=static_cast<std::uint8_t>(Bits(3));
        Huff code;
        if(bad_ || !Build(code,l,19))return false;
        std::uint8_t lens[320]={};
        for(int i=0;i<nl+nd;) {
            const int s=Decode(code);
            if(s<0)return false;
            if(s<16){lens[i++]=static_cast<std::uint8_t>(s);continue;}
            if(s==16 && i==0)return false;
            const std::uint8_t v=s==16 ? lens[i-1] : std::uint8_t{0};
            int run=s==16 ? 3+static_cast<int>(Bits(2)) : s==17 ? 3+static_cast<int>(Bits(3)) : 11+static_cast<int>(Bits(7));
            if(bad_ || i+run>nl+nd)return false;
            while(run--)lens[i++]=v;
        }
        return lens[256] && Build(lit_,lens,nl) && Build(dist_,lens+nl,nd);
    }
    bool Codes() noexcept {
        static constexpr std::uint16_t kLen[29]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
        static constexpr std::uint8_t kLenBits[29]={0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
        static constexpr std::uint16_t kDist[30]={1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,
                                                  6145,8193,12289,16385,24577};
        static constexpr std::uint8_t kDistBits[30]={0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
        for(;;) {
            const int s=Decode(lit_);
            if(s<0)return false;
            if(s<256){if(made_>=size_)return false;out_[made_++]=static_cast<unsigned char>(s);continue;}
            if(s==256)return true;
            if(s>285)return false;
            std::size_t len=kLen[s-257]+Bits(kLenBits[s-257]);
            const int d=Decode(dist_);
            if(d<0 || d>29)return false;
            const std::size_t back=kDist[d]+Bits(kDistBits[d]);
            if(bad_ || back>made_ || size_-made_<len)return false;
            for(;len;--len,++made_)out_[made_]=out_[made_-back];
        }
    }
    const unsigned char* p_;std::size_t n_,at_=0;
    unsigned char* out_;std::size_t size_,made_=0;
    std::uint32_t bits_=0;int have_=0;
    bool bad_=false;
    Huff lit_,dist_;
};
// A zlib stream of exactly `size` bytes unpacked.
inline bool Inflate(const unsigned char* p,std::size_t n,unsigned char* out,std::size_t size) noexcept {
    if(n<6 || (p[0]&15)!=8 || (p[0]>>4)>7 || (p[0]*256+p[1])%31 || (p[1]&0x20))return false;
    Inflater z(p+2,n-2,out,size);
    if(!z.Run())return false;
    const std::size_t at=2+z.Used();
    if(n-at!=4)return false;
    std::uint32_t a=1,b=0;
    for(std::size_t i=0;i<size;) {
        const std::size_t to=std::min(size,i+5552);
        for(;i<to;++i){a+=out[i];b+=a;}
        a%=65521;b%=65521;
    }
    return ((b<<16)|a)==(static_cast<std::uint32_t>(p[at])<<24|static_cast<std::uint32_t>(p[at+1])<<16|
                         static_cast<std::uint32_t>(p[at+2])<<8|static_cast<std::uint32_t>(p[at+3]));
}

// ---------------------------------------------------------------------------------------------------- the maths
constexpr std::int32_t kBlockM=5120,kNodeM=32,kBlockCells=kBlockM/kNodeM,kChunkNodes=kBlockCells+3;
constexpr std::int32_t kMaxSiteBlocks=20;
// The bundled TM-to-ETOPO fit covers each merged site's rectangle and
// 40,960 m on every side. Every member has at least a 20,480 m margin
// inside its site (pylib/hires_format.py fit_geo, tools/worldmap_hires.py).
constexpr std::int32_t kPlaceReach=61440;
// The last visible tile can be centred 2,048 m past the player and
// extend a further 16,384 m. Include that halo in the coarse reader.
constexpr std::int32_t kCoarseReach=kPlaceReach+20480;
constexpr std::int32_t kWarmReach=8192,kRegionBand=8192;
constexpr double kGeoScale=131072.0;

// 4 * the Catmull-Rom weights * 256 at k / 8 of a cell (they sum to 1024).
inline void CatmullRom(int k,std::int64_t w[4]) noexcept {
    const std::int64_t k1=k,k2=k1*k1,k3=k2*k1;
    w[0]=-k3+16*k2-64*k1;w[1]=3*k3-40*k2+1024;w[2]=-3*k3+32*k2+64*k1;w[3]=k3-8*k2;
}
// The bicubic's sum at 4 m position (px, py) from node (0, 0), 2^-20 of a q.
inline std::int64_t UpsampleSum(const std::uint16_t* q,std::int32_t w,std::int32_t h,std::int64_t px,std::int64_t py) noexcept {
    std::int64_t wx[4],wy[4];
    CatmullRom(static_cast<int>(px&7),wx);CatmullRom(static_cast<int>(py&7),wy);
    const std::int64_t cx=px>>3,cy=py>>3;
    std::int64_t t=0;
    for(int m=0;m<4;++m) {
        const std::int64_t r=std::clamp<std::int64_t>(cy+m-1,0,h-1);
        const std::uint16_t* row=q+r*w;
        std::int64_t s=0;
        for(int k=0;k<4;++k)s+=wx[k]*row[std::clamp<std::int64_t>(cx+k-1,0,w-1)];
        t+=wy[m]*s;
    }
    return t;
}
inline std::uint16_t Upsample(const std::uint16_t* q,std::int32_t w,std::int32_t h,std::int64_t px,std::int64_t py) noexcept {
    return static_cast<std::uint16_t>(std::clamp<std::int64_t>((UpsampleSum(q,w,h,px,py)+(1<<19))>>20,0,65535));
}
inline std::int64_t Upsample16(const std::uint16_t* q,std::int32_t w,std::int32_t h,std::int64_t px,std::int64_t py) noexcept {   // 2^-16 m
    const std::int64_t t=std::clamp<std::int64_t>(UpsampleSum(q,w,h,px,py),0,static_cast<std::int64_t>(65535)<<20);
    return ((t+32)>>6)-(static_cast<std::int64_t>(500)<<16);
}
inline std::int64_t FeatherWeight(std::int64_t d,std::int64_t feather) noexcept {   // 0 at the rim .. 65536
    const std::int64_t t=std::clamp<std::int64_t>((std::max<std::int64_t>(d,0)<<16)/feather,0,65536);
    return (t*t*((3ll<<16)-2*t))>>32;
}
// pylib/hires_format.py eval_geo, in its order of operations.
inline double EvalGeo(const double c[kGeoTerms],double e,double n) noexcept {
    const double x=e/kGeoScale,y=n/kGeoScale;
    double out=0.0;
    int k=kGeoTerms;
    for(int d=4;d>=0;--d) {
        k-=d+1;
        double form=0.0;
        for(int j=0;j<=d;++j) {
            double t=c[k+j];
            for(int i=0;i<d-j;++i)t=t*x;
            for(int i=0;i<j;++i)t=t*y;
            form=form+t;
        }
        out=out+form;
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------- the terrain
// (heights under 0 are the sea's floor in the file: kept as its surface, 0)
struct Coarse { std::int32_t c0=0,r0=0,cols=0,rows=0; std::vector<std::int16_t> m; };   // cells, their first cell's place

// One packed height tile owns the three boundary nodes shared with its
// neighbours. Verify the *whole* site's compressed data hash on load.
// Unpack the mission centre then, but materialise a remote tile only on
// the first request for it. The reader and the file may already be gone:
// fine height queries need no disk callbacks. The global reader is separate.
class HeightTile {
public:
    explicit HeightTile(std::vector<unsigned char> bytes)
        : compressed_(std::move(bytes)) {}
    const std::uint16_t* Nodes() const noexcept {
        if(valid_.load(std::memory_order_acquire))return nodes_.get();
        std::call_once(once_,[this]() noexcept {
            nodes_.reset(new(std::nothrow) std::uint16_t[kChunkNodes*kChunkNodes]);
            if(!nodes_)return;
            auto* const data=nodes_.get();
            auto* const bytes=reinterpret_cast<unsigned char*>(data);
            if(!Inflate(compressed_.data(),compressed_.size(),bytes,kChunkNodes*kChunkNodes*2u))return;
            for(int y=0;y<kChunkNodes;++y) {
                std::uint16_t sum=0;
                for(int x=0;x<kChunkNodes;++x) {
                    const auto at=y*kChunkNodes+x;
                    sum=static_cast<std::uint16_t>(sum+(bytes[2*at]|bytes[2*at+1]<<8));
                    data[at]=sum;
                }
            }
            valid_.store(true,std::memory_order_release);
        });
        return valid_.load(std::memory_order_acquire) ? nodes_.get() : nullptr;
    }
private:
    std::vector<unsigned char> compressed_;
    mutable std::unique_ptr<std::uint16_t[]> nodes_;
    mutable std::once_flag once_;
    mutable std::atomic<bool> valid_{false};
};

// One-minute cell-centred ETOPO. Each file row is independently delta
// coded. Cache only touched tiles, including the short east/south edges.
// The reader owns its file and survives mission teardown until the last
// outstanding terrain job releases its snapshot.
using Reader=std::function<bool(std::uint64_t,std::size_t,unsigned char*)>;
class Earth {
    static constexpr int width=21600,height=10800,side=256,across=85,down=43;
    static constexpr double rad=3.14159265358979323846/180.;
    struct Entry {std::uint64_t offset=0;unsigned size=0;};
    struct Tile {
        int id=-1;
        std::vector<std::int16_t> values;
    };
    struct Slot {std::mutex lock;Tile tile;};
    Reader read_;
    inline static std::atomic<std::uint64_t> nextId_{0};
    std::uint64_t id_=0;
    inline static thread_local unsigned failures_=0;
    std::array<Entry,across*down> entries_{};
    mutable std::array<Slot,32> slots_{};
    // Longitude converges at the poles. A single scan line can visit
    // every column of the polar row. Give these columns independent keys.
    mutable std::array<Slot,across> polar_{};
    double latSin_=0,latCos_=1,lat_=0,lon_=0;
    bool named_=false;
    int e0_=0,n0_=0;
    double col_[kGeoTerms]{},row_[kGeoTerms]{};
    bool Decode(int id,int w,int h,Tile& tile) const {
        const auto& e=entries_[id];
        std::vector<unsigned char> src(e.size);
        if(!read_(e.offset,src.size(),src.data()))return false;
        std::vector<std::int16_t> values(std::size_t(w)*h);
        auto* raw=reinterpret_cast<unsigned char*>(values.data());
        if(!Inflate(src.data(),src.size(),raw,values.size()*2))return false;
        for(int y=0;y<h;++y) {
            std::uint16_t sum=0;
            for(int x=0;x<w;++x) {
                const int i=y*w+x;
                sum=static_cast<std::uint16_t>(sum+(raw[i*2]|raw[i*2+1]<<8));
                values[i]=static_cast<std::int16_t>(sum);
            }
        }
        tile.values.swap(values);tile.id=id;return true;
    }
    bool Corners(int x,int y,int* q) const {
        const int rx=(x+1)%width,ry=(std::min)(y+1,height-1);
        for(int i=0;i<4;++i) {
            const int u=i&1 ? rx : x,v=i&2 ? ry : y;
            const int id=v/side*across+u/side;
            auto& slot=v/side==0 || v/side==down-1 ? polar_[u/side] : slots_[id%slots_.size()];
            const std::lock_guard<std::mutex> hold(slot.lock);
            const int w=(std::min)(side,width-u/side*side),h=(std::min)(side,height-v/side*side);
            if(slot.tile.id!=id && !Decode(id,w,h,slot.tile))return false;
            const auto* p=slot.tile.values.data()+v%side*w+u%side;
            if(i==0 && rx/side==x/side && ry/side==y/side && ry!=y) {
                q[0]=p[0];q[1]=p[1];q[2]=p[w];q[3]=p[w+1];return true;
            }
            q[i]=*p;
        }
        return true;
    }
public:
    static constexpr unsigned indexBytes=across*down*12;
    bool Init(const Reader& reader,std::uint64_t bytes,const unsigned char* index,double lat,double lon,
              std::uint64_t minimum,bool* partial=nullptr) {
        if(partial)*partial=false;
        if(id_ || !reader || !index || !(std::abs(lat)<=90. && std::abs(lon)<=180.))return false;
        bool sparse=false;
        for(auto& e:entries_) {
            e.offset=detail::GetU32(index)|(std::uint64_t(detail::GetU32(index+4))<<32);
            e.size=detail::GetU32(index+8);index+=12;
            if(!e.size){sparse=true;continue;}
            if(e.offset<minimum || e.size>(1u<<22) || e.offset>bytes || e.size>bytes-e.offset)return false;
            minimum=e.offset+e.size;
        }
        if(sparse){if(partial)*partial=true;return false;}
        id_=nextId_.fetch_add(1,std::memory_order_relaxed)+1;
        read_=reader;lat_=lat;latSin_=std::sin(lat*rad);latCos_=std::cos(lat*rad);lon_=lon;
        return true;
    }
    // A geographic grid rotated onto the site's tangent axes. Unlike a
    // polynomial extrapolation this wraps through the date line and poles.
    void Coordinates(double e,double n,double& lat,double& lon) const noexcept {
        if(e==0 && n==0){lat=lat_;lon=lon_;return;}
        const double a=e/6371008.8,b=n/6371008.8;
        const double x=std::cos(b)*std::cos(a),y=std::cos(b)*std::sin(a),z=std::sin(b);
        const double u=latCos_*x-latSin_*z;
        // Stabilise the final low bits of the transcendental functions
        // before converting degrees to the 16.16 raster cell coordinates.
        lat=std::round(1.e10*(std::atan2(latSin_*x+latCos_*z,std::sqrt(u*u+y*y))/rad))/1.e10;
        lon=std::round(1.e10*(lon_+std::atan2(y,u)/rad))/1.e10;
        if(lon>=180.)lon-=360.;
        if(lon< -180.)lon+=360.;
    }
    // The named mission's polynomial is fitted in its survey's WGS84
    // grid. Use it for *both* the photograph and survey projection cache.
    // Otherwise they sample different places at the edge of the region.
    void BindRegion(const PlaceBinding& place) noexcept {
        e0_=place.e0;n0_=place.n0;
        std::memcpy(col_,place.col,sizeof col_);
        std::memcpy(row_,place.row,sizeof row_);
        named_=true;
    }
    void Registered(double e,double n,double& lat,double& lon) const noexcept {
        const double distance=(std::max)(std::abs(e-e0_),std::abs(n-n0_));
        if(!named_ || distance>kCoarseReach)Coordinates(e,n,lat,lon);
        if(!named_ || distance>=kCoarseReach+kRegionBand)return;
        const double lat0=90.-(EvalGeo(row_,e,n)+.5)/60.;
        const double lon0=(EvalGeo(col_,e,n)+.5)/60.-180.;
        if(distance<=kCoarseReach){lat=lat0;lon=lon0;}
        else {
            const double t=double(FeatherWeight(std::int64_t(distance)-kCoarseReach,kRegionBand))/65536.;
            lat=lat0+(lat-lat0)*t;
            lon=lon0+std::remainder(lon-lon0,360.)*t;
        }
        if(lon>=180.)lon-=360.;
        if(lon< -180.)lon+=360.;
    }
    std::uint64_t Serial() const noexcept {return id_;}
    static unsigned Failures() noexcept {return failures_;}
    static void Refuse() noexcept {++failures_;}
    bool Sample(double lat,double lon,std::int64_t& result,bool signedBed=false) const noexcept {
        if(!(std::abs(lat)<=90. && std::abs(lon)<=180.))return false;
        const auto w=std::int64_t(PoleWeight(lat,60.));
        if(!w)return Raster(lat,lon,result,signedBed);
        if(w==65536)return Raster(lat,-180.,result,signedBed);
        std::int64_t edge=0,pole=0;
        if(!Raster(lat,lon,edge,signedBed) || !Raster(lat,-180.,pole,signedBed))return false;
        result=(edge*(65536-w)+pole*w)>>16;
        return true;
    }
private:
    bool Raster(double lat,double lon,std::int64_t& result,bool signedBed) const noexcept {
        double a=(lon+180.)*60.-.5;
        if(a<0)a+=width;
        const double b=std::clamp((90.-lat)*60.-.5,0.,double(height-1));
        const int x=int(a),y=int(b);
        // Thousands of 4 m samples share four one-minute height cells.
        // A tiny per-thread value cache avoids contending on the tile lock
        // and cannot keep a file alive or match a later load at this address.
        struct Patch {std::uint64_t source;int x,y,q[4];};
        static thread_local Patch recent[16]{};
        auto& patch=recent[(x+5*y)&15];
        if(!id_)return false;
        if(patch.source!=id_ || patch.x!=x || patch.y!=y) {
            Patch fresh{id_,x,y,{}};
            try {if(!Corners(x,y,fresh.q)){++failures_;return false;}}
            catch(...) {++failures_;return false;}
            patch=fresh;
        }
        const auto* q=patch.q;
        const auto fx=std::int64_t((a-x)*65536.),fy=std::int64_t((b-y)*65536.);
        const auto h=[&](int i){return signedBed ? q[i] : (std::max)(0,q[i]);};
        const auto h0=h(0)*(65536-fx)+h(1)*fx,h1=h(2)*(65536-fx)+h(3)*fx;
        result=(h0*(65536-fy)+h1*fy)>>16;
        return true;
    }
};

constexpr std::size_t kPackHeader=64,kSiteBytes=104,kPlaceBytes=72,kIndexBytes=12,kCoarseBytes=32;
#include "streamworld_earth_detail.inc"
#include "streamworld_earth_dem.inc"

class SiteTerrain final : public Terrain {
public:
    // [the pack's site] east / north of its south-west corner, blocks, blend band, bias (q)
    std::int32_t eMin=0,nMin=0,nx=0,ny=0,feather=0,rimBias=0;
    std::int32_t e0=0,n0=0;                  // the place, site frame
    double col[kGeoTerms]={},row[kGeoTerms]={};
    std::vector<std::unique_ptr<HeightTile>> tiles;
    int warmed=0;
    double lift=0;
    Coarse coarse;
    std::shared_ptr<const Earth> earth;
    std::shared_ptr<const EarthImage> imagery;
    std::shared_ptr<const DetailAtlas> details;
    std::shared_ptr<const surface::Surface> local; // optional OSM layer fixed to this offline origin
    std::shared_ptr<const WorldDem> addition; // supplied only by the offline free-coordinate range
    int primary=-1;
    // Home is the original local grid only. On the next lap of the
    // globe the survey is reached through its geographic projection.
    int LocalSheet(double wx,double wz) const noexcept {
        return (std::max)(std::abs(wx),std::abs(wz))<=kCoarseReach+kRegionBand ? primary : -1;
    }
    bool Geo(double wx,double wz,double& lat,double& lon) const noexcept {
        if(!earth || !(std::abs(wx)<=1.1e9 && std::abs(wz)<=1.1e9))return false;
        earth->Registered(e0-wx,n0+wz,lat,lon);
        return std::abs(lat)<=90. && std::abs(lon)<=180.;
    }
    bool earthOnly=false;
    bool Incremental() const noexcept {return earthOnly && addition && addition->Ready();}
    bool BelowSea(double x,double z,double lat,double lon,bool io) const noexcept {
        if(!Incremental())return false;
        const auto patch=addition->Sample(lat,lon,io);
        return patch.height<0 && patch.weight && (!details || details->BackgroundWeight(*earth,-x,z,lat,lon));
    }
    double BlockLift(const BlockKey& key) const noexcept override {
        if(!earth || (!earthOnly && std::abs(BlockCentreX(key))<=kCoarseReach && std::abs(BlockCentreZ(key))<=kCoarseReach))return lift;
        const auto x=BlockCentreX(key),z=BlockCentreZ(key);
        if(!Incremental())return lift+std::round((std::max)(0.,At(x,z)-2600.)/kHeightScale)*kHeightScale;
        // The source and this base height are immutable over the life
        // of the map. Craters affect the stored samples, not their phase.
        struct Storage {std::uint64_t source;BlockKey key;double value;};
        static thread_local Storage cache[32]{};
        auto& slot=cache[(unsigned(key.x)+7u*unsigned(key.z))&31u];
        if(slot.source==earth->Serial() && slot.key==key)return slot.value;
        const auto failed=Earth::Failures();
        const double h=At(x,z);
        double lat=0,lon=0;
        // The centre and edges can all be dry land while an interior
        // basin drops below -100 m. Cover the entire EDWG vertical range
        // at every potentially intersecting block, including neighbours
        // of the date line. Outside it retain the old encoding exactly.
        const double bottom=h<2600. && Geo(x,z,lat,lon) && addition->IntersectsBlock(lat,lon) ? -500. : 0.;
        const double result=lift+std::round((std::max)(bottom,h-2600.)/kHeightScale)*kHeightScale;
        if(failed==Earth::Failures())slot={earth->Serial(),key,result};
        return result;
    }
    std::uint64_t hash=0;

    double HeightShift() const noexcept override {
        return Incremental() ? lift-std::round(500./kHeightScale)*kHeightScale : lift;
    }
    // Compare each shared edge in full, including the interpolation halo.
    // Also used by the pack check to verify every deferred tile offline.
    bool CheckTiles(bool all,int& failed) const noexcept {
        for(int y=0;y<ny;++y)for(int x=0;x<nx;++x) {
            const int i=y*nx+x;
            if(!all && !Warm(x,y))continue;
            failed=i;
            if(!tiles[i])return false;
            const auto* here=tiles[i]->Nodes();
            if(!here)return false;
            if(x && (all || Warm(x-1,y))) {
                const auto* left=tiles[i-1]->Nodes();
                if(!left)return false;
                for(int j=0;j<kChunkNodes;++j)
                    if(std::memcmp(here+j*kChunkNodes,left+j*kChunkNodes+kBlockCells,3*sizeof(*here)))return false;
            }
            if(y && (all || Warm(x,y-1))) {
                const auto* above=tiles[i-nx]->Nodes();
                if(!above || std::memcmp(here,above+kBlockCells*kChunkNodes,3*kChunkNodes*sizeof(*here)))return false;
            }
        }
        return true;
    }
    bool Warm(int x,int y) const noexcept {
        const int west=eMin+x*kBlockM-e0,south=nMin+(ny-1-y)*kBlockM-n0;
        return west<=kWarmReach && west+kBlockM>=-kWarmReach && south<=kWarmReach && south+kBlockM>=-kWarmReach;
    }
    // The coarse world at whole metres (e, n), with the rim bias on its land, 2^-16 m.
    std::int64_t Coarse16(std::int64_t e,std::int64_t n) const noexcept {
        const double distance=(std::max)(std::abs(double(e)-e0),std::abs(double(n)-n0));
        if(!earth)return Regional16(e,n);
        double lat=0,lon=0;
        std::int64_t h=0;
        if(!earthOnly && distance<=kCoarseReach) {
            h=Regional16(e,n,&lat,&lon);
        } else {
            earth->Registered(double(e),double(n),lat,lon);
            if(!earth->Sample(lat,lon,h))return 0;
            if(!earthOnly && distance<kCoarseReach+kRegionBand) {
                const auto w=FeatherWeight(std::int64_t(distance)-kCoarseReach,kRegionBand);
                h=((65536-w)*Regional16(e,n)+w*h)>>16;
            }
        }
        // Grid16 handles the mission's own DEM and its feather. Blend
        // *other* surveys into the background even within the regional
        // fit, so arriving from a named map uses the same neighbouring
        // measured terrain as a free geographic origin.
        const int ignore=LocalSheet(e0-double(e),double(n)-n0);
        if(Incremental())h=addition->Sample(lat,lon).Blend(h);
        return details ? details->Blend(*earth,double(e),double(n),lat,lon,h,ignore) : h;
    }
    std::int64_t Regional16(std::int64_t e,std::int64_t n,double* lat=nullptr,double* lon=nullptr) const noexcept {
        const double column=EvalGeo(col,double(e),double(n)),line=EvalGeo(row,double(e),double(n));
        if(lat)*lat=90.-(line+.5)/60.;
        if(lon)*lon=(column+.5)/60.-180.;
        const auto at=[](double c,std::int32_t first,std::int32_t count) {
            const std::int64_t v=static_cast<std::int64_t>(std::floor(c*65536.0));
            return std::clamp<std::int64_t>(v-(static_cast<std::int64_t>(first)<<16),0,static_cast<std::int64_t>(count-1)<<16);
        };
        const std::int64_t u=at(column,coarse.c0,coarse.cols),v=at(line,coarse.r0,coarse.rows);
        const std::int64_t cx=std::min<std::int64_t>(u>>16,coarse.cols-2),cy=std::min<std::int64_t>(v>>16,coarse.rows-2);
        const std::int64_t fx=u-(cx<<16),fy=v-(cy<<16);
        const std::int16_t* a=coarse.m.data()+cy*coarse.cols+cx;
        const std::int16_t* b=a+coarse.cols;
        const std::int64_t top=a[0]*(65536-fx)+a[1]*fx,low=b[0]*(65536-fx)+b[1]*fx;
        // the bias in full on land from 16 m up, less with the height below it, none at the sea (no wall along a coast)
        const std::int64_t h=(top*(65536-fy)+low*fy)>>16;
        return std::max<std::int64_t>(h+((static_cast<std::int64_t>(rimBias)*16384*std::min<std::int64_t>(h,16ll<<16))>>20),0);
    }
    // The ground at the world's 4 m grid point (gx, gz), 2^-16 m.
    std::int64_t Grid16(std::int64_t gx,std::int64_t gz) const noexcept {
        if(earthOnly)return Coarse16(-4*gx,4*gz);
        const std::int64_t nMax=static_cast<std::int64_t>(nMin)+static_cast<std::int64_t>(ny)*kBlockM;
        const std::int64_t px=(static_cast<std::int64_t>(e0)-eMin)/4-gx,py=(nMax-n0)/4-gz;   // 4 m steps east / south of the corner
        const std::int64_t w4=static_cast<std::int64_t>(nx)*(kBlockM/4),h4=static_cast<std::int64_t>(ny)*(kBlockM/4);
        const std::int64_t w=FeatherWeight(4*std::min(std::min(px,w4-px),std::min(py,h4-py)),feather);
        if(w!=0) {
            constexpr std::int64_t span=kBlockM/4;
            const auto bx=px/span,by=py/span;
            const auto* q=tiles[static_cast<std::size_t>(by*nx+bx)]->Nodes();
            if(q) {
                const auto h=Upsample16(q,kChunkNodes,kChunkNodes,px%span+8,py%span+8);
                if(w==65536)return h;
                const auto c=Coarse16(eMin+4*px,nMax-4*py);
                return (c*(65536-w)+h*w)>>16;
            }
            // A verified tile that later fails to decompress (including
            // allocation failure) must never publish flatter collision.
            Earth::Refuse();
        }
        return Coarse16(eMin+4*px,nMax-4*py);
    }
    double At(double wx,double wz) const noexcept override {
        if(!(std::abs(wx)<=1.1e9 && std::abs(wz)<=1.1e9)){Earth::Refuse();return 0.;}
        const double gx=std::floor(wx/kCell),gz=std::floor(wz/kCell),fx=wx/kCell-gx,fz=wz/kCell-gz;
        const std::int64_t i=static_cast<std::int64_t>(gx),j=static_cast<std::int64_t>(gz);
        const auto h=[&](std::int64_t a,std::int64_t b) { return static_cast<double>(Grid16(a,b))*(1.0/65536.0); };
        if(fx==0.0 && fz==0.0)return h(i,j);
        return FoldHeight(h(i,j),h(i+1,j),h(i,j+1),h(i+1,j+1),fx,fz);
    }
};

// ---------------------------------------------------------------------------------------------------- the file
// `read(offset, size, out)`: exactly those bytes, or false. Everything read is checked against `fileSize` first.

struct Loaded { std::shared_ptr<const SiteTerrain> terrain; std::string why; std::size_t bytes=0; };   // bytes read of the pack

// The tables the room must agree on without reading the payloads (the whole room fingerprint is over every machine's own copy):
// FNV-1a over the header, the site and the place tables, and every site's height index and the coarse index. The offsets in them
// are the pack's layout, so any two packs of other sizes differ; the payload bytes are checked at a place's load by its hash.
inline bool PackFingerprint(const Reader& read,std::uint64_t fileSize,std::uint64_t* out) {
    unsigned char h[kPackHeader];
    if(fileSize<kPackHeader || !read(0,sizeof h,h) || std::memcmp(h,"EDWH",4)!=0 || detail::GetU32(h+4)!=1)return false;
    const auto u64=[](const unsigned char* p) { return static_cast<std::uint64_t>(detail::GetU32(p))|static_cast<std::uint64_t>(detail::GetU32(p+4))<<32; };
    std::uint64_t v=Fnv(14695981039346656037ull,h,sizeof h);
    v=Fnv(v,&fileSize,8);
    std::vector<unsigned char> b;
    const auto mix=[&](std::uint64_t off,std::uint64_t size) {
        if(size>(1u<<24) || off>fileSize || fileSize-off<size)return false;
        b.resize(static_cast<std::size_t>(size));
        if(size && !read(off,b.size(),b.data()))return false;
        v=Fnv(v,b.data(),b.size());
        return true;
    };
    const std::uint32_t sites=detail::GetU32(h+8),places=detail::GetU32(h+12);
    if(sites>4096 || places>4096)return false;
    if(!mix(u64(h+32),places*static_cast<std::uint64_t>(kPlaceBytes)) || !mix(u64(h+24),sites*static_cast<std::uint64_t>(kSiteBytes)))return false;
    const std::vector<unsigned char> table=b;
    for(std::uint32_t i=0;i<sites;++i) {
        const unsigned char* s=table.data()+i*kSiteBytes;
        const std::uint64_t n=static_cast<std::uint64_t>(detail::GetU32(s+56))*detail::GetU32(s+60);
        if(n>static_cast<std::uint64_t>(kMaxSiteBlocks)*kMaxSiteBlocks || !mix(u64(s+96),n*kIndexBytes))return false;
        // A traveller may enter another regional survey without reloading
        // the mission. Include its DEM payloads in the room identity too.
        const auto records=b;
        for(std::size_t j=0;j<records.size();j+=kIndexBytes) {
            const unsigned len=detail::GetU32(records.data()+j+8);
            if(!len || len>(1u<<20) || !mix(u64(records.data()+j),len))return false;
        }
    }
    if(!mix(u64(h+40),kCoarseBytes) || !(detail::GetU32(h+16)&1))return false;
    const std::uint64_t cols=detail::GetU32(b.data()),rows=detail::GetU32(b.data()+4),chunk=detail::GetU32(b.data()+8);
    const auto arcsec=detail::GetU32(b.data()+12);
    if(!chunk || cols>(1u<<20) || rows>(1u<<20) || !mix(u64(h+40)+kCoarseBytes,(cols+chunk-1)/chunk*((rows+chunk-1)/chunk)*kIndexBytes))return false;
    // The travelling ground can touch every chunk. Include every payload
    // in the room identity, even when compressed lengths are unchanged.
    if(cols==21600 && rows==10800 && chunk==256 && arcsec==60) {
        const auto index=b;
        for(std::size_t pos=0;pos<index.size();pos+=kIndexBytes) {
            const auto* item=index.data()+pos;
            const auto n=detail::GetU32(item+8);
            if(n && (n>(1u<<22) || !mix(u64(item),n)))return false;
        }
    }
    *out=v;
    return true;
}

// An arbitrary origin uses the actual global raster, never a repeated
// city or a polynomial fitted for a different place. The caller retains
// the file via the reader and aligns the mission spawn with this sample.
inline std::shared_ptr<const SiteTerrain> EarthRange(const Reader& read,std::uint64_t size,
                                                    double lat,double lon,double& datum,std::shared_ptr<const EarthImage> imagery={},
                                                    std::shared_ptr<const WorldDem> addition={},
                                                    std::shared_ptr<const surface::Surface> local={}) {
    unsigned char header[kPackHeader]{},grid[kCoarseBytes]{};
    if(!read || size<sizeof header || !read(0,sizeof header,header) || std::memcmp(header,"EDWH",4) ||
       detail::GetU32(header+4)!=1 || !(detail::GetU32(header+16)&1))return {};
    const auto off=detail::GetU32(header+40)|(std::uint64_t(detail::GetU32(header+44))<<32);
    if(off>size || size-off<kCoarseBytes+Earth::indexBytes || !read(off,kCoarseBytes,grid) ||
       detail::GetU32(grid)!=21600 || detail::GetU32(grid+4)!=10800 ||
       detail::GetU32(grid+8)!=256 || detail::GetU32(grid+12)!=60)return {};
    std::vector<unsigned char> index(Earth::indexBytes);
    auto earth=std::make_shared<Earth>();
    std::int64_t h=0;
    if(!read(off+kCoarseBytes,index.size(),index.data()) || !earth->Init(read,size,index.data(),lat,lon,off+kCoarseBytes+Earth::indexBytes) ||
       !earth->Sample(lat,lon,h))return {};
    auto t=std::make_shared<SiteTerrain>();
    t->earth=std::move(earth);t->earthOnly=true;t->imagery=std::move(imagery);
    t->addition=std::move(addition);
    t->details=DetailAtlas::Open(read,size,header,t->imagery.get());
    if(!t->details)return {};
    // Reserve the last ordinal only for a free-coordinate, fully covered
    // DEM origin outside every installed catalogue. Never shadow EDWH.
    if(local && t->Incremental() && detail::GetU32(header+12)<4096 &&
       t->details->BackgroundWeight(*t->earth,0.,0.,lat,lon)==65536 &&
       !t->details->Nearest(*t->earth,0.,0.,0.,0.,-1,8192.,false)) {
        const auto centre=t->addition->Sample(lat,lon);
        if(centre.covered && centre.weight==65536 && !t->addition->Bad())t->local=std::move(local);
    }
    const auto failed=Earth::Failures();
    datum=t->At(0,0);
    if(failed!=Earth::Failures())return {};
    if(t->imagery) {
        EarthImage::DecodeBatch batch;
        std::uint8_t colour[3]{};
        t->imagery->Sample(lat,lon,colour);
        t->details->Paint(*t->earth,*t->imagery,0,0,lat,lon,colour,true);
    }
    t->lift=std::round((1900.-datum)/kHeightScale)*double(kHeightScale);
    return t;
}

// Show all three sources separately: a nonzero delta alone is not proof
// that the optional DEM contributed to the final collision surface.
template<class Write> inline void LogWorldDem(const SiteTerrain& t,double lat,double lon,double datum,Write log) noexcept {
    const auto* dem=t.addition.get();
    const auto patch=t.Incremental() ? dem->Sample(lat,lon) : WorldDem::Reading{};
    std::int64_t coarse=0;
    if(t.earth)t.earth->Sample(lat,lon,coarse);
    const auto original=t.earth && t.details ? t.details->Blend(*t.earth,0.,0.,lat,lon,coarse) : coarse;
    const auto background=t.earth && t.details ? t.details->BackgroundWeight(*t.earth,0.,0.,lat,lon) : 65536;
    log("STREAMWORLD EDWG ready=%d tiles=%u loaded=%u bad=%u covered=%d full=%d etopo=%.6f raw=%.6f original=%.6f ground=%.6f weight=%.6f effective=%.6f",
        t.Incremental() ? 1 : 0,dem ? dem->Tiles() : 0u,dem ? dem->Loaded() : 0u,dem ? dem->Bad() : 0u,
        patch.covered ? 1 : 0,patch.weight==65536 ? 1 : 0,double(coarse)/65536.,double(patch.height)/65536.,
        double(original)/65536.,datum,double(patch.weight)/65536.,double(patch.weight*background)/4294967296.);
}

inline Loaded LoadSite(const Reader& read,std::uint64_t fileSize,const PlaceBinding& place,
                       std::shared_ptr<const EarthImage> imagery={}) {
    Loaded r;
    const auto fail=[&](const char* format,...) {
        char b[256];
        va_list a;
        va_start(a,format);
        std::vsnprintf(b,sizeof b,format,a);
        va_end(a);
        r.why=b;
        r.terrain.reset();
        return r;
    };
    const auto take=[&](std::uint64_t off,std::size_t size,std::vector<unsigned char>& b) {
        if(off>fileSize || fileSize-off<size)return false;
        b.resize(size);
        r.bytes+=size;
        return size==0 || read(off,size,b.data());
    };
    const auto u64=[](const unsigned char* p) { return static_cast<std::uint64_t>(detail::GetU32(p))|static_cast<std::uint64_t>(detail::GetU32(p+4))<<32; };
    const auto i32=[](const unsigned char* p) { return static_cast<std::int32_t>(detail::GetU32(p)); };
    std::vector<unsigned char> h,s,b;
    if(!take(0,kPackHeader,h) || std::memcmp(h.data(),"EDWH",4)!=0 || detail::GetU32(h.data()+4)!=1)return fail("not an EDWH v1 file");
    const std::uint32_t sites=detail::GetU32(h.data()+8);
    if(sites>4096 || !take(u64(h.data()+24),sites*kSiteBytes,s))return fail("its site table cannot be read");
    const unsigned char* rec=nullptr;
    for(std::uint32_t i=0;i<sites && !rec;++i)
        if(std::memcmp(s.data()+i*kSiteBytes,place.site,32)==0)rec=s.data()+i*kSiteBytes;
    if(!rec)return fail("no site %s in it",place.site);
    auto t=std::make_shared<SiteTerrain>();
    t->primary=int((rec-s.data())/kSiteBytes);
    t->eMin=i32(rec+48);t->nMin=i32(rec+52);t->nx=i32(rec+56);t->ny=i32(rec+60);
    t->feather=i32(rec+76);t->rimBias=i32(rec+80);
    if(t->nx<1 || t->ny<1 || t->nx>kMaxSiteBlocks || t->ny>kMaxSiteBlocks || i32(rec+68)!=kNodeM || i32(rec+72)!=kBlockM || t->feather<=0 ||
       std::abs(static_cast<std::int64_t>(t->eMin))>1000000 || std::abs(static_cast<std::int64_t>(t->nMin))>1000000)
        return fail("site %s's record is not this layout's",place.site);
    t->e0=place.e0;t->n0=place.n0;
    if((t->e0-t->eMin)%4 || (t->n0-t->nMin)%4 || t->e0<t->eMin || t->n0<t->nMin || t->e0>t->eMin+t->nx*kBlockM || t->n0>t->nMin+t->ny*kBlockM)
        return fail("place %s's origin is not on site %s's 4 m grid",place.place,place.site);
    std::memcpy(t->col,place.col,sizeof t->col);std::memcpy(t->row,place.row,sizeof t->row);

    std::uint64_t v=Fnv(14695981039346656037ull,rec,kSiteBytes-16);
    const std::uint32_t blocks=static_cast<std::uint32_t>(t->nx*t->ny);
    std::vector<unsigned char> index;
    if(!take(u64(rec+96),blocks*kIndexBytes,index))return fail("site %s's height index cannot be read",place.site);
    t->tiles.reserve(blocks);
    std::vector<unsigned char> raw;
    const auto part=[&](std::uint32_t size) {
        unsigned char m[8];
        const std::uint32_t crc=Crc32(b.data(),b.size());
        for(int k=0;k<4;++k){m[k]=static_cast<unsigned char>(size>>(8*k));m[4+k]=static_cast<unsigned char>(crc>>(8*k));}
        v=Fnv(v,m,8);
    };
    for(std::uint32_t k=0;k<blocks;++k) {
        const std::uint64_t off=u64(index.data()+k*kIndexBytes);
        const std::uint32_t size=detail::GetU32(index.data()+k*kIndexBytes+8);
        const int bx=static_cast<int>(k)%t->nx,by=static_cast<int>(k)/t->nx;
        if(!size || size>(1u<<20) || !take(off,size,b))return fail("site %s's height block (%d, %d) is missing",place.site,bx,by);
        part(size);
        t->tiles.push_back(std::make_unique<HeightTile>(std::move(b)));
        if(t->Warm(bx,by))++t->warmed;
    }
    int failed=0;
    if(!t->CheckTiles(false,failed))
        return fail("site %s's height block (%d, %d) does not unpack or has a mismatched shared node",place.site,failed%t->nx,failed/t->nx);
    // The place origin came from the original 6 km play area. Mt Fuji
    // and other peaks beyond it can exceed +2,000 m relative to that
    // origin. Move only the height field's storage, by whole sample
    // steps, retaining the old quantisation phase and 100 m below sea.
    const double shift=std::floor((1900.0-place.originY)/kHeightScale+0.5);
    t->lift=shift*static_cast<double>(kHeightScale);

    if(!(detail::GetU32(h.data()+16)&1) || !take(u64(h.data()+40),kCoarseBytes,s))return fail("it has no coarse heights");
    const std::int32_t cols=i32(s.data()),rows=i32(s.data()+4),chunk=i32(s.data()+8);
    if(cols<2 || rows<2 || cols>(1<<20) || rows>(1<<20) || chunk<2 || chunk>1024)return fail("its coarse record is not this layout's");
    // the chunks the rectangle reaches (pylib/hires_format.py coarse_rect)
    std::int64_t lo[2]={INT64_MAX,INT64_MAX},hi[2]={INT64_MIN,INT64_MIN};
    for(int k=0;k<9;++k)
        for(int m=0;m<9;++m) {
            const double e=static_cast<double>(t->eMin+static_cast<std::int64_t>(t->nx)*kBlockM*k/8);
            const double n=static_cast<double>(t->nMin+static_cast<std::int64_t>(t->ny)*kBlockM*m/8);
            const double c[2]={EvalGeo(t->col,e,n),EvalGeo(t->row,e,n)};
            for(int a=0;a<2;++a) {
                if(!(std::fabs(c[a])<1e7))return fail("place %s's map polynomial is not usable",place.place);
                lo[a]=std::min(lo[a],static_cast<std::int64_t>(std::floor(c[a])));hi[a]=std::max(hi[a],static_cast<std::int64_t>(std::floor(c[a])));
            }
        }
    const auto cut=[&](std::int64_t c,std::int32_t most) { return static_cast<std::int32_t>(std::clamp<std::int64_t>(c,0,most-1)/chunk); };
    const std::int32_t x0=cut(lo[0]-1,cols),y0=cut(lo[1]-1,rows),x1=cut(hi[0]+2,cols),y1=cut(hi[1]+2,rows);
    if((x1-x0+1)*(y1-y0+1)>16)return fail("place %s's map polynomial reaches over %d x %d coarse chunks",place.place,x1-x0+1,y1-y0+1);
    unsigned char words[32];
    const std::int32_t head[8]={cols,rows,chunk,i32(s.data()+12),x0,y0,x1,y1};
    for(int k=0;k<8;++k)for(int m=0;m<4;++m)words[k*4+m]=static_cast<unsigned char>(static_cast<std::uint32_t>(head[k])>>(8*m));
    v=Fnv(v,words,sizeof words);
    // Keep the existing site digest unchanged. Extend the *loaded* coarse
    // rectangle only for the global ETOPO data. Include the 128 m far
    // tiles' visual halo and the 4 m sample required by edge normals.
    int left=x0,top=y0,right=x1,bottom=y1;
    if(cols==21600 && rows==10800 && chunk==256 && i32(s.data()+12)==60) {
        const double lat=detail::GetF64(rec+32),lon=detail::GetF64(rec+40);
        if(!(std::fabs(lat)<=90. && std::fabs(lon)<=180.))return fail("site %s has no usable geographic centre",place.site);
        if(!take(u64(h.data()+40)+kCoarseBytes,Earth::indexBytes,index))return fail("incomplete Earth index");
        auto globe=std::make_shared<Earth>();
        bool regional=false;
        globe->BindRegion(place);
        if(globe->Init(read,fileSize,index.data(),lat,lon,u64(h.data()+40)+kCoarseBytes+Earth::indexBytes,&regional))
            t->earth=std::move(globe);
        else if(!regional)return fail("invalid Earth payload boundaries");
        const int cx=static_cast<int>((lon+180.0)*60/256),cy=static_cast<int>((90.0-lat)*60/256);
        for(int k=-4;k<=4;++k)for(int m=-4;m<=4;++m) {
            // The fading regional component is sampled through the end
            // of the blend, including the halo of a neighbouring chunk.
            const int reach=kCoarseReach+(t->earth ? kRegionBand : 0);
            const double e=t->e0+k*(reach/4+1),n=t->n0+m*(reach/4+1);
            const double c=EvalGeo(t->col,e,n),r0=EvalGeo(t->row,e,n);
            if(!(c>=0 && c<cols-1 && r0>=0 && r0<rows-1))return fail("place %s is outside its projected height data",place.place);
            const int u=static_cast<int>(c),r1=static_cast<int>(r0);
            left=std::min(left,cut(u-1,cols));right=std::max(right,cut(u+2,cols));
            top=std::min(top,cut(r1-1,rows));bottom=std::max(bottom,cut(r1+2,rows));
        }
        if(left<cx-1 || right>cx+1 || top<cy-1 || bottom>cy+1)
            return fail("place %s is beyond its verified geographic neighbourhood",place.place);
    }
    const std::int32_t per=(cols+chunk-1)/chunk;
    Coarse& c=t->coarse;
    c.c0=left*chunk;c.r0=top*chunk;
    c.cols=std::min((right+1)*chunk,cols)-c.c0;c.rows=std::min((bottom+1)*chunk,rows)-c.r0;
    if(c.cols<2 || c.rows<2)return fail("its coarse chunk is too narrow");
    c.m.assign(static_cast<std::size_t>(c.cols)*c.rows,0);
    for(std::int32_t cy=top;cy<=bottom;++cy)
        for(std::int32_t cx=left;cx<=right;++cx) {
            if(!take(u64(h.data()+40)+kCoarseBytes+(static_cast<std::uint64_t>(cy)*per+cx)*kIndexBytes,kIndexBytes,index))return fail("its coarse index cannot be read");
            const std::uint32_t size=detail::GetU32(index.data()+8);
            if(!size || size>(1u<<22) || !take(u64(index.data()),size,b))return fail("coarse chunk (%d, %d) is missing",cx,cy);
            if(cx>=x0 && cy>=y0 && cx<=x1 && cy<=y1)part(size);
            const std::int32_t cw=std::min(chunk,cols-cx*chunk),ch=std::min(chunk,rows-cy*chunk);
            raw.resize(static_cast<std::size_t>(cw)*ch*2);
            if(!Inflate(b.data(),b.size(),raw.data(),raw.size()))return fail("coarse chunk (%d, %d) does not unpack",cx,cy);
            for(std::int32_t y=0;y<ch;++y) {
                std::uint16_t sum=0;
                for(std::int32_t x=0;x<cw;++x) {
                    const unsigned char* d=raw.data()+(static_cast<std::size_t>(y)*cw+x)*2;
                    sum=static_cast<std::uint16_t>(sum+(d[0]|d[1]<<8));
                    c.m[static_cast<std::size_t>((cy-top)*chunk+y)*c.cols+(cx-left)*chunk+x]=std::max<std::int16_t>(static_cast<std::int16_t>(sum),0);
                }
            }
        }
    if(v!=place.dataHash)
        return fail("site %s's data is %016llX, place %s was made for %016llX: the pack and the place files are of two installs",place.site,
                    static_cast<unsigned long long>(v),place.place,static_cast<unsigned long long>(place.dataHash));
    if(t->earth) {
        t->details=DetailAtlas::Open(read,fileSize,h.data(),imagery.get());
        if(!t->details)return fail("invalid global detail index");
    }
    t->hash=v;t->imagery=std::move(imagery);
    r.terrain=std::move(t);
    return r;
}

}  // namespace crew::streamworld::site
