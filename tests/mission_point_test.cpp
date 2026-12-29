// The mission's player point as the game's own lookup finds it (src/mission_point.h), over RMPA files laid out here as the
// lookup reads them, in a private EDF.dll mapping; and the first packs asked for round it, not round the world's middle.
#include "../src/streamworld_props_logic.h"   // before Windows.h: std::min in its headers
#include "../src/streamworld_point.h"
#include "../src/streamworld_spare.h"
#include "../src/mission_point.h"
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace crew { unsigned char* image=nullptr; }

namespace {
using crew::image;
int checks=0,failed=0;
void Check(bool ok,const char* what) { ++checks;if(!ok){++failed;std::printf("FAIL %s\n",what);} }
struct Point { const wchar_t* name; float x,y,z; };
// One group, one set, its points: the counts and offsets 0x6F7FE0 goes by (each offset from its own record).
std::vector<unsigned char> File(const std::vector<Point>& points) {
    constexpr std::size_t kGroup=0x40,kSet=kGroup+0x14,kFirst=kSet+0x14,kRow=0x34;
    std::vector<unsigned char> b(kFirst+points.size()*kRow);
    const auto put=[&b](std::size_t at,auto v){std::memcpy(b.data()+at,&v,sizeof v);};
    put(0x20,1);put(0x24,static_cast<int>(kGroup));
    put(kGroup+0xC,1);put(kGroup+0x10,static_cast<int>(kSet-kGroup));
    put(kSet+0xC,static_cast<int>(points.size()));put(kSet+0x10,static_cast<int>(kFirst-kSet));
    for(std::size_t i=0;i<points.size();++i) {
        const std::size_t row=kFirst+i*kRow,name=b.size();
        put(row+4,points[i].x);put(row+8,points[i].y);put(row+0xC,points[i].z);put(row+0x28,static_cast<int>(name-row));
        const auto* const s=reinterpret_cast<const unsigned char*>(points[i].name);
        b.insert(b.end(),s,s+(wcslen(points[i].name)+1)*sizeof(wchar_t));
    }
    return b;
}
struct Data { void* pad[3]; const unsigned char* file; };   // the file at +0x18
struct Node { Node* next; Node* prev; void* handle; const Data* data; };
// The private mapping does not resolve imports. Both stock matrix helpers
// use the same four math imports as tests/camera_frame_native_test.cpp.
bool PointMath() {
    const auto bind=[](unsigned thunk,unsigned slot,float(*fn)(float),float(*atan)(float,float)=nullptr) {
        std::int32_t offset=0;
        std::memcpy(&offset,image+thunk+2,sizeof offset);
        if(image[thunk]!=0xFF || image[thunk+1]!=0x25 || std::int64_t(thunk)+6+offset!=slot)return false;
        DWORD old=0;
        if(!VirtualProtect(image+slot,sizeof fn,PAGE_READWRITE,&old))return false;
        if(fn)std::memcpy(image+slot,&fn,sizeof fn);
        else std::memcpy(image+slot,&atan,sizeof atan);
        DWORD ignored=0;
        return VirtualProtect(image+slot,sizeof fn,old,&ignored)!=0;
    };
    return bind(0x12DA90C,0x1756450,nullptr,[](float y,float x){return std::atan2(y,x);}) &&
           bind(0x12DA8BE,0x1756438,[](float v){return std::sqrt(v);}) &&
           bind(0x12DA8B8,0x1756408,[](float v){return std::sin(v);}) &&
           bind(0x12DA8B2,0x1756400,[](float v){return std::cos(v);});
}
void Poses(const void* mission,const void* other) {
    namespace spoint=crew::streamworld::point;
    const auto origin=spoint::Origin(-49152,12288);
    for(const auto& creator:spoint::kCreation) {
        const auto* code=image+creator.call;
        Check(spoint::Caller(image,code+5)==creator.actor,"verified single-actor creation matrix");
        Check(spoint::Caller(image,code+4)==spoint::Actor::none,"unrelated caller kept native");
        unsigned char bytes[14]{};
        for(unsigned k=0;k<sizeof bytes;++k) {
            std::memcpy(bytes,code-5,sizeof bytes);
            bytes[k]^=1;
            Check(!spoint::Verified(creator,bytes+5),"changed address, target or result check refused");
        }
    }
    Check(origin && !spoint::Origin(0,0) && !spoint::Origin(999,0),"whole-block origin");
    const std::wstring name=L"player",absent=L"absent";
    for(unsigned i=0;i<2;++i) {
        const auto* entry=image+spoint::kEntry[i];
        if(std::memcmp(entry,spoint::kHead[i],sizeof spoint::kHead[i])) {Check(false,"stock matrix signature");continue;}
        const auto call=reinterpret_cast<bool(__fastcall*)(const void*,float*,const void*)>(entry);
        alignas(16) float stock[16]{},shifted[16]{};
        Check(!call(mission,stock,&absent),"unknown name");
        Check(call(mission,stock,&name) && stock[12]==68 && stock[13]==2.01f && stock[14]==-168,"stock pose");
        for(const double elevation:{-174.125,252.416,1.25,0.}) {
            std::memcpy(shifted,stock,sizeof stock);
            Check(spoint::Seat(shifted,stock[12],stock[14],elevation) &&
                  shifted[13]==float(stock[13]+elevation) && shifted[12]==stock[12] && shifted[14]==stock[14] &&
                  !std::memcmp(shifted,stock,12*sizeof(float)) && shifted[15]==stock[15],"terrain preserves orientation and authored height");
        }
        std::memcpy(shifted,stock,sizeof stock);
        Check(!spoint::Seat(shifted,0,0,32768.) && !spoint::Seat(shifted,0,0,NAN) &&
              !spoint::Seat(shifted,300000,0,1.) && !std::memcmp(shifted,stock,sizeof stock),"invalid terrain keeps pose intact");
        spoint::Local(origin,mission,other,shifted);
        spoint::Local(0,mission,mission,shifted);
        Check(std::memcmp(shifted,stock,sizeof stock)==0,"other point lists and unshifted matrices stay unchanged");
        spoint::Local(origin,mission,mission,shifted);
        Check(std::memcmp(shifted,stock,12*sizeof(float))==0 && shifted[12]==68+49152 && shifted[13]==stock[13] &&
              shifted[14]==-168-12288 && shifted[15]==stock[15],"only horizontal translation changes");
        // Include a repeated destination (world expansion without a
        // lateral move), a late arrival, a reverse traversal and home.
        for(const double x:{36864.,56320.,90112.,121856.,121856.,90112.,56320.,-32768.,0.}) {
            const double z=x==0. ? 0. : -10240.;
            Check(call(mission,shifted,&name),"subsequent wave obtains a fresh pose");
            spoint::Local(spoint::Origin(x,z),mission,mission,shifted);
            Check(shifted[12]+x==stock[12] && shifted[14]+z==stock[14] && shifted[13]==stock[13] &&
                  !std::memcmp(stock,shifted,12*sizeof(float)),"absolute script point survives repeated shifts, return and retry");
        }
        Check(call(mission,shifted,&name) && std::memcmp(shifted,stock,sizeof stock)==0,"raw point is intact on return");
    }
}
void DistanceEvents() {
    for(const auto& target:crew::streamworld::spare::code)
        Check(std::memcmp(image+target.entry,target.head,sizeof target.head)==0,"native independent heightfield constructor profile");
    namespace spoint=crew::streamworld::point;
    const auto* code=image+spoint::kDistanceEntry;
    if(std::memcmp(code,spoint::kDistanceHead,sizeof spoint::kDistanceHead) ||
       reinterpret_cast<const void* const*>(image+spoint::kDistanceTable)[2]!=code) {
        Check(false,"distance factor native profile");return;
    }
    const auto call=reinterpret_cast<unsigned(__fastcall*)(const unsigned char*)>(code);
    alignas(16) unsigned char actor[0xB0]{},factor[0x70]{};
    struct Block {void* vtable=nullptr;int strong=1,weak=1;} ctrl;
    struct Ref {const void* object;Block* block;} ref{actor,&ctrl};
    const auto put=[](unsigned char* data,unsigned at,auto v){std::memcpy(data+at,&v,sizeof v);};
    put(factor,0x20,&ref);put(factor,0x30,std::size_t{1});
    put(factor,0x50,101.f);put(factor,0x58,-53.f);put(factor,0x60,5.f);
    unsigned char original[sizeof factor];
    std::memcpy(original,factor,sizeof factor);
    for(const double x:{0.,49152.,56320.,90112.,121856.,121856.,56320.,-32768.,0.})for(const double z:{0.,-10240.,24576.}) {
        const auto origin=spoint::Origin(x,z);
        put(actor,0x90,static_cast<float>(101.-x+3.));
        put(actor,0x98,static_cast<float>(-53.-z+4.));
        Check(spoint::Distance(origin,factor,call)==1,"exactly on the point-distance threshold");
        if(origin)Check(call(factor)==0,"raw local coordinates miss a shifted RMPA point");
        put(actor,0x98,static_cast<float>(-53.-z+4.5));
        Check(spoint::Distance(origin,factor,call)==0,"beyond the original radius");
        Check(ctrl.strong==1 && ctrl.weak==1 && !std::memcmp(factor,original,sizeof factor),
              "evaluation preserves ownership and the persistent event");
    }
    ctrl.strong=0;
    Check(spoint::Distance(spoint::Origin(1024,0),factor,call)==3,"expired actor uses the native result");
    put(factor,0x10,1u);
    Check(spoint::Distance(spoint::Origin(1024,0),factor,[&](const void* p){return p==factor ? 1u : 0u;})==1,
          "object-to-object mode uses the original factor");
}
}  // namespace

int wmain(int argc,wchar_t** argv) {
    namespace sp=crew::swprops;
    if(argc!=2 || !argv[1][0] || GetFileAttributesW(argv[1])==INVALID_FILE_ATTRIBUTES){std::puts("SKIP: supported EDF.dll required");return 77;}
    HMODULE module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    if(!module){std::puts("FAIL: private native image mapping");return 1;}
    image=reinterpret_cast<unsigned char*>(module);
    const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46){std::puts("SKIP: supported EDF.dll required");return 77;}
    unsigned char mgr[0x60]={};
    unsigned char* none=nullptr;
    unsigned char* here=mgr;
    DWORD old=0;
    if(!VirtualProtect(image+crew::missionpoint::kMissionMgr,sizeof here,PAGE_READWRITE,&old)){std::puts("FAIL: the mapping");return 1;}
    const auto set=[](unsigned char* m){std::memcpy(image+crew::missionpoint::kMissionMgr,&m,sizeof m);};

    float at[3]={};
    set(none);
    Check(!crew::missionpoint::Player(at),"no MissionMgr");
    set(here);
    Check(!crew::missionpoint::Player(at),"no list yet");
    Node end{&end,&end,nullptr,nullptr};
    const Node* head=&end;
    std::memcpy(mgr+crew::missionpoint::kPoints,&head,sizeof head);
    Check(!crew::missionpoint::Player(at),"no file");

    // The map's own points first, then the mission's (honmoku's start: edf5campaign/places.json).
    const auto map=File({{L"play",1,2,3},{L"player_2",4,5,6}}),mission=File({{L"a1",7,8,9},{L"player",68.0f,2.01f,-168.0f}});
    const Data mapData{{},map.data()},missionData{{},mission.data()};
    Node second{&end,nullptr,nullptr,&missionData},first{&second,&end,nullptr,&mapData};
    second.prev=&first;end.next=&first;end.prev=&second;
    Check(crew::missionpoint::Player(at) && at[0]==68.0f && at[1]==2.01f && at[2]==-168.0f,"a place's start");
    if(nt->OptionalHeader.SizeOfImage==0x22CE000 && PointMath()) {
        Poses(mgr+crew::missionpoint::kPoints,&end);
        DistanceEvents();
    }
    else Check(false,"supported point matrix math");
    std::vector<sp::sw::BlockKey> start,middle;
    sp::PrefetchBlocks(at[0],at[2],0.0,0.0,sp::LeadParams{},start);
    sp::PrefetchBlocks(0.0,0.0,0.0,0.0,sp::LeadParams{},middle);
    Check(!start.empty() && start[0]==sp::sw::BlockOf(at[0],at[2]),"the player's own block is asked first");
    Check(start!=middle && middle[0]!=start[0],"not what the world's middle asks");
    const auto range=File({{L"プレイヤー",-252.0f,0.7f,225.0f}});
    const Data rangeData{{},range.data()};
    second.data=&rangeData;
    Check(crew::missionpoint::Player(at) && at[0]==-252.0f && at[2]==225.0f,"the range's start");
    second.data=&mapData;
    Check(!crew::missionpoint::Player(at),"neither name");
    std::printf("mission_point_test: %d checks, %d failed\n",checks,failed);
    return failed ? 1 : 0;
}
