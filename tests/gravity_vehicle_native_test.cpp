// A vehicle put beside a building whole (src/gravity.cpp VehicleBox, ShiftVehicle) by the supported EDF.dll's own body functions, mapped
// WITHOUT its entry point, with every gate of ObjectUpdateMT cut into it first as the game has them (object_update_mt.cpp): run 24 of
// 2026-12-24, a signature read over the gate at 0x6ED6C5 and no vehicle was ever moved. The bodies are the game's: the tank's 22 and the
// helicopter's 8, their places and their shapes' boxes as VEHICLE403_TANK.SHKT and RAGDOLL_V506_HELI.SHKT have them (pylib/shkt_check.py),
// all their records dynamic and in the world, as CarBase's setup 0x663A70 leaves them. The Havok world behind them is the one stand-in.
// A character by its controller too (Round, PutAt): an ant's ball by the game's own 0x6DB060, from the ground and from a wall it clings to.
// Never attaches to the game, writes no file. Run: gravity_vehicle_native_test <EDF.dll>.
#include "../src/object_update_mt_logic.h"   // first: its own names are the later headers' globals
#include "../src/gravity.cpp"
#include "../src/body_box.cpp"

#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <vector>

namespace crew {
unsigned char* image=nullptr;
Config config{};
PluginBody plugins=PluginBody::none;
const Config& Cfg() noexcept { return config; }
void Log(const char* f,...) noexcept {
    va_list a;
    va_start(a,f);
    std::vprintf(f,a);
    std::puts("");
    va_end(a);
}
PluginBody BodyOf(const void*) noexcept { return plugins; }
// Of the rest of gravity.cpp (what it grabs, throws and hits), nothing is called here.
int strays=0;
bool ImpactDamage(const unsigned char*,const float*,float,float,const unsigned char*) noexcept { ++strays;return false; }
bool VisitEnemiesOf(int,EnemyVisitor,void*) noexcept { ++strays;return false; }
bool VisitLockPoints(EnemyVisitor,void*) noexcept { ++strays;return false; }
float GameStep(ULONGLONG) noexcept { ++strays;return 0.0f; }
float LayerRay(const float*,const float*,std::uint32_t,float*,std::uint32_t*) noexcept { ++strays;return 0.0f; }
float MapRay(const float*,const float*,float*) noexcept { ++strays;return 0.0f; }
float SoldierKg(const unsigned char*) noexcept { ++strays;return 0.0f; }
ULONGLONG GameMs() noexcept { ++strays;return 0; }
}  // namespace crew

namespace {
namespace g=crew::gravity;
namespace omt=crew::objmt;
using crew::image;
using edf::At;
using edf::Put;
int checks=0,failures=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}

// One body of the stand-in world: what the game's functions read of it (0x11B14A0: +0x54, 0x11B15B0: +0x30, 0x11B15E0: +0x78).
struct Part { const char* name; float at[3],lo[3],hi[3]; };
struct Shape { unsigned char head[0x18]{},type=0,rest[7]{}; float lo[3]{},hi[3]{}; };
struct alignas(16) Data { unsigned char bytes[0x100]{}; };
struct alignas(16) Body { unsigned char bytes[0x120]{}; };
alignas(16) unsigned char havok[0x200]{},wrap[0x200]{},holder[0x200]{};   // *(EDF+0x20B2958), *(body+0x100), its hknp world
struct World {
    std::vector<Data> data;
    std::vector<Shape> shape;
    std::vector<bool> in;
    int moves=0;
} world;
int __fastcall InSlot(void*,std::uint32_t id) { return world.in[id] ? 1 : 0; }
void* __fastcall DataSlot(void*,std::uint32_t id) { return world.data[id].bytes; }
void __fastcall MoveSlot(void*,std::uint32_t id,const double* to,int) {
    float* const at=reinterpret_cast<float*>(world.data[id].bytes+0x30);
    for(int i=0;i<3;++i)at[i]=static_cast<float>(to[i]);
    ++world.moves;
}
void __fastcall Aabb(const void* shape,const void* transform,float* out) {
    const auto& s=*static_cast<const Shape*>(shape);
    const float* const m=static_cast<const float*>(transform);      // its three axes, its place
    for(int i=0;i<3;++i) {
        float mid=m[12+i],half=0;
        for(int c=0;c<3;++c){mid+=m[c*4+i]*(s.lo[c]+s.hi[c])*0.5f;half+=std::fabs(m[c*4+i])*(s.hi[c]-s.lo[c])*0.5f;}
        out[i]=mid-half;out[4+i]=mid+half;
    }
}

const Part kTank[]={
    {"body",{0.00f,0.00f,0.00f},{-2.02f,0.41f,-2.86f},{2.02f,1.69f,4.72f}},
    {"cannon_main",{0.00f,1.42f,0.00f},{-1.52f,1.42f,-1.64f},{1.52f,2.43f,1.38f}},
    {"cannon",{0.00f,2.11f,-1.38f},{-1.63f,1.68f,-3.06f},{1.63f,3.03f,7.72f}},
    {"cannon_sub_cylinder",{0.00f,1.45f,1.07f},{-0.15f,1.42f,1.01f},{0.15f,2.62f,1.79f}},
    {"MachineGun_A_roll",{1.03f,2.11f,0.00f},{0.80f,2.10f,-0.29f},{1.33f,2.63f,0.18f}},
    {"MachineGun_A_aim",{1.03f,2.48f,0.03f},{0.83f,2.35f,-0.76f},{1.23f,2.85f,2.51f}},
    {"MachineGun_B_roll",{-1.03f,2.11f,0.00f},{-1.33f,2.10f,-0.29f},{-0.80f,2.63f,0.18f}},
    {"MachineGun_B_aim",{-1.03f,2.48f,0.03f},{-1.23f,2.35f,-0.77f},{-0.83f,2.85f,2.51f}},
    {"tire_moveA_l",{1.46f,0.42f,3.52f},{1.16f,0.06f,3.16f},{1.72f,0.78f,3.88f}},
    {"tire_moveA_r",{-1.46f,0.42f,3.52f},{-1.72f,0.06f,3.16f},{-1.16f,0.78f,3.88f}},
    {"tire_moveB_l",{1.46f,0.42f,2.69f},{1.16f,0.06f,2.33f},{1.72f,0.78f,3.05f}},
    {"tire_moveB_r",{-1.46f,0.42f,2.69f},{-1.72f,0.06f,2.33f},{-1.16f,0.78f,3.05f}},
    {"tire_moveC_l",{1.46f,0.42f,1.82f},{1.16f,0.06f,1.46f},{1.72f,0.78f,2.18f}},
    {"tire_moveC_r",{-1.46f,0.42f,1.82f},{-1.72f,0.06f,1.46f},{-1.16f,0.78f,2.18f}},
    {"tire_moveD_l",{1.46f,0.42f,0.93f},{1.16f,0.06f,0.57f},{1.72f,0.78f,1.29f}},
    {"tire_moveD_r",{-1.46f,0.42f,0.93f},{-1.72f,0.06f,0.57f},{-1.16f,0.78f,1.29f}},
    {"tire_moveE_l",{1.46f,0.42f,-0.01f},{1.16f,0.06f,-0.37f},{1.72f,0.78f,0.35f}},
    {"tire_moveE_r",{-1.46f,0.42f,-0.01f},{-1.72f,0.06f,-0.37f},{-1.16f,0.78f,0.35f}},
    {"tire_moveF_l",{1.46f,0.42f,-0.87f},{1.16f,0.06f,-1.23f},{1.72f,0.78f,-0.51f}},
    {"tire_moveF_r",{-1.46f,0.42f,-0.87f},{-1.72f,0.06f,-1.23f},{-1.16f,0.78f,-0.51f}},
    {"tire_moveG_l",{1.46f,0.42f,-1.68f},{1.16f,0.06f,-2.04f},{1.72f,0.78f,-1.32f}},
    {"tire_moveG_r",{-1.46f,0.42f,-1.68f},{-1.72f,0.06f,-2.04f},{-1.16f,0.78f,-1.32f}}};
const Part kHeli[]={
    {"body",{0.00f,1.64f,0.00f},{-2.76f,-0.06f,-8.05f},{2.76f,3.59f,4.17f}},
    {"rearWheelSus",{0.00f,0.29f,-7.25f},{-0.07f,0.00f,-7.44f},{0.06f,0.62f,-7.10f}},
    {"rotor",{0.00f,3.20f,0.00f},{-0.96f,2.71f,-0.96f},{0.96f,3.49f,0.96f}},
    {"bend_roterA",{0.00f,3.20f,0.52f},{-0.59f,3.18f,0.94f},{0.12f,3.22f,5.27f}},
    {"bend_roterB",{-0.52f,3.20f,0.00f},{-5.27f,3.18f,-0.59f},{-0.94f,3.22f,0.12f}},
    {"bend_roterC",{0.00f,3.20f,-0.52f},{-0.12f,3.18f,-5.27f},{0.59f,3.22f,-0.94f}},
    {"bend_roterD",{0.52f,3.20f,0.00f},{0.94f,3.18f,-0.12f},{5.27f,3.22f,0.59f}},
    {"tailRotor",{0.44f,3.28f,-7.15f},{0.20f,2.12f,-8.31f},{0.49f,4.44f,-5.99f}}};
constexpr unsigned kTankVtable=0x17D8FA0,kHeliVtable=0x17DB238,kHumanoidVtable=0x17C4D70;

// A vehicle of the class `vtable` made of `parts` standing at `place`.
struct Vehicle {
    alignas(16) unsigned char o[0x2400]{};
    std::vector<unsigned char> records;
    std::vector<Body> bodies;
    Vehicle(unsigned vtable,const Part* parts,std::size_t n,const float* place) : records(n*0xC0),bodies(n+1) {
        Put<const void*>(o,0,image+vtable);
        Put<const void*>(o,0x1320+0x78,records.data());
        Put<std::uint64_t>(o,0x1320+0x88,n);
        for(int i=0;i<3;++i)Put<float>(o,0x90+4*static_cast<std::size_t>(i),place[i]);
        world.data.assign(n+1,Data{});world.shape.assign(n+1,Shape{});world.in.assign(n+1,true);world.moves=0;
        for(std::size_t i=0;i<=n;++i) {   // the last: a helicopter's flight body, its hull's
            const Part& p=parts[i<n ? i : 0];
            unsigned char* const b=bodies[i].bytes;
            Put<std::uint32_t>(b,0xF0,static_cast<std::uint32_t>(i));
            Put<const void*>(b,0x100,wrap);
            for(std::size_t k=0;k<3;++k)Put<float>(world.data[i].bytes,k*0x14,1.0f);
            for(int k=0;k<3;++k) {
                Put<float>(world.data[i].bytes,0x30+4*static_cast<std::size_t>(k),place[k]+p.at[k]);
                world.shape[i].lo[k]=p.lo[k]-p.at[k];
                world.shape[i].hi[k]=p.hi[k]-p.at[k];
            }
            Put<const void*>(world.data[i].bytes,0x78,&world.shape[i]);
            if(i<n){Put<std::uint32_t>(records.data(),i*0xC0+0x9C,4);Put<const void*>(records.data(),i*0xC0+0x50,b);}
        }
    }
    void Mode(std::size_t i,int motion) { Put<std::uint32_t>(world.data[i].bytes,0x54,motion==1 ? 4u : motion==0 ? 1u : 0u); }
    void Turn(const float* place,float yaw) {        // all of it round its own place
        const float c=std::cos(yaw),s=std::sin(yaw);
        for(std::size_t i=0;i<bodies.size();++i) {
            float* const m=reinterpret_cast<float*>(world.data[i].bytes);
            for(int k=0;k<4;++k) {
                const float x=m[k*4]-(k==3 ? place[0] : 0),z=m[k*4+2]-(k==3 ? place[2] : 0);
                m[k*4]=c*x+s*z+(k==3 ? place[0] : 0);m[k*4+2]=c*z-s*x+(k==3 ? place[2] : 0);
            }
        }
    }
    float Where(std::size_t i,int k) const { return At<float>(world.data[i].bytes,0x30+4*static_cast<std::size_t>(k)); }
};
// An ant (GiantAnt) with its cling controller's ball, `turn` its controller's quaternion: its up is that of what it stands on.
struct Ant {
    alignas(16) unsigned char o[0x2400]{};
    Body body;
    unsigned char* const ctrl=o+0xE00;
    Ant(const float* place,const float* turn,float radius) {
        Put<const void*>(o,0,image+0x17BB798);
        world.data.assign(1,Data{});world.shape.assign(1,Shape{});world.in.assign(1,true);world.moves=0;
        Put<const void*>(body.bytes,0x100,wrap);
        Put<const void*>(world.data[0].bytes,0x78,&world.shape[0]);
        Put<const void*>(ctrl,0x10,body.bytes);
        Put<float>(ctrl,0xB0,radius);
        std::memcpy(ctrl+0x40,turn,16);
        for(std::size_t k=0;k<3;++k){Put<float>(world.data[0].bytes,k*0x14,1.0f);Put<float>(world.data[0].bytes,0x30+4*k,place[k]);}
    }
    float Centre(std::size_t k) const { return At<float>(world.data[0].bytes,0x30+4*k); }
};
constexpr unsigned kRows=32;
void* poseHandles[kRows]{};
std::uint32_t currentIds[kRows]{};
int __fastcall ValidId(void*,std::uint32_t id) {
    const unsigned slot=id&0xFFFFFF;
    return slot<kRows && id==currentIds[slot] ? 1 : 0;
}
void* __fastcall BodyProp(void*,std::uint32_t id,unsigned key,unsigned length) {
    return key==0x8001 && length==8 && ValidId(nullptr,id) ? &poseHandles[id&0xFFFFFF] : nullptr;
}

void PoseReader(const float* place) {
    constexpr unsigned n=static_cast<unsigned>(std::size(kTank));
    Vehicle v(kTankVtable,kTank,n,place);
    alignas(16) unsigned char worldData[0x200]{},records[kRows][0xB0]{},motions[kRows][0x80]{};
    Put<const void*>(wrap,0x58,worldData);
    Put<const void*>(worldData,0x20,image+g::kPoseReader);
    Put<const void*>(worldData,0x38,records);
    Put<unsigned>(worldData,0x40,n);
    Put<const void*>(worldData,0x178,motions);
    Put<unsigned>(worldData,0x180,n);
    Check(g::poseMassReady,"original motion type, mass and both read slots verified");
    for(unsigned i=0;i<n;++i) {
        poseHandles[i]=v.bodies[i].bytes;
        currentIds[i]=0xA1000000u+i;
        Put<unsigned>(poseHandles[i],0xF0,currentIds[i]);
        Put<unsigned>(records[i],0x50,currentIds[i]);
        Put<unsigned>(records[i],0x54,2u);
        Put<unsigned>(records[i],0x80,i);
        Put<float>(records[i],0x30,100.f+static_cast<float>(i));
        Put<float>(motions[i],0x60,200.f+static_cast<float>(i));
    }
    const auto saved=_mm_getcsr();
    for(const auto csr:{0x1F80u,0x9FC0u,0x3F80u}) {
        _mm_setcsr(csr);
        unsigned mismatch=0;
        for(unsigned first=0;first<65536;first+=4) {
            alignas(16) std::uint32_t bits[4]{};
            alignas(16) float scalar[4],packed[4];
            for(unsigned i=0;i<4;++i) {
                const auto half=static_cast<std::uint16_t>(first+i);
                Put<std::uint16_t>(motions[i],0x46,half);
                bits[i]=static_cast<unsigned>(half)<<16;
                scalar[i]=g::MassOf(poseHandles[i]);
            }
            _mm_store_ps(packed,g::PoseMass4(_mm_castsi128_ps(_mm_load_si128(reinterpret_cast<const __m128i*>(bits)))));
            for(unsigned i=0;i<4;++i)mismatch+=std::memcmp(scalar+i,packed+i,sizeof(float))!=0;
        }
        Check(!mismatch,"all 65,536 inverse masses match the original wrapper bit for bit");
        if(mismatch)std::printf("  %u mismatches for MXCSR %X\n",mismatch,csr);
    }
    _mm_setcsr(saved);
    for(unsigned i=0;i<n;++i) {
        Put<std::uint16_t>(motions[i],0x46,0x3F80);
        Put<unsigned>(records[i],0x54,i==0 ? 1u : i==1 ? 6u : 2u);
    }
    for(unsigned i:{0u,1u,3u,7u})Put<std::uint16_t>(motions[i],0x46,0x3B80);
    Put<std::uint16_t>(motions[2],0x46,0x7FC1);
    Put<std::uint16_t>(motions[8],0x46,0);
    for(unsigned size=4;size<=n;++size) {
        std::uint32_t selected=0;
        Check(g::PoseAnchor(poseHandles,static_cast<int>(size),selected) && selected==currentIds[3],
              "dynamic body order, tails, invalid mass and ties preserve the full id");
    }
    g::RawState raw;
    Check(g::RawBody(v.o,&raw) && raw.havePos && raw.haveVel && raw.pos[0]==103.f && raw.vel[0]==203.f,
          "team watcher reads position and velocity through the complete id");
    Put<float>(motions[3],0x60,NAN);
    Check(g::RawBody(v.o,&raw) && raw.haveVel && std::isnan(raw.vel[0]),"non-finite velocities still reach NaN watch");
    Put<float>(motions[3],0x60,203.f);
    currentIds[3]+=0x01000000;
    Put<unsigned>(records[3],0x50,currentIds[3]);
    std::uint32_t selected=0;
    Check(!g::PoseAnchor(poseHandles,n,selected) && !g::RawBody(v.o,&raw),
          "reused index cannot substitute a different generation");
    Put<unsigned>(poseHandles[3],0xF0,currentIds[3]);
    Check(g::PoseAnchor(poseHandles,n,selected) && selected==currentIds[3],"replacement resolves with its own complete id");
    Put<unsigned>(records[3],0x80,n);
    Check(!g::PoseAnchor(poseHandles,n,selected),"out of range motion refused before reading it");
    Put<unsigned>(records[3],0x80,3u);
    Put<const void*>(worldData,0x20,At<const void*>(holder,0x20));
    Check(!g::PoseAnchor(poseHandles,n,selected),"foreign world reader retains its wrappers");
    Put<const void*>(worldData,0x20,image+g::kPoseReader);
    std::array<double,5> before{},after{};
    unsigned seen=0;
    for(unsigned round=0;round<5;++round)for(unsigned pass=0;pass<2;++pass) {
        const bool fast=((round+pass)&1)!=0;
        g::poseMassReady=fast;
        const auto start=std::chrono::steady_clock::now();
        for(unsigned i=0;i<4000;++i)
            seen+=g::RawBody(v.o,&raw) && raw.havePos && raw.haveVel && raw.pos[0]==103.f && raw.vel[0]==203.f;
        (fast ? after : before)[round]=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count()/4000.;
    }
    Check(seen==40000,"every pose returned the same sample before and after batching");
    g::poseMassReady=true;
    std::sort(before.begin(),before.end());std::sort(after.begin(),after.end());
    std::printf("pose reader: full 22-body tank %.1f -> %.1f ns (median of five)\n",before[2],after[2]);
    Put<const void*>(wrap,0x58,holder);
}

bool Same(float a,float b) { return std::fabs(a-b)<0.005f; }
bool Is(const char* why,const char* part) { return why && std::strstr(why,part); }
}  // namespace

int main(int argc,char** argv) {
    if(argc<2 || GetFileAttributesA(argv[1])==INVALID_FILE_ATTRIBUTES) {
        std::puts("SKIP: pass the supported EDF.dll path for the native checks");
        return 77;
    }
    image=edf::IdentifyImage(LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
    if(!image){std::puts("FAIL: not the supported EDF.dll");return 1;}
    static std::uint32_t pending=0;
    for(const auto& s:omt::kGateSites) {
        unsigned char cave[omt::kCaveMax];
        const std::size_t n=omt::BuildGateCave(cave,sizeof cave,&pending,s.src,static_cast<std::uint32_t>(s.gate),&InSlot,s.bytes,s.size,image+s.site+s.size);
        Check(n && edf::RedirectToCode(image+s.site,s.bytes,s.size,cave,n,edf::Branch::kJump),"a gate cut in as the game has it");
    }
    Check(crew::InstallBodyBox() && g::Install(),"the operations go in after the gates");

    // the stand-in world
    static const void* reads[0x20]{};
    static const void* writes[0x20]{};
    static int none[32];
    for(int& i:none)i=-1;
    reads[0x68/8]=reinterpret_cast<const void*>(&ValidId);reads[0xE8/8]=reinterpret_cast<const void*>(&BodyProp);
    reads[0x70/8]=reinterpret_cast<const void*>(&InSlot);reads[0x80/8]=reinterpret_cast<const void*>(&DataSlot);
    writes[0x90/8]=reinterpret_cast<const void*>(&MoveSlot);
    Put<const void*>(holder,0x18,writes);Put<const void*>(holder,0x20,reads);
    Put<const void*>(holder,0x138,none);
    Put<const void*>(wrap,0x58,holder);
    Put<const void*>(havok,0x68,holder);
    static unsigned char shapes[0x100]{};
    Put<const void*>(shapes,0x18,reinterpret_cast<const void*>(&Aabb));
    DWORD old=0;
    for(const auto& [rva,to]:{std::pair<unsigned,const void*>{0x20B2958,havok},{0x20F1930,shapes}}) {
        VirtualProtect(image+rva,8,PAGE_READWRITE,&old);
        Put<const void*>(image,rva,to);
    }

    const float place[3]={100.0f,5.0f,-200.0f},by[3]={20.0f,0.25f,-3.0f};
    float mid[3]{},half[3]{};
    const char* why=nullptr;
    constexpr std::size_t kTankParts=std::size(kTank),kHeliParts=std::size(kHeli);
    {   // run 24's tank
        Vehicle v(kTankVtable,kTank,kTankParts,place);
        Check(g::VehicleBox(v.o,mid,half,&why),"the tank's box");
        Check(Same(half[0],2.02f) && Same(half[1],1.485f) && Same(half[2],5.39f) && Same(mid[0],100.0f) && Same(mid[1],6.545f) && Same(mid[2],-197.67f),
              "round all of it: tracks, hull and barrel");
        float girth=0,tall=0;
        Check(g::VehicleGirth(v.o,&girth,&tall) && Same(girth,2.02f) && Same(tall,2.97f),"what it goes through lengthways");
        v.Turn(place,0.7f);
        Check(g::VehicleBox(v.o,mid,half,&why) && half[0]>4.5f && g::VehicleGirth(v.o,&girth,&tall) && Same(girth,2.02f) && Same(tall,2.97f),"no wider for standing askew");
        v.Turn(place,-0.7f);
        Check(g::VehicleBox(v.o,mid,half,&why) && Same(half[0],2.02f),"and turned back");
        Check(g::ShiftVehicle(v.o,by,&why) && world.moves==static_cast<int>(kTankParts),"moved, each of its 22 bodies once");
        bool all=true;
        for(std::size_t i=0;i<kTankParts;++i)for(int k=0;k<3;++k)all=all && Same(v.Where(i,k),place[k]+kTank[i].at[k]+by[k]);
        Check(all,"all by the same, the joints between them as they were");
        const float was=mid[0];
        Check(g::VehicleBox(v.o,mid,half,&why) && Same(mid[0],was+20.0f),"and read back there");
    }
    {   // a body its bones drive, one missing, one out of the world
        Vehicle v(kTankVtable,kTank,kTankParts,place);
        v.Mode(4,1);
        Put<const void*>(v.records.data(),5*0xC0+0x50,nullptr);
        world.in[6]=false;
        Check(g::ShiftVehicle(v.o,by,&why) && world.moves==static_cast<int>(kTankParts)-3 && Same(v.Where(4,0),place[0]+kTank[4].at[0]) &&
              Same(v.Where(6,0),place[0]+kTank[6].at[0]) && Same(v.Where(7,0),place[0]+kTank[7].at[0]+by[0]),"those are left, the rest go");
    }
    const auto refused=[&](Vehicle& v,const char* part,const char* what) {
        why=nullptr;
        const int before=world.moves;
        Check(!g::ShiftVehicle(v.o,by,&why) && Is(why,part) && world.moves==before,what);
        if(!Is(why,part))std::printf("  why: %s\n",why ? why : "(none)");
    };
    {
        Vehicle v(kTankVtable,kTank,kTankParts,place);
        for(std::size_t i=0;i<=kTankParts;++i)world.in[i]=false;
        refused(v,"in the world","none in the world: not moved, and says so");
        Check(!g::VehicleBox(v.o,mid,half,&why) && Is(why,"in the world"),"no box of it either");
        for(std::size_t i=0;i<=kTankParts;++i){world.in[i]=true;v.Mode(i,1);}
        refused(v,"bones","all of them driven by its bones");
        for(std::size_t i=0;i<=kTankParts;++i)v.Mode(i,2);
        Put<float>(world.data[3].bytes,0x34,NAN);
        refused(v,"nowhere","one body with no place: none is moved");
    }
    {
        Vehicle v(kTankVtable,kTank,kTankParts,place);
        v.o[0x2E8]=1;
        refused(v,"wreck","a wreck");
        v.o[0x2E8]=0;
        crew::plugins=crew::PluginBody::jet;
        refused(v,"plugin","a plugin's aircraft");
        crew::plugins=crew::PluginBody::none;
        Put<std::uint64_t>(v.o,0x1320+0x88,0);
        refused(v,"records","no records");
        Put<const void*>(v.o,0,image+0x17CDF28);
        refused(v,"not a vehicle","a Ranger");
    }
    {   // a helicopter: its flight body apart, its parts driven by its bones
        Vehicle v(kHeliVtable,kHeli,kHeliParts,place);
        for(std::size_t i=0;i<kHeliParts;++i)v.Mode(i,1);
        Put<const void*>(v.o,0x1650,v.bodies[kHeliParts].bytes);
        Check(g::VehicleBox(v.o,mid,half,&why) && Same(half[0],5.27f) && Same(half[2],6.79f),"its rotor's reach and its tail");
        Check(g::ShiftVehicle(v.o,by,&why) && world.moves==static_cast<int>(kHeliParts)+1 && Same(v.Where(kHeliParts,0),place[0]+by[0]) &&
              Same(v.Where(7,2),place[2]+kHeli[7].at[2]+by[2]),"the flight body and the parts");
        Check(Same(At<float>(v.o,0x90),120.0f) && Same(At<float>(v.o,0x98),-203.0f),"and its place, as its own clamp writes it");
    }
    {   // run 25's ant: 2 m of ball, on the ground, on a wall (its up along x) and under a ceiling: over the point it is put at each time
        const float turns[3][4]={{0,0,0,1},{0,0,-0.70710678f,0.70710678f},{1,0,0,0}},feet[3]={150.0f,7.0f,-90.0f};
        for(const auto& turn:turns) {
            Ant a(place,turn,2.0f);
            g::Target t;
            g::RawState raw{};
            Put<float>(a.ctrl,0x80,5.25f);
            Check(g::RawBody(a.o,&raw) && raw.havePos && raw.haveVel && Same(raw.pos[1],place[1]) && Same(raw.vel[0],5.25f),
                  "the NaN watcher reads the ant's body and its airborne controller speed");
            Put<float>(a.ctrl,0x80,0.0f);
            float middle[3]{},radius=0.0f,tall=0.0f;
            Check(g::TargetOf(a.o,0xFFFFFF,&t) && t.kind==g::Kind::cling && g::Round(t,middle,&radius,&tall) && radius==2.0f && tall==2.0f && Same(middle[0],place[0]) &&
                  Same(middle[1],place[1]),"an ant's ball: where it is and how big");
            Check(g::PutAt(t,feet) && Same(a.Centre(0),150.0f) && Same(a.Centre(1),9.0f) && Same(a.Centre(2),-90.0f),"put with its ball over the point, whatever it clung to");
            if(!Same(a.Centre(1),9.0f))std::printf("  its ball at (%g, %g, %g)\n",a.Centre(0),a.Centre(1),a.Centre(2));
        }
        Vehicle v(kTankVtable,kTank,kTankParts,place);
        g::Target t;
        t.obj=crew::ObjRef::Of(v.o);t.kind=g::Kind::ragdoll;
        float middle[3]{},radius=0.0f,tall=0.0f;
        Check(!g::Round(t,middle,&radius,&tall),"a vehicle is no ball");
    }
    {   // a Humanoid's capsule, 4.5 m of it 25 m high, by its body's box
        alignas(16) static unsigned char o[0x2400]{};
        const float level[4]={0,0,0,1};
        Ant a(place,level,1.0f);
        Put<const void*>(o,0,image+kHumanoidVtable);
        Put<const void*>(o,0xB40+0x08,a.body.bytes);
        const float lo[3]={-4.5f,0.0f,-4.5f},hi[3]={4.5f,25.0f,4.5f};
        std::memcpy(world.shape[0].lo,lo,12);std::memcpy(world.shape[0].hi,hi,12);
        g::Target t;
        float middle[3]{},radius=0.0f,tall=0.0f;
        Check(g::TargetOf(o,0xFFFFFF,&t) && t.kind==g::Kind::walk && g::Round(t,middle,&radius,&tall) && Same(radius,4.5f) && Same(tall,12.5f) && Same(middle[1],place[1]+12.5f),
              "a Humanoid's capsule");
    }
    PoseReader(place);
    {   // the code changed under it
        Vehicle v(kTankVtable,kTank,kTankParts,place);
        VirtualProtect(image+0x11B1A00,8,PAGE_EXECUTE_READWRITE,&old);
        image[0x11B1A00]^=1;
        refused(v,"0x11B1A00","unexpected code: not called");
        image[0x11B1A00]^=1;
        FlushInstructionCache(GetCurrentProcess(),image+0x11B1A00,8);
    }
    Check(crew::strays==0,"nothing else of the plugin asked");
    std::printf("gravity_vehicle_native: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
