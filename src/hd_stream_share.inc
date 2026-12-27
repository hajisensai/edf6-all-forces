// Included by hd_stream.cpp. The game still allocates, queues, reads,
// decompresses and replaces every native texture at its original sites.
// Only the terminal DDS creation for a shader-only HD material may reuse
// an earlier pair of COM resources. No native holders or model keys alias.
using UploadFn=HRESULT(__fastcall*)(ID3D11Device*,Bytes,std::size_t,ID3D11Resource**,
                                   ID3D11ShaderResourceView**,std::size_t,unsigned*);
using BuildFn=bool(__fastcall*)(void*,void*,const void*,Bytes,std::size_t);
std::atomic<bool> sharing{false};
pool::HashFn hashDds=nullptr;
pool::Hints* hints=nullptr;
std::uint64_t cohort=0;
bool viable=false; // current queue snapshot on the single native worker
struct Ticket {
    std::uintptr_t target=0;
    unsigned generation=0;
    std::uint64_t batch=0;
    bool check=false,lastSize=false,lastJob=false;
};
thread_local Ticket scheduled{};
static_assert(kMax<65536);

// A reader keeps a local reference for the duration of one native call.
// Cancellation or scene exit detaches its batch without waiting on the
// driver. Never release graphics resources while holding the queue lock.
SRWLOCK batchLock=SRWLOCK_INIT;
// The slot has process lifetime like the worker scratch. A forced DLL
// unload under the loader lock must not call the graphics driver. Normal
// batch end, scene release and reload all detach the contents explicitly.
struct BankSlot {
    std::shared_ptr<pool::Batch> batch;
    std::uint64_t id=0;
};
BankSlot* resident=nullptr;
void DetachBatch(std::uint64_t id=0) noexcept {
    if(!sharing.load(std::memory_order_acquire))return;
    std::shared_ptr<pool::Batch> retired;
    AcquireSRWLockExclusive(&batchLock);
    if(!id || id==resident->id){retired.swap(resident->batch);resident->id=0;}
    ReleaseSRWLockExclusive(&batchLock);
}
std::shared_ptr<pool::Batch> BankFor(const Ticket& job) noexcept {
    std::shared_ptr<pool::Batch> retired,out;
    AcquireSRWLockExclusive(&batchLock);
    if(epoch.load(std::memory_order_acquire)==job.generation) {
        if(resident->id!=job.batch) {
            retired.swap(resident->batch);
            resident->id=job.batch;
        }
        if(!resident->batch && job.check && !job.lastSize) {
            try {resident->batch=std::make_shared<pool::Batch>();}
            catch(...) {} // the factory still has its original path
        }
        out=resident->batch;
    }
    ReleaseSRWLockExclusive(&batchLock);
    return out;
}

// Called only inside PlanShare's SEH guard, before the worker pops the
// request. Compressed length is a cheap prefilter, not an identity.
unsigned Stored(const Node& node) noexcept {
    const auto* p=static_cast<Bytes>(node.request);
    if(!p || !node.control || At<Bytes>(p,0)!=image+kDDS || At<Bytes>(node.control,8)!=p)return 0;
    const auto* archive=At<Bytes>(p,0x10);
    if(!archive)return 0;
    const unsigned index=At<unsigned>(p,0x38);
    const auto member=Member(archive,index);
    if(member.empty())return 0;
    const auto* path=archive+0x60;
    const auto size=At<std::size_t>(path,0x10),cap=At<std::size_t>(path,0x18);
    if(!size || size>512 || size>cap)return 0;
    const auto* text=cap<8 ? reinterpret_cast<const wchar_t*>(path) : At<const wchar_t*>(path,0);
    if(!text || !pool::Archive(Text(text,size),member))return 0;
    const auto* header=At<Bytes>(archive,0x58);
    const auto* entry=header+At<int>(header,0x18)+index*0x20;
    return At<unsigned>(entry,0x0c)&1u ? At<unsigned>(entry,4) : 0;
}
void PlanShare(const Queue& q,bool fresh,bool ok) noexcept {
    scheduled={};
    __try {
        if(fresh) {
            ++cohort;viable=false;
            if(!ok || !hints || q.count<2)return;
            hints->left.fill(0);hints->repeated.fill(false);
            for(std::size_t i=0;i<q.count;++i)hints->Add(Stored(*work->sorted[i]));
            viable=true;
        }
        if(!viable)return;
        const auto* node=fresh ? work->sorted[0] : q.head->next;
        if(!node || node==q.head || !node->request)return;
        const unsigned size=Stored(*node);
        const auto at=reinterpret_cast<std::uintptr_t>(node->request);
        scheduled={at+0x60,gate.generation,cohort,hints->Check(size),!hints->Take(size),!gate.remaining};
    } __except(EXCEPTION_EXECUTE_HANDLER) {scheduled={};viable=false;}
}

struct UploadScope {
    pool::Batch* batch;
    Bytes source;
    std::size_t bytes;
    bool last;
};
thread_local UploadScope* upload=nullptr;

// 0x111FEE3 only. Low resolution textures, render targets, other formats,
// nested unrelated calls and nonstandard options always use the factory.
HRESULT __fastcall Upload(ID3D11Device* owner,Bytes src,std::size_t bytes,ID3D11Resource** texture,
                          ID3D11ShaderResourceView** view,std::size_t maximum,unsigned* alpha) {
    const auto original=reinterpret_cast<UploadFn>(image+kUpload);
    auto* const scope=upload;
    if(!scope || !scope->batch || src!=scope->source || bytes!=scope->bytes || !texture || !view || maximum || alpha)
        return original(owner,src,bytes,texture,view,maximum,alpha);
    auto& batch=*scope->batch;
    pool::Key key;
    const auto start=Now();
    const bool hashed=key.Set(hashDds,owner,src,bytes);
    batch.stats.hashTicks+=Now()-start;
    if(!hashed)return original(owner,src,bytes,texture,view,maximum,alpha);
    ++batch.stats.checked;
    if(batch.Get(key,scope->last,texture,view))return S_OK;
    const auto result=original(owner,src,bytes,texture,view,maximum,alpha);
    if(result==S_OK && !scope->last)batch.Save(key,*texture,*view);
    return result;
}
bool BuildScoped(void* self,void* renderer,const void* name,UploadScope& scope) {
    auto* const previous=upload;
    upload=&scope;
    bool ok=false;
    __try {ok=reinterpret_cast<BuildFn>(image+kHdBuild)(self,renderer,name,scope.source,scope.bytes);}
    __finally {upload=previous;}
    return ok;
}
bool __fastcall BuildHd(void* self,void* renderer,const void* name,Bytes data,std::size_t bytes) {
    const Ticket job=scheduled;
    scheduled={};
    if(!sharing.load(std::memory_order_acquire) || job.target!=reinterpret_cast<std::uintptr_t>(self) ||
       (!job.check && !job.lastJob))
        return reinterpret_cast<BuildFn>(image+kHdBuild)(self,renderer,name,data,bytes);
    const auto batch=BankFor(job);
    UploadScope scope{job.check ? batch.get() : nullptr,data,bytes,job.lastSize};
    const bool ok=BuildScoped(self,renderer,name,scope);
    if(job.lastJob) {
        DetachBatch(job.batch);
        if(batch && Cfg().debug) {
            const auto& s=batch->stats;
            Log("HDSTREAM share checked=%u cached=%u reused=%u rejected=%u payload_bytes=%llu peak_ref_bytes=%u hash_ms=%.3f",
                s.checked,s.inserted,s.reused,s.rejected,static_cast<unsigned long long>(s.bytes),s.peak,
                static_cast<double>(s.hashTicks)*msPerTick);
        }
    }
    return ok;
}

bool InstallShareHooks() noexcept {
    __try {
        if(!ShareSupported([](unsigned at,const unsigned char* b,std::size_t n){return Matches(at,b,n);}))return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    hashDds=pool::LoadHash();
    if(!hashDds)return false;
    hints=new(std::nothrow) pool::Hints;
    if(!hints)return false;
    resident=new(std::nothrow) BankSlot;
    if(!resident){delete hints;hints=nullptr;return false;}
    bool changed=false;
    // No scope exists until both calls are installed and sharing goes live.
    if(RedirectCall(image+kUploadSite,image+kUpload,reinterpret_cast<void*>(&Upload),changed) && changed) {
        changed=false;
        if(RedirectCall(image+kHdBuildSite,image+kHdBuild,reinterpret_cast<void*>(&BuildHd),changed) && changed)return true;
    }
    delete resident;resident=nullptr;
    delete hints;hints=nullptr;
    return false;
}
