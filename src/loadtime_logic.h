// The mission load's measurement and the shader caches' keys, the parts without the game (src/loadtime.h,
// docs/re/loadtime-re.md). Header only: tests/loadtime_test.cpp runs it.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace crew::loadtime {

// ---- the shader caches' keys (docs/re/loadtime-re.md §1) ----
//
// The renderer keeps every vertex shader, pixel shader and input layout it made in a vector searched front to back by
// a key the game builds on the caller's stack: 0x1117AA0 writes the bytecode's hash at +0 and its size at +8 and
// leaves +4 as the stack had it; 0x1117AD0 (the layout's) also leaves +4 and +0x14. The search compares all of the
// key's dwords (4 / 8), so a key with other garbage than the stored one misses and the shader is made and appended
// again, for good. The plugin's keys are zeroed first: the same bytecode finds its first shader.
constexpr std::size_t kShaderKeyBytes=0x10,kLayoutKeyBytes=0x20;

// The layout's hash covers its D3D11_INPUT_ELEMENT_DESCs byte for byte, the SemanticName pointer among them, and the
// model loader hands every mesh its own copy of the names (0x1105DF0, a name table in each mesh's 0x140-byte object):
// two meshes of one vertex format had two layouts. The plugin's key hashes a copy whose name pointer is replaced by
// the name's own hash, so one format is one layout whatever mesh asks.
struct ElementDesc {             // D3D11_INPUT_ELEMENT_DESC, 0x20 bytes
    std::uint64_t name;          // const char* SemanticName (in the copy: NameHash of it)
    std::uint32_t index,format,slot,offset,slotClass,stepRate;
};
static_assert(sizeof(ElementDesc)==0x20,"the game hashes count<<5 bytes");
constexpr std::uint32_t kMaxElements=32;   // D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT
constexpr std::size_t kMaxNameChars=64;    // a semantic name longer than this is no name the game's shaders use

// FNV-1a 64 of the name's characters (at most kMaxNameChars); never 0, so a hashed name is no null pointer.
inline std::uint64_t NameHash(const char* name) noexcept {
    std::uint64_t h=0xCBF29CE484222325ull;
    for(std::size_t i=0;name && i<kMaxNameChars && name[i];++i)h=(h^static_cast<unsigned char>(name[i]))*0x100000001B3ull;
    return h ? h : 1;
}
// `count` descs with their names hashed into `out` (kMaxElements at least). False: more than D3D11 takes.
inline bool NormaliseElements(const ElementDesc* in,std::uint32_t count,ElementDesc* out) noexcept {
    if(count>kMaxElements)return false;
    for(std::uint32_t i=0;i<count;++i) {
        out[i]=in[i];
        out[i].name=NameHash(reinterpret_cast<const char*>(static_cast<std::uintptr_t>(in[i].name)));
    }
    return true;
}

// ---- the caches' entries, read back for the duplicate count ----
// A cache entry: the object's pointer, then the key. What a key says (the fields the builders write): the hash and
// the size, the layout's also the elements' hash and their count; a duplicate is a second entry saying the same.
struct KeyFields {
    std::uint32_t hash=0,hash2=0;
    std::uint64_t size=0,count=0;
    friend bool operator<(const KeyFields& a,const KeyFields& b) noexcept {
        if(a.hash!=b.hash)return a.hash<b.hash;
        if(a.size!=b.size)return a.size<b.size;
        if(a.hash2!=b.hash2)return a.hash2<b.hash2;
        return a.count<b.count;
    }
    friend bool operator==(const KeyFields& a,const KeyFields& b) noexcept {
        return a.hash==b.hash && a.size==b.size && a.hash2==b.hash2 && a.count==b.count;
    }
};
constexpr std::size_t kShaderEntry=0x18,kLayoutEntry=0x28,kEntryKey=0x08;
inline KeyFields ShaderFields(const unsigned char* entry) noexcept {
    KeyFields k;
    std::memcpy(&k.hash,entry+kEntryKey,4);
    std::memcpy(&k.size,entry+kEntryKey+8,8);
    return k;
}
inline KeyFields LayoutFields(const unsigned char* entry) noexcept {
    KeyFields k=ShaderFields(entry);
    std::memcpy(&k.hash2,entry+kEntryKey+0x10,4);
    std::memcpy(&k.count,entry+kEntryKey+0x18,8);
    return k;
}
// The entries past the first of each key (sorts `keys`).
inline std::size_t Duplicates(std::vector<KeyFields>& keys) {
    std::sort(keys.begin(),keys.end());
    return keys.size()-static_cast<std::size_t>(std::unique(keys.begin(),keys.end())-keys.begin());
}

// ---- the workers' loads by file kind ----
constexpr std::size_t kExtChars=8;   // 7 and the terminator
// The path's extension, upper case, at most 7 characters; "-" without one (the last '.' after the last separator).
inline void ExtensionOf(const wchar_t* path,std::size_t n,char (&out)[kExtChars]) noexcept {
    std::size_t dot=n;
    for(std::size_t i=n;i-->0;) {
        if(path[i]==L'.'){dot=i;break;}
        if(path[i]==L'/' || path[i]==L'\\' || path[i]==L':')break;
    }
    std::size_t k=0;
    if(dot<n) {
        for(std::size_t i=dot+1;i<n && k<kExtChars-1;++i) {
            wchar_t c=path[i];
            if(c>=L'a' && c<=L'z')c=static_cast<wchar_t>(c-L'a'+L'A');
            out[k++]=c>=0x20 && c<0x7F ? static_cast<char>(c) : '?';
        }
    }
    if(!k)out[k++]='-';
    out[k]=0;
}

struct Bucket { char ext[kExtChars]{}; std::uint32_t n=0; std::uint64_t ticks=0; };
// The loads' self time by extension: kBuckets kinds, the rest under "other".
constexpr std::size_t kBuckets=16;
struct Buckets {
    Bucket kinds[kBuckets+1]{};
    std::size_t used=0;
    void Add(const char* ext,std::uint64_t ticks) noexcept {
        Bucket* b=nullptr;
        for(std::size_t i=0;i<used && !b;++i)if(!std::strcmp(kinds[i].ext,ext))b=&kinds[i];
        if(!b && used<kBuckets) {
            b=&kinds[used++];
            std::memcpy(b->ext,ext,(std::min)(std::strlen(ext)+1,kExtChars));
            b->ext[kExtChars-1]=0;
        }
        if(!b) {
            b=&kinds[kBuckets];
            std::memcpy(b->ext,"other",6);
        }
        ++b->n;b->ticks+=ticks;
    }
    std::uint32_t Count() const noexcept { std::uint32_t n=0;for(const auto& b:kinds)n+=b.n;return n; }
    std::uint64_t Ticks() const noexcept { std::uint64_t t=0;for(const auto& b:kinds)t+=b.ticks;return t; }
};

// The slowest loads (their own time, the dependencies' not in it), slowest first.
constexpr std::size_t kSlowest=5,kSlowPath=120;
struct Slow { std::uint64_t ticks=0; wchar_t path[kSlowPath]{}; };
struct Slowest {
    Slow top[kSlowest]{};
    void Add(std::uint64_t ticks,const wchar_t* path,std::size_t n) noexcept {
        std::size_t at=kSlowest;
        for(std::size_t i=0;i<kSlowest;++i)if(ticks>top[i].ticks){at=i;break;}
        if(at==kSlowest)return;
        for(std::size_t i=kSlowest-1;i>at;--i)top[i]=top[i-1];
        Slow& s=top[at];
        s.ticks=ticks;
        // the tail when it is long (the name matters more than the archive's directory)
        const std::size_t keep=(std::min)(n,kSlowPath-1),from=n-keep;
        for(std::size_t i=0;i<keep;++i)s.path[i]=path[from+i];
        s.path[keep]=0;
    }
};

// ---- the first seconds' frames ----
struct FirstFrames {
    std::uint32_t frames=0,over50=0,over100=0;
    double worst=0.0;
    void Add(double ms) noexcept {
        ++frames;
        if(ms>worst)worst=ms;
        if(ms>50.0)++over50;
        if(ms>100.0)++over100;
    }
};
}  // namespace crew::loadtime
