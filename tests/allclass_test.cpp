// Every class in every seat (src/allclass.cpp, src/seat_class.h, ini AllClassesRide), without the game: the real hooks
// run against a private image whose seat build (0x62B430) and CAS state call (0x116C2D0) are jumps to stand-ins.
//  - seatclass::Widen on every stock mask (15, 9, 143) and on 0: the stock seat test then admits all four classes in
//    each open seat, a closed seat (0, the Proteus rework's) stays closed, bit 7 (another team) is kept;
//  - SeatBuild: the stock build runs, the seat it appended (and only it) is widened; an entry that built no seat
//    changes nothing; with the option off (or the plugin off) the stock mask is kept;
//  - the Proteus rework's closing over a widened seat (proteus.cpp Seats / OpenSeats: save, write 0, put back): closed
//    to every class while closed, every class again after;
//  - the plugin's own seat tests (the same triple test as the stock's) agree with the stock test on every case;
//  - RideState: a state the rider's CAS has is played as asked; a refused one is followed by the bench pose
//    (vehicle_striker_rear) with the option on, not with it off; a null name is not retried;
//  - the bench lift: a Wing Diver / Fencer put on the bench pose for a bike state is registered with the table's lift,
//    PlaceRider moves the copied matrix by it in the rider's axes and then runs the stock normalise; a Ranger with the
//    bike pose, a rider on another seat or off the seat, and the option off are not moved.
#include "../src/allclass.cpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>

namespace crew {
unsigned char* image=nullptr;
Config testConfig{};
unsigned char* BoneRecord506(const unsigned char*,const wchar_t*) noexcept { return nullptr; }
ULONGLONG GameMs() noexcept { return 0; }
bool EntranceHudReady() noexcept { return true; }
const char* VehicleClassName(const void*) noexcept { return "Car"; }
const Config& Cfg() noexcept { return testConfig; }
void Log(const char*,...) noexcept {}
}  // namespace crew

namespace {
int checks=0;
void Check(bool b,const char* what) {
    ++checks;
    if(!b){std::fprintf(stderr,"FAIL %s\n",what);std::exit(1);}
}

// The fake vehicle: its seat vector as the stock keeps it (+0x608 data, +0x618 count, stride 0x340).
unsigned char vehicle[0x700]{};
std::vector<unsigned char> seatData(8*edf::kSeatStride);
std::uint32_t nextMask=0;
bool buildsSeat=true;
int builds=0;

void __fastcall StockSeatBuild(unsigned char* v,void*) {
    ++builds;
    if(!buildsSeat)return;
    const auto count=crew::At<std::uint64_t>(v,edf::kSeatCount);
    unsigned char* seat=crew::At<unsigned char*>(v,edf::kSeats)+count*edf::kSeatStride;
    std::memset(seat,0,edf::kSeatStride);
    crew::Put<std::uint32_t>(seat,0x30,nextMask);
    crew::Put<std::uint32_t>(seat,0x34,0xFFFFFFFFu);   // the seat constructor's (0x6293A4)
    crew::Put<std::uint64_t>(v,edf::kSeatCount,count+1);
}

std::vector<std::wstring> casStates;   // the rider CAS's states
std::vector<std::wstring> played;      // every name asked of the CAS
bool __fastcall StockSetCasState(void*,std::int32_t,const wchar_t* name,std::int32_t) {
    played.push_back(name ? name : L"<null>");
    if(!name)return false;
    for(const auto& s:casStates)if(s==name)return true;
    return false;
}

int normalised=0;
void* __fastcall StockNormalize(float*) { ++normalised; return nullptr; }

// An absolute jump at image+rva to `to` (jmp [rip+0]; dq to).
void JumpAt(std::size_t rva,void* to) {
    unsigned char* at=crew::image+rva;
    const unsigned char jmp[6]={0xFF,0x25,0x00,0x00,0x00,0x00};
    std::memcpy(at,jmp,6);std::memcpy(at+6,&to,8);
}

void ResetVehicle() {
    std::memset(vehicle,0,sizeof(vehicle));
    crew::Put<unsigned char*>(vehicle,edf::kSeats,seatData.data());
    crew::Put<std::uint64_t>(vehicle,edf::kSeatCount,0);
    builds=0;buildsSeat=true;
}
unsigned char* Seat(unsigned i) { return seatData.data()+i*edf::kSeatStride; }
std::uint32_t MaskOf(unsigned i) { return crew::At<std::uint32_t>(Seat(i),0x30); }

// The stock test (0x6346FC) and the plugin's, which make the same one (npcai.cpp SeatTakes, seatswitch.cpp ClassMay,
// crew.cpp PlayerBoardingEntrance, heli.cpp DoorSeat).
bool StockTest(std::uint32_t human,const unsigned char* seat) {
    return seatclass::Admits(human,crew::At<std::uint32_t>(seat,0x34),crew::At<std::uint32_t>(seat,0x30));
}
bool PluginTest(std::uint32_t human,const unsigned char* seat) {
    return (human&crew::At<std::uint32_t>(seat,0x30)&crew::At<std::uint32_t>(seat,0x34))!=0;
}
constexpr std::uint32_t kClasses[4]={1,2,4,8};   // game_object_vehicle_mask: R, WD, F, AR
}  // namespace

int main() {
    {
        using namespace crew::accessmotion;
        Move path{};
        float matrix[16]={1,0,0,0,0,1,0,0,0,0,1,0,10,0,0,1},out[16]{};
        const float start[3]={8,0,0};
        Check(path.Start(start,matrix,Choose("505_Tank",1)),"entry begins within reach");
        path.Draw(out,matrix,0);
        Check(out[12]==8 && out[13]==0,"starts at rider");
        matrix[12]=12;
        path.Draw(out,matrix,0.5f);
        Check(out[12]==11 && out[13]>0.6f && out[6]>0,"moving vehicle, rise and lean");
        path.Draw(out,matrix,1);
        Check(!std::memcmp(matrix,out,sizeof(out)),"exact seat on completion");
        Check(Choose("503_Bike",2).seconds<Choose("505_Tank",4).seconds,"distinct class and vehicle timing");
        path.Draw(out,matrix,0.52f,true);
        Check(out[13]>1.50f,"climber rises over deck");
        // Sweep all four approaches instead of only checking the final seat.
        bool clear=true,cab=true,saddle=true,reverse=true;
        for(int j=0;j<=1000;++j){
            const float t=j/1000.f;
            for(int side:{-1,1}){
                const Point from{.2f*side,0.f,0.f};
                for(bool jet:{false,true}){
                    const auto q=Track(Route::rearDeck,from,t,jet).p;
                    // Rear wall and counterweight, measured relative to the door.
                    if(q.z>.81f && q.z<1.94f && std::fabs(q.x)<1.95f)clear=false;
                    if(q.z>2.f && q.y<1.10f)clear=false;
                }
                const auto on=Track(Route::saddle,{side*1.3f,0.f,0.f},t,false).p;
                if(std::fabs(on.x)<.24f && on.y<.10f)saddle=false;
                for(auto type:{Route::tractorCab,Route::keiCab}){
                    const auto pt=Track(type,from,t,false).p;
                    if(pt.x>.54f && pt.x<.96f && Open(t)<.98f)cab=false;
                }
                Move route{};route.profile.route=Route::rearDeck;route.local[0]=from.x;
                float walk[16],off[16];
                route.Draw(walk,matrix,t,true,false);route.Draw(off,matrix,1.f-t,true,true);
                for(unsigned k=0;k<16;++k)if(std::fabs(walk[k]-off[k])>.0001f)reverse=false;
            }
        }
        Check(clear,"403 root clears the rear wall and counterweight before traversing");
        Check(cab,"cab doorway traversed only while open");
        Check(saddle,"hips clear the saddle before crossing");
        Check(reverse,"dismount follows the same route in reverse");
        using namespace crew;
        // Render a known straight six-joint pose through the same final palette path as the game.
        unsigned char records[7*0x110]{};
        float src[7*16]{},dst[7*16]{};
        constexpr int parents[]={-1,0,1,2,0,4,5};
        constexpr float heights[]={1.f,1.f,.55f,.10f,1.5f,1.25f,1.f};
        for(int j=0;j<7;++j){
            const auto mat=fpview::Translate(0,heights[j],0);
            std::memcpy(src+16*j,mat.m,64);std::memcpy(records+0x110*j+16,parents+j,4);
        }
        boardrig::Sample s{};
        s.hip=0;s.frame=fpview::Identity();s.arm[0]={4,5,6};s.leg[0]={1,2,3};
        for(auto action:{Action::step,Action::climb,Action::lift,Action::mount,Action::fly}){
            s.action=action;s.phase=.32f;
            Check(boardrig::Compose(s,records,src,7,dst),"pose composes");
            Check(dst[4*16+14]>.10f,"chest pitches forward");
            Check(dst[2*16+14]>.05f,"knee bends forwards");
            for(int j:{2,3,5,6}){
                float v[3];
                fpview::Sub(dst+j*16+12,dst+(j-1)*16+12,v);
                Check(std::fabs(fpview::Length(v)-(heights[j-1]-heights[j]))<1.e-4f,"limb length preserved");
            }
        }
        s.action=Action::climb;s.phase=.32f;
        boardrig::Compose(s,records,src,7,dst);
        Check(dst[3*16+13]>.55f,"lead boot actually lifted in uploaded palette");
        matrix[12]=100;
        Check(!path.Start(start,matrix,Choose("Car",1)),"never sweep across map");
    }
    {
        using namespace crew;
        int owner=0,other=0,seat=0;
        auto& c=accessmotion::claims[0];
        c.rider=&owner;c.seat=&seat;
        Check(accessmotion::For(&owner)==&c && !accessmotion::For(&other),"claim owner");
        Check(accessmotion::Taken(&seat,&other) && !accessmotion::Taken(&seat,&owner),"NPC and other rider excluded");
        c={};
        Check(!accessmotion::Taken(&seat,&other),"release on cancellation");
        wingenergy::Chain chain{};
        const wingenergy::V root{0.f,2.f,0.f},direction{0.f,0.f,-1.f};
        for(float power:{0.f,1.f}){
            auto& profile=wingenergy::settings.flight;
            profile.length=power ? .048f : .018f;profile.iterations=4;
            profile.rgba[1]=1.f;profile.width=.1f;profile.tip=.02f;
            chain.Solve(root,direction,profile,true);
            for(int j=1;j<=wingenergy::links;++j){
                const float length=std::sqrt(wingenergy::Square(chain.p[j]-chain.p[j-1]));
                Check(std::fabs(length-profile.length)<0.00001f,"link constraint");
            }
        }
        const auto left=fpview::Identity(),right=fpview::Translate(0.2f,0.f,0.f);
        wingenergy::Update(&owner,&seat,left.m,right.m,true,nullptr,0.f);
        std::vector<gpufx::ShapePrim> prim;
        wingenergy::Append(prim);
        Check(prim.size()==4*wingenergy::links,"two independent energy trails");
        Check(!prim.empty() && prim[0].color[0]==0 && prim[0].color[1]==1 && prim[0].p[2]==.1f,
              "SGO colour and width reach the shader payload");
        wingenergy::Clear();prim.clear();
        wingenergy::Append(prim);
        Check(prim.empty(),"no energy across missions");
    }
    using namespace crew;
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1200000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    Check(image!=nullptr,"private image");
    JumpAt(0x62B430,reinterpret_cast<void*>(&StockSeatBuild));
    JumpAt(0x116C2D0,reinterpret_cast<void*>(&StockSetCasState));
    JumpAt(0x511C0,reinterpret_cast<void*>(&StockNormalize));

    // The policy on every stock mask.
    Check(seatclass::Widen(15)==15 && seatclass::Widen(9)==15 && seatclass::Widen(143)==143 && seatclass::Widen(0)==0,
          "stock masks: 15 and 143 stay, 9 opens, 0 stays closed");
    Check(seatclass::Widen(0x80)==0x80 && seatclass::Widen(2)==15 && seatclass::Widen(0x81)==0x8F,"bit 7 kept; one class opens all");
    for(std::uint32_t m:{9u,15u,143u})for(std::uint32_t c:kClasses)
        Check(seatclass::Admits(c,0xFFFFFFFFu,seatclass::Widen(m)),"every class admitted by every widened stock mask");
    Check(!seatclass::Admits(2,0xFFFFFFFFu,9) && !seatclass::Admits(4,0xFFFFFFFFu,9) && seatclass::Admits(1,0xFFFFFFFFu,9) &&
          seatclass::Admits(8,0xFFFFFFFFu,9),"stock 9: Ranger and Air Raider only (the bug the option fixes)");
    for(std::uint32_t c:kClasses)Check(!seatclass::Admits(c,0xFFFFFFFFu,seatclass::Widen(0)),"a closed seat admits no class");

    // SeatBuild, option on: each appended seat widened.
    testConfig.enabled=true;testConfig.allClassesRide=true;
    ResetVehicle();
    const std::uint32_t stock[]={9,15,143,0};
    for(unsigned i=0;i<4;++i){nextMask=stock[i];SeatBuild(vehicle,nullptr);}
    Check(builds==4 && At<std::uint64_t>(vehicle,edf::kSeatCount)==4,"the stock build ran once per entry");
    Check(MaskOf(0)==15 && MaskOf(1)==15 && MaskOf(2)==143 && MaskOf(3)==0,"each appended seat widened, the closed one kept");
    Check(At<std::uint32_t>(Seat(0),0x34)==0xFFFFFFFFu,"seat+0x34 untouched");
    for(unsigned i=0;i<3;++i)for(std::uint32_t c:kClasses)
        Check(StockTest(c,Seat(i)) && PluginTest(c,Seat(i)),"stock and plugin tests admit every class in an open seat");
    for(std::uint32_t c:kClasses)Check(!StockTest(c,Seat(3)) && !PluginTest(c,Seat(3)),"...and none in the closed one");

    // An entry of another shape builds no seat: the seat before it is not touched again.
    Put<std::uint32_t>(Seat(0),0x30,9);   // as if built while the option was off
    buildsSeat=false;SeatBuild(vehicle,nullptr);
    Check(At<std::uint64_t>(vehicle,edf::kSeatCount)==4 && MaskOf(0)==9 && MaskOf(3)==0,"no seat built: nothing widened");

    // Option off, plugin off: the stock mask.
    testConfig.allClassesRide=false;
    ResetVehicle();nextMask=9;SeatBuild(vehicle,nullptr);
    Check(MaskOf(0)==9 && !StockTest(2,Seat(0)) && !StockTest(4,Seat(0)),"AllClassesRide=0: the stock 9");
    testConfig.allClassesRide=true;testConfig.enabled=false;
    ResetVehicle();nextMask=9;SeatBuild(vehicle,nullptr);
    Check(MaskOf(0)==9,"the plugin off: the stock 9");
    testConfig.enabled=true;

    // The Proteus rework's closing over a widened seat (proteus.cpp Seats / OpenSeats).
    ResetVehicle();nextMask=15;SeatBuild(vehicle,nullptr);nextMask=9;SeatBuild(vehicle,nullptr);
    const std::int32_t saved=At<std::int32_t>(Seat(1),0x30);
    Put<std::int32_t>(Seat(1),0x30,0);
    for(std::uint32_t c:kClasses)Check(!StockTest(c,Seat(1)) && !PluginTest(c,Seat(1)),"closed by the Proteus rework: no class");
    Put<std::int32_t>(Seat(1),0x30,saved);
    for(std::uint32_t c:kClasses)Check(StockTest(c,Seat(1)),"opened again: every class (the widened mask put back)");

    // RideState: the seat's state, else the bench pose.
    casStates={L"vehicle_striker_rear",L"stand"};   // a Wing Diver's / Fencer's CAS: no bike state
    played.clear();
    Check(RideState(nullptr,0,L"vehicle_striker_rear",0) && played.size()==1,"a state the CAS has: played as asked, once");
    played.clear();
    Check(RideState(nullptr,0,L"vehicle503_bike_driver",0) && played.size()==2 && played[1]==seatclass::kFallbackRide,
          "a state the CAS lacks: the bench pose next");
    played.clear();
    Check(!RideState(nullptr,0,nullptr,0) && played.size()==1,"a null name is not retried");
    testConfig.allClassesRide=false;played.clear();
    Check(!RideState(nullptr,0,L"vehicle503_bike_driver",0) && played.size()==1,"AllClassesRide=0: refused as the stock refuses");
    testConfig.allClassesRide=true;
    casStates={L"stand"};played.clear();
    Check(!RideState(nullptr,0,L"vehicle503_bike_driver",0) && played.size()==2,"no bench pose either: false, as the stock");
    casStates={L"vehicle503_bike_driver",L"vehicle_striker_rear"};played.clear();   // a Ranger's CAS
    Check(RideState(nullptr,0,L"vehicle503_bike_driver",0) && played.size()==1,"the Ranger keeps the bike pose");

    // The bench lift.
    {
        static unsigned char rider[0x1600]{};
        unsigned char seatA[0x300]{},seatB[0x300]{};
        void* const cas=rider+kRiderCas;
        auto place=[&](float yaw){   // the ride's copy: the rider's axes turned by yaw about y, at (10, 2, 30)
            float* m=reinterpret_cast<float*>(rider+kRiderMatrix);
            const float c=std::cos(yaw),s=std::sin(yaw);
            const float rows[16]={c,0,-s,0, 0,1,0,0, s,0,c,0, 10,2,30,1};
            std::memcpy(m,rows,sizeof(rows));
            PlaceRider(m);
            return m;
        };
        auto board=[&](std::uint32_t cls,void* seat){
            Put<std::uint32_t>(rider,kRiderClass,cls);Put<void*>(rider,kRiderSeat,seat);Put<void*>(rider,kRiderVehicle,vehicle);
        };
        casStates={L"vehicle_striker_rear"};   // a Wing Diver's
        board(2,seatA);
        Check(RideState(cas,0,L"vehicle503_bike_driver",0),"the Wing Diver sits the bench");
        normalised=0;
        float* m=place(0.0f);
        Check(normalised==1,"the stock normalise still runs");
        Check(std::fabs(m[12]-(10.0f-0.0052f))<1e-4f && std::fabs(m[13]-(2.0f+0.6556f))<1e-4f && std::fabs(m[14]-(30.0f+0.3802f))<1e-4f,
              "lifted by the 503 seat's pelvis less the Wing Diver's bench pelvis");
        m=place(1.5707964f);   // facing +x: the lift's forward goes along the rider's own z row
        Check(std::fabs(m[12]-(10.0f+0.3802f))<1e-3f && std::fabs(m[13]-(2.0f+0.6556f))<1e-3f,"in the rider's own axes");
        Put<void*>(rider,kRiderSeat,seatB);
        m=place(0.0f);
        Check(m[12]==10.0f && m[13]==2.0f && m[14]==30.0f,"on another seat: not moved");
        Put<void*>(rider,kRiderSeat,seatA);
        m=place(0.0f);
        Check(m[13]==2.0f,"...and forgotten");
        board(4,seatA);
        Check(RideState(cas,0,L"vehicle613_bike_driver",0),"the Fencer on the 613 seat");
        m=place(0.0f);
        Check(std::fabs(m[13]-(2.0f+0.6887f))<1e-4f && std::fabs(m[14]-(30.0f+0.3882f))<1e-4f,"the Fencer's 613 lift");
        Put<void*>(rider,kRiderVehicle,nullptr);
        m=place(0.0f);
        Check(m[13]==2.0f,"off the vehicle: not moved");
        casStates={L"vehicle503_bike_driver",L"vehicle_striker_rear"};   // a Ranger's
        board(1,seatA);
        Check(RideState(cas,0,L"vehicle503_bike_driver",0),"the Ranger rides its own pose");
        m=place(0.0f);
        Check(m[13]==2.0f && m[14]==30.0f,"the Ranger is not moved");
        casStates={L"vehicle_striker_rear"};
        board(2,seatA);
        Check(RideState(cas,0,L"vehicle_striker_rear",0),"a bench seat's own state");
        m=place(0.0f);
        Check(m[13]==2.0f,"a bench seat: no lift");
        Check(RideState(cas,0,L"vehicle503_bike_driver",0),"back on the bike");
        testConfig.allClassesRide=false;
        m=place(0.0f);
        Check(m[13]==2.0f,"AllClassesRide=0: not moved");
        testConfig.allClassesRide=true;
        Check(seatclass::BenchLiftFor(L"vehicle503_bike_driver",1)==nullptr && seatclass::BenchLiftFor(L"vehicle503_bike_driver",8)==nullptr &&
              seatclass::BenchLiftFor(L"vehicle503_bike_drive",2)==nullptr && seatclass::BenchLiftFor(nullptr,2)==nullptr,
              "no lift for the classes with the pose, a near name or none");
    }

    // A vehicle whose seat vector's count (+0x618) lies past readable memory: SeatBuild reads nothing of it (its check
    // covers +0x608..+0x61F, every byte it reads), the stock build still runs, nothing is widened.
    {
        SYSTEM_INFO si{};GetSystemInfo(&si);
        const std::size_t pageSize=si.dwPageSize;
        auto* pages=static_cast<unsigned char*>(VirtualAlloc(nullptr,2*pageSize,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        DWORD was=0;
        Check(pages && VirtualProtect(pages+pageSize,pageSize,PAGE_NOACCESS,&was),"a readable page, then a guard page");
        unsigned char* const edge=pages+pageSize-edf::kSeatCount;   // +0x608..+0x617 readable, +0x618 not
        Put<unsigned char*>(edge,edf::kSeats,seatData.data());
        Check(Readable(edge+edf::kSeats,0x10,true) && !Readable(edge+edf::kSeatCount,8),"the count alone unreadable");
        builds=0;buildsSeat=false;
        SeatBuild(edge,nullptr);
        Check(builds==1,"the stock build ran; the unreadable count was never read");
        VirtualFree(pages,0,MEM_RELEASE);
    }

    std::printf("allclass: %d checks passed\n",checks);
    return 0;
}
