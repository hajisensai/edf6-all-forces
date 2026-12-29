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
bool releaseReady=false; // published with sharing after all hooks are in place
struct Ticket {
    std::uintptr_t target=0;
    unsigned generation=0;
    std::uint64_t batch=0;
    bool check=false,lastSize=false,lastJob=false,modelRab=false;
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
unsigned Stored(const Node& node,bool* modelRab=nullptr) noexcept {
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
    if(Ends(Text(text,size),L".RAB")) {
        if(!pool::ModelRab(*reinterpret_cast<const scratch::Archive*>(archive),index))return 0;
        if(modelRab)*modelRab=true;
    }
    const auto* header=At<Bytes>(archive,0x58);
    const auto* entry=header+At<int>(header,0x18)+index*0x20;
    return At<unsigned>(entry,0x0c)&1u ? At<unsigned>(entry,4) : 0;
}
void PlanShare(const Queue& q,bool fresh,bool ok) noexcept {
    scheduled={};
    receipt={};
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
        bool modelRab=false;
        const unsigned size=Stored(*node,&modelRab);
        const auto at=reinterpret_cast<std::uintptr_t>(node->request);
        scheduled={at+0x60,gate.generation,cohort,hints->Check(size),!hints->Take(size),!gate.remaining,modelRab};
        if(releaseReady && node->control && At<void*>(node->control,8)==node->request &&
           At<Bytes>(node->request,0)==image+kDDS)
            receipt.Begin(node->request,image+kDDS,gate.generation);
    } __except(EXCEPTION_EXECUTE_HANDLER) {receipt={};scheduled={};viable=false;}
}

struct UploadScope {
    pool::Batch* batch;
    Bytes source;
    std::size_t bytes;
    bool last,modelRab;
    decoded::Upload* completed;
};
thread_local UploadScope* upload=nullptr;

// 0x111FEE3 only. Low resolution textures, render targets, other formats,
// nested unrelated calls and nonstandard options always use the factory.
HRESULT __fastcall Upload(ID3D11Device* owner,Bytes src,std::size_t bytes,ID3D11Resource** texture,
                          ID3D11ShaderResourceView** view,std::size_t maximum,unsigned* alpha) {
    const auto original=reinterpret_cast<UploadFn>(image+kUpload);
    auto* const scope=upload;
    if(scope && scope->completed && src==scope->source)++scope->completed->calls;
    if(!scope || src!=scope->source || bytes!=scope->bytes || !texture || !view || maximum || alpha)
        return original(owner,src,bytes,texture,view,maximum,alpha);
    const auto complete=[&](HRESULT hr) {
        if(auto* result=scope->completed) {
            if(hr==S_OK){result->device=owner;result->texture=*texture;result->view=*view;}
        }
        return hr;
    };
    if(!scope->batch)return complete(original(owner,src,bytes,texture,view,maximum,alpha));
    auto& batch=*scope->batch;
    pool::Key key;
    const auto start=Now();
    const bool hashed=key.Set(hashDds,owner,src,bytes);
    batch.stats.hashTicks+=Now()-start;
    if(!hashed)return complete(original(owner,src,bytes,texture,view,maximum,alpha));
    ++batch.stats.checked;
    if(scope->modelRab)++batch.stats.rabChecked;
    if(batch.Get(key,scope->last,texture,view)) {
        if(scope->modelRab){++batch.stats.rabReused;batch.stats.rabBytes+=bytes;}
        return complete(S_OK);
    }
    const auto result=original(owner,src,bytes,texture,view,maximum,alpha);
    if(result==S_OK && !scope->last)batch.Save(key,*texture,*view);
    return complete(result);
}
bool BuildScoped(void* self,void* renderer,const void* name,UploadScope& scope) {
    auto* const previous=upload;
    upload=&scope;
    bool ok=false;
    __try {ok=reinterpret_cast<BuildFn>(image+kHdBuild)(self,renderer,name,scope.source,scope.bytes);}
    __finally {upload=previous;}
    return ok;
}
void RetireDecoded(const decoded::Receipt& raw,void* self,void* renderer,const decoded::Upload& completed) noexcept {
    scratch::Vector owned{};
    __try {
        if(!renderer || !raw.Detach(self,renderer,At<void*>(renderer,0x80),completed,
                                    epoch.load(std::memory_order_acquire),owned))return;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return;}
    // The request's destructor sees an empty vector. Only the original
    // game allocator releases its storage, outside all queue and batch locks.
    scratchio::Drop(owned);
    if(!probe.load(std::memory_order_relaxed))return;
    AcquireSRWLockExclusive(&traceLock);
    if(raw.generation==epoch.load(std::memory_order_acquire) && trace.started) {
        ++trace.released;trace.releaseBytes+=raw.bytes;
        if(!trace.cleared){++trace.early;trace.earlyBytes+=raw.bytes;}
    }
    ReleaseSRWLockExclusive(&traceLock);
}
bool __fastcall BuildHd(void* self,void* renderer,const void* name,Bytes data,std::size_t bytes) {
    const Ticket job=std::exchange(scheduled,{});
    const auto raw=std::exchange(receipt,{});
    const bool observe=!upload && !current && raw.Matches(self,data,bytes,epoch.load(std::memory_order_acquire));
    if(!sharing.load(std::memory_order_acquire) || job.target!=reinterpret_cast<std::uintptr_t>(self) ||
       (!job.check && !job.lastJob && !observe))
        return reinterpret_cast<BuildFn>(image+kHdBuild)(self,renderer,name,data,bytes);
    const auto batch=job.check || job.lastJob ? BankFor(job) : nullptr;
    decoded::Upload completed{};
    UploadScope scope{job.check ? batch.get() : nullptr,data,bytes,job.lastSize,job.modelRab,observe ? &completed : nullptr};
    const bool ok=BuildScoped(self,renderer,name,scope);
    if(ok && observe)RetireDecoded(raw,self,renderer,completed);
    if(job.lastJob) {
        DetachBatch(job.batch);
        if(batch && Cfg().debug) {
            const auto& s=batch->stats;
            Log("HDSTREAM share checked=%u cached=%u reused=%u rejected=%u payload_bytes=%llu peak_ref_bytes=%u hash_ms=%.3f "
                "rab_checked=%u rab_reused=%u rab_bytes=%llu",s.checked,s.inserted,s.reused,s.rejected,
                static_cast<unsigned long long>(s.bytes),s.peak,static_cast<double>(s.hashTicks)*msPerTick,
                s.rabChecked,s.rabReused,static_cast<unsigned long long>(s.rabBytes));
        }
    }
    return ok;
}

bool InstallShareHooks() noexcept {
    __try {
        if(!ShareSupported([](unsigned at,const unsigned char* b,std::size_t n){return Matches(at,b,n);}))return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    __try {
        releaseReady=scratchio::enabled.load(std::memory_order_acquire) &&
                     At<Bytes>(image+kDDS,0)==image+kDdsDestroy &&
                     ReleaseSupported([](unsigned at,unsigned count,unsigned expected) {
                         return layout::Fingerprint(image+at,count)==expected;
                     });
    } __except(EXCEPTION_EXECUTE_HANDLER) {releaseReady=false;}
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
