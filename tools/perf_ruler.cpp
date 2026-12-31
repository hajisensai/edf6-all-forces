// perf_ruler: the standard state of the ruler (common/edf/cost_ruler.h), and a stand-in for the game to try it on without one.
//
//   perf_ruler.exe id                         the ruler's version and compiler, as in the PERF STD rows
//   perf_ruler.exe calibrate SECONDS          one JSON line: each part's cost when nothing disturbs it (a low percentile of many
//                                             readings), in cycles and per second; tools/perf_standard.py keeps it for the machine
//   perf_ruler.exe game SECONDS [SPIN]     a step of five phases of known, unlike work at 60 a second, a frame part and a second thread,
//                                             through src/perf_standard.cpp as the plugin runs it: its PERF STD rows on stdout. SPIN:
//                                             so many times more work in the pre phase in every B of A B B A B .., 5 s each (a known difference)
//   perf_ruler.exe load core|mem THREADS SECONDS   disturbs: threads computing, or streaming through memory (6 at most)
// All below normal priority, as the game is under the harness.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <numeric>
#include <random>
#include <thread>
#include <vector>

#include "edf/cost_ruler.h"
#include "perf_standard.h"
#include "plugin_log.h"

namespace crew {
// The plugin's log line, on stdout.
void Log(const char* format,...) noexcept {
    SYSTEMTIME t;GetLocalTime(&t);
    char line[2048];
    va_list args;va_start(args,format);
    std::vsnprintf(line,sizeof line,format,args);
    va_end(args);
    std::printf("[%02u:%02u:%02u.%03u] %s\n",t.wHour,t.wMinute,t.wSecond,t.wMilliseconds,line);
    std::fflush(stdout);
}
}  // namespace crew

namespace {
namespace ruler=edf::ruler;
namespace standard=crew::perfstandard;
std::atomic<std::uint64_t> sink{0};
long long Qpc() { LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart; }
long long Hz() { LARGE_INTEGER t;QueryPerformanceFrequency(&t);return t.QuadPart; }

int Calibrate(double seconds) {
    ruler::Ruler r;
    if(!r.Prepare())return 1;
    std::vector<std::uint64_t> all[ruler::kParts];
    const long long hz=Hz(),began=Qpc();
    const std::uint64_t tsc=__rdtsc();
    while(static_cast<double>(Qpc()-began)<seconds*static_cast<double>(hz)) {
        ruler::Reading one;
        if(r.Take(&one,nullptr))for(unsigned p=0;p<ruler::kParts;++p)all[p].push_back(one.cycles[p]);
        Sleep(2);   // another core now and then, and never a core's worth of work
    }
    const double rate=static_cast<double>(__rdtsc()-tsc)*static_cast<double>(hz)/static_cast<double>(Qpc()-began);
    if(all[0].size()<100)return 1;
    std::printf("{\"ruler\": \"%u.%u\", \"hz\": %.0f, \"readings\": %zu",ruler::kVersion,ruler::Compiler(),rate,all[0].size());
    const char* const names[]={"clock","core","l3","dram"};
    for(unsigned p=0;p<ruler::kParts;++p) {
        std::sort(all[p].begin(),all[p].end());
        const auto at=[&](double q){return all[p][static_cast<std::size_t>(q*static_cast<double>(all[p].size()-1))];};
        std::printf(", \"%s\": %llu, \"%s_median\": %llu",names[p],at(.05),names[p],at(.5));
    }
    std::printf("}\n");
    return 0;
}

// The stand-in's work: none of it the ruler's, each phase leaning on something else.
struct Node { std::uint32_t next;float x,y,z,vx,vy,vz,hp;std::uint32_t kind,pad[7]; };
static_assert(sizeof(Node)==64);
struct World {
    std::vector<Node> objects,scattered;          // 12 MB walked by link; 96 MB touched here and there
    std::vector<float> bodies,from,to;            // 512 KB in L2; 2 x 12 MB copied
    std::uint32_t at=0,roll=12345;
    World():objects(12u<<14),scattered(96u<<14),bodies(128u<<10),from(3u<<20,1.5f),to(3u<<20) {
        std::vector<std::uint32_t> order(objects.size());
        std::iota(order.begin(),order.end(),0u);
        std::mt19937 rng(1);
        std::shuffle(order.begin(),order.end(),rng);
        for(std::size_t i=0;i<order.size();++i) {
            Node& n=objects[order[i]];
            n.next=order[(i+1)%order.size()];
            n.x=static_cast<float>(i&1023);n.vx=.5f;n.hp=100.f;n.kind=rng();
        }
        for(auto& b:bodies)b=static_cast<float>(rng()&255)*.01f;
    }
};
// Decisions on what is in L1: branches nobody predicts, integers, a square root now and then.
std::uint64_t Think(World& w,unsigned n) {
    std::uint32_t r=w.roll;
    std::uint64_t score=0;
    for(unsigned i=0;i<n;++i) {
        r^=r<<13;r^=r>>17;r^=r<<5;
        if(r&1)score+=r>>3;else if(r&2)score^=r;else score+=static_cast<std::uint64_t>(std::sqrt(static_cast<float>(r&0xFFFF)));
        if((r&0x70)==0x70)score=score*31+i;
    }
    w.roll=r;
    return score;
}
// The object list: a link, then some arithmetic on the object.
std::uint64_t Objects(World& w,unsigned n) {
    float sum=0.f;
    for(unsigned i=0;i<n;++i) {
        Node& o=w.objects[w.at];
        const float d=std::sqrt(o.x*o.x+o.y*o.y+o.z*o.z+1.f);
        o.x+=o.vx/d;o.y+=o.vy/d;o.z+=o.vz/d;
        if((o.kind&7)==0)o.hp-=.001f;
        sum+=d;w.at=o.next;
    }
    return static_cast<std::uint64_t>(sum);
}
// The solver: floats back and forth over an array in L2.
std::uint64_t Solve(World& w,unsigned rounds) {
    float* const b=w.bodies.data();
    const std::size_t n=w.bodies.size();
    for(unsigned r=0;r<rounds;++r)
        for(std::size_t i=8;i+8<n;i+=8) {
            const __m128 a=_mm_loadu_ps(b+i),c=_mm_loadu_ps(b+i-8),d=_mm_loadu_ps(b+i+4);
            const __m128 e=_mm_add_ps(_mm_mul_ps(a,_mm_set1_ps(.98f)),_mm_mul_ps(_mm_sub_ps(d,c),_mm_set1_ps(.01f)));
            _mm_storeu_ps(b+i,e);
        }
    return static_cast<std::uint64_t>(b[64]*1000.f);
}
// Far-apart records, each a miss: the memory-bound end.
std::uint64_t Scatter(World& w,unsigned n) {
    std::uint32_t r=w.roll;
    std::uint64_t sum=0;
    for(unsigned i=0;i<n;++i) {
        r=r*1664525u+1013904223u;
        Node& o=w.scattered[(static_cast<std::uint64_t>(r)*w.scattered.size())>>32];
        o.pad[0]+=i;sum+=o.pad[0]^o.kind;r+=o.kind;
    }
    w.roll=r;
    return sum;
}
std::uint64_t Copy(World& w,std::size_t bytes) {
    std::memcpy(w.to.data(),w.from.data(),bytes);
    return static_cast<std::uint64_t>(w.to[17]);
}

int Game(double seconds,double spin) {
    standard::Start();
    if(!standard::on)return 1;
    auto world=std::make_unique<World>(),scene=std::make_unique<World>();
    std::atomic<bool> stop{false};
    std::atomic<unsigned> frame{0};
    std::thread render([&] {
        unsigned done=0;
        while(!stop) {
            const unsigned now=frame.load();
            if(now==done){frame.wait(done);continue;}
            done=now;
            sink+=Think(*scene,60000)+Objects(*scene,8000)+Solve(*scene,2);
            standard::Presented();
        }
    });
    const long long hz=Hz(),began=Qpc();
    const HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
    for(long long n=0;;++n) {
        const long long due=began+n*hz/60;
        for(long long now=Qpc();now<due;now=Qpc()) {
            LARGE_INTEGER wait;wait.QuadPart=-((due-now)*10000000/hz+1);
            SetWaitableTimer(timer,&wait,0,nullptr,nullptr,FALSE);
            WaitForSingleObject(timer,50);
        }
        const double at=static_cast<double>(Qpc()-began)/static_cast<double>(hz);
        if(at>=seconds)break;
        standard::Frame(n ? 1u : 0u);
        frame.fetch_add(1);frame.notify_one();
        sink+=Think(*world,5000);   // the application's part
        standard::UpdateBegin();
        standard::DrawBegin();
        sink+=Think(*world,30000)+Objects(*world,4000);
        standard::DrawEnd();
        sink+=Think(*world,120000);
        standard::PhaseEnd(0);
        sink+=Objects(*world,24000);
        if(spin>0. && ((static_cast<long long>(at)/5+1)>>1&1))sink+=Objects(*world,static_cast<unsigned>(24000*spin));
        standard::PhaseEnd(1);
        sink+=Solve(*world,20);
        standard::PhaseEnd(2);
        sink+=Scatter(*world,12000);
        standard::PhaseEnd(3);
        sink+=Copy(*world,12u<<20);
        standard::PhaseEnd(4);
        standard::UpdateEnd();
        standard::Fence();
    }
    stop=true;frame.fetch_add(1);frame.notify_one();
    render.join();
    return 0;
}

int Load(const char* kind,unsigned threads,double seconds) {
    threads=(std::min)(threads,6u);
    const bool memory=std::strcmp(kind,"mem")==0;
    const long long hz=Hz(),until=Qpc()+static_cast<long long>(seconds*static_cast<double>(hz));
    std::vector<std::thread> all;
    for(unsigned t=0;t<threads;++t)all.emplace_back([=] {
        if(memory) {
            std::vector<std::uint64_t> a(16u<<20),b(16u<<20,t);   // 2 x 128 MB: nothing stays in a cache
            while(Qpc()<until){std::memcpy(a.data(),b.data(),a.size()*8);std::swap(a,b);}
            sink+=a[5];
        } else {
            World w;
            while(Qpc()<until)sink+=Think(w,100000)+Solve(w,1);
        }
    });
    for(auto& t:all)t.join();
    return 0;
}
}  // namespace

int main(int argc,char** argv) {
    SetPriorityClass(GetCurrentProcess(),BELOW_NORMAL_PRIORITY_CLASS);
    const auto number=[&](int i,double none){return argc>i ? std::atof(argv[i]) : none;};
    if(argc>1 && !std::strcmp(argv[1],"id")){std::printf("%u.%u\n",ruler::kVersion,ruler::Compiler());return 0;}
    if(argc>2 && !std::strcmp(argv[1],"calibrate"))return Calibrate(number(2,8.));
    if(argc>2 && !std::strcmp(argv[1],"game"))return Game(number(2,10.),number(3,0.));
    if(argc>4 && !std::strcmp(argv[1],"load"))return Load(argv[2],static_cast<unsigned>(number(3,6.)),number(4,8.));
    std::fprintf(stderr,"usage: perf_ruler id | calibrate SECONDS | game SECONDS [SPIN] | load core|mem THREADS SECONDS\n");
    return 2;
}
