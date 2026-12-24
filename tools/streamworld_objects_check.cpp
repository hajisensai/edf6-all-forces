// The stream world objects probe's pure part (src/streamworld_objects_logic.h): the autopilot's request, the grid,
// the fragment read back the way 0x1169B0 / the Preload_Structure ctor read a stock map, and the verdicts.
//   cmake --build build --target streamworld_objects_check && build\streamworld_objects_check.exe
#include "streamworld_objects_logic.h"
#include "../tests/autopilot/probe_args.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <utility>
#include <string>
#include <cwchar>
#include <vector>

namespace {
int failures=0,checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
std::int32_t I32(const unsigned char* b,std::size_t at) { std::int32_t v;std::memcpy(&v,b+at,4);return v; }
float F32(const unsigned char* b,std::size_t at) { float v;std::memcpy(&v,b+at,4);return v; }
// A relative field the game's way: 0 is null.
const unsigned char* Rel(const unsigned char* base,const unsigned char* field) {
    const std::int32_t r=I32(field,0);
    return r ? base+r : nullptr;
}
bool WideIs(const unsigned char* p,const wchar_t* s) {
    if(!p)return false;
    for(std::size_t i=0;;++i) {
        wchar_t c;
        std::memcpy(&c,p+2*i,2);
        if(c!=s[i])return false;
        if(!c)return true;
    }
}
}  // namespace

int main() {
    using namespace swobj;
    const char* why="";
    Request r;
    Check(ParseRequest("",r,&why) && r.n==4 && r.d==200.0f && r.modelA && r.modelB && r.thread==Thread::kBoth,"empty: the defaults");
    Check(std::strcmp(r.stemB,"ksm_ym_parkbridge01")==0 && r.pack[0]==0,"the default model b, no extra pack");
    Check(ParseRequest("pack=EDF6SWPK_PARKBRIDGE",r,&why) && std::strcmp(r.pack,"EDF6SWPK_PARKBRIDGE")==0,"the extra pack's name");
    Check(!ParseRequest("pack=../x",r,&why) && !ParseRequest("pack=a.b",r,&why),"a pack name with other characters");
    Check(ParseRequest("pack=P cycles=20",r,&why) && r.cycles==20,"the pack cycles");
    Check(ParseRequest("pack=P",r,&why) && r.cycles==0,"no cycles by default");
    Check(!ParseRequest("cycles=51",r,&why) && !ParseRequest("cycles=-1",r,&why) && !ParseRequest("cycles=2.5",r,&why),
          "cycles is a whole 0..50");
    {
        Settle s;
        bool settled=false;
        for(int i=0;i<kSettleSamples-1;++i)settled=s.Feed(9000.0,1700.0) || settled;
        Check(!settled,"settle: not before the window is full");
        Check(s.Feed(9000.0,1700.0),"settle: a full window of flat samples settles");
        Settle load;
        int at=-1;
        for(int i=0;i<60 && at<0;++i) {
            const double p=i<20 ? 7500.0+90.0*i : 9300.0+(i%2 ? 1.5 : -1.5);   // the load, then flat with jitter
            if(load.Feed(p,1700.0))at=i;
        }
        Check(at==19+kSettleSamples,"settle: the first full window after the load (jitter under the span) settles");
        Settle drift;
        bool drifted=false;
        for(int i=0;i<60;++i)drifted=drift.Feed(9000.0+0.5*i,1700.0) || drifted;
        Check(!drifted,"settle: a steady 0.5 MB/s drift (5 MB over the window) never settles");
        Settle heap;
        bool heapMoved=false;
        for(int i=0;i<60;++i)heapMoved=heap.Feed(9000.0,1700.0-(i%10==0 ? 6.0 : 0.0)) || heapMoved;
        Check(!heapMoved,"settle: the heap moving 6 MB inside every window keeps it unsettled");
    }
    Check(ParseRequest(" n=9 d=150 models=b thread=worker dur=20 dmg=5000 r=4 spacing=30 b=com_kk_largevision01 ",r,&why),"the full request");
    Check(r.n==9 && r.d==150.0f && !r.modelA && r.modelB && r.thread==Thread::kWorker && r.durability==20.0f && r.damage==5000.0f &&
          r.radius==4.0f && r.spacing==30.0f && std::strcmp(r.stemB,"com_kk_largevision01")==0,"every field read");
    {   // the orientation row
        Request q;
        Check(ParseRequest("models=b row=a_0@0,b_1@30,c_2,a_0@-90 shot=1",q,&why) && q.rowCount==4 && q.n==4 && q.shot,"a row of four, shot");
        Check(std::strcmp(q.rowStem[1],"b_1")==0 && q.rowYaw[1]==30.0f && q.rowYaw[2]==0.0f && q.rowYaw[3]==-90.0f,"the row's stems and yaws");
        Check(!ParseRequest("row=a,,b",q,&why) && !ParseRequest("row=a,",q,&why) && !ParseRequest("row=A",q,&why),"an empty or bad row stem");
        Check(!ParseRequest("row=a@",q,&why) && !ParseRequest("row=a@400",q,&why) && !ParseRequest("row=a@x",q,&why),"a bad row yaw");
        Check(ParseRequest("models=b row=a_0@30#6,b_1#2,c_2@-90,d_3#16",q,&why) && q.rowCount==4 && q.rowParts[0]==6 && q.rowYaw[0]==30.0f &&
              q.rowParts[1]==2 && q.rowYaw[1]==0.0f && q.rowParts[2]==0 && q.rowYaw[2]==-90.0f && q.rowParts[3]==16 &&
              std::strcmp(q.rowStem[0],"a_0")==0 && std::strcmp(q.rowStem[1],"b_1")==0,"a row's part counts");
        Check(ParseRequest("b=x_1 bparts=7",q,&why) && q.stemBParts==7 && !ParseRequest("bparts=0",q,&why) && !ParseRequest("bparts=17",q,&why) &&
              !ParseRequest("bparts=x",q,&why),"model b's part count");
        Check(!ParseRequest("models=b row=a#0",q,&why) && !ParseRequest("models=b row=a#17",q,&why) && !ParseRequest("models=b row=a#x",q,&why) &&
              !ParseRequest("models=b row=a#",q,&why) && !ParseRequest("models=b row=a#2.5",q,&why),"a bad part count");
        Check(!ParseRequest("row=a,b,c,d,e,f,g",q,&why),"a row over six");
        Check(!ParseRequest("models=a row=a",q,&why),"a row without model b");
        Check(!ParseRequest("shot=1",q,&why) && !ParseRequest("row=a shot=2",q,&why),"shot needs a row, and is 0 or 1");
        Check(ParseRequest("",q,&why) && q.hitY==3.0f && q.radius==8.0f && q.storeyRadius>=3.0f &&
              q.storeyHitY+q.storeyRadius<3.0f && q.storeyHitY+q.storeyRadius>0.0f,
              "the storey hit by default: a building-breaking blast (3 m and more) whose top stays in a 3 m storey");
        Check(ParseRequest("sr=3 sy=-10",q,&why) && q.storeyRadius==3.0f && q.storeyHitY==-10.0f && q.radius==8.0f && q.hitY==3.0f &&
              !ParseRequest("sr=2.9",q,&why) && !ParseRequest("sr=101",q,&why) && !ParseRequest("sy=-11",q,&why) &&
              !ParseRequest("sy=201",q,&why) && !ParseRequest("sy=x",q,&why) && !ParseRequest("hity=1",q,&why),
              "the storey hit's keys: sr 3..100 m, sy -10..200 m, apart from r");
        {
            // The probe's storeys file (tools/swobj_pack.py storeys_file): "SWST", version, count, then stem[48] + bytes + blob.
            const auto file=[](std::initializer_list<std::pair<const char*,std::string>> models,std::uint32_t version=kStoreysVersion) {
                std::string b("SWST",4);
                const auto u32=[&](std::uint32_t v){b.append(reinterpret_cast<const char*>(&v),4);};
                u32(version);
                u32(static_cast<std::uint32_t>(models.size()));
                for(const auto& m:models) {
                    std::string name(m.first);
                    name.resize(kStemMax,'\0');
                    b+=name;
                    u32(static_cast<std::uint32_t>(m.second.size()));
                    b+=m.second;
                }
                return b;
            };
            const auto find=[](const std::string& b,const char* stem,std::string* blob=nullptr) {
                std::size_t at=0;
                std::uint32_t bytes=0;
                const Storeys f=FindStoreys(reinterpret_cast<const unsigned char*>(b.data()),b.size(),stem,at,bytes);
                if(f==Storeys::kFound && blob)*blob=b.substr(at,bytes);
                return f;
            };
            const std::string two=file({{"a_0","AAAA"},{"b_1",std::string("BB\0B",4)}});
            std::string blob;
            Check(find(two,"b_1",&blob)==Storeys::kFound && blob==std::string("BB\0B",4),"storeys: a model's structure found");
            Check(find(two,"a_0",&blob)==Storeys::kFound && blob=="AAAA" && find(two,"c_2")==Storeys::kNone && find(two,"a")==Storeys::kNone,
                  "storeys: the stem matched whole, none for another");
            Check(find(file({}),"a_0")==Storeys::kNone,"storeys: an empty file names none");
            Check(find(file({{"a_0","AAAA"}},2),"a_0")==Storeys::kBad && find("SWSX"+two.substr(4),"a_0")==Storeys::kBad,
                  "storeys: another version or magic is malformed");
            Check(find(two.substr(0,two.size()-1),"a_0")==Storeys::kBad && find(two+"x","a_0")==Storeys::kBad,
                  "storeys: a short or a long file is malformed (even with the stem found first)");
            std::string unterminated=two;
            std::fill_n(unterminated.begin()+12,kStemMax,'s');
            Check(find(unterminated,"b_1")==Storeys::kBad,"storeys: a stem without its NUL is malformed");
            std::string huge=file({{"a_0","AAAA"}});
            const std::uint32_t big=0xFFFFFFF0u;
            std::memcpy(&huge[12+kStemMax],&big,4);
            Check(find(huge,"a_0")==Storeys::kBad,"storeys: a size past the file is malformed");
            Check(kBurstShots==3 && kBurstMs[0]==500 && kBurstMs[1]==1000 && kBurstMs[2]==2000 && std::strcmp(kBurstLabels[2],"hit20")==0,
                  "the burst: 0.5 / 1 / 2 s after the hit (pylib/building_shots.py BURST)");
        }
        // The request chain offline: the runner's command line (tests/autopilot/streamworld_objects_run.py --row sample
        // --shots, 2026-12-14: 206 bytes of arguments, cut at 159 by the autopilot's old buffers and refused) through the
        // autopilot's hand-over (probe_args.h) into the plugin's parse.
        static const char kRowLine[]="probe swobj n=4 d=200 models=ab thread=both b=edf6bldpk_sample_0000 "
            "row=edf6bldpk_sample_0000@0#6,edf6bldpk_sample_0001@30#2,edf6bldpk_sample_0002@0#7,edf6bldpk_sample_0000@90#6 "
            "spacing=70 shot=1 sy=-0.5 sr=3.2 pack=EDF6BLDPK_SAMPLE cycles=0";
        char args[autopilot::kProbeArgsMax];
        Check(autopilot::ProbeArgs(kRowLine,"swobj",args,sizeof(args)) && std::strncmp(args,"n=4 ",4)==0 &&
              std::strlen(args)==std::strlen(kRowLine)-12,"the row line's arguments handed over whole");
        Request c;
        Check(ParseRequest(args,c,&why) && c.rowCount==4 && c.shot && c.spacing==70.0f && std::strcmp(c.pack,"EDF6BLDPK_SAMPLE")==0 &&
              std::strcmp(c.rowStem[3],"edf6bldpk_sample_0000")==0 && c.rowYaw[3]==90.0f && c.rowParts[2]==7 && c.storeyHitY==-0.5f &&
              c.storeyRadius==3.2f && c.radius==8.0f,"the row line parsed by the plugin");
        char small[160];
        Check(!autopilot::ProbeArgs(kRowLine,"swobj",small,sizeof(small)) && small[0]==0,"too long for the buffer: not handed over cut");
        Check(!autopilot::ProbeArgs("probe swobjx n=4",  "swobj",args,sizeof(args)) && !autopilot::ProbeArgs("probes swobj",
              "swobj",args,sizeof(args)),"another probe's name is not this one");
        Check(autopilot::ProbeArgs("probe  swobj",  "swobj",args,sizeof(args)) && args[0]==0,"no arguments: an empty request");
        // The longest request a row can make (six stems of the longest, every yaw 4 characters, every other key) fits.
        std::string longest="probe swobj n=16 d=200 models=ab thread=worker dur=100000 dmg=100000 r=10 sr=10.5 sy=-10.5 spacing=100 shot=1 "
                            "b=" + std::string(39,'s') + " bparts=16 pack=" + std::string(39,'P') + " cycles=50 row=";
        for(int i=0;i<kMostRow;++i)longest+=(i ? "," : "")+std::string(39,'s')+"@-360#16";
        Check(longest.size()<autopilot::kProbeArgsMax && autopilot::ProbeArgs(longest.c_str(),"swobj",args,sizeof(args)),
              "the longest row request fits the hand-over");
        Check(RowOffset(0,4,70.0f)==-105.0f && RowOffset(3,4,70.0f)==105.0f && RowOffset(0,1,70.0f)==0.0f,"the row along +x, centred");
        float m[16];
        const float pos[3]={1.0f,2.0f,3.0f};
        PlaceMatrix(90.0f,pos,m);
        // row vectors: local +x -> world -z (north), local +z -> world +x
        Check(std::fabs(m[0])<1e-6f && std::fabs(m[2]+1.0f)<1e-6f && std::fabs(m[8]-1.0f)<1e-6f && std::fabs(m[10])<1e-6f && m[5]==1.0f,
              "yaw 90: +x turns to -z (counter-clockwise from above), +z to +x");
        Check(m[12]==1.0f && m[13]==2.0f && m[14]==3.0f && m[15]==1.0f,"the translation row");
        // 0x1169B0's composition with x = z = 0 (its rows written out): the same matrix
        const float a=0.7f,cb=std::cos(a),sb=std::sin(a);
        PlaceMatrix(a*180.0f/3.14159265358979f,pos,m);
        Check(std::fabs(m[0]-cb)<1e-5f && std::fabs(m[2]+sb)<1e-5f && std::fabs(m[8]-sb)<1e-5f && std::fabs(m[10]-cb)<1e-5f,"the stock record's yaw");
        float eye[3],look[3];
        ShotView(pos,eye,look);
        Check(eye[0]==1.0f && eye[2]>pos[2] && eye[1]>look[1] && look[0]==1.0f && look[2]==3.0f,"the shot looks north and down, x level");
        Check(SurveyChar(false,3.0f)=='.' && SurveyChar(true,-2.0f)=='0' && SurveyChar(true,9.4f)=='9' && SurveyChar(true,21.0f)=='L' &&
              SurveyChar(true,61.0f)=='z' && SurveyChar(true,300.0f)=='z',"the survey's height characters");
    }
    Request keep;
    keep.n=7;
    Check(!ParseRequest("n=0",keep,&why) && keep.n==7,"n=0 refused, the request untouched");
    Check(!ParseRequest("n=17",r,&why) && !ParseRequest("n=2.5",r,&why),"n out of range or not whole");
    Check(!ParseRequest("d=10",r,&why) && !ParseRequest("d=nan",r,&why),"d out of range");
    Check(!ParseRequest("models=c",r,&why) && !ParseRequest("models=aa",r,&why),"models other than a / b");
    Check(!ParseRequest("thread=gpu",r,&why),"an unknown thread");
    Check(!ParseRequest("b=../x",r,&why) && !ParseRequest("b=Abc",r,&why),"a stem with other characters");
    Check(!ParseRequest("x=1",r,&why) && !ParseRequest("n",r,&why) && !ParseRequest("n=",r,&why) && !ParseRequest(nullptr,r,&why),
          "an unknown key, no '=', an empty value, no text");
    Check(RoundOnWorker(Thread::kBoth,0) && !RoundOnWorker(Thread::kBoth,1) && RoundOnWorker(Thread::kWorker,1) &&
          !RoundOnWorker(Thread::kGame,0),"which round the worker builds");

    float x=0.0f,z=0.0f,sx=0.0f,sz=0.0f;
    for(int i=0;i<4;++i){GridPoint(i,4,60.0f,&x,&z);sx+=x;sz+=z;}
    GridPoint(0,4,60.0f,&x,&z);
    Check(x==-30.0f && z==-30.0f && sx==0.0f && sz==0.0f,"4 on a 2x2 grid, centred");
    GridPoint(0,1,60.0f,&x,&z);
    Check(x==0.0f && z==0.0f,"1 at the centre");
    GridPoint(4,5,10.0f,&x,&z);
    Check(x==0.0f && z==5.0f,"5: three columns, the fifth in the middle of row 1");
    Check(LocalIndex(209,3)==212 && ExternalId(3)==0x40000003u,"the record numbers");

    // The fragment, read back as 0x1169B0 and the Preload_Structure ctor read a map.
    FragmentIn in;
    for(std::size_t i=0;i<kRecordSize;++i)in.record[i]=0x5A;   // a stock record: everything but the GUID replaced
    for(std::size_t i=0;i<kDefSize;++i)in.def[i]=static_cast<unsigned char>(i);
    std::memcpy(in.defName,L"ksm_ym_parkbridge01.mosb",sizeof L"ksm_ym_parkbridge01.mosb");
    in.type=1;
    in.durability=50.0f;
    in.pos[0]=10.0f;in.pos[1]=-2.0f;in.pos[2]=300.0f;
    in.local=209+5;
    StemNames("ksm_ym_parkbridge01",in.part);
    in.part.v4[0]=0.5f;
    std::vector<unsigned char> buf(kFragmentMost);
    const std::uintptr_t at=0x7FF000000000ull;
    in.sgo=at-0x1000;   // the stock def's SGO, 4 KB below
    FragmentOut out;
    Check(BuildFragment(buf.data(),buf.size(),at,in,out),"the fragment builds");
    const unsigned char* const b=buf.data();
    const unsigned char* const mapb=b+out.mapb;
    const unsigned char* const rec=mapb+I32(mapb,kMapbRecords)+static_cast<std::size_t>(in.local)*kRecordSize;
    Check(rec==b+out.record,"mapb +0x20 + local * 0x48 is the record");
    const unsigned char* const def=Rel(rec,rec+kRecDef);
    Check(def==b+out.def,"the record's def");
    Check(I32(def,kDefType)==1 && F32(def,kDefDurability)==50.0f,"type and durability rewritten");
    Check(WideIs(Rel(def+kDefName,def+kDefName),L"ksm_ym_parkbridge01.mosb"),"the def name, relative to its field");
    Check(at+out.def+kDefSgo+static_cast<std::uintptr_t>(static_cast<std::intptr_t>(I32(def,kDefSgo)))==in.sgo,"the SGO, relative to its field");
    Check(def[8]==8 && def[0x10]==0x10 && def[0x1C]==0x1C,"the rest of the def copied");
    Check(F32(rec,kRecPos)==10.0f && F32(rec,kRecPos+4)==-2.0f && F32(rec,kRecPos+8)==300.0f,"the position");
    Check(F32(rec,kRecRot)==0.0f && F32(rec,kRecRot+4)==0.0f && F32(rec,kRecRot+8)==0.0f && I32(rec,kRecChildCount)==0 &&
          I32(rec,kRecChildren)==0,"no rotation, no child list");
    {
        FragmentIn turned=in;
        turned.yaw=30.0f;
        std::vector<unsigned char> b2(kFragmentMost);
        FragmentOut o2;
        Check(BuildFragment(b2.data(),b2.size(),at,turned,o2) && F32(b2.data()+o2.record,kRecRot+4)==30.0f &&
              F32(b2.data()+o2.record,kRecRot)==0.0f && F32(b2.data()+o2.record,kRecRot+8)==0.0f,"the yaw at record +0x14");
    }
    Check(rec[kRecGuid]==0x5A && rec[kRecordSize-1]==0x5A,"the GUID kept");
    const unsigned char* const mapo=b+out.mapo;
    const unsigned char* const entry=mapo+I32(mapo,kMapoEntries)+static_cast<std::size_t>(in.local)*kEntrySize;
    Check(entry==b+out.entry,"mapo +8 + local * 0x1C is the entry");
    Check(I32(entry,kEntryPartCount)==1 && I32(entry,0x10)==0 && I32(entry,0x14)==0 && I32(entry,0x18)==0,"one part, no other links");
    const unsigned char* const array=Rel(entry,entry+kEntryParts);
    const unsigned char* const part=array+I32(array,0);
    Check(part==b+out.part,"the part through its pointer array");
    Check(WideIs(Rel(part,part+4),L"ksm_ym_parkbridge01.hkt") && WideIs(Rel(part,part+0x14),L"ksm_ym_parkbridge01_hk.mdb") &&
          WideIs(Rel(part,part+0x18),L"ksm_ym_parkbridge01_hk.hkt") && WideIs(Rel(part,part+0x20),L"ksm_ym_parkbridge01.mdb") &&
          WideIs(Rel(part,part+0x28),L"ksm_ym_parkbridge01_lod.mdb"),"the part names, relative to the part");
    Check(I32(part,0x30)==0 && F32(part,kPartF2C)==0.0f && F32(part,kPartF24)==-1.0f,"no lod2, the stock floats");
    const unsigned char* const v4=Rel(part,part+kPartVec4);
    const unsigned char* const v3=Rel(part,part+kPartVec3);
    Check(v3 && v4 && F32(v4,0)==0.5f && F32(v3,0)==0.0f,"the vectors");
    Check(out.size<=buf.size() && reinterpret_cast<std::uintptr_t>(v4)%4==0,"within the buffer");
    {   // a generated building: one part a slab, `<stem>_sK`, no LOD
        FragmentIn many=in;
        many.partCount=7;
        for(int k=0;k<7;++k) {
            SlabNames("edf6bldpk_sample_0002",k,many.PartAt(k));
            many.PartAt(k).kind=k;
            many.PartAt(k).v3[2]=16.0f;
            many.PartAt(k).v4[0]=0.25f*static_cast<float>(k);
        }
        std::vector<unsigned char> bm(kFragmentMost);
        FragmentOut om;
        Check(BuildFragment(bm.data(),bm.size(),at,many,om),"the seven-part fragment builds");
        const unsigned char* const e=bm.data()+om.mapo+I32(bm.data()+om.mapo,kMapoEntries)+static_cast<std::size_t>(many.local)*kEntrySize;
        Check(I32(e,kEntryPartCount)==7,"seven parts");
        const unsigned char* const arr=Rel(e,e+kEntryParts);
        bool ok=true;
        for(int k=0;k<7;++k) {
            const unsigned char* const pk=arr+4*k+I32(arr,4*static_cast<std::size_t>(k));
            char want[64];
            std::snprintf(want,sizeof want,"edf6bldpk_sample_0002_s%d.mdb",k);
            wchar_t wide[64];
            for(std::size_t i=0;i<=std::strlen(want);++i)wide[i]=static_cast<wchar_t>(want[i]);
            const unsigned char* const v4k=Rel(pk,pk+kPartVec4);
            const unsigned char* const v3k=Rel(pk,pk+kPartVec3);
            ok=ok && I32(pk,kPartKind)==k && WideIs(Rel(pk,pk+0x20),wide) && I32(pk,0x28)==0 && I32(pk,0x30)==0 &&
               F32(v4k,0)==0.25f*static_cast<float>(k) && F32(v3k,8)==16.0f && v4k<bm.data()+bm.size();
        }
        Check(ok,"each part: its kind, its slab names (no LOD), its own vectors");
        many.partCount=kMostParts+1;
        Check(!BuildFragment(bm.data(),bm.size(),at,many,om),"more parts than kMostParts refused");
        many.partCount=kMostParts;
        Check(BuildFragment(bm.data(),bm.size(),at,many,om) && om.size<=bm.size(),"kMostParts parts fit kFragmentMost");
    }
    in.sgo=at+0x100000000ull;
    Check(!BuildFragment(buf.data(),buf.size(),at,in,out),"an SGO past +-2 GB refused");
    in.sgo=0;
    Check(BuildFragment(buf.data(),buf.size(),at,in,out) && I32(buf.data()+out.def,kDefSgo)==0,"no SGO: the field 0");
    Check(!BuildFragment(buf.data(),64,at,in,out),"a short buffer refused");

    // The verdicts.
    ModelStats m[2];
    Check(std::strcmp(VerdictU1(m[1]),"skipped")==0 && std::strcmp(VerdictU2(m,2,Thread::kBoth),"no_run")==0 &&
          std::strcmp(VerdictU3(m,2),"no_run")==0 && std::strcmp(VerdictU4(m,2),"no_damage_run")==0,"nothing ran");
    for(ModelStats& s:m) {
        s.asked=true;
        for(RoundStats& rs:s.round) {
            rs.ran=true;rs.asked=rs.built=rs.placed=rs.attached=rs.rayDown=rs.rayAcross=rs.umbra=rs.expired=4;
            rs.bodies0=100;rs.bodiesSpawned=104;rs.bodiesDeleted=104;rs.bodiesReleased=100;rs.raysAfterRelease=0;
            rs.ownAttached=4;rs.ownLeft=0;rs.releaseRemoved=4;
        }
        s.damaged=true;s.hpBefore=50.0f;s.hpAfter=0.0f;s.destroyed=true;s.stockDestroyedBefore=s.stockDestroyedAfter=3;
    }
    m[1].lookupHkt=true;
    Check(std::strcmp(VerdictU1(m[1]),"yes")==0,"u1 yes");
    m[1].lookupHkt=false;
    Check(std::strcmp(VerdictU1(m[1]),"yes_after_build")==0,"u1 the Preload loaded it");
    m[1].round[0].rayDown=0;
    Check(std::strcmp(VerdictU1(m[1]),"render_only")==0,"u1 no collision");
    m[1].round[0].rayDown=4;
    Check(std::strcmp(VerdictU2(m,2,Thread::kBoth),"worker")==0 && std::strcmp(VerdictU2(m,2,Thread::kGame),"game")==0,"u2");
    m[0].round[0].built=3;
    Check(std::strcmp(VerdictU2(m,2,Thread::kBoth),"worker_short")==0,"u2 a worker round short");
    m[0].round[0].built=4;
    Check(std::strcmp(VerdictU3(m,2),"clean")==0,"u3 clean");
    m[0].round[1].bodiesSpawned=180;m[0].round[1].bodiesReleased=135;   // debris and the battle: not the probe's
    Check(std::strcmp(VerdictU3(m,2),"clean")==0,"u3 the scene's count moving is not a leak");
    m[0].round[1].ownAttached=8;
    Check(std::strcmp(VerdictU3(m,2),"doubled")==0,"u3 the respawn attaches more");
    m[0].round[1].ownAttached=4;
    m[0].round[1].ownLeft=1;
    Check(std::strcmp(VerdictU3(m,2),"bodies_left")==0,"u3 an own body still in the world");
    m[0].round[1].ownLeft=0;
    m[0].round[0].ownLeft=-1;
    Check(std::strcmp(VerdictU3(m,2),"no_run")==0,"u3 the own bodies not counted");
    m[0].round[0].ownLeft=0;
    m[0].round[0].ownAttached=0;
    Check(std::strcmp(VerdictU3(m,2),"own_uncounted")==0,"u3 an own count below the placed buildings: no verdict");
    m[0].round[0].ownAttached=4;
    m[0].round[0].raysAfterRelease=1;
    Check(std::strcmp(VerdictU3(m,2),"ray_left")==0,"u3 a ray still hits");
    m[0].round[0].raysAfterRelease=RaysLeft(1,true,true);
    Check(std::strcmp(VerdictU3(m,2),"clean")==0,"u3 the ray on what the hit building 0 broke into is no leak");
    Check(RaysLeft(1,false,true)==1 && RaysLeft(1,true,false)==1 && RaysLeft(2,true,true)==1,"u3 any other building's ray is");
    m[0].round[0].raysAfterRelease=0;
    m[0].round[0].expired=3;
    Check(std::strcmp(VerdictU3(m,2),"not_expired")==0,"u3 an object not gone");
    m[0].round[0].expired=4;
    Check(std::strcmp(VerdictU4(m,2),"safe")==0,"u4 safe");
    m[1].stockDestroyedAfter=4;
    Check(std::strcmp(VerdictU4(m,2),"stock_hit")==0,"u4 a stock object went with it");
    m[1].stockDestroyedAfter=3;
    m[1].runtimeParts=2;
    Check(std::strcmp(VerdictU4(m,2),"runtime_took_it")==0,"u4 the runtime took it");
    m[1].storeys=6;m[1].runtimeParts=6;
    Check(std::strcmp(VerdictU4(m,2),"safe")==0,"u4 registered with the storey collapse: the runtime's to take");
    m[1].runtimeParts=0;
    Check(std::strcmp(VerdictU4(m,2),"runtime_missed_it")==0,"u4 registered, the runtime does not have it");
    m[1].storeys=0;
    m[1].notInPack=true;
    Check(std::strcmp(VerdictU1(m[1]),"not_in_pack")==0 && std::strcmp(VerdictU3(m,2),"clean")==0 &&
          std::strcmp(VerdictU4(m,2),"safe")==0,"u1 not in the pack; u3 / u4 on model a alone");
    m[1].packAsked=true;
    Check(std::strcmp(VerdictU1(m[1]),"pack_not_open")==0,"u1 the extra pack asked for did not open");
    m[1].packOpen=true;
    Check(std::strcmp(VerdictU1(m[1]),"not_in_pack")==0,"u1 the extra pack open, the model still in no pack");
    {
        Part p;
        StemNames("ksm_ym_parkbridge01",p);
        Need need[kMostNeeds];
        const int k=PreloadNeeds(p,need);
        Check(k==3 && need[0].name==3 && need[0].type==Res::kModel && need[1].name==4 && need[1].type==Res::kModel &&
              need[2].name==0 && need[2].type==Res::kCollision && std::wcscmp(p.names[need[1].name],L"ksm_ym_parkbridge01_lod.mdb")==0,
              "the Preload's lookups: model, LOD, collision");
        p.names[4][0]=0;
        Check(PreloadNeeds(p,need)==2,"no LOD name: none asked");
    }
    Check(std::strcmp(VerdictU5(true),"safe")==0 && std::strcmp(VerdictU5(false),"no_end")==0,"u5");

    std::printf("streamworld_objects_check: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
