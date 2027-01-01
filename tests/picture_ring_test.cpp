// A producer and a consumer with the stock "reset to zero" wrap rule.
// No game code is loaded or executed by the queue tests.
#include "picture_umbra_logic.h"
#include <cstdio>
#include <random>
#include <vector>

namespace {
using namespace crew::picture;
using ring::Cell;
using ring::Table;
using umbra::Boundary;
using umbra::Route;
using umbra::Token;
using umbra::Window;
int failures=0;
#define CHECK(x) do { if(!(x)){std::printf("FAIL line %d: %s\n",__LINE__,#x);++failures;return;} } while(false)

Cell Data(std::uint32_t row) noexcept {
    Cell c{};
    for(auto& v:c.bytes){row=1664525u*row+1013904223u;v=static_cast<unsigned char>(row>>24);}
    return c;
}

struct Ring {
    std::vector<Cell> memory;
    std::vector<unsigned> events;
    unsigned at=0,skip=0,copied=0,limit=61,wraps=0;
    bool corrupt=false,log=false,failReserve=false;
    Window* reenter=nullptr;
    Token token{};
    const void* target=nullptr;
    bool ownerReturned=false;
    Ring():memory(61+Table::kBlock) {}
    void* Reserve(std::uint32_t n) noexcept {
        skip=0;copied=n;
        if(failReserve || at>=limit || n>Table::kBlock)return nullptr;
        return memory.data()+at;
    }
    void Commit(std::uint32_t n) noexcept {
        if(log)events.push_back(n);
        if(n>copied-skip){corrupt=true;return;}
        skip+=n;
        at+=n+(corrupt?1u:0u);
        if(at>=limit){at=0;++wraps;}
    }
    ring::Cursor Position() const noexcept {return {at,limit};}
    void Submit() noexcept {events.push_back(100);}
    bool Apply(std::uint32_t id) noexcept {events.push_back(200+id);return true;}
    void Apply(const umbra::Change&) const noexcept {}
    bool Live(umbra::Handle) const noexcept {return false;}
    bool Fence() noexcept {
        events.push_back(300);
        if(reenter) {
            const Table::Packet header{1,{1}};
            ownerReturned=reenter->Start(token,target,0x111D850,header)==Route::Original &&
                !reenter->Begin(target,token.epoch,true) && !reenter->Flush(token,Boundary::Fence,*this);
        }
        return true;
    }
};
// Compare against cells freshly emitted by the ordinary producer on each
// individual commit, not a digest that could mask one missed publication.
struct Compare:Ring {
    std::vector<Cell> expected;
    std::uint32_t offset=0;
    Cell* first=nullptr;
    bool equal=true;
    void* Reserve(std::uint32_t n) noexcept {
        first=static_cast<Cell*>(Ring::Reserve(n));return first;
    }
    void Commit(std::uint32_t n) noexcept {
        if(offset+n>expected.size() || !first ||
           std::memcmp(first+skip,expected.data()+offset,n*sizeof(Cell))!=0)equal=false;
        offset+=n;Ring::Commit(n);
    }
};
void RandomReplay() {
    Table table;
    Compare sink;
    std::mt19937 generator(17055427);
    std::uint64_t total=0;
    constexpr std::uint32_t groups=1000000;
    for(std::uint32_t i=1;i<=groups;++i) {
        const auto n=std::uint32_t(generator()%8+1);
        const bool partial=i%17==0;
        const auto length=n+std::uint32_t(partial);
        CHECK(table.Start({1,{length}})==Table::Result::Ready);
        auto* row=table.Reserve(length);
        CHECK(row && reinterpret_cast<std::uintptr_t>(row)%16==0);
        for(std::uint32_t j=0;j<n;++j) {
            const auto input=Data(std::uint32_t(generator()));
            row[j]=input;sink.expected.push_back(input);
        }
        if(partial)row[n]=Data(0); // uncommitted suffix must not leak
        if(n>1 && i%3==0){CHECK(table.Commit(1));CHECK(table.Commit(n-1));}
        else CHECK(table.Commit(n));
        total+=n;
        CHECK(table.Finish());
        if(i%23==0)CHECK(table.Submit());
        if(i%1024==0 || i==groups) {
            CHECK(table.Drain(sink));
            CHECK(sink.equal && sink.offset==sink.expected.size());
            sink.expected.clear();sink.offset=0;
            table.EndStep();
        }
    }
    CHECK(table.Counts().wrong==0 && table.Counts().groups==groups);
    CHECK(table.Counts().units==total && sink.wraps>0);
    CHECK(sink.events.size()==groups/23);
    std::printf("ordered groups=%u units=%llu publishes=%zu wraps=%u\n",groups,
                static_cast<unsigned long long>(total),sink.events.size(),sink.wraps);
}
void GroupLifetime() {
    Table t;
    Ring sink;
    CHECK(t.Start({1,{2}})==Table::Result::Ready);
    auto* first=t.Reserve(2);CHECK(first);
    first[0]=Data(1);first[1]=Data(2);
    CHECK(t.Commit(1) && t.Marker(9) && t.Commit(1) && t.Finish());
    CHECK(t.Start({1,{3}})==Table::Result::Ready);
    auto* second=t.Reserve(3);CHECK(second);
    second[0]=Data(3);second[1]=Data(4);
    CHECK(t.Commit(2) && t.Finish() && t.Submit());
    CHECK(t.Start({1,{1}})==Table::Result::Ready && t.Reserve(1) && t.Finish());
    sink.log=true;
    CHECK(t.Drain(sink));
    CHECK(t.Counts().units==4 && t.Counts().wrong==0 && t.Counts().groups==2);
    CHECK(sink.events==std::vector<unsigned>({1,209,1,2,100}));
    for(std::uint32_t i=0;i<4;++i) {
        const auto x=Data(i+1);
        CHECK(std::memcmp(&sink.memory[i],&x,sizeof(x))==0);
    }
    CHECK(t.Start({1,{2}})==Table::Result::Ready && t.Reserve(2));
    CHECK(!t.Commit(3) && t.Broken() && !t.Drain(sink));
    CHECK(sink.events.size()==5);
}
void CellsAndKeep() {
    Table t;
    Ring out;
    CHECK(t.Start({1,{Table::kBlock-1}})==Table::Result::Ready);
    auto* first=t.Reserve(Table::kBlock-1);
    CHECK(first);
    first[0]=Data(1);CHECK(t.Commit(1) && t.Finish());
    CHECK(t.Start({1,{2}})==Table::Result::Ready);
    auto* second=t.Reserve(2);CHECK(second && t.Blocks()==2);
    second[0]=Data(2);second[1]=Data(3);
    CHECK(t.Commit(2) && t.Finish());
    for(std::uint32_t i=0;i<5000;++i) {
        CHECK(t.Start({1,{1}})==Table::Result::Ready);
        auto* p=t.Reserve(1);CHECK(p);*p=Data(i+20);CHECK(t.Commit(1) && t.Finish());
    }
    auto* stable=first;
    *stable=Data(777);CHECK(t.Blocks()==3);
    auto saved=Data(123),copy=saved;
    auto* bytes=t.Keep(&saved,sizeof(saved));CHECK(bytes);
    saved=Data(987);
    CHECK(!t.RetireAfterFence());
    Compare check;
    check.expected={Data(777),Data(2),Data(3)};
    for(std::uint32_t i=0;i<5000;++i)check.expected.push_back(Data(i+20));
    CHECK(t.Drain(check) && check.equal && check.offset==5003);
    CHECK(std::memcmp(bytes,&copy,sizeof(copy))==0);
    CHECK(t.Drain(out) && std::memcmp(bytes,&copy,sizeof(copy))==0);
    CHECK(t.KeptBytes()==sizeof(copy) && t.RetireAfterFence() && !t.KeptBytes());
    t.EndStep();
    for(unsigned i=0;i<599;++i)t.EndStep();
    CHECK(t.Blocks()==3);
    t.EndStep();CHECK(t.Blocks()==1);
}
void AdmissionAndErrors() {
    for(bool split:{false,true})for(bool gpu:{false,true}) {
        auto parts=ring::PartsFor(split,gpu);
        CHECK(parts.render==gpu && parts.game==(gpu && !split));
    }
    Window poison;
    int testRing=0;
    auto stamp=poison.Begin(&testRing,1,true);
    CHECK(poison.Start(stamp,&testRing,0x111D850,{1,{1}})==Route::Buffered);
    CHECK(poison.Reserve(stamp,1) && !poison.Commit(stamp,2) && poison.Stats().refused);
    Table noSpace(0);
    CHECK(noSpace.Start({1,{1}})==Table::Result::Original && noSpace.Empty());
    Table t;
    CHECK(t.Start({2,{Table::kBlock,1}})==Table::Result::Original && t.Empty());
    CHECK(t.Start({2,{1,1}})==Table::Result::Ready);
    CHECK(t.Reserve(1) && t.Commit(1));
    CHECK(!t.Finish() && t.Broken()); // missing body
    Table nested;
    CHECK(nested.Start({1,{1}})==Table::Result::Ready && nested.Reserve(1));
    CHECK(nested.Start({1,{1}})==Table::Result::Invalid && nested.Broken());
    Table bad;
    CHECK(bad.Start({1,{0}})==Table::Result::Invalid && bad.Broken());
    for(bool lost:{false,true}) {
        Table failed;Ring out;
        out.corrupt=!lost;out.failReserve=lost;
        CHECK(failed.Start({1,{1}})==Table::Result::Ready);
        auto* p=failed.Reserve(1);CHECK(p);*p=Data(19);
        CHECK(failed.Commit(1) && failed.Finish());
        CHECK(!failed.Drain(out) && failed.Broken() && !failed.Drain(out));
        CHECK(failed.Counts().units==(lost?0u:1u));
        CHECK(failed.Counts().wrong==(lost?0u:1u));
    }
}
void Routing() {
    Window q;
    int target=0,other=0;
    Ring out;out.log=true;
    const Table::Packet head{1,{1}},pair{2,{1,1}};
    CHECK(q.Start({},&target,0x111D850,head)==Route::Original);
    CHECK(!q.Begin(&target,1,false));
    auto token=q.Begin(&target,1,true);CHECK(token);
    CHECK(q.Start(token,&other,0x111D850,head)==Route::Original);
    Route result=Route::Original;
    std::thread foreign([&]{result=q.Start(token,&target,0x111D850,head);});
    foreign.join();
    CHECK(result==Route::Refused && out.events.empty());
    CHECK(q.Start(token,&target,0x111F910,pair,true)==Route::Buffered);
    for(unsigned i=0;i<2;++i) {
        auto* data=q.Reserve(token,1);CHECK(data);*data=Data(i+2);
        CHECK(q.Commit(token,1));
        if(!i)CHECK(!q.Flush(token,Boundary::Fence,out));
    }
    CHECK(q.FinishPacket(token) && q.Publish(token)==Route::Buffered);
    out.target=&target;out.token=token;out.reenter=&q;
    CHECK(q.Flush(token,Boundary::Fence,out) && out.ownerReturned);
    out.reenter=nullptr;
    CHECK(q.Start(token,&target,0x111D850,head)==Route::Buffered);
    auto* one=q.Reserve(token,1);CHECK(one);*one=Data(12);
    CHECK(q.Commit(token,1) && q.FinishPacket(token));
    CHECK(q.Flush(token,Boundary::End,out));
    CHECK(out.events==std::vector<unsigned>({1,1,100,300,1}));
    CHECK(q.Stats().ordered.groups==3 && q.Stats().fenced==1 && !q.Stats().refused);
    for(auto unknown:{0x7D8400u,0x11B6AA0u,0x111CC20u,0x16316B0u,0x1104D70u,0x111F910u,1u}) {
        const auto fresh=q.Begin(&target,1,true);CHECK(fresh && fresh.window!=token.window);
        CHECK(q.Start(token,&target,0x111D850,head)==Route::Refused);
        CHECK(q.Start(fresh,&target,unknown,pair)==Route::NeedBoundary);
        CHECK(q.Flush(fresh,Boundary::Original,out));
        CHECK(q.Start(fresh,&target,unknown,pair)==Route::Original);
        CHECK(q.Flush(fresh,Boundary::End,out));
        CHECK(!q.Stats().refused && !q.Stats().spilled);
    }
}
// Mirror just the ownership operation of 111F910. Consumption lives
// beyond publication. Neither the producer's old address nor a second
// drain may release the resource.
struct Resource {
    unsigned owners=1,destroyed=0;
    void Release() noexcept {
        --owners;
        if(!owners)++destroyed;
    }
};
struct Reference {void* object;Resource* owner;};
static_assert(sizeof(Reference)==sizeof(Cell));
struct ReleaseSink:Ring {
    bool header=false;
    unsigned published=0;
    Reference consumer{};
    void Commit(std::uint32_t n) noexcept {
        const auto* frame=&memory[at];
        if(!header) {
            std::uintptr_t handler=0;
            std::memcpy(&handler,frame,sizeof(handler));
            header=n==1 && handler==0x1120B90;
        } else if(n==1 && !consumer.owner)std::memcpy(&consumer,frame,sizeof(consumer));
        Ring::Commit(n);
    }
    void Submit() noexcept {++published;}
    bool Fence() noexcept {
        if(!header || !published || !consumer.owner || consumer.object!=consumer.owner)return false;
        consumer.owner->Release();
        consumer={};header=false;
        return true;
    }
};
void Ownership() {
    int id=0;
    Resource resource;
    Reference input{&resource,&resource};
    Window window;
    ReleaseSink sink;
    const Table::Packet shape{2,{1,1}};
    auto token=window.Begin(&id,12,true);
    CHECK(window.Start(token,&id,0x111F910,shape,false)==Route::NeedBoundary);
    CHECK(resource.owners==1 && input.owner==&resource);
    CHECK(window.Flush(token,Boundary::End,sink)==false); // sink reported an unavailable fence
    CHECK(window.Stats().refused && input.owner==&resource && !resource.destroyed);
    Window admitted;
    token=admitted.Begin(&id,13,true);
    sink.at=sink.limit-1; // head and body on opposite sides of the wrap
    CHECK(admitted.Start(token,&id,0x111F910,shape,true)==Route::Buffered);
    auto* header=admitted.Reserve(token,1);CHECK(header);*header={};
    const std::uintptr_t release=0x1120B90;
    std::memcpy(header,&release,sizeof(release));
    CHECK(admitted.Commit(token,1));
    auto* body=admitted.Reserve(token,1);CHECK(body);
    std::memcpy(body,&input,sizeof(input));input={};
    CHECK(admitted.Commit(token,1) && admitted.FinishPacket(token));
    CHECK(resource.owners==1 && !input.owner && !input.object);
    CHECK(admitted.Publish(token)==Route::Buffered);
    CHECK(admitted.Flush(token,Boundary::End,sink));
    CHECK(resource.owners==1 && sink.wraps==1 && sink.published==1 && sink.consumer.owner==&resource);
    CHECK(!admitted.Flush(token,Boundary::End,sink));
    CHECK(sink.Fence() && resource.destroyed==1 && !resource.owners && !sink.consumer.owner);
    CHECK(admitted.Stats().ordered.units==2 && !admitted.Stats().ordered.wrong);
}
void Spill() {
    int ringId=0;
    Window q(1);
    const Table::Packet packet{1,{1}};
    Ring out;out.log=true;
    for(unsigned epoch=1;epoch<=3;++epoch) {
        const auto t=q.Begin(&ringId,epoch,true);CHECK(t);
        for(unsigned i=0;i<Table::kBlock;++i) {
            CHECK(q.Start(t,&ringId,0x111D850,packet)==Route::Buffered);
            auto* a=q.Reserve(t,1);CHECK(a);*a=Data(i);
            CHECK(q.Commit(t,1) && q.FinishPacket(t));
        }
        CHECK(q.Start(t,&ringId,0x111D850,packet)==Route::NeedBoundary);
        CHECK(q.Flush(t,Boundary::Original,out));
        CHECK(out.events.size()==Table::kBlock+1 && out.events.back()==300);
        CHECK(q.Start(t,&ringId,0x111D850,packet)==Route::Original);
        out.events.clear();
        CHECK(q.Flush(t,Boundary::End,out));
        CHECK(q.Stats().spilled==epoch && q.Stats().refused==(epoch==3));
    }
    CHECK(!q.Begin(&ringId,4,true));
}
} // namespace
int main() {
    RandomReplay();GroupLifetime();CellsAndKeep();AdmissionAndErrors();Routing();Ownership();Spill();
    std::printf("picture ring failures=%d\n",failures);
    return failures?1:0;
}
