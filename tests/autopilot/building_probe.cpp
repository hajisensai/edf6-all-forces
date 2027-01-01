#include "building_probe.h"
#include "edf/memory.h"
#include "edf/layout.h"
#include <Windows.h>
#include <atomic>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace autopilot {
namespace {
enum Shot { idle, roof, middle, offsetSupport, warehouse, weakRoof, strongRoof, inspect13, inspect66, inspect1775, inspectGround, pointBlast, pointFrame, containers, inspectContainers, clearContainers, traverse, aisleStart, aisleBefore, aisleFire, aisleAfter, concourseStart, concourseScan };
std::atomic<float> pointXyzR[4]{};
std::atomic<Shot> pending{idle};
std::atomic<ULONGLONG> waitUntil{};
using Player=unsigned char*(*)();
using Blast=bool(*)(void*,const float*,float,float);
using Camera=bool(*)(float*);
using MapRay=float(*)(const float*,const float*,float*);
using Warp=bool(*)(unsigned char*,const float*);
struct Api { Player player; Blast blast; Camera camera; MapRay ray; Warp warp; };
using Byte=const unsigned char;
template<class T> T Read(Byte* p,std::size_t offset) { T value{};std::memcpy(&value,p+offset,sizeof(T));return value; }

// Read the stock draw/physical state on the game thread, independently of the plugin's Fracture result.
// Map's weak SceneObject table and the placement's part mapping are checked afresh on every sample.
unsigned Present(Byte* image,unsigned target,void(*log)(const char*,...) noexcept,float* center=nullptr) {
    Byte* map=Read<Byte*>(image,0x20b2990);
    if(!edf::Readable(map,0x158))return 0;
    Byte* slots=Read<Byte*>(map,0x140);
    const auto count=Read<std::size_t>(map,0x150);
    if(!count || count>0x100000 || !edf::Readable(slots,count*16))return 0;
    for(std::size_t i=0;i<count;++i) {
        Byte* obj=Read<Byte*>(slots,i*16);
        if(!edf::Readable(obj,0x1c0) || Read<Byte*>(obj,0)!=image+0x176b818)continue;
        Byte* pre=Read<Byte*>(obj,0x190);
        if(!edf::Readable(pre,0x328) || Read<unsigned>(pre,0x3c)!=target)continue;
        Byte* ent=Read<Byte*>(obj,0x1b8);
        if(!edf::Readable(ent,0xc))return 0;
        const int n=Read<int>(ent,8);
        Byte* list=ent+Read<int>(ent,4);
        Byte* parts=Read<Byte*>(pre,0x310);
        const auto size=Read<std::size_t>(pre,0x320);
        if(center)std::memcpy(center,obj+0x90,3*sizeof(float));
        log("BUILDTEST binding record=%u expected=%d registered=%zu",target,n,size);
        if(n<=0 || n>4096 || !edf::Readable(list,static_cast<std::size_t>(n)*4) ||
           size>8192 || !edf::Readable(parts,size*0x120))return 0;
        unsigned observed=0;
        for(int k=0;k<n;++k) {
            Byte* ref=list+4*k;
            Byte* descriptor=ref+Read<int>(ref,0);
            if(!edf::Readable(descriptor,1))continue;
            for(std::size_t j=0;j<size;++j) {
                Byte* rec=parts+j*0x120;
                if(Read<Byte*>(rec,0x110)!=descriptor || rec==Read<Byte*>(pre,0x300))continue;
                Byte* group=reinterpret_cast<Byte*(*)(Byte*,Byte*)>(image+0x1594e0)(pre,rec);
                if(!edf::Readable(group,0x90))break;
                int index=Read<int>(rec,0x118);
                if(index<0 || static_cast<std::size_t>(index)>=Read<std::size_t>(group,0x88))break;
                Byte* draw=Read<Byte*>(group,0x78)+static_cast<std::size_t>(index)*0x50;
                if(!edf::Readable(draw,0x50))break;
                // Structure's own live predicate checks the primary body is present in Havok (0x17E7A0).
                const bool body=reinterpret_cast<bool(*)(Byte*)>(image+0x17e7a0)(rec);
                log("BUILDTEST STATE record=%u part=%d drawable=%u collision=%d",target,k,draw[0x24]&1u,body);
                ++observed;
                break;
            }
        }
        return observed;
    }
    return 0;
}

// The driver stages the linker map from the same build as the plugin. Only resolve these two
// named symbols; a command file never supplies an address, position, radius or function name.
Api Resolve(void(*log)(const char*,...) noexcept) {
    HMODULE mod=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    if(!mod){ log("BUILDTEST map: vehicle plugin module missing");return {}; }
    wchar_t filename[MAX_PATH]{};
    DWORD len=GetModuleFileNameW(mod,filename,MAX_PATH);
    if(!len || len>=MAX_PATH){ log("BUILDTEST map: plugin path unavailable");return {}; }
    std::ifstream map(std::filesystem::path(filename).replace_extension(L".map"));
    if(!map){ log("BUILDTEST map: cannot open linker map beside %ls",filename);return {}; }
    const auto base=reinterpret_cast<const unsigned char*>(mod);
    const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    // The mod loader can rebase the live optional header. The linker map's absolute values
    // use the preferred base recorded in the DLL on disk; the loaded address is used for RVAs.
    std::ifstream file(std::filesystem::path(filename),std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 disk{};
    if(!file.read(reinterpret_cast<char*>(&dos),sizeof(dos)) || dos.e_magic!=IMAGE_DOS_SIGNATURE ||
       dos.e_lfanew<=0 || !file.seekg(dos.e_lfanew) ||
       !file.read(reinterpret_cast<char*>(&disk),sizeof(disk)) || disk.Signature!=IMAGE_NT_SIGNATURE ||
       disk.OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
       disk.FileHeader.TimeDateStamp!=pe->FileHeader.TimeDateStamp ||
       disk.OptionalHeader.SizeOfImage!=pe->OptionalHeader.SizeOfImage){
        log("BUILDTEST map: on-disk DLL does not match loaded module");return {};
    }
    std::uintptr_t start=0,stamp=0;
    const char* const symbols[]={"?PlayerHuman@crew@@YAPEAEXZ","?Blast@edf41c@crew@@YA_NPEAXPEBMMM@Z",
                                 "?LastViewProj@crew@@YA_NPEAM@Z","?MapRay@crew@@YAMPEBM0PEAM@Z","?WarpHuman@crew@@YA_NPEAEPEBM@Z"};
    const unsigned char* found[5]{};
    std::string line;
    while(std::getline(map,line)) {
        constexpr char preferred[]=" Preferred load address is ";
        constexpr char timestamp[]=" Timestamp is ";
        if(line.compare(0,sizeof(preferred)-1,preferred)==0) {
            std::from_chars(line.data()+sizeof(preferred)-1,line.data()+line.size(),start,16);
            continue;
        }
        if(line.compare(0,sizeof(timestamp)-1,timestamp)==0) {
            std::from_chars(line.data()+sizeof(timestamp)-1,line.data()+line.size(),stamp,16);
            continue;
        }
        if(!start || line.compare(0,6," 0001:")!=0)continue;
        for(unsigned k=0;k<5;++k) {
            if(found[k] || line.find(symbols[k])==std::string::npos)continue;
            std::istringstream fields(line);
            std::string section,name,type;
            std::uintptr_t va=0;
            fields>>section>>name>>std::hex>>va>>type;
            if(name!=symbols[k] || type!="f" || va<start || va-start>=pe->OptionalHeader.SizeOfImage)continue;
            const auto addr=reinterpret_cast<DWORD64>(base)+(va-start);
            DWORD64 moduleBase=0;
            const auto entry=RtlLookupFunctionEntry(addr,&moduleBase,nullptr);
            if(entry && moduleBase==reinterpret_cast<DWORD64>(mod) && moduleBase+entry->BeginAddress==addr)
                found[k]=reinterpret_cast<const unsigned char*>(addr);
        }
        if(found[0] && found[1] && found[2] && found[3] && found[4])break;
    }
    if(start!=disk.OptionalHeader.ImageBase || stamp!=pe->FileHeader.TimeDateStamp || !found[0] || !found[1]){
        log("BUILDTEST map: base=%llx/%llx stamp=%llx/%lx PlayerHuman=%d Blast=%d",
            static_cast<unsigned long long>(start),static_cast<unsigned long long>(disk.OptionalHeader.ImageBase),
            static_cast<unsigned long long>(stamp),static_cast<unsigned long>(pe->FileHeader.TimeDateStamp),
            found[0]!=nullptr,found[1]!=nullptr);
        return {};
    }
    return {reinterpret_cast<Player>(found[0]),reinterpret_cast<Blast>(found[1]),reinterpret_cast<Camera>(found[2]),
            reinterpret_cast<MapRay>(found[3]),reinterpret_cast<Warp>(found[4])};
}
}

bool ArmBuildingShot(const char* stage) noexcept {
    Shot s=!std::strcmp(stage,"concourse") ? concourseStart : !std::strcmp(stage,"base228all") ? aisleStart : !std::strcmp(stage,"base228") ? containers : !std::strcmp(stage,"roof") ? roof : !std::strcmp(stage,"middle") ? middle :
           !std::strcmp(stage,"offset") ? offsetSupport : !std::strcmp(stage,"state13") ? inspect13 :
           !std::strcmp(stage,"state66") ? inspect66 : !std::strcmp(stage,"warehouse") ? warehouse :
           !std::strcmp(stage,"weakroof") ? weakRoof : !std::strcmp(stage,"strongroof") ? strongRoof :
           !std::strcmp(stage,"state1775") ? inspect1775 : !std::strcmp(stage,"state10992") ? inspectGround : idle;
    Shot empty=idle;
    if(s==containers || s==aisleStart || s==concourseStart)waitUntil.store(GetTickCount64()+60000);
    return s!=idle && pending.compare_exchange_strong(empty,s);
}
bool ArmBuildingPoint(bool blast,float x,float y,float z,float radius) noexcept {
    Shot empty=idle;
    if(pending.load()!=idle)return false;
    pointXyzR[0]=x;pointXyzR[1]=y;pointXyzR[2]=z;pointXyzR[3]=radius;
    return pending.compare_exchange_strong(empty,blast ? pointBlast : pointFrame);
}
bool BuildingShotPending() noexcept { return pending.load()!=idle; }

void BuildingShotStep(int offlineStoryRow,void(*log)(const char*,...) noexcept) noexcept {
    Shot s=pending.exchange(idle);
    if(s==idle)return;
    if(s==concourseStart || s==concourseScan) {
        if(s==concourseStart && offlineStoryRow==-1 && GetTickCount64()<waitUntil.load()){pending.store(s);return;}
        if(offlineStoryRow!=-105){log("BUILDTEST refused outside EDF4.1 M105");return;}
        static unsigned row=0;
        static ULONGLONG start=0;
        static const Api api=Resolve(log);
        if(!api.ray)return;
        if(s==concourseStart){row=0;start=GetTickCount64()+12000;}
        if(!row) {
            const float top[]={1.5f,1.5f,86.8f},bottom[]={1.5f,-1.5f,86.8f};
            float floor[3]{};
            if(!api.player || !api.player() || api.ray(top,bottom,floor)<0) {
                if(GetTickCount64()<waitUntil.load())pending.store(concourseScan);
                else log("BUILDTEST concourse no live floor");
                return;
            }
        }
        if(GetTickCount64()<start){pending.store(concourseScan);return;}
        // Half-metre edges across the central shopping arcade. A hit
        // in either direction is enough, including a one-sided wall.
        for(float height:{.45f,1.2f,2.2f}) {
            char edges[25]{};
            for(int i=0;i<24;++i) {
                const float a[]={-6.f+.5f*i,height,-135.f+.5f*row};
                unsigned mask=0;
                for(int axis:{0,2}) {
                    float b[]={a[0],a[1],a[2]},hit[3]{};
                    b[axis]+=.5f;
                    if(api.ray(a,b,hit)>=0 || api.ray(b,a,hit)>=0)mask|=1u<<axis;
                }
                edges[i]=static_cast<char>('0'+mask);
            }
            log("BUILDTEST concourse row=%u height=%.2f edges=%s",row,height,edges);
        }
        if(++row<560)pending.store(concourseScan);
        return;
    }
    if(s>=aisleStart) {
        // Walk the horizontal one-metre edges in both directions. Only the
        // isolated offline fixture is allowed to fire at these records.
        if(s==aisleStart && offlineStoryRow==-1 && GetTickCount64()<waitUntil.load()){pending.store(s);return;}
        if(offlineStoryRow!=-228){log("BUILDTEST refused outside EDF5 M072_2");return;}
        static const Api api=Resolve(log);
        static float boxes[14][3]{};
        static ULONGLONG next=0;
        static unsigned row=0;
        auto* module=reinterpret_cast<Byte*>(GetModuleHandleW(L"EDF.dll"));
        auto* soldier=api.player ? api.player() : nullptr;
        if(!soldier && s==aisleStart && GetTickCount64()<waitUntil.load()){pending.store(s);return;}
        if(!soldier || !module || !api.ray || !api.blast){log("BUILDTEST aisle unavailable");return;}
        if(s==aisleStart){next=GetTickCount64()+6000;row=0;pending.store(aisleBefore);return;}
        if(GetTickCount64()<next){pending.store(s);return;}
        if(s==aisleFire) {
            const float at[]={boxes[row][0],boxes[row][1]+1.2f,boxes[row][2]};
            if(!api.blast(soldier,at,9.f,1000.f)){log("BUILDTEST aisle blast refused");return;}
            if(++row<14){next=GetTickCount64()+250;pending.store(s);}
            else {next=GetTickCount64()+15000;row=0;pending.store(aisleAfter);}
            return;
        }
        if(!row)for(unsigned k=0;k<14;++k) {
            Present(module,k+104,log,boxes[k]);
            const auto* b=boxes[k];
            if(!(b[0]>95 && b[0]<185 && b[1]>174 && b[1]<176 && b[2]>70 && b[2]<190)) {
                log("BUILDTEST aisle unexpected placement %u %.3f %.3f %.3f",104+k,b[0],b[1],b[2]);return;
            }
            log("BUILDTEST aisle center %u %.3f %.3f %.3f",104+k,b[0],b[1],b[2]);
        }
        char mask[97]{};
        for(int i=0;i<96;++i) {
            unsigned bits=0;
            const float a[]={91.5f+float(i),176.2f,66.5f+float(row)};
            for(int axis:{0,2}) {
                float b[]={a[0],a[1],a[2]},hit[3]{};
                b[axis]+=1.f;
                if(api.ray(a,b,hit)>=0 || api.ray(b,a,hit)>=0)bits|=1u<<axis;
            }
            mask[i]=static_cast<char>('0'+bits);
        }
        log("BUILDTEST aisle pass=%d row=%u edges=%s",s==aisleBefore?0:1,row,mask);
        if(++row<128)pending.store(s);
        else if(s==aisleBefore){row=0;pending.store(aisleFire);}
        else log("BUILDTEST aisle complete");
        return;
    }
    if(s==containers || s==inspectContainers || s==clearContainers || s==traverse) {
        if(s==containers && offlineStoryRow==-1 && GetTickCount64()<waitUntil.load()){pending.store(s);return;}
        if(offlineStoryRow!=-228){log("BUILDTEST refused outside EDF5 M072_2");return;}
        static const Api check=Resolve(log);
        static ULONGLONG after=0;
        if(s!=containers && GetTickCount64()<after){pending.store(s);return;}
        static ULONGLONG readyAt=0;
        static bool placed=false;
        auto* soldier=check.player ? check.player() : nullptr;
        if(s==containers && GetTickCount64()<waitUntil.load()) {
            if(soldier && !readyAt)readyAt=GetTickCount64()+6000;
            if(!soldier || GetTickCount64()<readyAt){pending.store(s);return;}
        }
        if(s==containers && soldier && !placed) {
            const float pos[]={153.f,175.25f,91.f};
            if(!check.warp || !check.warp(soldier,pos)){log("BUILDTEST base228 cannot place observer");return;}
            placed=true;readyAt=GetTickCount64()+5000;pending.store(s);return;
        }
        readyAt=0;placed=false;
        if(!soldier || !check.ray || !check.blast){log("BUILDTEST base228 missing test API soldier=%d ray=%d blast=%d",soldier!=nullptr,check.ray!=nullptr,check.blast!=nullptr);return;}
        static unsigned samples=0;
        if(s==traverse) {
            if(!edf::Readable(soldier,edf::kPosition+12))return;
            const auto* pos=reinterpret_cast<const float*>(soldier+edf::kPosition);
            log("BUILDTEST walk x=%.3f y=%.3f z=%.3f",pos[0],pos[1],pos[2]);
            if(++samples<35){after=GetTickCount64()+1000;pending.store(traverse);}
            return;
        }
        auto* module=reinterpret_cast<Byte*>(GetModuleHandleW(L"EDF.dll"));
        if(!module)return;
        log("BUILDTEST base228 %s",s==containers?"before":s==inspectContainers?"partial":"after");
        for(unsigned record=104;record<=117;++record)Present(module,record,log);
        for(float height:{175.25f,176.2f,176.7f})for(int i=-7;i<=7;++i) {
            const float start[]={155.f+float(i),height,94.f},end[]={start[0],start[1],124.f};
            float hit[3]{};
            const bool blocked=check.ray(start,end,hit)>=0.f;
            log("BUILDTEST base228 x=%.1f blocked=%d z=%.3f height=%.2f",start[0],blocked,hit[2],height);
        }
        if(s==containers) {
            const float at[]={155.f,176.2f,104.8f};
            if(!check.blast(soldier,at,9.f,1000.f)){log("BUILDTEST base228 no blast");return;}
            after=GetTickCount64()+8000;
            pending.store(inspectContainers);
        } else if(s==inspectContainers) {
            // Break both stacked layers in the middle, away from the observer.
            for(int i=0;i<4;++i) {
                const float at[]={155.f,178.f,106.f+float(i)*2.5f};
                if(!check.blast(soldier,at,12.f,8000.f)){log("BUILDTEST base228 incomplete salvo");return;}
            }
            after=GetTickCount64()+13000;
            pending.store(clearContainers);
        } else {
            samples=0;after=0;pending.store(traverse);
        }
        return;
    }
    const bool harbour=s==warehouse || s==inspect1775;
    if(offlineStoryRow!=(harbour ? 109 : 14)){log("BUILDTEST refused outside selected offline test map");return;}
    static const Api api=Resolve(log);
    if(s==pointFrame) {
        // Test-only: where a world point lands in the current view, so a driver can aim at any record.
        float vp[16]{};
        if(api.camera && api.camera(vp)) {
            const float c[]={pointXyzR[0],pointXyzR[1],pointXyzR[2]};
            const auto clip=[&](unsigned k){return c[0]*vp[k]+c[1]*vp[4+k]+c[2]*vp[8+k]+vp[12+k];};
            const float w=clip(3);
            if(w>0.01f)log("BUILDTEST framing record=0 ndc=(%.3f,%.3f)",clip(0)/w,clip(1)/w);
            else log("BUILDTEST framing record=0 behind the camera");
        }
        return;
    }
    if(s==pointBlast) {
        if(!api.blast){log("BUILDTEST refused: no matching linker map");return;}
        auto* player=api.player();
        if(!player){log("BUILDTEST refused: no live local soldier");return;}
        const float p[]={pointXyzR[0],pointXyzR[1],pointXyzR[2]};
        const bool fired=api.blast(player,p,pointXyzR[3],1000.f);
        log("BUILDTEST stage=point real GrenadeBullet01 spawned=%d centre=(%.3f,%.3f,%.3f)",fired,p[0],p[1],p[2]);
        return;
    }
    if(s==inspect13 || s==inspect66 || s==inspect1775 || s==inspectGround) {
        const unsigned record=harbour ? 1775u : s==inspect13 ? 13u : s==inspectGround ? 10992u : 66u;
        if(api.ray && record==13) {
            const float top[]={437.23832f,25.f,182.95084f}, bottom[]={top[0],-5.f,top[2]};
            float hit[3]{};
            if(api.ray(top,bottom,hit)>=0.f)log("BUILDTEST roof-ray record=13 y=%.4f",hit[1]);
        }
        float vp[16]{};
        if(api.camera && api.camera(vp)) {
            const float centres[][3]={{438.77f,8.36f,183.01f},{655.78f,6.05f,549.82f},{1007.45f,9.52f,60.35f},
                                      {-602.3f,0.15f,460.57f}};
            const float* c=centres[harbour ? 2 : s==inspect13 ? 0 : s==inspectGround ? 3 : 1];
            const auto clip=[&](unsigned k){return c[0]*vp[k]+c[1]*vp[4+k]+c[2]*vp[8+k]+vp[12+k];};
            const float w=clip(3);
            if(w>0.01f)log("BUILDTEST framing record=%u ndc=(%.3f,%.3f)",record,clip(0)/w,clip(1)/w);
        }
        auto* img=reinterpret_cast<Byte*>(GetModuleHandleW(L"EDF.dll"));
        const auto count=img ? Present(img,record,log) : 0u;
        log("BUILDTEST snapshot record=%u parts=%u player=%d",record,count,api.player && api.player()!=nullptr);
        return;
    }
    // Resolve once at the first shot, not every frame.
    if(!api.blast){log("BUILDTEST refused: no matching linker map");return;}
    auto* player=api.player();
    if(!player){log("BUILDTEST refused: no live local soldier");return;}
    // NW_DANTI01 MAC record 13, translation (437.17932,-0.000488,183.00984), yaw +90 degrees.
    // The 3m sphere meets only the selected part in this building, as checked on the stock MDBs.
    // Record 66 loses a single eccentric support while two upper parts still touch an edge.
    const float points[][3]={{437.23867f,19.11623f,182.95049f},{436.33235f,10.43751f,174.93864f},
                             {663.8918f,3.1725f,551.2225f},{1011.69287f,15.12717f,45.06772f},
                             {437.23832f,16.34141f,182.95084f},{437.23832f,16.34141f,182.95084f}};
    const float* point=points[static_cast<unsigned>(s)-1];
    bool fired=api.blast(player,point,s==weakRoof ? .5f : 3.f,1000.f);
    log("BUILDTEST stage=%s real GrenadeBullet01 spawned=%d centre=(%.3f,%.3f,%.3f)",
        s==roof ? "roof" : s==middle ? "middle" : harbour ? "warehouse" :
        s==weakRoof ? "weakroof" : s==strongRoof ? "strongroof" : "offset",fired,point[0],point[1],point[2]);
}
}
