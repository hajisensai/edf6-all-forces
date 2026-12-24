// The mission's player point as the game's own lookup finds it (src/mission_point.h), over RMPA files laid out here as the
// lookup reads them, in a private EDF.dll mapping; and the first packs asked for round it, not round the world's middle.
#include "../src/streamworld_props_logic.h"   // before Windows.h: std::min in its headers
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
