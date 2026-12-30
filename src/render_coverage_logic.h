#pragma once
#include "render_coverage.h"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::coverage::logic {
using U64=std::uint64_t;
constexpr unsigned kMaxFrames=600;
constexpr std::size_t kPaths=static_cast<unsigned>(Path::Count);
constexpr std::size_t kOps=static_cast<unsigned>(Op::Count);
constexpr unsigned kHostStages=unsigned(HostStage::Count),kHostOps=unsigned(HostOp::Count);
static_assert(kHostStages<100 && kHostOps<100);
constexpr unsigned FrameGoal(const wchar_t* digits,std::size_t length) noexcept {
    if(!digits || !length || length>3 || digits[0]==L'0')return 0;
    unsigned n=0;
    for(std::size_t i=0;i<length;++i) {
        if(digits[i]<L'0' || digits[i]>L'9')return 0;
        n=n*10+unsigned(digits[i]-L'0');
    }
    return n<=kMaxFrames ? n : 0;
}
// Only the first valid offline world can start a delay. Waiting sees no
// call data, and a new scene cannot inherit time spent in an earlier one.
constexpr unsigned kMaxDelay=600000;
constexpr unsigned kInvalidDelay=kMaxDelay+1;
constexpr unsigned Delay(const wchar_t* digits,std::size_t n) noexcept {
    if(!digits || !n || n>6 || (n>1 && digits[0]==L'0'))return kInvalidDelay;
    unsigned value=0;
    for(std::size_t i=0;i<n;++i) {
        if(digits[i]<L'0' || digits[i]>L'9')return kInvalidDelay;
        value=10*value+unsigned(digits[i]-L'0');
    }
    return value<=kMaxDelay ? value : kInvalidDelay;
}
struct Warmup {
    U64 start=0,elapsed=0;
    bool waiting=false;
    void Reset() noexcept {start=elapsed=0;waiting=false;}
    bool Ready(U64 now,unsigned delay) noexcept {
        if(!waiting || now<start){start=now;waiting=true;}
        elapsed=now-start;
        return elapsed>=delay;
    }
};
enum class Shape : unsigned char {Direct,TableAX,ArgBX,ArgR12,ArgPlus6,TailR13,TailBP,TailStack,ListR9};
struct Site {
    unsigned rva;
    Op op;
    Shape shape;
    unsigned patch,length,guard,extent,signature;
    const char* family;
};
constexpr Site kSites[]={
#define COVER_SITE(rva,op,shape,patch,length,guard,extent,stamp,family) \
    {rva,Op::op,Shape::shape,patch,length,guard,extent,stamp,#family},
#include "render_coverage_sites.inc"
#undef COVER_SITE
};
constexpr unsigned kSiteCount=sizeof(kSites)/sizeof(*kSites);
static_assert(kSiteCount<64);
constexpr unsigned Find(unsigned rva) noexcept {
    unsigned a=0,b=kSiteCount;
    while(a<b) {
        const auto m=(a+b)/2;
        if(kSites[m].rva<rva)a=m+1;else b=m;
    }
    return a<kSiteCount && kSites[a].rva==rva ? a : kSiteCount;
}
constexpr U64 Bit(unsigned index) noexcept {
    return index<kSiteCount ? (U64{1}<<index) : 0;
}
constexpr U64 kKnown=(U64{1}<<kSiteCount)-1;
constexpr bool CatalogValid() noexcept {
    unsigned end=0;
    for(auto& s:kSites) {
        if(s.patch<end || s.patch<s.guard || s.length<5 || s.length>7 ||
           s.patch+s.length>s.guard+s.extent || s.rva<s.patch || s.rva>=s.guard+s.extent)return false;
        if(s.op!=Op::Draw && s.op!=Op::DrawIndexed && s.op!=Op::DrawIndexedInstanced &&
           s.op!=Op::Dispatch && s.op!=Op::CommandList)return false;
        if((s.op==Op::CommandList)!=(s.shape==Shape::ListR9))return false;
        end=s.patch+s.length;
    }
    return true;
}
static_assert(CatalogValid());
inline unsigned Signature(const unsigned char* p,unsigned n) noexcept {
    unsigned h=2166136261u;
    for(unsigned i=0;i<n;++i)h=(h^p[i])*16777619u;
    return h;
}

struct Row {
    unsigned source=0;
    Op op=Op::Unknown;
    Path path=Path::Unknown;
    U64 count=0;
    // Explicit replacement receipts only. Several original operations
    // may fit one submission, or one input can require many commands.
    U64 inputs=0,issued=0;
};
// Fixed storage on the one render thread. A sparse key that cannot fit
// loses only attribution. Its exact API and path counts remain available.
template<unsigned Capacity=256>
struct Frame {
    static_assert(Capacity && !(Capacity&(Capacity-1)) && Capacity<65535);
    Row rows[Capacity]{};
    unsigned short slots[Capacity]{};
    U64 spill[kPaths][kOps]{};
    U64 calls=0,overflow=0,untrusted=0,conflict=0,badCredit=0;
    U64 host[kHostStages][kHostOps]{};
    U64 transfers=0,failedSync=0,otherHost=0;
    unsigned used=0,worlds=0;
    void Host(HostStage stage,HostOp op,bool failed,bool same) noexcept {
        if(!same || unsigned(stage)>=kHostStages || unsigned(op)>=kHostOps) {
            ++otherHost;return;
        }
        ++host[unsigned(stage)][unsigned(op)];
        ++transfers;
        if(failed)++failedSync;
    }
    void Clear() noexcept {
        if(transfers)std::memset(host,0,sizeof(host));
        transfers=failedSync=otherHost=0;
        if(overflow)std::memset(spill,0,sizeof(spill));
        if(used)std::memset(slots,0,sizeof(slots));
        calls=overflow=untrusted=conflict=badCredit=0;
        used=worlds=0;
    }
    static unsigned Key(unsigned source,Op op,Path path) noexcept {
        unsigned hash=source*0x9E3779B1u ^ unsigned(op)*0x85EBCA6Bu ^ unsigned(path)*0xC2B2AE35u;
        return hash^(hash>>16);
    }
    // Never add to the API counts here. Associate only with a preceding
    // real native submission in this same successful Present interval.
    void Credit(unsigned source,Op op,unsigned inputs,unsigned issued) noexcept {
        if(!inputs || !issued || Find(source)==kSiteCount || op==Op::Unknown ||
           op==Op::CommandList || unsigned(op)>=kOps){++badCredit;return;}
        const auto hash=Key(source,op,Path::Native12);
        for(unsigned j=0;j<Capacity;++j) {
            const auto index=slots[(hash+j)&(Capacity-1)];
            if(!index)break;
            auto& row=rows[index-1];
            if(row.source!=source || row.op!=op || row.path!=Path::Native12)continue;
            if(issued>row.count-row.issued || inputs>UINT64_MAX-row.inputs)break;
            row.inputs+=inputs;
            row.issued+=issued;
            return;
        }
        ++badCredit;
    }
    void Add(unsigned source,Op op,Path path,unsigned n=1) noexcept {
        if(!n)return;
        if(unsigned(op)>=kOps)op=Op::Unknown;
        if(unsigned(path)>=kPaths)path=Path::Unknown;
        calls+=n;
        const auto hash=Key(source,op,path);
        for(unsigned j=0;j<Capacity;++j) {
            auto& index=slots[(hash+j)&(Capacity-1)];
            if(!index) {
                rows[used]={source,op,path,n};
                index=static_cast<unsigned short>(++used);
                return;
            }
            auto& r=rows[index-1];
            if(r.source==source && r.op==op && r.path==path){r.count+=n;return;}
        }
        overflow+=n;
        spill[unsigned(path)][unsigned(op)]+=n;
    }
    template<class Visit> void Each(Visit visit) const noexcept {
        for(unsigned i=0;i<used;++i)visit(rows[i]);
        if(overflow)for(unsigned a=0;a<kPaths;++a)for(unsigned b=0;b<kOps;++b)
            if(spill[a][b])visit(Row{0,Op(b),Path(a),spill[a][b]});
    }
};
enum class Boundary {Seed,Complete,Failed,Switch,NoWorld};
struct Interval {
    Frame<> frame{};
    const void* chain=nullptr;
    const void* context=nullptr;
    bool armed=false,changed=false;
    unsigned frames=0,losses=0,menu=0;
    void Mark(const void* next) noexcept {
        if(armed && context!=next)changed=true;
        context=next;
        if(armed)++frame.worlds;
    }
    void Host(const void* receiver,HostStage stage,HostOp op,bool failed) noexcept {
        if(armed)frame.Host(stage,op,failed,receiver && context==receiver);
    }
    void Raw(const Site& site,const void* receiver,bool recognized=true) noexcept {
        if(!armed)return;
        const bool same=recognized && context && context==receiver;
        if(!same)++frame.untrusted;
        frame.Add(site.rva,site.op,same ? Path::Game11 : Path::Unknown);
    }
    void Resolved(U64 intercepted,unsigned source,Op op,Path path,unsigned n) noexcept {
        if(!armed || !n)return;
        // A stock tap already witnesses a forwarded call. The explicit
        // destination hook may still claim a *replacing* DX12 command.
        if(path==Path::Game11 && (intercepted&Bit(Find(source)))) {
            frame.conflict+=n;return;
        }
        frame.Add(source,op,path,n);
    }
    template<class Emit>
    Boundary End(const void* next,bool success,Emit emit) noexcept {
        Boundary status;
        if(!success || !next){status=Boundary::Failed;++losses;}
        else if(!armed)status=Boundary::Seed;
        else if(chain!=next || changed){status=Boundary::Switch;++losses;}
        else if(!frame.worlds){status=Boundary::NoWorld;++menu;}
        else {status=Boundary::Complete;emit(++frames,frame);}
        frame.Clear();
        armed=success && next;
        chain=armed ? next : nullptr;
        changed=false;
        return status;
    }
};
} // namespace crew::coverage::logic
