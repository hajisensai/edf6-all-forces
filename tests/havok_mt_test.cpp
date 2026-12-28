// hknp 物理多线程的站点、补丁字节与每帧决策（src/havok_mt_logic.h）离线校验，不需要 EDF.dll：
// 三个调用点都是 mov rcx,[rip→0x20B30A0]; call rel32，原 rel32 指向表里的目标；CallBytes 写出的 E8 rel32 解得回目标
// （含 rel32 边界）；指纹里决定顺序的字段（processTaskQueue 写的 +0x140 / +0x380 / +0x128 / +0x155，waitForCompletion
// 清的 +0x154，复位先释放 pool 再释放 queue，析构的 vt+0x68 close）与常量一致；DecideStep / ResetNeedsDetach 的每个分支。
// cmake --build build --target havok_mt_test && build\havok_mt_test.exe
#include "../src/havok_mt_logic.h"
#include "../src/havok_primer_history.h"
#include "../src/havok_post_sample.h"
#include "../src/primer_joint_filter.h"
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
using namespace crew::havokmt;
int failures=0,checks=0;
bool Expect(bool ok,const char* what,std::uint32_t rva=0) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %#x %s\n",rva,what);}
    return ok;
}
std::uint32_t Rd32(const std::uint8_t* b) {
    return static_cast<std::uint32_t>(b[0])|static_cast<std::uint32_t>(b[1])<<8|static_cast<std::uint32_t>(b[2])<<16|
           static_cast<std::uint32_t>(b[3])<<24;
}
const Fingerprint* Find(std::uint32_t rva) {
    for(const Fingerprint& f:kFingerprints)if(f.rva==rva)return &f;
    return nullptr;
}
// bytes 里第一次出现 pattern 的偏移，没有则 -1。
int Seek(const Fingerprint& f,std::initializer_list<std::uint8_t> pattern) {
    const auto* p=pattern.begin();
    const int n=static_cast<int>(pattern.size());
    for(int i=0;i+n<=f.size;++i)if(std::memcmp(f.bytes+i,p,n)==0)return i;
    return -1;
}

void PrimerJointFilter() {
    using namespace crew::primerfilter;
    using namespace crew::collisiongroup;
    Part parts[kBodies]{};
    for(unsigned i=0;i<kBodies;++i)
        parts[i]={0x3000001u+i,Compose(6,750,i+1,0)|(i%2 ? 0x80000000u : 0u),kParent[i]};
    Plan p{};
    Expect(Build(parts,750,p)==Result::ready,"single-bone group accepted");
    unsigned excluded=0,kept=0;
    for(unsigned i=0;i<kBodies;++i) {
        Expect((p.after[i]&~kExclude)==(p.before[i]&~kExclude),"no change to layer, subsystem, system group or high bit");
        for(unsigned k=0;k<32;++k)for(unsigned group:{0u,1u,751u,65535u}) {
            const auto outside=Compose(k,group,1,1);
            Expect(ByGroup(p.after[i],outside)==ByGroup(p.before[i],outside),"external contact unchanged");
        }
        for(unsigned j=0;j<i;++j) {
            const bool linked=j==kParent[i];
            Expect(ByGroup(p.after[i],p.after[j])==(linked ? Verdict::apart : Verdict::contact),"only joint endpoints excluded");
            if(linked)++excluded;else ++kept;
        }
    }
    Expect(excluded==7 && kept==21,"seven exclusions preserve the remaining 21 pairs");
    Expect(Build(parts,751,p)==Result::foreign && Build(parts,0,p)==Result::foreign,"wrong group refused");
    for(unsigned k=0;k<kBodies;++k) {
        const auto keptPart=parts[k];
        for(unsigned changed:{1u,32u,1024u,32768u}) {
            parts[k].filter=keptPart.filter^changed;
            Expect(Build(parts,750,p)==Result::foreign,"mismatched filter rejects all");
        }
        parts[k]=keptPart;parts[k].parent^=1;
        Expect(Build(parts,750,p)==Result::foreign,"mismatched joint rejects all");
        parts[k]=keptPart;parts[k].id=parts[(k+1)%kBodies].id+0x1000000u;
        Expect(Build(parts,750,p)==Result::foreign,"repeated body index rejects all");
        parts[k]=keptPart;
    }
    auto match=[&](unsigned i,unsigned filter){return parts[i].filter==filter;};
    for(unsigned fail=1;fail<kBodies;++fail) {
        auto set=[&](unsigned i,unsigned filter){parts[i].filter=filter;return i!=fail || filter==p.before[i];};
        Expect(Commit(p,match,set)==Result::restored,"native failure restored this call's writes");
        for(unsigned i=0;i<kBodies;++i)Expect(match(i,p.before[i]),"no partial repair left");
    }
    unsigned writes=0;
    auto set=[&](unsigned i,unsigned filter){++writes;parts[i].filter=filter;return true;};
    parts[7].filter^=1;
    Expect(Commit(p,match,set)==Result::foreign && !writes,"one mismatch precludes every write");
    parts[7].filter^=1;
    Expect(Commit(p,match,set)==Result::applied && writes==7,"only seven child writes");
    Expect(Build(parts,750,p)==Result::already,"repeated application idempotent");
}

void PostCollideSamples() {
    using namespace crew::perfprobe::postsample;
    alignas(16) unsigned char blocks[4][0x20+kPayload]{},range[32]{};
    const auto put=[](unsigned char* where,const auto& value){std::memcpy(where,&value,sizeof value);};
    const auto* head=blocks[0];
    put(range,head);put(range+8,std::uint16_t{16});put(range+10,std::uint16_t{3});put(range+12,10u);
    constexpr unsigned counts[]={3,2,3,2};
    unsigned ordinal=0;
    for(unsigned b=0;b<4;++b) {
        if(b!=3){const auto* next=blocks[b+1];put(blocks[b]+8,next);}
        put(blocks[b],static_cast<std::uint16_t>(counts[b]+(b==3 ? 2 : 0)));
        unsigned offset=b==0 ? 16 : 0;
        for(unsigned i=0;i<counts[b];++i,++ordinal) {
            auto* cmd=blocks[b]+0x20+offset;
            const auto size=static_cast<std::uint16_t>(16+16*(ordinal%3));
            put(cmd,size);
            cmd[2]=1;cmd[3]=ordinal==3 ? 1 : 4;
            put(cmd+4,std::uint16_t(ordinal==6 ? 12 : 11));
            put(cmd+8,0xAB000021u+ordinal);put(cmd+12,0xCD000041u+ordinal);
            offset+=size;
        }
    }
    const auto samples=Inspect(range);
    Expect(samples.count==4 && samples.blocks==4,"first, two interiors and last across block boundaries");
    for(unsigned j=0;j<4;++j) {
        const auto& cmd=samples.selected[j];
        Expect(cmd.ordinal==3*j,"deterministic command ordinal");
        if(j==0 || j==3) {
            Expect(cmd.Pair() && cmd.ids[0]==0xAB000021u+3*j && cmd.ids[1]==0xCD000041u+3*j,
                   "pair event preserves both serial numbers");
        } else Expect(!cmd.Pair() && !cmd.ids[0] && !cmd.ids[1],"never infer pairs from other channels or unary events");
    }
    put(range+12,1u);put(range+10,std::uint16_t{1});
    Expect(Inspect(range).count==1,"one command does not repeat");
    put(range+8,std::uint16_t{15});
    Expect(!Inspect(range).count,"unaligned range ignored");
    put(range+8,std::uint16_t{16});put(range+12,10u);put(range+10,std::uint16_t{3});
    put(blocks[0]+8,head);
    Expect(Inspect(range).count==1,"malformed next block stops sampling");
    put(blocks[0]+0x30,std::uint16_t{0});
    Expect(!Inspect(range).count,"zero-size command rejected");
    put(blocks[0]+0x30,std::uint16_t{kPayload});
    Expect(!Inspect(range).count,"command overrun rejected");
    put(range+12,0xFFFFFFFFu);
    Expect(!Inspect(range).count && !Inspect(nullptr).count,"invalid range sizes rejected");
}

void FullCastContacts() {
    using namespace crew::perfprobe::castcontact;
    alignas(16) unsigned char first[0xF00]{},second[0xF00]{},range[32]{};
    const auto put=[](unsigned char* where,const auto& value){std::memcpy(where,&value,sizeof value);};
    constexpr unsigned me=0x03000011,peer=0x06000017,remote=0x08000017;
    const auto add=[&](unsigned char* cmd,unsigned current,unsigned other) {
        put(cmd,std::uint16_t{0x80});put(cmd+2,0x50400u);
        put(cmd+8,other);put(cmd+12,current);put(cmd+0x74,0xABu);put(cmd+0x78,0xCDu);
        put(cmd+0x10,25.5f);put(cmd+0x14,-42.f);put(cmd+0x24,1.f);
    };
    const auto* block=first;
    const auto* next=second;
    put(range,block);put(range+8,std::uint16_t{0x80});put(range+10,std::uint16_t{1});put(range+12,0u-12u);
    put(first,0x01000002u);put(first+8,next);
    add(first+0x20,me,remote);     // belongs to an earlier motion
    add(first+0xA0,me,peer);
    put(second,0x02000004u);
    add(second+0x20,me+0x1000000,remote);
    add(second+0xA0,me,remote);second[0xA4]=4;  // different event type
    add(second+0x120,me,peer);
    add(second+0x1A0,me,remote);
    const auto a=Inspect(range,16,me);
    Expect(a.scanned==4 && !a.partial && a.matched==2 && a.peer==peer && !a.other,"new full-cast events only");
    Expect(a.peerKey==0xCD && a.selfKey==0xAB,"shape key order is opposite the body ID order");
    Expect(a.hit[0]==25.5f && a.hit[1]==-42.f && a.normal[1]==1.f,"event position and direction preserved");
    const auto b=Inspect(range,17,me);
    Expect(b.peer==peer && b.other==remote && b.matched==3,"additional distinct contact");
    const auto none=Inspect(range,12,me);
    Expect(!none.scanned && !none.matched && !none.partial,"no fresh event means no inferred peer");
    Expect(Inspect(range,11,me).partial,"invalid range cursor rejected");
    put(range+8,std::uint16_t{0x100});put(range+10,std::uint16_t{2});
    const auto crossed=Inspect(range,16,me);
    Expect(crossed.matched==2 && crossed.peer==peer && crossed.other==remote,"new events start in next block");
    put(second+0x20,std::uint16_t{0});
    Expect(Inspect(range,16,me).partial,"malformed command rejected");
    const unsigned ids[]={me,peer};
    Expect(PeerPart(ids,2,me)==0 && PeerPart(ids,2,peer)==1 && PeerPart(ids,2,remote)==-1 &&
           PeerPart(ids,2,0)==-2 && PeerPart(ids,2,0xFFFFFF)==-2,"same body index in a different generation is external");
    crew::perfprobe::primerwatch::LimitSlot slot;
    auto p=crew::perfprobe::primerwatch::DecodePass(5,5,.002f,.016f);
    p.contacts=b;slot.Set(me);slot.Note(me,p);
    const auto copy=slot.Take(me).contacts;
    Expect(copy.peer==peer && copy.other==remote && copy.matched==3 && copy.scanned==5 &&
           copy.peerKey==0xCD && copy.selfKey==0xAB && !copy.partial,"contact publication keeps IDs and shape keys");
    Expect(copy.hit[0]==25.5f && copy.hit[1]==-42.f && copy.normal[1]==1.f,"worker publishes both vectors");
    Expect(!slot.Take(me).contacts.peer,"no previous peer on the next step");
    p.contacts.matched=301;p.contacts.scanned=kMaxCommands;p.contacts.partial=true;
    slot.Note(me,p);
    const auto large=slot.Take(me).contacts;
    Expect(large.matched==301 && large.scanned==kMaxCommands && large.partial,"large queues keep both counts");
    put(range+8,std::uint16_t{0});put(range+10,std::uint16_t{0});
    put(first,0x08800081u);
    for(unsigned i=0;i<128;++i)put(first+0x20+i*16,std::uint16_t{16});
    add(first+0x820,me,peer);
    const auto late=Inspect(range,12+129,me);
    Expect(late.peer==peer && late.matched==1 && late.scanned==129 && !late.partial,"contact after other commands");
}

void PrimerApproach() {
    using namespace crew::perfprobe::primerwatch;
    constexpr unsigned a=0x3003656u,b=a+512;
    RootIndex roots{};
    roots.Add(a,0);roots.Add(b,63);roots.Add(0,1);roots.Add(b,64);
    Expect(roots.Candidates(a)==(1ull|(1ull<<63)) && !roots.Candidates(a+1),
           "coincident root buckets, bounded index");
    roots.Remove(a,0);
    Expect(roots.Candidates(b)==(1ull<<63),"never disarm a bucket alias");
    roots.Remove(b,63);
    Expect(!roots.Candidates(a),"empty root index");
    const Sweep ordinary{1,0,true,false,false,false,0};
    const auto pass=Sweep::Unpack(ordinary.Pack());
    Expect(pass.called && !pass.checked && pass.iterations==1 && !pass.peer && !pass.phase,
           "single complete sweep is not an inspected contact");
    const Sweep resumed{65535,b,true,true,true,false,1};
    const auto read=Sweep::Unpack(resumed.Pack());
    Expect(read.called && read.checked && read.partial && !read.exhausted && read.phase==1 &&
           read.iterations==65535 && read.peer==b && !Sweep::Unpack(0).called,"completed multi-pass status");
    Inbox inbox;
    constexpr float v[]={-1.f,2.f,3.f},w[]={-1.e-7f,4.3f,-21.f};
    inbox.Publish(resumed,v,w);
    const auto snapshot=inbox.Take();
    Expect(snapshot.status.peer==b && !std::memcmp(v,snapshot.linear,sizeof v) && !std::memcmp(w,snapshot.angular,sizeof w)
           && !inbox.Take().status.called,"solver velocities cross the graph exactly once");
    inbox.Publish(ordinary,v,w);
    inbox.Reset();
    Expect(!inbox.Take().status.called,"reset must not resurrect a previous body's observation");
    Trail trail;
    Approach row;
    row.id=a;
    for(unsigned i=1;i<=Trail::kLead+2;++i) {
        row.step=i;row.motion=i+1;row.sweep=ordinary;trail.Record(row);
    }
    Expect(!trail.Find(a,1) && trail.Find(a,2) && trail.Find(a,2)->motion==3 &&
           !trail.Find(a+0x1000000u,2) && !trail.Find(a,2+Trail::kLead+1),
           "retain all 48 prior steps without slot, generation or step alias");
}

void PrimerHistoryStorage() {
    using namespace crew::perfprobe::primerwatch;
    // Mission history belongs to the game thread. No sampler state
    // or zero-valued synthetic observation is published by allocation.
    static_assert(sizeof(HistoryStore)<=32,"keep the observer tables out of the DLL image");
    constexpr unsigned id=0x300023Fu,last=RootIndex::kCapacity-1;
    constexpr stepfresh::Step stamp=19;
    HistoryStore history;
    Expect(!history && !history.Pending() && !history.Ensure(0),"idle observer owns no histories");
    static unsigned attempts=0;
    const auto fail=[]() noexcept -> Histories* {++attempts;return nullptr;};
    Expect(!history.Ensure(stamp,fail) && !history.Ensure(stamp+1,fail) && attempts==1 && !history,
           "failed diagnostic allocation stays disarmed in the same mission");
    Expect(history.Expired(false,stamp) && history.Expired(true,stamp+stepfresh::kMissionGap),
           "diagnostic disable and scene change both retire a failure");
    history.Clear();
    if(!Expect(history.Ensure(stamp) && history.Pending(),"first real observation owns both tables"))return;
    auto& tracked=history->tracked[last];
    auto& target=history->targets[last];
    Expect(!tracked.ids[0] && !tracked.previous[0].valid && !target.id &&
           !tracked.trail.Find(id,0) && !target.poses.Find(id,0),"fresh rows cannot impersonate a sampled body");
    Approach row{};
    row.id=id;row.step=stamp;row.motion=37;
    tracked.ids[0]=id;tracked.previous[0].valid=true;tracked.trail.Record(row);
    target.id=id;target.poses.Record(row);
    Expect(history.Ensure(stamp+1,fail) && attempts==1 && !history.Expired(true,stamp) &&
           !history.Expired(true,stamp+1200) && history->tracked[last].trail.Find(id,stamp) &&
           history->targets[last].poses.Find(id,stamp),"a pause or another death retains the actual samples");
    Expect(history.Expired(true,stamp+stepfresh::kMissionGap),"scene release expires storage without another graph");
    history.Clear();
    Expect(!history && !history.Pending(),"last observer releases both histories");
    if(!Expect(history.Ensure(stamp+stepfresh::kMissionGap),"new mission can allocate again"))return;
    Expect(!history->tracked[last].previous[0].valid && !history->tracked[last].trail.Find(id,stamp) &&
           !history->targets[last].poses.Find(id,stamp),"same numeric body IDs do not resurrect old samples");
    history.Clear();
    std::printf("primer history storage: %zu bytes on demand, %zu bytes resident\n",sizeof(Histories),sizeof(HistoryStore));
}

void PrimerMotionSchedule() {
    using namespace crew::perfprobe::primerwatch;
    Track track;
    unsigned events=0,shots=0;
    for(unsigned i=0;i<=kLastStep;++i) {
        track.age=i;
        if(track.Observe(80.f*80.f,40.f*40.f,events))++shots;
        Expect(events==0,"equality at velocity thresholds is quiet",i);
    }
    Expect(shots==18,"bounded checkpoint count",shots);
    track.age=7;
    Expect(track.Observe(81.f*81.f,40.f*40.f,events) && events==1,"first high translation");
    Expect(!track.Observe(99.f*99.f,40.f*40.f,events) && !events,"repeated translation is quiet");
    Expect(track.Observe(99.f*99.f,41.f*41.f,events) && events==2,"first high angular speed");
    Expect(!track.Observe(99.f*99.f,55.f*55.f,events) && !events,"repeated spin is quiet");
    track.age=90;
    Expect(track.Observe(99.f*99.f,55.f*55.f,events) && !events,"forced checkpoint still observed");
    track={};track.age=43;
    Expect(track.Observe(100.f*100.f,100.f*100.f,events) && events==3,"new body resets trigger flags");
    Expect(track.Observe(0,0,events,true) && events==4,"first exhausted step");
    Expect(track.Observe(0,0,events,true,true) && events==8,"first hinge separation");
    Expect(track.Observe(0,0,events,true,true) && events==64 && track.limits==3,"first run of three unfinished steps");
    for(unsigned i=0;i<3;++i)
        Expect(track.Observe(0,0,events,false,true) && !events && !track.consecutive,"three follow-up samples");
    Expect(!track.Observe(0,0,events,false,true),"no repeated trigger after follow-up");
    Expect(track.Observe(0,0,events,false,true,true,true) && events==48,"helper limit and severe stretch are independent");
    auto complete=DecodePass(4,5,.016f,.016f);
    auto ended=DecodePass(5,5,.004f,.016f);
    Expect(complete.iterations==5 && !complete.exhausted && complete.fraction==1.f,"success on last pass");
    Expect(ended.iterations==5 && ended.exhausted && ended.fraction==.25f,"budget exhausted at a quarter step");
    Expect(DecodePass(0,5,.016f,.016f).iterations==1,"first pass completes");
    Expect(!DecodePass(0,5,.004f,.016f).iterations && !DecodePass(5,5,.016f,.016f).iterations &&
           !DecodePass(0,0,0,0).iterations && !DecodePass(6,5,.004f,.016f).iterations &&
           !DecodePass(0,5,0,0).iterations,"invalid or inconsistent stack data is not a sample");
    LimitSlot s;
    constexpr unsigned id=0x300023Fu;
    Expect(!s.Note(id,ended),"empty slot ends scan");
    s.Set(id);
    Expect(s.Note(0x400023Fu,ended) && !s.Take(id).iterations,"a different generation cannot trigger a sample");
    Expect(!s.Note(id,ended),"active body found");
    const auto hit=s.Take(id);
    Expect(hit.limit==5 && std::abs(hit.fraction-.25f)<.00002f && !s.Take(id).iterations,"limit read once");
    const unsigned parts[kBodies]={id,id+1,0,id+3,id+4,id+5,id+6,id+7};
    PartSlots group;
    group.Set(parts);
    Expect(group.Note(id+0x1000000u,ended) && group.Note(id+2,ended),"mismatched IDs do not match a part");
    Expect(!group.Note(id,ended) && !group.Note(id+7,DecodePass(5,5,.002f,.016f)),"record both ends of a joint");
    const auto hits=group.Take(parts);
    Expect(hits.mask==0x81 && hits.root.exhausted && hits.part==7 && std::abs(hits.least-.125f)<.00002f,
           "distinguish the earliest clipped helper from the parent");
    Expect(!group.Take(parts).mask,"no stale cutoff bit");
    group.Clear();
    Expect(!group.Note(123,ended),"inactive group ends worker scan");
    float travel=0.f;
    constexpr float wheel[]={-.000543804f,-1.34695625f+.08f*.94874078f,-7.24678326f+.08f*.31605533f};
    Expect(WheelGap(wheel,travel)<1e-6f && std::abs(travel-.08f)<1e-6f,"allowed suspension travel is not a lateral error");
    constexpr float hub[]={0.f,1.5601964f,0.f};
    Expect(HingeGap(hub,0.f,1.5601964f,0.f)==0.f && HingeGap(hub,.1f,1.5601964f,0.f)==.1f,
           "hub gap measured at the child pivot");
}

void CallSites() {
    const CallSite* sites[]={&kStepSite,&kResetSites[0],&kResetSites[1]};
    for(const CallSite* s:sites) {
        Expect(s->call==s->context+7,"the call follows the 7-byte mov rcx,[rip+x]",s->call);
        Expect(s->stock[0]==0x48 && s->stock[1]==0x8B && s->stock[2]==0x0D,"mov rcx,[rip+disp32]",s->context);
        const std::uint32_t global=s->context+7+Rd32(s->stock+3);
        Expect(global==kHolderGlobal,"rcx = [0x20B30A0], the physics holder",s->context);
        Expect(s->stock[7]==0xE8,"E8 rel32",s->call);
        Expect(CallTarget(s->call,s->stock+7)==s->target,"the stock rel32 reaches the table's target",s->call);
    }
    Expect(kStepSite.target==kStepNop && kResetSites[0].target==kReset && kResetSites[1].target==kReset,"targets");
    Expect(kResetSites[0].call!=kResetSites[1].call,"two different reset callers");
    // CallBytes 往返：近处、远处、rel32 边界。
    const std::uint64_t base=0x180000000ull;
    for(const CallSite* s:sites) {
        std::uint8_t out[5]{};
        Expect(CallBytes(base+s->call,base+s->target,out),"stock target in reach",s->call);
        Expect(std::memcmp(out,s->stock+7,5)==0,"CallBytes rewrites the stock bytes",s->call);
        const std::uint64_t thunk=base+s->call-0x7FFF0000ull;   // RedirectCall 的近处 thunk 可在 ±2 GB 内任何地方
        Expect(CallBytes(base+s->call,thunk,out) && CallTarget(s->call,out)==static_cast<std::uint32_t>(thunk-base),"backward thunk",s->call);
    }
    std::uint8_t out[5]{};
    Expect(CallBytes(0x1000,0x1005+0x7FFFFFFFull,out) && Rd32(out+1)==0x7FFFFFFFu,"rel32 max");
    Expect(!CallBytes(0x1000,0x1005+0x80000000ull,out),"rel32 max+1 refused");
    Expect(CallBytes(0x90000000ull,0x90000005ull-0x80000000ull,out) && Rd32(out+1)==0x80000000u,"rel32 min");
    Expect(!CallBytes(0x90000000ull,0x90000005ull-0x80000001ull,out),"rel32 min-1 refused");
}

void Fingerprints() {
    for(std::size_t i=0;i<kFingerprintCount;++i) {
        Expect(kFingerprints[i].size>0 && kFingerprints[i].size<=sizeof(kFingerprints[i].bytes),"fingerprint size",kFingerprints[i].rva);
        for(std::size_t j=i+1;j<kFingerprintCount;++j)Expect(kFingerprints[i].rva!=kFingerprints[j].rva,"fingerprint once",kFingerprints[i].rva);
    }
    const Fingerprint* nop=Find(kStepNop);
    Expect(nop && nop->size==3 && nop->bytes[0]==0xC2 && nop->bytes[1]==0 && nop->bytes[2]==0,"0x118F270 is ret 0",kStepNop);
    if(const Fingerprint* p=Find(kPoolProcess)) {
        // mov [rcx+0x140],rdx; mov [rdx+0x380],eax; lea rax,[rip+0x45C]; mov [rcx+0x128],rax; mov byte [rcx+0x155],1
        const int q=Seek(*p,{0x48,0x89,0x91,0x40,0x01,0x00,0x00});
        Expect(q>=0 && kPoolQueue==0x140,"processTaskQueue writes [pool+0x140]=queue",kPoolProcess);
        Expect(Seek(*p,{0x89,0x82,0x80,0x03,0x00,0x00})>=0 && kQueueThreads==0x380,"[queue+0x380]=threads: the full queue pointer",kPoolProcess);
        const int lea=Seek(*p,{0x48,0x8D,0x05});
        Expect(lea>=0 && kPoolProcess+lea+7+Rd32(p->bytes+lea+3)==kWorkerJob,"[pool+0x128]=0x13102A0",kPoolProcess);
        Expect(Seek(*p,{0xC6,0x81,0x55,0x01,0x00,0x00,0x01})>=0 && kPoolProcessing==0x155,"[pool+0x155]=1",kPoolProcess);
        Expect(Seek(*p,{0x8B,0x41,0x20})>=0 && kPoolThreads==0x20,"threads read from [pool+0x20]",kPoolProcess);
    } else Expect(false,"processTaskQueue fingerprint");
    if(const Fingerprint* w=Find(kPoolWait)) {
        Expect(Seek(*w,{0x80,0xB9,0x55,0x01,0x00,0x00,0x00})==6,"waitForCompletion tests [pool+0x155] first",kPoolWait);
        Expect(Seek(*w,{0x48,0x8D,0x8B,0x48,0x01,0x00,0x00})>=0,"waits on the pool's +0x148 semaphore",kPoolWait);
        Expect(Seek(*w,{0x66,0xC7,0x83,0x54,0x01,0x00,0x00,0x00,0x00})>=0,"clears word +0x154 (+0x155 with it)",kPoolWait);
        Expect(Seek(*w,{0x48,0x8B,0x83,0x40,0x01,0x00,0x00})>=0,"then reads +0x140 to clear it",kPoolWait);
    } else Expect(false,"waitForCompletion fingerprint");
    if(const Fingerprint* c=Find(kQueueClose))
        Expect(Seek(*c,{0x80,0xBF,0x48,0x03,0x00,0x00,0x00})>=0 && kQueueClosed==kQueueSub+0x348,"close tests sub+0x348",kQueueClose);
    else Expect(false,"close fingerprint");
    if(const Fingerprint* r=Find(0x118F110)) {
        const int pool=Seek(*r,{0x48,0x8B,0x4F,0x08});
        const int queue=Seek(*r,{0x48,0x8B,0x4F,0x20});
        Expect(pool>=0 && queue>pool && kHolderPool==8 && kHolderQueue==0x20,"reset frees [holder+8] then [holder+0x20]",0x118F110);
        int calls=0;
        for(int i=0;i+5<=r->size;++i)
            if(r->bytes[i]==0xE8 && 0x118F110+i+5+Rd32(r->bytes+i+1)==0x978FB0){++calls;i+=4;}
        Expect(calls==2,"two hkReferencedObject releases (0x978FB0), no close in between",0x118F110);
    } else Expect(false,"reset fingerprint");
    if(const Fingerprint* d=Find(0x118ECAD))
        Expect(Seek(*d,{0x48,0x83,0xC1,0x18})>=0 && Seek(*d,{0xFF,0x50,0x68})>=0 && kQueueCloseSlot*8==0x68,"destructor closes sub vt+0x68",0x118ECAD);
    else Expect(false,"destructor fingerprint");
    Expect(kPoolProcessSlot*8==0x20 && kPoolWaitSlot*8==0x40 && kPoolSetThreadsSlot*8==0x50,"slot offsets");
    Expect(kWorldTaskCount==3 && kWorldTaskProcessSlot*8==0x30,"three world tasks, process at vt+0x30");
    for(std::size_t i=0;i<kWorldTaskCount;++i)
        for(std::size_t j=i+1;j<kWorldTaskCount;++j)
            Expect(kWorldTasks[i].vtable!=kWorldTasks[j].vtable && kWorldTasks[i].process!=kWorldTasks[j].process,"world tasks distinct",kWorldTasks[i].vtable);
}

void Decisions() {
    StepView v;
    Expect(DecideStep(v)==StepAction::none,"no holder");
    v.holder=true;
    Expect(DecideStep(v)==StepAction::none,"no pool / queue");
    v.pool=true;v.queue=true;
    Expect(DecideStep(v)==StepAction::badVtable,"objects not recognized");
    v.vtables=true;v.queueAddr=0x5000;v.threads=15;
    Expect(DecideStep(v)==StepAction::attach,"fresh pool: attach");
    v.attached=0x5000;v.processing=true;
    Expect(DecideStep(v)==StepAction::none,"attached: nothing");
    v.attached=0x6000;
    Expect(DecideStep(v)==StepAction::foreign,"another queue: not touched");
    v.attached=0x5000;v.processing=false;
    Expect(DecideStep(v)==StepAction::stale,"queue set, processing clear: not a state the plugin makes, not touched");
    v.attached=0x6000;
    Expect(DecideStep(v)==StepAction::foreign,"another queue, processing clear: not touched");
    v.attached=0;v.threads=0;
    Expect(DecideStep(v)==StepAction::noWorkers,"no workers");
    v.threads=15;v.closed=true;
    Expect(DecideStep(v)==StepAction::closedQueue,"closed queue");
    v.closed=false;v.vtables=false;
    Expect(DecideStep(v)==StepAction::badVtable,"vtable checked before anything else");
    Expect(ResetNeedsDetach(true,0x5000),"attached: close + wait before the reset");
    Expect(!ResetNeedsDetach(true,0),"not attached (stock, or already waited): the reset as stock");
    Expect(!ResetNeedsDetach(false,0x5000),"unrecognized objects: not touched");
}
}  // namespace

int main() {
    CallSites();
    PrimerApproach();
    PrimerHistoryStorage();
    PrimerMotionSchedule();
    PostCollideSamples();
    FullCastContacts();
    PrimerJointFilter();
    Fingerprints();
    Decisions();
    std::printf("havok_mt: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
