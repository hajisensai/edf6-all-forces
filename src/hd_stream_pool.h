// Exact HD uploads for static MRAB and model RAB materials. A compressed-size collision
// is only a reason to examine the fully decoded DDS. It cannot share a
// texture. All native material names, holders and LOD jobs stay distinct.
#pragma once
#include "hd_stream_logic.h"
#include "hd_stream_scratch.h"
#include "content_hash.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

namespace crew::hdstream::pool {
using Microsoft::WRL::ComPtr;
constexpr unsigned kBuckets=32768;
constexpr unsigned kMinBytes=32u<<10,kMaxBytes=64u<<20;
// Extra references, not copies of the pixels. Normally the native model
// owns the same pair. Bound how much a cancelled stream can pin until reset.
constexpr unsigned kMaxPinned=512u<<20;
struct Hints {
    std::array<std::uint16_t,kBuckets> left{};
    std::array<bool,kBuckets> repeated{};
    static unsigned Bucket(unsigned bytes) noexcept {
        return (bytes*0x9e3779b9u)>>17;
    }
    void Add(unsigned bytes) noexcept {
        if(!bytes)return;
        const auto k=Bucket(bytes);
        if(++left[k]>1)repeated[k]=true;
    }
    bool Check(unsigned bytes) const noexcept {return bytes && repeated[Bucket(bytes)];}
    unsigned Take(unsigned bytes) noexcept {
        if(!bytes)return 0;
        auto& n=left[Bucket(bytes)];
        if(!n)return 0;
        return --n;
    }
};
inline bool Archive(Text path,Text member) noexcept {
    if(!Ends(member,L".DDS") || Contains(member,L".LOD."))return false;
    if(Ends(path,L".MRAB"))return Contains(path,L"/OBJECT/") || Starts(path,L"OBJECT/") ||
                                  Contains(path,L"/WEAPON/") || Starts(path,L"WEAPON/");
    if(!Ends(path,L".RAB") || Leaf(member)!=member || Starts(member,L"_POOL_"))return false;
    const auto leaf=Leaf(path),dir=path.substr(0,path.size()-leaf.size());
    if(leaf.size()<=4 || Contains(leaf,L".."))return false;
    return (dir.size()==12 && (Starts(dir,L"APP:/OBJECT/") || Starts(dir,L"APP:/WEAPON/"))) ||
           (dir.size()==7 && (Starts(dir,L"OBJECT/") || Starts(dir,L"WEAPON/")));
}

// Stock weapon models use .RAB, as do the older vehicle models. Never
// extend sharing to arbitrary archives, map arrays, weather or effects.
inline bool ModelRab(const scratch::Archive& a,unsigned index) noexcept {
    using scratch::Word;
    const unsigned maximum=scratch::Maximum(a);
    const auto* h=a.header;
    if(!maximum || Word(h+8)!=a.directory.used || Word(h+32)!=3 || index>=Word(h+20))return false;
    const std::size_t end=a.directory.used,folders=Word(h+36);
    const auto table=std::size_t(Word(h+24));
    if(folders<table+std::size_t(Word(h+20))*32 || folders>end || end-folders<12)return false;
    const auto folder=[&](unsigned k,Text expected) {
        const auto base=folders+4*k;
        const auto offset=base+Word(h+base);
        return !(offset&1u) && offset>=folders+12 && offset<end &&
               (expected.size()+1)*sizeof(wchar_t)<=end-offset &&
               !std::memcmp(h+offset,expected.data(),(expected.size()+1)*sizeof(wchar_t));
    };
    if(!folder(0,L"TEXTURE") || !folder(1,L"MODEL") || !folder(2,L"HD-TEXTURE"))return false;
    const auto rowAt=table+std::size_t(index)*32;
    const auto* row=h+rowAt;
    const unsigned stored=Word(row+4);
    const auto label=rowAt+Word(row);
    if(Word(row+8)!=2 || Word(row+12)!=1 || stored<8 || stored>maximum ||
       (label&1u) || label<folders+12 || label>=end)return false;
    // Keep even a corrupt label bounded by the native directory.
    const auto* text=reinterpret_cast<const wchar_t*>(h+label);
    const auto chars=(end-label)/sizeof(wchar_t);
    if(!chars)return false;
    std::size_t n=0;
    while(n<chars && n<256 && text[n])++n;
    return n<chars && n<256 && n>4 && Ends(Text(text,n),L".DDS");
}
inline bool Eligible(const D3D11_TEXTURE2D_DESC& d) noexcept {
    // Compressed, single-image material surfaces. Never share a render
    // target, a depth surface, generated mips, a shared/external resource,
    // a CPU-mapped resource, or any of the terrain arrays.
    if(!d.Width || !d.Height || !d.MipLevels || d.ArraySize!=1 || d.SampleDesc.Count!=1 ||
       d.SampleDesc.Quality || d.CPUAccessFlags || d.MiscFlags ||
       d.BindFlags!=D3D11_BIND_SHADER_RESOURCE ||
       (d.Usage!=D3D11_USAGE_DEFAULT && d.Usage!=D3D11_USAGE_IMMUTABLE))return false;
    switch(d.Format) {
    case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC4_UNORM:case DXGI_FORMAT_BC4_SNORM:
    case DXGI_FORMAT_BC5_UNORM:case DXGI_FORMAT_BC5_SNORM:
    case DXGI_FORMAT_BC6H_UF16:case DXGI_FORMAT_BC6H_SF16:
    case DXGI_FORMAT_BC7_UNORM:case DXGI_FORMAT_BC7_UNORM_SRGB:return true;
    default:return false;
    }
}
using content::HashFn;
using content::LoadHash;
struct Key {
    ID3D11Device* device=nullptr;
    unsigned size=0;
    std::array<unsigned char,32> digest{};
    bool operator==(const Key& other) const noexcept {
        return size==other.size && device==other.device && digest==other.digest;
    }
    bool Set(HashFn hash,ID3D11Device* owner,const unsigned char* src,std::size_t bytes) noexcept {
        if(!hash || !owner || !src || bytes<kMinBytes || bytes>kMaxBytes ||
           std::memcmp(src,"DDS ",4) || src[4]!=124 || src[76]!=32)return false;
        device=owner;size=static_cast<unsigned>(bytes);
        return hash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,const_cast<PUCHAR>(src),size,
                    digest.data(),static_cast<ULONG>(digest.size()))>=0;
    }
};
struct Hash {
    std::size_t operator()(const Key& k) const noexcept {
        std::size_t h=0;
        std::memcpy(&h,k.digest.data(),sizeof(h));
        return h;
    }
};
struct Pair {
    ComPtr<ID3D11Resource> texture;
    ComPtr<ID3D11ShaderResourceView> view;
};
struct Stats {
    unsigned checked=0,inserted=0,reused=0,rejected=0,peak=0;
    std::uint64_t bytes=0,rabBytes=0;
    unsigned rabChecked=0,rabReused=0;
    long long hashTicks=0;
};
// Owned only by the HD worker within a single admitted batch. The scene
// can detach the batch while it finishes; no worker sees a stale raw COM
// pointer. A hit returns the two references the original caller owns.
class Batch {
    std::unordered_map<Key,Pair,Hash> pairs_;
    unsigned pinned_=0;
public:
    Stats stats;
    bool Get(const Key& key,bool last,ID3D11Resource** resource,ID3D11ShaderResourceView** view) noexcept {
        const auto it=pairs_.find(key);
        if(it==pairs_.end())return false;
        *resource=it->second.texture.Get();(*resource)->AddRef();
        *view=it->second.view.Get();(*view)->AddRef();
        if(last) {pinned_-=key.size;pairs_.erase(it);}
        ++stats.reused;stats.bytes+=key.size;
        return true;
    }
    void Save(const Key& key,ID3D11Resource* resource,ID3D11ShaderResourceView* view) noexcept {
        if(!resource || !view || key.size>kMaxPinned-pinned_ || pairs_.size()>=4096)return;
        ComPtr<ID3D11Texture2D> texture;
        if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture))))return;
        D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};view->GetDesc(&srv);
        if(!Eligible(desc) || srv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || srv.Format!=desc.Format) {
            ++stats.rejected;return;
        }
        ComPtr<ID3D11Resource> fromView;
        view->GetResource(&fromView);
        if(fromView.Get()!=resource)return;
        try {
            Pair pair;
            pair.texture=resource;pair.view=view;
            if(pairs_.emplace(key,std::move(pair)).second) {
                ++stats.inserted;pinned_+=key.size;
                if(stats.peak<pinned_)stats.peak=pinned_;
            }
        } catch(...) {} // native load already succeeded; optional cache only
    }
};
} // namespace crew::hdstream::pool
