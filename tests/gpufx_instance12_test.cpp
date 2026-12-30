// No D3D device required. The scene census never treats a different
// stream, a different draw call or different resource layout as a match.
#include "gpufx/gpufx_instance12.h"
#include "gpufx/gpufx_instance12_plan.h"
#include "gpufx/gpufx_instance12_chain.h"
#include "gpufx/gpufx_retire12.h"
#include "gpufx/gpufx_mesh12_session.h"
#include <cstdio>
#include <limits>

namespace {
using namespace crew::instance12;
unsigned tests=0;
#define CHECK(x) do {++tests;if(!(x)){std::printf("failure at %u: %s\n",__LINE__,#x);return false;}}while(0)
struct SimulatedFence {
    UINT64 value=0;
    UINT64 GetCompletedValue() const noexcept {return value;}
};
struct SimulatedQueue {
    UINT64 target=0;
    unsigned attempts=0,flushes=0;
    bool reject=false;
    int Signal(SimulatedFence*,UINT64 value) noexcept {
        ++attempts;
        if(reject)return -1;
        target=value;return 0;
    }
    void Flush() noexcept {++flushes;}
};
struct QueuedImages {
    static inline unsigned releases=0;
    ID3D11DeviceContext* owner=nullptr;
    bool drawing=false;
    SimulatedQueue commands{};
    SimulatedFence ready{},done{};
    crew::retire12::ReturnFence tail{};
    bool TryRetire(ID3D11DeviceContext* dc) noexcept {
        return !drawing && tail.Poll(dc,owner,&commands,&ready,&ready,&done,UINT64(73));
    }
    ~QueuedImages(){++releases;}
};
bool TestRetirement() {
    using Owner=crew::retire12::ThreadOwner<QueuedImages>;
    int left=0,right=0;
    auto* const dc=reinterpret_cast<ID3D11DeviceContext*>(&left);
    auto* const other=reinterpret_cast<ID3D11DeviceContext*>(&right);
    Owner scope{"instances"};
    auto* old=scope.Acquire(dc);
    CHECK(old);old->owner=dc;old->drawing=true;
    scope.Defer();
    CHECK(!scope && !Owner::Collect(dc) && !old->commands.attempts);
    old->drawing=false;
    CHECK(!Owner::Collect(other) && !Owner::Collect(dc) && !old->commands.attempts);
    old->done.value=73;old->tail.unconfirmed=true;
    CHECK(!Owner::Collect(dc) && !old->commands.attempts);
    old->tail.unconfirmed=false;old->commands.reject=true;
    CHECK(!Owner::Collect(dc) && old->commands.attempts==1 && !old->commands.flushes);
    old->commands.reject=false;
    CHECK(!Owner::Collect(dc) && old->commands.target==76 && old->commands.flushes==1);
    old->ready.value=75;
    CHECK(!Owner::Collect(dc) && old->commands.attempts==2);
    QueuedImages* second=nullptr;
    {
        Owner temporary{"instances"};
        second=temporary.Acquire(dc);
        CHECK(second && second!=old);
        second->owner=dc;second->done.value=73;
    }
    // Destruction can hand the slot off, never poll it or release it.
    CHECK(!QueuedImages::releases && !second->commands.attempts);
    CHECK(!scope.Acquire(dc) && second->commands.target==76);
    CHECK(!Owner::Collect(other));
    old->ready.value=76;
    CHECK(Owner::Collect(dc)==1 && QueuedImages::releases==1);
    CHECK(!Owner::Collect(dc));
    second->ready.value=76;
    CHECK(Owner::Collect(dc)==1 && QueuedImages::releases==2);
    CHECK(!Owner::Collect(dc));
    return true;
}
bool TestContiguous() {
    SamplerTables tables;
    int filters[SamplerTables::capacity+1]{};
    bool write=false;
    unsigned index=0;
    const SamplerTables::Row first{filters,filters+1,nullptr,filters+3,nullptr};
    for(unsigned i=0;i<kBatchLimit;++i) {
        CHECK(tables.Select(first,index,write) && !index && write==(i==0) && tables.used==1);
    }
    auto permuted=first;std::swap(permuted[0],permuted[1]);
    CHECK(tables.Select(permuted,index,write) && index==1 && write);
    for(unsigned i=2;i<SamplerTables::capacity;++i) {
        auto key=first;key[4]=filters+i;
        CHECK(tables.Select(key,index,write) && index==i && write);
    }
    auto excess=first;excess[4]=filters+SamplerTables::capacity;
    CHECK(!tables.Select(excess,index,write) && !write);
    CHECK(tables.Select(first,index,write) && !index && !write);
    tables.used=0;CHECK(tables.Select(first,index,write) && !index && write);
    ListHistory history;
    MarkList fresh;
    auto append=[&](unsigned begin,unsigned end,unsigned bad=UINT_MAX) {
        for(unsigned i=begin;i<end;++i)
            fresh.Add({i+50u,i+100u,i%3+1,i%2?kCached:kMaterial,6u+i%5*3u,1u},i==bad);
    };
    // A single observation can never certify a list.
    append(0,173);CHECK(!history.Select(fresh).draws && fresh.rows.empty());
    append(0,173);
    auto whole=history.Select(fresh);
    CHECK(whole.draws==173 && whole.first.item==50);
    CHECK(whole.Starts({50,100,1,kMaterial,6,1}));
    CHECK(!whole.Starts({50,100,1,kCached,6,1}));
    CHECK(!whole.Starts({50,100,1,kMaterial,6,2}));
    CHECK(!whole.Starts({50,100,1,kMaterial,3,1}));
    CHECK(!whole.Starts({50,101,1,kMaterial,6,1}));
    // The first and last objects disappear while a new object arrives
    // before the old third. Only the common contiguous centre is selected.
    append(1,2);append(900,901);append(2,170);
    auto inner=history.Select(fresh);
    CHECK(inner.first.item==52 && inner.draws==168);
    // A failed terminal at object 53 never permits a concatenation.
    append(1,2);append(900,901);append(2,170,53);
    auto tail=history.Select(fresh);
    CHECK(tail.first.item==104 && tail.draws==116);
    append(1,2);append(900,901);append(2,170);
    CHECK(history.Select(fresh).draws==116);
    for(unsigned i=2;i<=Plan::recheck+7;++i) {
        append(1,2);append(900,901);append(2,170);
        CHECK(history.Select(fresh).draws==116);
    }
    append(1,2);append(900,901);append(2,170);
    CHECK(history.Select(fresh).draws==170);
    CHECK(!whole.Prefix(0) && !whole.Prefix(173) && !whole.Prefix(174));
    CHECK(whole.Prefix(53) && whole.first.item==50 && whole.draws==53);
    int source=0;
    Hint key{&source,2};
    Plan pick{};
    Range pending;
    Anchor anchor{};
    pick.choice=key;pick.qualified=true;pick.trials=2;
    anchor.Observe({&source,1},pick,whole);
    anchor.Advance(pick,pending);
    CHECK(pick.qualified && !pending.draws);
    anchor.Observe(key,pick,whole);anchor.found=true;
    anchor.Advance(pick,pending);
    CHECK(pick.qualified && !pending.draws);
    anchor.Observe(key,pick,whole);anchor.Observe(key,pick,tail);
    anchor.Advance(pick,pending);
    CHECK(!pick.qualified && !pick.choice.level && pick.trials==2 && pending.draws==116);
    pick.Start(7);
    CHECK(pick.Select(key) && pick.trials==3 && !pick.qualified);
    // More than one command page. A long list is not rejected in full.
    history={};append(0,kBatchLimit+107);CHECK(!history.Select(fresh).draws);
    append(0,kBatchLimit+107);
    CHECK(history.Select(fresh).draws==kBatchLimit);
    append(0,kBatchLimit+107,33);
    auto longTail=history.Select(fresh);
    CHECK(longTail.first.item==84 && longTail.draws==kBatchLimit);
    append(0,MarkList::maximum+17);
    CHECK(fresh.full && fresh.rows.size()==MarkList::maximum);
    CHECK(history.Select(fresh).draws==kBatchLimit);
    // A gap in the new stream cannot be packed away, even if it is
    // the only thing that changed between two views.
    history={};append(0,4);history.Select(fresh);append(0,2);append(3,4);
    CHECK(history.Select(fresh).draws==2);
    append(0,2);fresh.Add({},true);append(3,4);
    CHECK(history.Select(fresh).draws==2);
    return true;
}
bool TestLanes() {
    CHECK(PoseElements(9000,1,true,true)==256);
    CHECK(PoseElements(9000,1,true,true,1)==9000);
    CHECK(PoseElements(9000,0,true,true)==9000);
    CHECK(PoseElements(9000,2,true,true)==9000);
    CHECK(PoseElements(9000,1,false,true)==9000);
    CHECK(PoseElements(9000,1,true,false)==9000);
    for(unsigned width:{1u,255u,256u,257u,9000u,UINT_MAX}) {
        const auto clipped=PoseElements(width,1,true,true);
        CHECK(clipped<=width && clipped<=256);
        for(unsigned byte=0;byte<256;++byte)CHECK((byte<width)==(byte<clipped));
    }
    CHECK(kAllPasses==0x2b && !PassBit(2) && !PassBit(UINT_MAX));
    CHECK(Variant(0,0)==0 && Variant(1,0)==1 && Variant(3,0)==3 && Variant(1,1)==5);
    CHECK(!PassBit(Variant(5,0)) && !PassBit(Variant(0,1)) && !PassBit(Variant(3,1)));
    for(unsigned i=0;i<=7;++i)for(unsigned j=0;j<=kShadowSlices+1;++j) {
        const unsigned lane=Lane(i,j);
        CHECK((lane!=kNoLane)==(PassBit(i) && j && j<=(i==3?kShadowSlices:1u)));
        if(lane!=kNoLane)CHECK(PassOf(lane)==i);
    }
    const unsigned targets[]={0,1,5,3,3,3,3};
    static_assert(std::size(targets)==kLanes);
    Plan plans[kLanes]{};
    int source=1;
    for(unsigned index=0;index<kLanes;++index) {
        auto& p=plans[index];const auto layer=index<3?1u:index-2;
        CHECK(Lane(targets[index],layer)==index);
        p.Start(1);p.Learn({&source,layer},173);
        p.Start(2);CHECK(p.Select({&source,layer}));
        p.Complete(true,true,false,false);
    }
    plans[3].Complete(false,true,true,false);
    plans[2].Complete(false,true,false,false,true);
    plans[4].Complete(false,true,false,true);
    for(unsigned index=0;index<kLanes;++index) {
        auto& p=plans[index];const auto layer=index<3?1u:index-2;
        p.Start(3);
        CHECK(p.Select({&source,layer})==(index!=3 && index!=2));
        CHECK(p.qualified==(index!=3 && index!=2));
    }
    CHECK(Lane(3,1)!=Lane(0,1) && Lane(5,1)!=Lane(1,1));
    CHECK(Lane(3,2)!=Lane(3,1) && Lane(3,0)==kNoLane);
    return true;
}
bool Test() {
    CHECK(Window(7)==0 && Window(8)==8 && Window(8+kSteps-1)==8 && !Window(8+kSteps));
    CHECK(Window(120)==120 && Window(600)==600 && Window(1800)==1800 && Window(3600)==3600);
    unsigned sampled=0;
    for(unsigned i=0;i<12000;++i)sampled+=Window(i)!=0;
    CHECK(sampled==kSteps*5);
    CHECK(Eligible(kCached,3,4,0,0,0,4,true) && Eligible(kMaterial,3,4,0,0,0,4,true));
    CHECK(!Eligible(kCached,3,4,0,0,0,3,true) && !Eligible(kMaterial,3,4,0,0,0,4,false));
    CHECK(!Eligible(kCached,0,1,0,0,0,1,true) && !Eligible(kMaterial,3,0,0,0,0,0,true));
    CHECK(!Eligible(kCached,3,1,1,0,0,1,true) && !Eligible(kMaterial,3,1,0,-1,0,1,true));
    CHECK(!Eligible(0x10FF559,3,1,0,0,0,1,true) && !Eligible(kMaterial,3,1,0,0,1,1,true));
    Count many{};
    many.Add(200000,500000);
    CHECK(many.indices==100000000000ull && many.instances==500000 && many.calls==1);
    Census c;
    Sample s{kMaterial,1,0};
    s.vs={7204,0x2C0CB801};
    s.ps={5428,0x19A63CCE};
    s.layout={8,14};s.stride[0]=36;s.stride[1]=16;s.indexFormat=57;s.targets=127;s.depth=40;
    bool first=false;
    c.Start();
    auto* row=c.Add(s,1,90,10,first);
    CHECK(row && first && c.used==1 && row->groups==1 && row->count.calls==1);
    c.Add(s,1,3,1,first);
    CHECK(!first && row->longest==2 && row->count.indices==903);
    c.Add(s,2,6,2,first);
    CHECK(!first && row->groups==2 && row->longest==2 && row->count.peak==10);
    auto separate=[&](auto change) {
        auto a=s;change(a);
        auto* next=c.Add(a,2,6,1,first);
        return first && next && next!=row && next->count.calls==1;
    };
    CHECK(separate([](Sample& a){a.origin=kCached;}));
    CHECK(separate([](Sample& a){a.pass=3;}));
    CHECK(separate([](Sample& a){a.flags=1;}));
    CHECK(separate([](Sample& a){a.vs.stamp^=1;}));
    CHECK(separate([](Sample& a){a.ps.bytes+=1;}));
    CHECK(separate([](Sample& a){a.layout.stamp^=2;}));
    CHECK(separate([](Sample& a){a.stride[0]=16;}));
    CHECK(separate([](Sample& a){a.stride[1]=8;}));
    CHECK(separate([](Sample& a){a.indexFormat=42;}));
    CHECK(separate([](Sample& a){a.targets=0;}));
    CHECK(separate([](Sample& a){a.depth=0;}));
    CHECK(separate([](Sample& a){a.slice=2;}));
    c.Start();
    CHECK(!c.used && !c.total.calls && !c.groups);
    for(unsigned i=0;i<kMaxRows;++i) {
        s.layout.stamp=i;
        CHECK(c.Add(s,1,3,2,first) && first);
    }
    s.layout.stamp=kMaxRows;
    CHECK(!c.Add(s,2,3,2,first) && !first && c.overflow==1);
    CHECK(c.used==kMaxRows && c.total.calls==kMaxRows+1 && c.total.indices==(kMaxRows+1)*6);
    s.layout.stamp=0;
    CHECK(c.Add(s,2,6,3,first) && !first && c.rows[0].count.calls==2);
    for(const auto& program:supported) {
        CHECK(Match(program.vs,program.ps)==&program);
        auto wrong=program.vs;wrong.bytes+=4;
        CHECK(!Match(wrong,program.ps));
        CHECK(program.textures<=SamplerTables::slots && program.constants[0]>=192 && program.constants[1]>=16);
        CHECK(!program.colour || (program.constants[2]>=336 && program.textures>0));
    }
    Evidence handoff{};
    CHECK(handoff.MayReplay());
    handoff.direct=true;CHECK(handoff.MayReplay());
    handoff.submitted=17;CHECK(!handoff.MayReplay());
    handoff.direct=false;CHECK(handoff.MayReplay());
    handoff.published=true;CHECK(!handoff.MayReplay());
    handoff.published=false;handoff.proof=true;CHECK(!handoff.MayReplay());
    Evidence proof{};
    proof.width=3840;proof.height=2160;proof.pass=1;proof.draws=proof.submitted=2;
    proof.bytes=331776000;proof.changed=42;proof.proof=true;
    CHECK(proof.Exact());
    --proof.bytes;CHECK(!proof.Exact());++proof.bytes;
    proof.differentMask=0x80;CHECK(!proof.Exact());proof.differentMask=0;
    proof.different=1;CHECK(!proof.Exact());proof.different=0;
    proof.changed=0;CHECK(!proof.Exact());
    proof.bytes=33177600;proof.pass=3;CHECK(!proof.Exact());
    proof.originalZ=11;proof.candidateZ=10;CHECK(!proof.Exact());
    proof.candidateZ=11;CHECK(proof.Exact());
    proof.failure="cancel";CHECK(!proof.Exact());
    int alpha=0,beta=1;
    Hint one{&alpha,3},two{&beta,2};
    Plan plan{};
    plan.Start(1);plan.Learn(one,6);plan.Learn(two,9);plan.Learn(one,8);
    CHECK(!plan.Select(two));
    plan.Start(2);CHECK(!plan.Select(one) && plan.Select(two) && !plan.Select(two));
    CHECK(plan.trials==1 && !plan.qualified);
    plan.Complete(false,true,false,true);CHECK(plan.trials==0);
    plan.Start(3);CHECK(plan.Select(two));plan.Complete(false,true,false,false);
    plan.Learn(two,50);plan.Learn(one,6);
    plan.Start(4);CHECK(!plan.Select(two) && !plan.Select(one));
    plan.Start(33);plan.Learn(two,50);plan.Learn(one,6);
    plan.Start(34);CHECK(plan.Select(one));plan.Complete(true,true,false,false);
    CHECK(plan.qualified && !plan.halted && !plan.Select(one));
    plan.Start(35);CHECK(plan.Select(one) && plan.trials==2);
    plan.Complete(false,true,true,false);CHECK(plan.halted && !plan.qualified);
    plan.Start(200);CHECK(!plan.Select(one));
    plan={};plan.Start(1);plan.Learn(one,1);plan.Start(2);CHECK(plan.Select(one));
    plan.Complete(true,false,false,false);CHECK(plan.halted);
    CHECK(KnownUnit(0x176B9F0,0x1701D0) && KnownUnit(0x178FCC0,0x170250));
    CHECK(!KnownUnit(0x176B9F0,0x170250) && !KnownUnit(0x176B9C0,0x12DA74A));
    int holder=0,context=0,firstItem=0,secondItem=0,other=0;
    for(const auto& loop:kLoops) {
        Chain chain{};
        CHECK(!chain.Start(loop,&holder,&context,&firstItem,&firstItem));
        CHECK(chain.Start(loop,&holder,&context,&firstItem,&secondItem));
        CHECK(!chain.Start(loop,&holder,&context,&secondItem,nullptr));
        const bool visible=loop.pass==forward::stage;
        const int pass=visible?1:int(loop.pass);
        CHECK(!chain.Allows(&other,pass,unsigned(visible)) && !chain.Allows(&context,pass,unsigned(!visible)));
        CHECK(chain.Allows(&context,pass,unsigned(visible)));
        CHECK(chain.Continue(&secondItem,true));
        CHECK(!chain.Follows(loop,&holder,&context,&other));
        CHECK(!chain.Follows(loop,&holder,&other,&secondItem));
        CHECK(!chain.Follows(loop,&other,&context,&secondItem));
        CHECK(chain.Follows(loop,&holder,&context,&secondItem));
        CHECK(chain.Start(loop,&holder,&context,&secondItem,nullptr));
        CHECK(!chain.Continue(nullptr,true));
        chain={};
        CHECK(chain.Start(loop,&holder,&context,&firstItem,&secondItem));
        CHECK(!chain.Continue(&other,true));
    }
    const auto pixel=[](UINT plane,std::uint64_t x,std::uint64_t y) {
        ColourDelta delta{};
        return delta.Pixel(plane,reinterpret_cast<const unsigned char*>(&x),
                           reinterpret_cast<const unsigned char*>(&y));
    };
    // Packed R11G11B10 and half channels must be compared as separate
    // floats. Moving one encoded unit is allowed only for a nonzero,
    // finite channel of the same sign.
    CHECK(pixel(0,0x3c0,0x3c1));
    CHECK(pixel(1,0x3c0u<<11,0x3bfu<<11));
    CHECK(pixel(1,0x1e0u<<22,0x1e1u<<22));
    CHECK(!pixel(1,0x1e0u<<22,0x1e2u<<22));
    CHECK(!pixel(1,0x7bf,0x7c0));
    CHECK(!pixel(1,0x3ff,0x400u<<11));
    CHECK(pixel(2,0x3c00,0x3c01));
    CHECK(pixel(3,0xbc00,0xbbff));
    CHECK(pixel(4,0x3c00ull<<48,0x3bffull<<48));
    CHECK(!pixel(2,0,1) && !pixel(2,0x8000,0));
    CHECK(!pixel(3,0x3c00,0xbc00) && !pixel(4,0x7bff,0x7c00));
    CHECK(!pixel(4,0x7c01,0x7c02));
    CHECK(!pixel(5,0x3c0,0x3c1) && !pixel(6,0x3c0,0x3c1));
    CHECK(!pixel(7,0x3f800000,0x3f800001));
    Evidence drift{};
    drift.width=3840;drift.height=2160;drift.pass=1;
    drift.draws=drift.submitted=173;drift.proof=true;drift.changed=1151;
    drift.bytes=331776000;drift.different=2;drift.differentMask=4;
    const std::uint64_t a=0x3bff,b=0x3c00;
    drift.delta.Record(2,reinterpret_cast<const unsigned char*>(&a),reinterpret_cast<const unsigned char*>(&b),2);
    CHECK(drift.Compatible() && !drift.Exact());
    drift.alphaChanged=1;CHECK(!drift.Compatible());drift.alphaChanged=0;
    drift.delta.visibilityChanges=1;CHECK(!drift.Compatible());drift.delta.visibilityChanges=0;
    drift.differentMask|=0x80;CHECK(!drift.Compatible());drift.differentMask=4;
    ++drift.different;CHECK(!drift.Compatible());--drift.different;
    drift.delta.unsafePixels=1;CHECK(!drift.Compatible());drift.delta.unsafePixels=0;
    --drift.submitted;CHECK(!drift.Compatible());++drift.submitted;
    drift.changed=0;CHECK(!drift.Compatible());drift.changed=1151;
    --drift.bytes;CHECK(!drift.Compatible());++drift.bytes;
    drift.pass=0;drift.bytes=33177600;drift.originalZ=drift.candidateZ=800;
    CHECK(!drift.Compatible());
    plan={};plan.Start(1);plan.Learn(one,173);plan.Start(2);CHECK(plan.Select(one));
    plan.Complete(true,true,false,false);CHECK(plan.qualified);
    plan.Start(3);CHECK(plan.Select(one));
    plan.Complete(false,true,false,false,true);
    CHECK(!plan.qualified && plan.choice==one && !plan.rejected);
    plan.Start(30);CHECK(!plan.Select(one));
    plan.Start(34);CHECK(plan.Select(one) && plan.trials==2);
    static_assert(std::size(supported)==103 && std::size(forwardPrograms)==12);
    for(const auto& program:forwardPrograms) {
        CHECK(Match(program.vs,program.ps)==&program);
        CHECK(!Match(program.vs,program.ps,true));
        CHECK(program.ps.bytes<=maxPixelBytes && program.lighting && !program.debris);
        CHECK(program.textures>=5 && program.textures<=SamplerTables::slots);
        CHECK(program.Materials()+2==program.textures && program.Samplers()==program.textures-1);
        CHECK(program.auxiliary==program.cubeArray);
    }
    CHECK(Match(kForward.vs,kForward.ps)==&kForward);
    CHECK(!Match(kForward.vs,supported[0].ps));
    CHECK(kForward.ps.bytes>16384 && kForward.Samplers()==4 && kForward.textures==5);
    CHECK(forward::Accept(5,1,5,1));
    CHECK(!forward::Accept(5,1,1,1) && !forward::Accept(5,1,5,0));
    CHECK(!forward::Accept(5,5,5,1) && !forward::Accept(1,1,5,1));
    CHECK(forward::Accept(3,3,3,0) && forward::Accept(1,1,1,0));
    CHECK(forward::Cube(0,3,18,0,6,6) && forward::Cube(6,2,18,1,5,6));
    CHECK(!forward::Cube(5,1,18,0,1,6) && !forward::Cube(6,3,18,0,6,6));
    CHECK(!forward::Cube(0,1,18,6,1,6) && !forward::Cube(0,0,18,0,6,6));
    CHECK(forward::Cube(0,1,24,0,6,6));
    CHECK(forward::Cube(24,4,48,0,6,6) && forward::Cube(0,341,2046,0,1,1));
    CHECK(!forward::Cube(0,342,2052,0,1,1) && !forward::Cube(24,5,48,0,1,1));
    CHECK(forward::Shadow(0,2,2) && forward::Shadow(1,1,2));
    CHECK(!forward::Shadow(1,2,2) && !forward::Shadow(0,1,3));
    UINT bytes=0,offset=288000;
    for(unsigned i=0;i<forward::lightSlots;++i) {
        const auto stride=forward::Stride(i),size=forward::Bytes(i),n=forward::Elements(i);
        CHECK(forward::Structured(i,stride,0,n,size));
        CHECK(!forward::Structured(i,stride+4,0,n,size));
        CHECK(!forward::Structured(i,stride,0,n-1,size));
        CHECK(!forward::Structured(i,stride,UINT_MAX,n,UINT_MAX));
        CHECK(!forward::Structured(i,stride,1,n,size));
        CHECK(forward::Structured(i,stride,1,n,size+stride));
        const auto pos=forward::Place(offset,stride,size,1000000);
        CHECK(pos>=offset && pos%stride==0 && pos-offset<stride);
        offset=pos+size;
        bytes+=size;
    }
    CHECK(bytes==230912);
    CHECK(forward::Place(UINT_MAX-255,260,33280,UINT_MAX)==UINT_MAX);
    CHECK(forward::Place(256,0,400,4096)==UINT_MAX);
    CHECK(forward::Place(0,260,33279,4096)==UINT_MAX);
    Evidence hdr{};
    hdr.pass=5;hdr.width=3840;hdr.height=2160;
    CHECK(hdr.Colours()==1 && hdr.First()==0 && hdr.Next(0)==7 && hdr.Next(7)==8);
    CHECK(hdr.Accepts(kForward) && !hdr.Accepts(supported[0]));
    hdr.proof=true;hdr.draws=hdr.submitted=173;hdr.changed=127;
    hdr.bytes=99532800;hdr.lightBytes=230912;hdr.shadowSlices=2;
    CHECK(!hdr.Compatible());
    hdr.cubeFaces=18;CHECK(hdr.Exact());
    hdr.alphaChanged=1;CHECK(!hdr.Compatible());hdr.alphaChanged=0;
    --hdr.lightBytes;CHECK(!hdr.Compatible());++hdr.lightBytes;
    hdr.shadowSlices=0;CHECK(!hdr.Compatible());hdr.shadowSlices=2;
    hdr.bytes=331776000;CHECK(!hdr.Compatible());
    hdr.bytes=99532800;hdr.differentMask=1;hdr.different=2;
    hdr.delta.Record(4,reinterpret_cast<const unsigned char*>(&a),reinterpret_cast<const unsigned char*>(&b),2);
    CHECK(hdr.Compatible() && !hdr.Exact());
    hdr.differentMask=2;CHECK(!hdr.Compatible());hdr.differentMask=1;
    hdr.alphaChanged=1;CHECK(!hdr.Compatible());
    crew::geometry12::Session availability;
    std::uint64_t ticket=0;
    availability.RequireOffline();
    CHECK(!availability.Current(ticket));
    availability.Set(true);
    CHECK(availability.Refresh(ticket) && availability.Current(ticket));
    availability.Set(false);availability.Set(true);
    CHECK(!availability.Current(ticket));
    return true;
}
}
int main() {
    if(!Test() || !TestRetirement() || !TestLanes() || !TestContiguous())return 1;
    std::printf("instance12 admission and census: %u checks passed\n",tests);
    return 0;
}
