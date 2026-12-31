// Test the actual step-end dispatcher against a stand-in original. No
// game process, installed files or patched instructions are involved.
#include "snapshot_feed.h"
#include "snapshot_capture.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include <cstdio>
#include <cstring>

namespace {
using namespace crew;
namespace feed=crew::snapshot::feed;
int checks=0,failures=0;
void Expect(bool ok,const char* what) {
    ++checks;
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}

unsigned char systemA[0xD00]{},systemB[0xD00]{};
unsigned char* systemNow=systemA;
std::uint32_t tick=0;
int redirects=0,checksOfCode=0,offLogs=0,failLogs=0;
int captures=0,starts=0,stops=0,clears=0;
bool allowsCapture=true;
using Fn=void(__fastcall*)(void*,void*);
Fn hook=nullptr;
int order=0;
void __fastcall Original(void* sys,void* step) {
    Expect(sys==systemNow && step==&tick,"original arguments forwarded");
    order=1;
    edf::Put(systemNow,0xCE0,tick);
}
void AfterA(void* sys,void* step,std::int64_t) noexcept {
    Expect(sys==systemNow && step==&tick && order==1,"original before listeners");
    order=12;
}
void AfterB(void*,void*,std::int64_t) noexcept {order=order*10+3;}
void AfterC(void*,void*,std::int64_t) noexcept {order=order*10+4;}
void AfterD(void*,void*,std::int64_t) noexcept {order=order*10+5;}
void Extra(void*,void*,std::int64_t) noexcept {}
void Step(std::uint32_t n) {
    tick=n;order=0;hook(systemNow,&tick);
    Expect(order==12345,"exactly four listeners in registration order");
}
}

namespace edf {
bool Matches(const unsigned char* base,std::size_t rva,const unsigned char* bytes,std::size_t n) noexcept {
    ++checksOfCode;
    return base==crew::image && rva==0x11996B3-8 && n==13 && bytes[8]==0xE8;
}
bool RedirectCall(unsigned char* site,void* expected,void* target,bool& changed,Claim,const char*) noexcept {
    ++redirects;
    if(site!=crew::image+0x11996B3 || expected!=reinterpret_cast<void*>(&Original) || hook)return false;
    hook=reinterpret_cast<Fn>(target);changed=true;
    return true;
}
}
namespace crew {
unsigned char* image=nullptr;
void Log(const char* text,...) noexcept {
    if(!std::strcmp(text,"PICTURE poses off: SnapshotProbe"))++offLogs;
    if(std::strstr(text,"PICTURE feed failed"))++failLogs;
}
namespace snapshot {
bool Listen(bool on) noexcept {
    if(on)++starts;else ++stops;
    return true;
}
bool Capture(std::int64_t time,Captured&) noexcept {
    Expect(order==1 && At<std::uint32_t>(systemNow,0xCE0)==tick,"capture reads the completed step");
    ++captures;
    if(!allowsCapture || !Main().Begin())return false;
    SnapshotHeader h;h.tick=tick;h.qpc=time;
    return Main().Publish(h);
}
void Forget() noexcept {Main().Clear();++clears;}
}
}

int main() {
    image=reinterpret_cast<unsigned char*>(reinterpret_cast<std::uintptr_t>(&Original)-0x1193D50);
    const auto all=picture::Modes::From(511u);
    const auto request=picture::Modes::From(1u|2u|4u|8u|16u|32u|64u|128u|256u);
    Expect(!feed::Select(false,false) && !starts && !redirects && !checksOfCode,"off stays out");
    Expect(feed::Resolve(request,all,true).Bits()==(1u|32u|64u),"probe blocks poses and only their dependents");
    Expect(!feed::Resolve(request,all,true).poses && offLogs==1,"one log per transition");
    Expect(feed::Resolve(request,all,false).Bits()==511u,"normal modes restored");
    Expect(!feed::Resolve(request,all,true).poses && offLogs==2,"second transition reported");
    Expect(!feed::Add(&AfterA) && feed::Install() && feed::Install() && hook &&
           redirects==1 && checksOfCode==1,"one hook owner");
    if(!hook)return 1;
    Expect(!feed::Add(nullptr) && feed::Add(&AfterA) && !feed::Add(&AfterA) &&
           feed::Add(&AfterB) && feed::Add(&AfterC) && feed::Add(&AfterD) && !feed::Add(&Extra),"bounded subscriptions");
    Expect(!feed::Select(true,true),"probe wins");
    Step(1);
    Expect(!captures && !starts && !feed::View(),"probe receives a callback but no second capture");
    Expect(feed::Select(true,false) && feed::Select(true,false) && starts==1,"one recording subscription");
    Step(2);Step(2);
    std::uint64_t actual=0;
    Expect(captures==1 && feed::Captured(actual) && actual==2,"one capture per simulation step");
    Step(3);Step(4);
    Expect(captures==3 && feed::Open(systemNow,4,.25f),"catch-up samples every step");
    Expect(feed::View().prev && feed::View().prev->Header().tick==3 &&
           feed::View().cur->Header().tick==4 && feed::View().alpha==.25f,"latest pair in shared window");
    feed::Close();
    Expect(!feed::View() && feed::Open(systemNow,4,.5f) && captures==3,"repeated display does not recapture");
    Expect(!feed::Open(systemB,4,.45f) && !feed::Open(systemA,3,.45f),"different owner or old step rejected");
    allowsCapture=false;Step(5);Step(5);
    Expect(!feed::Captured(actual) && captures==4 && failLogs==1 && !feed::Open(systemNow,5,.5f),
           "failure never uses an earlier publication");
    allowsCapture=true;Step(6);
    Expect(feed::Open(systemNow,6,.15f),"later successful capture");
    feed::Close();
    systemNow=systemB;Step(6);
    Expect(feed::Open(systemNow,6,.35f) && !feed::View().prev && clears==1,"fresh system cannot inherit the pair");
    Expect(!feed::Select(true,true) && stops==1 && !feed::View() && clears==2,"revocation releases the lease");
    feed::Reset();Step(7);
    Expect(!feed::Captured(actual) && captures==6 && stops==1,"reset does not touch another reader");
    std::printf("snapshot feed: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
