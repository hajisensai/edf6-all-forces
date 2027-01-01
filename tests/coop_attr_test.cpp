// EDF6Coop's member attributes as every module reads them (src/coop_attr.h), over a fake v1 table, and the host's
// settings / the room's builds (src/host_settings_logic.h), offline:
//   - a table of another version, or one that ends before snapshot, is not used;
//   - a key is published only when its value changed, a refusal's reason told once, all of it again after Forget;
//   - a member's value by its id, the host's, a mission player's through the resolver; every member / every mission
//     player passing a test, the first failing one named;
//   - the word: formatted and parsed strictly; a guest plays by the host's values, its own ini without a host word or
//     outside a room; the builds counted (a member without the word, one with fewer features), the 408 gunner seat
//     open only when every member has it.
// cmake --build build --target coop_attr_test && build\coop_attr_test.exe
#include "coop_attr.h"
#include "host_settings_logic.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
using namespace crew;
int failures=0,checks=0;
void Expect(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}

// --- A fake EDF6Coop: members, each with a value of one key (or none), a publish that may refuse.
struct Member { std::string id; bool host=false,self=false,has=false; std::string value; };
std::vector<Member> members;
std::string publishedKey,publishedValue;
int publishes=0;
bool refuse=false;
std::uint32_t refuseWhy=EDF6COOP_MA_VALUE_BUDGET;
std::uint32_t EDF6COOP_MA_CALL Publish(const char* key,const char* value) {
    ++publishes;
    if(refuse)return 0;
    publishedKey=key;publishedValue=value;
    return 1;
}
std::uint32_t EDF6COOP_MA_CALL Clear(const char*) { return 1; }
std::uint32_t EDF6COOP_MA_CALL RoomNow(EDF6CoopRoomState* out) { out->inRoom=1;return 1; }
std::uint32_t EDF6COOP_MA_CALL Snapshot(const char* key,EDF6CoopMemberValueFn each,void* context,std::uint64_t* gen) {
    if(!key || !each)return 0;
    if(gen)*gen=1;
    std::uint32_t ordinal=0;
    for(const Member& m:members) {
        EDF6CoopMemberValue v{m.id.c_str(),ordinal++,m.host ? 1u : 0u,m.self ? 1u : 0u,m.has ? 1u : 0u,m.has ? m.value.c_str() : "",
                              static_cast<std::uint32_t>(m.value.size())};
        each(context,&v);
    }
    return 1;
}
std::uint32_t EDF6COOP_MA_CALL LastError() { return refuseWhy; }
EDF6CoopMemberAttributeApi Table(std::uint32_t version=EDF6COOP_MEMBER_ATTRIBUTE_VERSION,bool lastError=true) {
    EDF6CoopMemberAttributeApi t{};
    t.size=lastError ? static_cast<std::uint32_t>(sizeof(t)) : static_cast<std::uint32_t>(offsetof(EDF6CoopMemberAttributeApi,lastError));
    t.version=version;t.publish=&Publish;t.clear=&Clear;t.room=&RoomNow;t.snapshot=&Snapshot;
    if(lastError)t.lastError=&LastError;
    return t;
}
// Mission index i -> "P<i>" (none past 3).
std::uint32_t EDF6COOP_CALL Resolve(std::int32_t index,EDF6CoopPeer* out) {
    if(index<0 || index>3)return 0;
    std::snprintf(out->id,sizeof(out->id),"P%d",index);
    return 1;
}
bool IsOne(const char* v,void*) { return v && std::strcmp(v,"1")==0; }

void Usable() {
    const auto t=Table();
    Expect(coopattr::Usable(&t)==&t,"a v1 table is used");
    const auto other=Table(2);
    Expect(!coopattr::Usable(&other),"another version's table is not");
    auto shortT=Table();
    shortT.size=static_cast<std::uint32_t>(offsetof(EDF6CoopMemberAttributeApi,snapshot));
    Expect(!coopattr::Usable(&shortT),"a table that ends before snapshot is not");
    Expect(!coopattr::Usable(nullptr),"none is not");
    coopattr::Beat beat;
    Expect(beat.Due(1000) && !beat.Due(1400) && beat.Due(1500) && !beat.Due(1999),"the 500 ms beat");
}

void Publishing() {
    const auto t=Table();
    coopattr::Publisher p{"EDF6X_TEST"};
    publishes=0;refuse=false;
    Expect(p.Publish(&t,"a")==coopattr::Publisher::Result::published && publishedValue=="a","the first value published");
    Expect(p.Publish(&t,"a")==coopattr::Publisher::Result::same && publishes==1,"the same value: not again");
    Expect(p.Publish(&t,"b")==coopattr::Publisher::Result::published && publishes==2,"a changed value: published");
    refuse=true;
    std::uint32_t why=0;
    Expect(p.Publish(&t,"c",&why)==coopattr::Publisher::Result::refused && why==EDF6COOP_MA_VALUE_BUDGET,"a refusal and its reason");
    Expect(p.Publish(&t,"c")==coopattr::Publisher::Result::refusedAgain,"the same refusal: not told again");
    Expect(p.Publish(&t,"d")==coopattr::Publisher::Result::refused,"another value refused for the same reason: told");
    Expect(p.Publish(&t,"d")==coopattr::Publisher::Result::refusedAgain,"and only once");
    // A retry period: the refused value is not asked again before it is over (a caller called every frame).
    coopattr::Publisher r{"EDF6X_TEST"};
    const int before=publishes;
    Expect(r.Publish(&t,"e",&why,1000,1000)==coopattr::Publisher::Result::refused && publishes==before+1,"refused at 1000 ms");
    why=0;
    Expect(r.Publish(&t,"e",&why,1500,1000)==coopattr::Publisher::Result::refusedAgain && publishes==before+1 &&
           why==EDF6COOP_MA_VALUE_BUDGET,"500 ms later: not asked, the reason kept");
    Expect(r.Publish(&t,"f",&why,1600,1000)==coopattr::Publisher::Result::refused && publishes==before+2,"a new value: asked at once");
    Expect(r.Publish(&t,"f",&why,2700,1000)==coopattr::Publisher::Result::refusedAgain && publishes==before+3,"the period over: asked again, not told");
    refuse=false;
    Expect(r.Publish(&t,"f",&why,2800,1000)==coopattr::Publisher::Result::refusedAgain && publishes==before+3,"accepted only once the period is over");
    Expect(r.Publish(&t,"f",&why,3700,1000)==coopattr::Publisher::Result::published && publishes==before+4,"then published");
    Expect(p.Publish(&t,"c")==coopattr::Publisher::Result::published,"accepted later");
    p.Forget();
    Expect(p.Publish(&t,"c")==coopattr::Publisher::Result::published && publishes==12,"after Forget (another EDF6Coop): published again");
    const auto noError=Table(EDF6COOP_MEMBER_ATTRIBUTE_VERSION,false);
    coopattr::Publisher q{"EDF6X_TEST"};
    refuse=true;why=7;
    Expect(q.Publish(&noError,"x",&why)==coopattr::Publisher::Result::refused && why==0,"an older table without lastError: reason 0");
    refuse=false;
}

void Reading() {
    const auto t=Table();
    members={{"P0",true,false,true,"1"},{"P1",false,true,true,"1"},{"P2",false,false,false,""},{"P3",false,false,true,"2"}};
    coopattr::Value v;
    Expect(coopattr::MemberValue(&t,"EDF6X_K","P3",v) && v.found && v.has && !std::strcmp(v.text,"2"),"a member's value by its id");
    Expect(coopattr::MemberValue(&t,"EDF6X_K","P2",v) && v.found && !v.has,"a member without a value");
    Expect(coopattr::MemberValue(&t,"EDF6X_K","nobody",v) && !v.found,"a member not in the room");
    Expect(coopattr::HostValue(&t,"EDF6X_K",v) && v.found && v.isHost && !std::strcmp(v.id,"P0"),"the host's");
    char why[200]="";
    Expect(coopattr::MissionPlayerValue(&t,&Resolve,"EDF6X_K",1,v,why,sizeof(why)) && v.isSelf,"a mission player through the resolver");
    Expect(!coopattr::MissionPlayerValue(&t,&Resolve,"EDF6X_K",9,v,why,sizeof(why)) && std::strstr(why,"no member"),"an index EDF6Coop does not know");
    Expect(!coopattr::MissionPlayerValue(&t,nullptr,"EDF6X_K",0,v,why,sizeof(why)) && std::strstr(why,"older EDF6Coop"),"no resolver");
    Expect(coopattr::EveryMissionPlayer(&t,&Resolve,"EDF6X_K",2,&IsOne,nullptr,why,sizeof(why)),"mission players 1-2 all say 1");
    Expect(!coopattr::EveryMissionPlayer(&t,&Resolve,"EDF6X_K",3,&IsOne,nullptr,why,sizeof(why)) && std::strstr(why,"player 3") &&
           std::strstr(why,"older All Forces"),"player 3 says nothing: named");
    members[2].has=true;members[2].value="1";
    Expect(!coopattr::EveryMissionPlayer(&t,&Resolve,"EDF6X_K",4,&IsOne,nullptr,why,sizeof(why)) && std::strstr(why,"says otherwise"),
           "player 4 says another value: named");
    Expect(!coopattr::EveryMember(&t,"EDF6X_K",&IsOne,nullptr,why,sizeof(why)) && std::strstr(why,"1 of 4") && std::strstr(why,"P3"),
           "every member: the first failing one named");
    members[3].value="1";
    Expect(coopattr::EveryMember(&t,"EDF6X_K",&IsOne,nullptr,why,sizeof(why)),"every member says 1");
}

// The longest k= that reads: one pack with every other row a placeholder, its tag's length picked so the field is
// exactly kTextSize-1 characters.
void LongestPacks(char (&out)[crew::roompack::kTextSize]) {
    for(int tag=15;tag>0;--tag) {
        std::string s="65/"+std::string(static_cast<std::size_t>(tag),'A')+"/0123456789abcdef/512/";
        for(int r=0;;r+=2) {
            const std::string run=(r ? "." : "")+std::to_string(r);
            if(s.size()+run.size()>crew::roompack::kTextSize-1)break;
            s+=run;
        }
        if(s.size()==crew::roompack::kTextSize-1){strcpy_s(out,s.c_str());return;}
    }
    out[0]=0;
}

void WordAndRoom() {
    using namespace crew::hostcfg;
    hostcfg::Word w;
    strcpy_s(w.version,"0.8.0");w.features=kFeatures;w.vanillaRecruit=true;w.npcFreeSquadCover=false;
    char text[kWordMost];
    Expect(FormatWord(w,text,sizeof(text)) && !std::strcmp(text,"8;v=0.8.0;f=F7FF;r=1;c=0;m=0;s=1,40000,150,12500,8000;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000"),"the word");
    hostcfg::Word back;
    Expect(ParseWord(text,back) && !std::strcmp(back.version,"0.8.0") && back.features==kFeatures && back.vanillaRecruit &&
           !back.npcFreeSquadCover && !back.commander,"parsed back");
    Expect(back.scope.on && back.scope.sniperHip==4.0f && std::fabs(back.scope.sniperHipMin-0.015f)<1e-6f &&
           back.scope.hip==1.25f && back.scope.aim==0.8f,"the scope spread parsed back");
    w.commander=true;
    Expect(FormatWord(w,text,sizeof(text)) && ParseWord(text,back) && back.commander && back.scope.on,
           "commander and scope settings round trip together");
    w.needs.Add(crew::preload::Item::sub);w.needs.Add(crew::preload::Soldier(14));
    w.room=w.needs;w.room.Add(crew::preload::Body(crew::preload::body::xmBomber));
    Expect(FormatWord(w,text,sizeof(text)) && ParseWord(text,back) && back.needs==w.needs && back.room==w.room && back.commander,
           "the preload sets round trip (word v4 n= / p=)");
    strcpy_s(w.packs,"65/EDF5/0123456789abcdef/120/,67/P2/fedcba9876543210/90/3.7-9");
    Expect(FormatWord(w,text,sizeof(text)) && std::strstr(text,";k=65/EDF5/0123456789abcdef/120/,67/P2/fedcba9876543210/90/3.7-9") &&
           ParseWord(text,back) && !std::strcmp(back.packs,w.packs),"the installed packs round trip (word v6 k=)");
    w.terrain=0x0123456789ABCDEFull;
    Expect(FormatWord(w,text,sizeof(text)) && std::strstr(text,";g=0123456789ABCDEF") && ParseWord(text,back) &&
           back.terrain==0x0123456789ABCDEFull,"the terrain dig data round trips (word v7 g=)");
    w.terrain=~0ull;
    Expect(FormatWord(w,text,sizeof(text)) && std::strstr(text,";g=FFFFFFFFFFFFFFFF") && ParseWord(text,back) && back.terrain==~0ull,
           "the widest g=");
    strcpy_s(w.packs,"67/P2/fedcba9876543210/90/,65/EDF5/0123456789abcdef/120/");
    Expect(!FormatWord(w,text,sizeof(text)),"a k= field that does not read is not sent");
    w.packs[0]=0;
    Expect(std::strlen(text)<kWordMost && std::strstr(text,";n=") && std::strstr(text,";p="),"the v4 word fits");
    for(const char* bad:{"6;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=","8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0","8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=00000000000000000","8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=000000000000000G",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;x=1","8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=;k=",
                         "","5;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=66/X/0123456789abcdef/0/;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;x=1","2;v=1;f=1;r=0;c=0;m=0","3;v=1;f=1;r=0;c=0;m=2;s=1,1,1,1,1","3;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000","8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;n=00000000000000000000000000000000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;t=00000000000000000000000000000000;n=00000000000000000000000000000000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000","8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;n=0000000000000000000000000000000;t=00000000000000000000000000000000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;n=a0000000000000000000000000000000;t=00000000000000000000000000000000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000","8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;n=00000000000000000000000000000000;t=00000000000000000000000000000000;x=1;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000","1;v=1;f=1;r=0;c=0","3;v=1;f=1;r=0;c=0","3;v=;f=1;r=0;c=0;m=0;s=1,1,1,1,1","3;v=1;f=G;r=0;c=0;m=0;s=1,1,1,1,1",
                         "3;v=1;f=1;r=2;c=0;m=0;s=1,1,1,1,1","3;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;x=1","3;v=1;f=123456789;r=0;c=0;m=0;s=1,1,1,1,1",
                         "3;v=1;r=0;f=1;c=0;m=0;s=1,1,1,1,1","3;v=1;f=1;r=0;c=0;m=0;s=2,1,1,1,1","3;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1",
                         "3;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1,1","3;v=1;f=1;r=0;c=0;m=0;s=1,1,,1,1","3;v=1;f=1;r=0;c=0;m=0;s=1,1,-1,1,1",
                         "3;v=1;f=1;r=0;c=0;m=0;s=1,1,1.5,1,1","3;v=1;f=1;r=0;c=0;m=0;s=1,1,1234567,1,1"})
        Expect(!ParseWord(bad,back),"another version's word is no word");
    // A host's value outside the ranges is played at the range's end, as this machine's ini would be.
    // v4 (2026-11-24): the host's SupportDisabled mask and SupportPtScale round trip exactly.
    w.supportDisabled=0x8000000000000005ull;w.ptScale=0.37f;
    Expect(FormatWord(w,text,sizeof(text)) && std::strstr(text,";d=8000000000000005;t=3EBD70A4") && ParseWord(text,back) &&
           back.supportDisabled==0x8000000000000005ull && back.ptScale==0.37f,"the support rules round trip");
    w.supportDisabled=~0ull;w.ptScale=100.0f;strcpy_s(w.version,"12345678901234567890123");w.features=0xFFFFFFFFu;
    w.vanillaRecruit=w.npcFreeSquadCover=w.commander=true;w.scope.sniperHip=w.scope.sniperHipMin=w.scope.hip=w.scope.aim=200.0f;
    LongestPacks(w.packs);
    Expect(FormatWord(w,text,sizeof(text)) && std::strlen(text)+1==kWordLongest && ParseWord(text,back) && back.ptScale==100.0f,
           "the longest word: exactly kWordLongest, within kWordMost");
    for(const float bad:{-1.0f,100.5f,std::nanf("")}){w.ptScale=bad;Expect(!FormatWord(w,text,sizeof(text)),"a scale out of 0..100 is not sent");}
    for(const char* bad:{"3;v=0.8.0;f=7FF;r=1;c=0;m=0;s=1,40000,150,12500,8000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=1a;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=10000000000000000;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F80000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=BF800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",    // -1
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=42C90000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",    // 100.5
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=7FC00000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",    // NaN
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;t=3F800000;d=0;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",
                         "8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=0;t=3F800000;x=1;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000"})
        Expect(!ParseWord(bad,back),"a v3 word or a broken support rules field is no word");
    Expect(ParseWord("8;v=1;f=1;r=0;c=0;m=0;s=1,1,1,1,1;d=4;t=00000000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",back) && back.supportDisabled==4 && back.ptScale==0.0f,
           "everything free (scale 0) and one call disabled");
    Expect(ParseWord("8;v=1;f=1;r=0;c=0;m=0;s=1,999999,0,0,999999;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",back) && back.scope.sniperHip==20.0f && back.scope.sniperHipMin==0.0f &&
           back.scope.hip==1.0f && back.scope.aim==1.0f,"the host's scope spread clamped");
    Expect(ParseWord("8;v=1;f=1;r=0;c=0;m=0;s=0,40000,150,12500,8000;d=0;t=3F800000;n=00000000000000000000000000000000;p=00000000000000000000000000000000;k=;g=0000000000000000;a=0000000000000000000000000000000000000000000000000000000000000000",back) && !back.scope.on,"the host's scope spread off");
    strcpy_s(w.version,"a;b");
    Expect(!FormatWord(w,text,sizeof(text)),"a version that would break the word is not sent");

    hostcfg::Word host;host.vanillaRecruit=true;host.npcFreeSquadCover=true;
    Effective e=Decide(true,false,true,host,false,false);
    Expect(e.source==Source::host && e.vanillaRecruit && e.npcFreeSquadCover,"a guest plays by the host's values");
    e=Decide(true,true,true,host,false,false);
    Expect(e.source==Source::local && !e.vanillaRecruit,"the host by its own ini");
    e=Decide(true,false,false,host,true,false);
    Expect(e.source==Source::localHostSilent && e.vanillaRecruit && !e.npcFreeSquadCover,"a silent host: this machine's ini, said");
    e=Decide(false,false,true,host,false,true);
    Expect(e.source==Source::local && e.npcFreeSquadCover,"no room: this machine's ini");
    // ScopeSpread is the host's as well (a round's spread is drawn and its hits settled on the shooter's machine).
    crew::scopespread::Params mine;mine.hip=2.0f;
    host.scope.on=false;
    e=Decide(true,false,true,host,false,false,mine);
    Expect(!e.scope.on,"a guest plays by the host's scope spread");
    e=Decide(true,true,true,host,false,false,mine);
    Expect(e.scope.on && e.scope.hip==2.0f,"the host by its own scope spread");
    e=Decide(true,false,false,host,false,false,mine);
    Expect(e.scope.on && e.scope.hip==2.0f,"a silent host: this machine's scope spread");
    Expect(SameScope(crew::scopespread::Params{},crew::scopespread::Params{}) && !SameScope(mine,crew::scopespread::Params{}),
           "the same scope spread told apart from another");
    crew::scopespread::Params offA,offB;offA.on=offB.on=false;offB.hip=3.0f;
    Expect(SameScope(offA,offB),"two off settings play the same");

    // The support rules the 整备 page shows: the host's for a guest, its own ini for the host / offline, none yet: waiting.
    host.supportDisabled=0x6;host.ptScale=2.5f;
    SupportRules sr=DecideSupportRules(true,false,true,host,0x1,1.0f);
    Expect(sr.known && sr.source==Source::host && sr.disabled==0x6 && sr.ptScale==2.5f,"a guest: the host's SupportDisabled and scale");
    Expect(!SupportCallable(sr,1) && !SupportCallable(sr,2) && SupportCallable(sr,0) && SupportCallable(sr,64) && SupportCallable(sr,-1),
           "callable by the host's mask");
    sr=DecideSupportRules(true,true,true,host,0x1,1.0f);
    Expect(sr.known && sr.source==Source::local && sr.disabled==0x1 && sr.ptScale==1.0f,"the host: its own ini");
    sr=DecideSupportRules(false,false,true,host,0x1,0.5f);
    Expect(sr.known && sr.source==Source::local && sr.disabled==0x1 && sr.ptScale==0.5f,"offline: this machine's ini");
    sr=DecideSupportRules(true,false,false,host,0x1,1.0f);
    Expect(!sr.known && sr.source==Source::localHostSilent && !sr.disabled,"a guest before the host's word: waiting, never its own ini");
    Expect(SameSupportRules(sr,DecideSupportRules(true,false,false,host,0x3,2.0f)) &&
           !SameSupportRules(DecideSupportRules(true,false,true,host,0,1),DecideSupportRules(true,true,true,host,0,1)),
           "rules told apart for the log");
    Expect((kFeatures&kFeatHostRules)!=0,"this build carries the host's rules");

    Builds b;
    hostcfg::Word older;strcpy_s(older.version,"0.8.0");older.features=kFeatures&~kFeatBikeGunner;
    hostcfg::Word same;strcpy_s(same.version,"0.8.0");same.features=kFeatures;
    Count(b,true,true,&same,"0.8.0");
    Count(b,false,true,&same,"0.8.0");
    Expect(b.members==2 && !b.silent && !b.differing && !b.missing,"the same build everywhere");
    Count(b,false,true,&older,"0.8.0");
    Count(b,false,false,nullptr,"0.8.0");
    Expect(b.members==4 && b.silent==1 && b.differing==1 && (b.missing&kFeatBikeGunner) && (b.missing&kFeatHostSettings),
           "one older (no word: everything may differ), one without the gunner");
    Expect(EveryoneHas(kFeatures,kFeatBikeGunner) && !EveryoneHas(older.features,kFeatBikeGunner),"the gunner seat: every member must have it");
    // 2026-10-21: a build whose 408 data still holds the chassis in the air (gun keyframed) is named, nothing gated (data).
    Builds h;hostcfg::Word hover;strcpy_s(hover.version,"0.8.0");hover.features=kFeatures&~kFeatBikeGrounded;
    Count(h,true,true,&same,"0.8.0");Count(h,false,true,&hover,"0.8.0");
    Expect(h.members==2 && h.differing==1 && h.missing==kFeatBikeGrounded && (kFeatures&kFeatBikeGrounded),
           "a member whose 408 still hovers: named in the notice");
    // 2026-10-25: a build that shipped the keyframed gun / the driven sidecar wheel / the bench driver is named too.
    Builds r;hostcfg::Word ride;strcpy_s(ride.version,"0.8.0");ride.features=kFeatures&~kFeatBikeRide;
    Count(r,true,true,&same,"0.8.0");Count(r,false,true,&ride,"0.8.0");
    Expect(r.members==2 && r.differing==1 && r.missing==kFeatBikeRide && (kFeatures&kFeatBikeRide),
           "a member whose shipped 408 still creeps (pinned, sidecar wheel driven): named in the notice");
    // 2026-10-21: a member with the gunner seat but not its built gun (the #219 / #234-first builds) closes the seat.
    Expect(!BikeGunnerAtSync(true,true,0,kFeatures&~kFeatBikeGunMount) && BikeGunnerAtSync(true,true,0,kFeatures),
           "the gunner seat needs every member's built gun as well");
    Expect(std::strlen(kKey)<=EDF6COOP_MEMBER_ATTRIBUTE_MAX_KEY && !std::strncmp(kKey,EDF6COOP_MEMBER_ATTRIBUTE_KEY_PREFIX,6),"the key's form");
}
// The 408's gunner seat over missions (2026-10-20 review): a closed seat of an online mission does not follow into an
// offline one, whether the player left the room first (the room / HQ frame) or went straight to an offline mission.
void GunnerSeat() {
    using namespace crew::hostcfg;
    bool seat=kBikeGunnerLocal;
    Expect(seat,"this machine's own: open");
    seat=BikeGunnerAtSync(true,true,1,kFeatures);
    Expect(!seat,"an online mission with an older member: closed");
    Expect(!BikeGunnerAtSync(true,true,0,kFeatures&~kFeatBikeGunner) && !BikeGunnerAtSync(true,false,0,kFeatures),
           "a member without it, or the room not read: closed");
    Expect(BikeGunnerAtSync(true,true,0,kFeatures) && BikeGunnerAtSync(false,false,3,0),"every member has it, or offline: open");
    Expect(!BikeGunnerOutOfMission(true,seat),"still in the room: the last sync's say kept");
    Expect(BikeGunnerOutOfMission(false,seat),"the room left: this machine's again");
    seat=BikeGunnerAtSync(true,true,1,kFeatures);
    seat=BikeGunnerOffline();
    Expect(seat,"an offline mission straight after a closed online one: open");
    Expect(BikeGunnerOutOfMission(true,true) && BikeGunnerOutOfMission(false,true),"an open seat stays open");
}
// The commander mode (docs/plans/feature-2026-11-21-commander-mode.md): the host's word, every member's build.
void Commander() {
    using namespace crew::hostcfg;
    Expect(CommanderAtSync(false,false,true,false,false,false,5,0) && !CommanderAtSync(false,false,false,true,true,true,0,kFeatures),
           "offline: this machine's ini alone");
    Expect(CommanderAtSync(true,true,true,false,false,true,0,kFeatures),"the host by its own ini, every member has it");
    Expect(!CommanderAtSync(true,true,true,false,false,true,1,kFeatures),"a member without a word (an older build): off for all");
    Expect(!CommanderAtSync(true,true,true,false,false,true,0,kFeatures&~kFeatCommander),"a member's build without it: off for all");
    Expect(!CommanderAtSync(true,true,true,false,false,false,0,kFeatures),"the room not read: off");
    Expect(CommanderAtSync(true,false,false,true,true,true,0,kFeatures),"a guest by the host's word, whatever its own ini");
    Expect(!CommanderAtSync(true,false,true,true,false,true,0,kFeatures),"a guest whose host has it off: off");
    Expect(!CommanderAtSync(true,false,true,false,false,true,0,kFeatures),"a guest whose host published no word: off");
}
// The explosion model (blast_wave.cpp): the host's switch (its word's kStateExplosionModel), every member's build.
void ExplosionModel() {
    using namespace crew::hostcfg;
    Expect(ExplosionModelAtSync(false,false,true,false,false,false,5,0) && !ExplosionModelAtSync(false,false,false,true,true,true,0,kFeatures),
           "offline: this machine's ini alone");
    Expect(ExplosionModelAtSync(true,true,true,false,false,true,0,kFeatures),"the host by its own ini, every member has it");
    Expect(!ExplosionModelAtSync(true,true,true,false,false,true,1,kFeatures),"a member without a word: off for all");
    Expect(!ExplosionModelAtSync(true,true,true,false,false,true,0,kFeatures&~kFeatExplosionModel),"a member's build without it: off for all");
    Expect(!ExplosionModelAtSync(true,true,true,false,false,false,0,kFeatures),"the room not read: off");
    Expect(ExplosionModelAtSync(true,false,false,true,true,true,0,kFeatures),"a guest by the host's word, whatever its own ini");
    Expect(!ExplosionModelAtSync(true,false,true,true,false,true,0,kFeatures),"a guest whose host has it off: off");
    Expect(!ExplosionModelAtSync(true,false,true,false,false,true,0,kFeatures),"a guest whose host published no word: off");
    Word w;
    strcpy_s(w.version,"0.8.0");w.features=kFeatures|kStateExplosionModel;
    char text[kWordMost];
    Word back;
    Expect(FormatWord(w,text,sizeof(text)) && ParseWord(text,back) && (back.features&kStateExplosionModel) &&
           (back.features&kFeatures)==kFeatures,"the host's switch rides in f= beside the features");
}
}  // namespace

// The room protocol's EDF6Coop: 2.11.0 and later (coop_attr.h kRoomCoop*).
void RoomVersion() {
    using crew::coopattr::CoopVersion;
    int a=-1,b=-1,c=-1;
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=2.11.0",&a,&b,&c)==CoopVersion::ok && a==2 && b==11 && c==0,"2.11.0 is enough");
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=2.11.1",nullptr,nullptr,nullptr)==CoopVersion::ok,"2.11.1 is later than 2.11.0");
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=2.10.0",&a,&b,&c)==CoopVersion::old && a==2 && b==10 && c==0,"2.10.0 (extension ABI 2) is too old");
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=2.9.0",&a,&b,&c)==CoopVersion::old && a==2 && b==9 && c==0,"2.9.0 (four soldier classes) is too old");
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=2.9.9",nullptr,nullptr,nullptr)==CoopVersion::old,"2.9.9 is older than 2.11.0, not newer");
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=2.8.0",&a,&b,&c)==CoopVersion::old && a==2 && b==8 && c==0,"2.8.0 (extension ABI 1, no state messages) is too old");
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=2.7.2",&a,&b,&c)==CoopVersion::old && a==2 && b==7 && c==2,"2.7.2 (no recoverable overflow) is too old");
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=3.0.0",nullptr,nullptr,nullptr)==CoopVersion::ok,"3.0.0 too");
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=2.6.1",&a,&b,&c)==CoopVersion::old && a==2 && b==6 && c==1,"2.6.1 is too old, read back");
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=2.5.0",nullptr,nullptr,nullptr)==CoopVersion::old,"2.5.0 too old");
    Expect(crew::coopattr::RoomCoopVersion(nullptr,nullptr,nullptr,nullptr)==CoopVersion::unreadable,"no marker: unreadable");
    Expect(crew::coopattr::RoomCoopVersion("EDF6COOP_VERSION=2.7",nullptr,nullptr,nullptr)==CoopVersion::unreadable,"another shape: unreadable");
}

int main() {
    Usable();
    RoomVersion();
    Publishing();
    Reading();
    WordAndRoom();
    GunnerSeat();
    Commander();
    ExplosionModel();
    std::printf("coop_attr_test: %d/%d checks passed\n",checks-failures,checks);
    return failures ? 1 : 0;
}
