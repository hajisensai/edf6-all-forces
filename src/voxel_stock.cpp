#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include "voxel_stock.h"
#include "voxel_core.h"
#include "voxel_forms.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <utility>
#include <windows.h>
#include <compressapi.h>

namespace crew::voxel {
namespace {

using Bytes=std::vector<unsigned char>;
constexpr std::uint32_t kMagic=0x54535856u,kVersion=4,kNone=0xFFFFFFFFu;     // 'VXST'
constexpr std::uint32_t kMostPlain=1u<<27;      // a lot unpacked: a model of 1.8 million triangles, far over the stock's
constexpr std::uint32_t kMostRows=1u<<22;
constexpr std::int32_t kMostParts=4096;           // in either of an entry's lists
constexpr double kFar=1<<22;                    // a corner, in 1/256 m

struct Lot { std::uint64_t at;std::uint32_t packed,plain; };
struct Blob { std::uint32_t lot,at,bytes; };
struct Placement { std::uint32_t grid,own,rest,known;StockBox box;std::uint32_t modes,parts; };
struct Map { char name[56];std::uint32_t first,count; };
struct Head { std::uint32_t magic,version,lots,blobs,models,placements,modes,maps,rows,zero;std::uint64_t digest; };
static_assert(sizeof(Lot)==16 && sizeof(Blob)==12 && sizeof(Placement)==52 && sizeof(Map)==64 && sizeof(Stock::Row)==16 && sizeof(Head)==48 &&
              sizeof(Stock::Rest)==28);


struct Closing { void operator()(void* h) const noexcept { CloseHandle(h); } };
struct Unpacking {
    using pointer=DECOMPRESSOR_HANDLE;
    void operator()(pointer h) const noexcept { CloseDecompressor(h); }
};

// Numbers one after another; false once there are none left.
struct Reading {
    const unsigned char* at;
    std::size_t left;
    template<class T> bool Take(T* out,std::size_t count=1) noexcept {
        if(left/sizeof(T)<count)return false;
        if(count!=0)std::memcpy(out,at,count*sizeof(T));
        at+=count*sizeof(T);
        left-=count*sizeof(T);
        return true;
    }
};

// A model's triangles where the part stands: pylib/voxel_bake.py placed(), an operation at a time, so the same whole numbers.
bool Place(const std::vector<double>& model,const std::array<double,7>& stands,std::vector<Triangle>* out) {
    const auto [px,py,pz,x,y,z,w]=stands;
    const double n=x*x+y*y+z*z+w*w;
    if(!std::isfinite(n) || n<1e-10)return false;
    const double s=2./n,offset[3]={px,py,pz};
    const double rows[3][3]={{1-s*(y*y+z*z),s*(x*y+z*w),s*(x*z-y*w)},{s*(x*y-z*w),1-s*(x*x+z*z),s*(y*z+x*w)},{s*(x*z+y*w),s*(y*z-x*w),1-s*(x*x+y*y)}};
    for(std::size_t t=0;t<model.size()/9;++t) {
        Triangle corners;
        for(std::size_t c=0;c<3;++c) {
            const double* p=&model[9*t+3*c];
            std::int32_t at[3];
            for(std::size_t k=0;k<3;++k) {
                const double v=std::floor((((p[0]*rows[0][k]+p[1]*rows[1][k])+p[2]*rows[2][k])+offset[k])*kUnit+.5);
                if(!(std::abs(v)<=kFar))return false;
                at[k]=static_cast<std::int32_t>(v);
            }
            corners[c]={at[0],at[1],at[2]};
        }
        out->push_back(corners);
    }
    return true;
}

class File final : public Stock {
public:
    const char* Load(const wchar_t* path) {
        const HANDLE h=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(h==INVALID_HANDLE_VALUE)return "no file";
        file_.reset(h);
        LARGE_INTEGER size{};
        Head head;
        if(!GetFileSizeEx(h,&size) || !Read(0,&head,sizeof head))return "too short";
        if(head.magic!=kMagic)return "another kind of file";
        if(head.version!=kVersion)return "another version";
        for(const std::uint32_t n:{head.lots,head.blobs,head.models,head.placements,head.modes,head.maps,head.rows})if(n>kMostRows)return "damaged";
        digest_=head.digest;
        std::uint64_t at=sizeof head;
        const auto take=[&](auto& rows,std::uint32_t count) {
            const std::uint64_t bytes=std::uint64_t{count}*sizeof rows[0];
            if(at+bytes>static_cast<std::uint64_t>(size.QuadPart))return false;
            rows.resize(count);
            if(!Read(at,rows.data(),static_cast<std::size_t>(bytes)))return false;
            at+=bytes;
            return true;
        };
        if(!take(lots_,head.lots) || !take(blobs_,head.blobs) || !take(models_,head.models) || !take(placements_,head.placements) ||
           !take(modes_,head.modes) || !take(maps_,head.maps) || !take(rows_,head.rows))return "too short";
        const std::uint64_t end=static_cast<std::uint64_t>(size.QuadPart);
        for(const Lot& l:lots_)if(l.at>end || l.packed>end-l.at || l.plain>kMostPlain)return "damaged";
        for(const Blob& b:blobs_)if(b.lot>=lots_.size() || b.at>lots_[b.lot].plain || b.bytes>lots_[b.lot].plain-b.at)return "damaged";
        for(const std::uint32_t m:models_)if(m>=blobs_.size())return "damaged";
        for(const Placement& p:placements_) {
            const bool none=p.grid==kNone && p.own==kNone && p.rest==kNone && p.known==kNone;
            if(!none && (p.grid>=blobs_.size() || p.own>=blobs_.size() || p.rest>=blobs_.size() || p.known>=blobs_.size()))return "damaged";
            if(p.modes>modes_.size() || p.parts>modes_.size()-p.modes)return "damaged";
        }
        for(const Map& m:maps_)if(m.first>rows_.size() || m.count>rows_.size()-m.first)return "damaged";
        for(const Row& r:rows_)if(r.placement>=placements_.size())return "damaged";
        return nullptr;
    }

    std::uint64_t Digest() const noexcept override { return digest_; }
    Rows MapOf(std::wstring_view name) const noexcept override {
        for(const Map& m:maps_) {
            std::size_t n=0;
            while(n<sizeof m.name && n<name.size() && m.name[n]!=0 && static_cast<wchar_t>(m.name[n])==name[n])++n;
            if(n!=0 && n==name.size() && (n==sizeof m.name || m.name[n]==0))return {rows_.data()+m.first,rows_.data()+m.first+m.count};
        }
        return {};
    }
    StockBox BoxOf(std::uint32_t placement) const noexcept override { return Has(placement) ? placements_[placement].box : StockBox{}; }
    Modes ModesOf(std::uint32_t placement) const noexcept override {
        if(placement>=placements_.size())return {};
        return {modes_.data()+placements_[placement].modes,placements_[placement].parts};
    }
    std::uint32_t Placements() const noexcept override { return static_cast<std::uint32_t>(placements_.size()); }
    bool Has(std::uint32_t placement) const noexcept override { return placement<placements_.size() && placements_[placement].grid!=kNone; }
    bool Make(std::uint32_t placement,Building* out,const char** why) const override {
        const char* bad=nullptr;
        try {
            Building made;
            bad=Has(placement) ? Made(placements_[placement],&made) : "no voxels of it";
            if(bad==nullptr)*out=std::move(made);
        } catch(const std::bad_alloc&) { bad="no memory"; }
        if(why!=nullptr)*why=bad;
        return bad==nullptr;
    }

private:
    const char* Made(const Placement& p,Building* out) const {
        Bytes bytes;
        if(!Of(p.grid,&bytes) || !Decode(bytes.data(),bytes.size(),&out->grid))return "damaged grid";
        Bytes parts,rest;
        if(!Of(p.own,&parts) || parts.empty() || !Of(p.rest,&rest) || rest.size()%sizeof(Rest)!=0)return "damaged parts";
        out->rest.resize(rest.size()/sizeof(Rest));
        if(!rest.empty())std::memcpy(out->rest.data(),rest.data(),rest.size());
        for(const Rest& r:out->rest)if(r.part>=p.parts+static_cast<std::uint32_t>(kMostParts))return "damaged parts";
        Reading r{parts.data(),parts.size()};
        std::vector<Triangle> surfaces;
        std::vector<std::pair<std::uint32_t,std::vector<double>>> models;       // a placement has many of a kind
        while(r.left!=0) {
            std::uint32_t part=0,model=0;
            std::array<double,7> stands;
            if(!r.Take(&part) || !r.Take(&model) || !r.Take(stands.data(),7) || part>=p.parts || model>=models_.size())return "damaged parts";
            auto known=std::find_if(models.begin(),models.end(),[&](const auto& m) { return m.first==model; });
            if(known==models.end()) {
                if(!Of(models_[model],&bytes) || bytes.size()%(9*sizeof(double))!=0)return "damaged model";
                known=models.emplace(models.end(),model,std::vector<double>(bytes.size()/sizeof(double)));
                if(!bytes.empty())std::memcpy(known->second.data(),bytes.data(),bytes.size());
            }
            if(!Place(known->second,stands,&surfaces))return "damaged parts";
            out->own.push_back(part);
        }
        if(!Of(p.known,&bytes))return "damaged forms";
        std::shared_ptr<const Forms> forms=FormsKnown(out->grid,surfaces,bytes.data(),bytes.size());
        if(forms==nullptr)return "its forms are not those of its installation";
        out->grid.formsHash=forms->hash;
        out->grid.forms=std::move(forms);
        return nullptr;
    }
    // Where it is told at every call: nobody waits for another.
    bool Read(std::uint64_t at,void* out,std::size_t bytes) const noexcept {
        for(auto* to=static_cast<unsigned char*>(out);bytes!=0;) {
            OVERLAPPED from{};
            from.Offset=static_cast<DWORD>(at);
            from.OffsetHigh=static_cast<DWORD>(at>>32);
            DWORD got=0;
            if(!ReadFile(file_.get(),to,static_cast<DWORD>(std::min<std::size_t>(bytes,1u<<30)),&got,&from) || got==0)return false;
            to+=got;
            at+=got;
            bytes-=got;
        }
        return true;
    }
    bool Of(std::uint32_t blob,Bytes* out) const {
        const Blob& b=blobs_[blob];
        const Lot& l=lots_[b.lot];
        Bytes packed(l.packed),plain(l.plain);
        if(!Read(l.at,packed.data(),packed.size()))return false;
        DECOMPRESSOR_HANDLE h=nullptr;
        if(!CreateDecompressor(COMPRESS_ALGORITHM_LZMS,nullptr,&h))return false;
        const std::unique_ptr<void,Unpacking> closing(h);
        SIZE_T size=0;
        if(!Decompress(h,packed.data(),packed.size(),plain.data(),plain.size(),&size) || size!=plain.size())return false;
        out->assign(plain.begin()+b.at,plain.begin()+b.at+b.bytes);
        return true;
    }

    std::unique_ptr<void,Closing> file_;
    std::vector<Lot> lots_;
    std::vector<Blob> blobs_;
    std::vector<std::uint32_t> models_;
    std::vector<Placement> placements_;
    std::vector<std::uint16_t> modes_;
    std::vector<Map> maps_;
    std::vector<Row> rows_;
    std::uint64_t digest_=0;
};

// pylib/voxel_stock.py _fold: FNV-1a, a word at a time.
std::uint64_t Fold(std::uint64_t h,const void* data,std::size_t words) noexcept {
    for(std::size_t i=0;i<words;++i) {
        std::uint32_t w;
        std::memcpy(&w,static_cast<const unsigned char*>(data)+4*i,4);
        h=(h^w)*0x100000001B3ull;
    }
    return h;
}
template<class T> T At(const unsigned char* p) noexcept { T v;std::memcpy(&v,p,sizeof v);return v; }

}  // namespace

// voxel_stock.py parts_check over what bigmap.py MapO and pylib/voxel_bake.py parts read: +4 where the entry's table of
// parts is and +8 how many; a part: +8 its turn, +0xC its place (0: as it is), +0x20 its model's name; each from where it is told.
bool CheckOf(const unsigned char* record,const unsigned char* entry,bool (*readable)(const void*,std::size_t),std::uint64_t* out,std::uint32_t* parts) {
    if(!readable(record,0x1C) || !readable(entry,0x1C))return false;
    struct List { const unsigned char* base;std::int32_t table,count; } lists[2]={{entry,At<std::int32_t>(entry+4),At<std::int32_t>(entry+8)},{nullptr,0,0}};
    std::size_t some=1;
    if(const std::int32_t other=At<std::int32_t>(entry+0x18);other!=0) {        // the signs' (voxel_bake.py signs)
        const unsigned char* const at=entry+other;
        if(!readable(at,8))return false;
        if(At<std::int32_t>(at+4)!=0)lists[some++]={at,At<std::int32_t>(at),At<std::int32_t>(at+4)};
    }
    std::uint64_t h=0xCBF29CE484222325ull;
    for(std::size_t l=0;l<some;++l) {
      const List& in=lists[l];
      if(in.table==0 || in.count<1 || in.count>kMostParts || !readable(in.base+in.table,static_cast<std::size_t>(in.count)*4))return false;
      h=Fold(h,&in.count,1);
      for(std::int32_t i=0;i<in.count;++i) {
        const unsigned char* ref=in.base+in.table+4*i;
        const unsigned char* part=ref+At<std::int32_t>(ref);
        if(!readable(part,0x24))return false;
        const std::int32_t turn=At<std::int32_t>(part+8),place=At<std::int32_t>(part+0xC),name=At<std::int32_t>(part+0x20);
        float stands[7]={0,0,0,0,0,0,1};
        if((place!=0 && !readable(part+place,12)) || (turn!=0 && !readable(part+turn,16)) || name==0)return false;
        if(place!=0)std::memcpy(stands,part+place,12);
        if(turn!=0)std::memcpy(stands+3,part+turn,16);
        h=Fold(h,stands,7);
        for(std::size_t at=0;;at+=2) {
            wchar_t two[2]={};
            if(at>=512 || !readable(part+name+2*at,2))return false;
            std::memcpy(two,part+name+2*at,2);
            if(two[0]!=0) {
                if(!readable(part+name+2*at+2,2))return false;
                std::memcpy(two+1,part+name+2*at+2,2);
            }
            for(wchar_t& c:two)if(c>=L'A' && c<=L'Z')c=static_cast<wchar_t>(c-L'A'+L'a');
            h=Fold(h,two,1);
            if(two[0]==0 || two[1]==0)break;
        }
      }
    }
    *out=Fold(h,record+4,6);
    *parts=static_cast<std::uint32_t>(lists[0].count);
    return true;
}

std::shared_ptr<const Stock> Stock::Open(const wchar_t* path,const char** why) {
    const auto out=std::make_shared<File>();
    const char* bad=out->Load(path);
    if(why!=nullptr)*why=bad;
    return bad==nullptr ? out : nullptr;
}

}  // namespace crew::voxel
