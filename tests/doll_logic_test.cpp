// The doll drones' dolls (src/doll_logic.h): the five in turn, the same on every machine; the penguin's four looks all
// picked; a doll's lines on their timing, never the same one twice running, its voice stopped the moment it goes.
#include "../src/doll_logic.h"
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace {
int failures=0,checks=0;
void Check(bool pass,const char* label) {
    ++checks;
    if(!pass){++failures;std::fprintf(stderr,"FAIL %s\n",label);}
}
using namespace crew::doll;
}  // namespace

int main() {
    // The table: five kinds, the three hololive decoys first and silent (their SGOs speak), the plugin's two voiced.
    Check(kKindCount==5,"five dolls in turn");
    Check(!std::wcscmp(kKinds[0].sgo[0],L"app:/object/e_throw_decoyscreen_ayame.sgo") &&
          !std::wcscmp(kKinds[1].sgo[0],L"app:/object/e_throw_decoyscreen_mio.sgo") &&
          !std::wcscmp(kKinds[2].sgo[0],L"app:/object/e_throw_decoyscreen_fubuki.sgo"),"the three stock dolls kept, in order");
    Check(kKinds[0].voice<0 && kKinds[1].voice<0 && kKinds[2].voice<0,"the stock dolls speak through their own SGOs");
    Check(!std::wcscmp(kKinds[3].sgo[0],L"app:/object/edf6vc_doll_nailong.sgo") && kKinds[3].looks==1 &&
          kKinds[3].voice==kVoice_nailong,"the Nailong: its SGO, its voice");
    Check(kKinds[4].looks==4 && kKinds[4].voice==kVoice_tomori,"the penguin: four looks, its voice");
    const wchar_t* const tomori[4]={L"app:/object/edf6vc_doll_tomori_kowalski.sgo",L"app:/object/edf6vc_doll_tomori_private.sgo",
                                    L"app:/object/edf6vc_doll_tomori_rico.sgo",L"app:/object/edf6vc_doll_tomori_skipper.sgo"};
    for(int i=0;i<4;++i)Check(!std::wcscmp(kKinds[4].sgo[i],tomori[i]),"the penguin's looks' SGOs");
    Check(kVoiceGroups==2 && kVoiceClips[kVoice_nailong]==2 && kVoiceClips[kVoice_tomori]==1 &&
          !std::wcscmp(kVoiceName[kVoice_nailong],L"nailong") && !std::wcscmp(kVoiceName[kVoice_tomori],L"tomori"),
          "the voice groups: nailong_1..2, tomori_1");
    for(int g=0;g<kVoiceGroups;++g)Check(kVoiceClips[g]>=1 && kVoiceClips[g]<=kMostVoiceClips,"a group fits kMostVoiceClips");

    // A counter's variants: each kind in turn, every look of the penguin within four rounds.
    int seen[kKindCount][kMostLooks]{};
    for(std::uint32_t v=0;v<20;++v) {
        const Pick p=PickOf(v);
        Check(p.kind==static_cast<int>(v%5),"a counter takes the five in turn");
        Check(p.look>=0 && p.look<kKinds[p.kind].looks && SgoOf(p)!=nullptr,"a look of its kind");
        ++seen[p.kind][p.look];
    }
    for(int l=0;l<4;++l)Check(seen[4][l]==1,"twenty in turn: each penguin look once");
    for(int k=0;k<4;++k)Check(seen[k][0]==4,"twenty in turn: each other doll four times");

    // An ID's: the same ID, the same doll and look (every machine reads the same ID); a spread of IDs covers all five
    // kinds about evenly and the penguin's four looks about evenly.
    int kinds[kKindCount]{},looks[kMostLooks]{};
    constexpr int kIds=20000;
    for(int n=0;n<kIds;++n) {
        unsigned char id[32]{};
        id[0]=static_cast<unsigned char>(n);id[1]=static_cast<unsigned char>(n>>8);id[5]=static_cast<unsigned char>(n*7);
        id[31]=static_cast<unsigned char>(n>>3);
        const std::uint32_t a=IdVariant(id,sizeof(id)),b=IdVariant(id,sizeof(id));
        const Pick p=PickOf(a),q=PickOf(b);
        if(p.kind!=q.kind || p.look!=q.look)Check(false,"one ID, one doll");
        ++kinds[p.kind];
        if(p.kind==4)++looks[p.look];
    }
    for(int k=0;k<kKindCount;++k)Check(kinds[k]>kIds/5*8/10 && kinds[k]<kIds/5*12/10,"IDs spread over the five kinds");
    for(int l=0;l<4;++l)Check(looks[l]>kinds[4]/4*8/10 && looks[l]<kinds[4]/4*12/10,"the penguin's IDs spread over its four looks");
    {
        unsigned char id[32]{};id[0]=1;   // tests/carrier_drone_transaction_test.cpp's ID: FNV-1a as DollMake had it
        std::uint32_t h=2166136261u;for(unsigned char c:id)h=(h^c)*16777619u;
        Check(IdVariant(id,sizeof(id))==h,"IdVariant is the FNV-1a DollMake used");
    }

    // The timing: the first line 0.5..2 s after it is made.
    Talk t{};
    Check(Step(t,0)==Do::nothing,"no doll, no voice");
    Begin(t,-1,1000,0.5f);
    Check(t.group<0 && Step(t,100000)==Do::nothing,"a stock doll: no plugin voice");
    Begin(t,kVoice_nailong,1000,0.0f);
    Check(t.at==1000+kFirstMinMs,"first line 0.5 s at the earliest");
    Begin(t,kVoice_nailong,1000,1.0f);
    Check(t.at==1000+kFirstMaxMs,"first line 2 s at the latest");
    Begin(t,kVoice_nailong,1000,0.5f);
    Check(t.at>1000+kFirstMinMs && t.at<1000+kFirstMaxMs,"first line between");
    Check(Step(t,t.at-1)==Do::nothing && Step(t,t.at)==Do::start,"starts once due");
    // A line not started (no voice, the clips not read yet): picked again the next frame, nothing recorded.
    Check(t.last<0 && !t.playing && Step(t,t.at+16)==Do::start,"a line that could not start is tried again");

    // The lines: never the same twice running in a group of two; a group of one repeats its one.
    std::uint32_t rng=12345u;
    std::uint64_t now=t.at;
    int prev=-1,counts[2]{},lines=0;
    for(int n=0;n<400;++n) {
        if(Step(t,now)!=Do::start){Check(false,"due to start");break;}
        const int line=Line(t,kVoiceClips[kVoice_nailong],Rand01(rng));
        Check(line>=0 && line<2,"a line of the group");
        if(prev>=0 && line==prev)Check(false,"never the same line twice running");
        ++counts[line];prev=line;++lines;
        Started(t,7,line,now,27.0f);
        Check(t.playing && t.voice==7 && t.last==line && t.at==now+27000,"plays its length");
        Check(Step(t,now+26999)==Do::nothing && Step(t,now+27000)==Do::close,"closed as it ends");
        now+=27000;
        Ended(t,now,Rand01(rng));
        Check(!t.playing && t.voice<0 && t.at>=now+kGapMinMs && t.at<=now+kGapMaxMs,"then quiet 4..10 s");
        now=t.at;
    }
    Check(lines==400 && counts[0]==200 && counts[1]==200,"two lines alternate");
    Talk one{};Begin(one,kVoice_tomori,0,0.3f);
    for(int n=0;n<3;++n) {
        Check(Line(one,kVoiceClips[kVoice_tomori],Rand01(rng))==0,"a group of one plays its one again");
        Started(one,3,0,one.at,13.6f);Ended(one,one.at,Rand01(rng));
    }
    // Picks over three lines (a group grown later): every line but the last, evenly.
    Talk three{};three.group=0;three.last=1;
    Check(Line(three,3,0.0f)==0 && Line(three,3,0.49f)==0 && Line(three,3,0.51f)==2 && Line(three,3,1.0f)==2,
          "the last line skipped, the others both reachable");
    Ended(three,0,0.0f);Check(three.at==kGapMinMs,"gap 4 s at the earliest");
    Ended(three,0,1.0f);Check(three.at==kGapMaxMs,"gap 10 s at the latest");

    // The doll gone: the voice playing handed back to close, the talk silent after.
    Talk going{};Begin(going,kVoice_nailong,0,0.0f);Started(going,42,1,going.at,79.0f);
    Check(Stop(going)==42,"the doll gone: its playing voice to close");
    Check(going.group<0 && going.voice<0 && !going.playing && Step(going,1000000)==Do::nothing,"silent after it goes");
    Check(Stop(going)==-1,"stopped twice: nothing more to close");
    Talk quiet{};Begin(quiet,kVoice_tomori,0,0.0f);
    Check(Stop(quiet)==-1,"a doll gone between lines: no voice to close");

    std::printf("doll logic: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
