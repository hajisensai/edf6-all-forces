// The sample autocannons' burst before and after, offline (docs/plans/feature-wt-sound.md 「机炮」): the same salvos through the
// synthesised shot they had (vsynth.h) and through the layers (sound_event.h Autocannon, autocannon_burst.h,
// shot_cut.h), mixed as jetaudio.cpp's voices are (surround.h's matrices, the layers' rates and low-passes) before the
// master limiter. Writes the stereo mixes as 32-bit float WAVs and prints their measures. Plays nothing.
//
//   autocannon_render <assets\sound\wt> <output directory>
#include "autocannon_burst.h"
#include "gun_punch.h"
#include "shot_cut.h"
#include "sound_event.h"
#include "surround.h"
#include "vehmix.h"
#include "vsynth.h"
#include <algorithm>
#include <complex>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace crew;
constexpr int kRate=48000;
constexpr float kOldPeak=0.95f,kOldGrenadePeak=0.9f;   // jetaudio.cpp kClipPeak of kClipAutocannon, kClipGrenadeShot
struct Pcm { std::vector<std::int16_t> s; int channels=1; };
Pcm wav[wt::kCount][wt::kMostVariants];

template<class T> T Get(const std::vector<char>& b,std::size_t at) { T v{};std::memcpy(&v,b.data()+at,sizeof v);return v; }
bool Read(const std::filesystem::path& path,Pcm& out) {
    std::ifstream f(path,std::ios::binary);
    const std::vector<char> b((std::istreambuf_iterator<char>(f)),{});
    if(b.size()<44 || std::memcmp(b.data(),"RIFF",4))return false;
    for(std::size_t at=12;at+8<=b.size();) {
        const std::size_t n=Get<std::uint32_t>(b,at+4);
        if(at+8+n>b.size())return false;
        if(!std::memcmp(b.data()+at,"fmt ",4)) {
            if(Get<std::uint16_t>(b,at+8)!=1 || Get<std::uint32_t>(b,at+12)!=kRate || Get<std::uint16_t>(b,at+22)!=16)return false;
            out.channels=Get<std::uint16_t>(b,at+10);
        } else if(!std::memcmp(b.data()+at,"data",4)) {
            out.s.resize(n/2);std::memcpy(out.s.data(),b.data()+at+8,out.s.size()*2);
            return true;
        }
        at+=8+n+(n&1);
    }
    return false;
}

struct Mix {
    surround::Layout layout;
    std::vector<std::vector<float>> ch;
    std::vector<std::pair<std::size_t,int>> voices;   // where one starts (+1) and ends (-1)
    Mix(const surround::Layout& l,float seconds):layout(l),ch(static_cast<std::size_t>(l.channels),std::vector<float>(static_cast<std::size_t>(seconds*kRate))) {}
    // A voice as PlayPcm starts one: cut, low-passed at its source rate (jetaudio.cpp CutoffFilter), resampled, placed.
    void Voice(const Pcm& c,float at,float ratio,float cutoff,float play,const surround::Placing& p) {
        const auto in=static_cast<std::size_t>(c.channels);
        const std::size_t frames=c.s.size()/in,keep=shotcut::Frames(frames,play,ratio,static_cast<float>(kRate));
        std::vector<std::int16_t> cut;
        if(keep<frames)shotcut::Cut(c.s,c.channels,keep,cut);
        const std::vector<std::int16_t>& s=keep<frames ? cut : c.s;
        std::vector<std::vector<float>> x(in,std::vector<float>(keep+1));
        const float f=std::clamp(cutoff,20.0f,0.5f*kRate);
        for(std::size_t k=0;k<in;++k) {
            float y=0.0f,band=0.0f;
            const float open=1.0f-2.0f*f/kRate,one=1.0f-open*open,svf=2.0f*std::sin(3.14159265f*f/kRate);
            for(std::size_t i=0;i<keep;++i) {
                const float v=s[i*in+k]/32768.0f;
                if(f>=kRate/6.0f)y+=one*(v-y);
                else{y+=svf*band;band+=svf*(v-y-band);}
                x[k][i]=y;
            }
        }
        float m[surround::kMostChannels*2];
        surround::Matrix(layout,p,c.channels,m);
        const auto from=static_cast<std::size_t>(at*kRate);
        std::size_t n=0;
        for(;from+n<ch[0].size();++n) {
            const double pos=static_cast<double>(n)*ratio;
            const auto i=static_cast<std::size_t>(pos);
            if(i>=keep)break;
            const float t=static_cast<float>(pos-static_cast<double>(i));
            for(std::size_t k=0;k<in;++k) {
                const float v=x[k][i]+t*(x[k][i+1]-x[k][i]);
                for(std::size_t d=0;d<ch.size();++d)ch[d][from+n]+=v*m[k+in*d];
            }
        }
        voices.push_back({from,1});voices.push_back({from+n,-1});
    }
    int Most() {
        std::sort(voices.begin(),voices.end());
        int now=0,most=0;
        for(const auto& v:voices){now+=v.second;most=(std::max)(most,now);}
        return most;
    }
    float Peak() const {
        float p=0.0f;
        for(const auto& c:ch)for(float v:c)p=(std::max)(p,std::fabs(v));
        return p;
    }
};

void Fft(std::vector<std::complex<double>>& a) {
    const std::size_t n=a.size();
    for(std::size_t i=1,j=0;i<n;++i){std::size_t bit=n>>1;for(;j&bit;bit>>=1)j^=bit;j^=bit;if(i<j)std::swap(a[i],a[j]);}
    for(std::size_t len=2;len<=n;len<<=1) {
        const std::complex<double> w=std::polar(1.0,-2.0*3.14159265358979/static_cast<double>(len));
        for(std::size_t i=0;i<n;i+=len) {
            std::complex<double> k=1.0;
            for(std::size_t j=0;j<len/2;++j,k*=w){const auto u=a[i+j],v=a[i+j+len/2]*k;a[i+j]=u+v;a[i+j+len/2]=u-v;}
        }
    }
}
struct Measure { double loud=0,low=0,high=0,attack=0,half=0,deep=0,deepDb=0; };
// Over the first `seconds` (the burst): BS.1770's K-weighted loudness, ungated, of the two channels; the energy's
// shares; the first round's attack (its first `round` s: from 10 to 90 %
// of its peak, and to half of it); below 100 Hz: the share and the level (dB, unweighted).
Measure Of(const Mix& m,double seconds,double round) {
    Measure r{};
    const auto n=(std::min)(static_cast<std::size_t>(seconds*kRate),m.ch[0].size());
    double all=0,low=0,high=0,deep=0,deepRaw=0,power=0;
    for(const auto& c:m.ch) {
        std::size_t size=1;
        while(size<n)size<<=1;
        std::vector<std::complex<double>> a(size);
        for(std::size_t i=0;i<n;++i)a[i]=c[i];
        Fft(a);
        for(std::size_t i=1;i<size/2;++i) {
            const double hz=static_cast<double>(i)*kRate/static_cast<double>(size),e=std::norm(a[i]);
            all+=e;if(hz<200.0)low+=e;if(hz<100.0){deepRaw+=e;deep+=e/static_cast<double>(size);}if(hz>2000.0)high+=e;
        }
        double x1=0,x2=0,y1=0,y2=0,z1=0,z2=0;
        for(std::size_t i=0;i<n;++i) {
            const double x=c[i];
            const double y=1.53512485958697*x-2.69169618940638*x1+1.19839281085285*x2+1.69065929318241*y1-0.73248077421585*y2;
            const double z=y-2.0*y1+y2+1.99004745483398*z1-0.99007225036621*z2;
            x2=x1;x1=x;y2=y1;y1=y;z2=z1;z1=z;
            power+=z*z;
        }
    }
    r.loud=-0.691+10.0*std::log10(power/static_cast<double>(n)+1e-20);
    r.deepDb=10.0*std::log10(2.0*deep/static_cast<double>(n)+1e-20);
    if(all>0){r.low=100.0*low/all;r.deep=100.0*deepRaw/all;r.high=100.0*high/all;}
    const auto first=static_cast<std::size_t>(round*kRate);
    std::vector<double> env(first);
    double top=0;
    for(std::size_t i=0;i<first;++i){for(const auto& c:m.ch)env[i]=(std::max)(env[i],std::fabs(static_cast<double>(c[i])));top=(std::max)(top,env[i]);}
    std::size_t from=0,to=0;
    while(from<first && env[from]<0.1*top)++from;
    to=from;
    while(to<first && env[to]<0.9*top)++to;
    std::size_t half=from;
    while(half<first && env[half]<0.5*top)++half;
    r.half=1000.0*static_cast<double>(half-from)/kRate;
    r.attack=1000.0*static_cast<double>(to-from)/kRate;
    return r;
}
void Write(const std::filesystem::path& path,const Mix& m) {
    std::ofstream f(path,std::ios::binary);
    const auto put=[&f](auto v){ f.write(reinterpret_cast<const char*>(&v),sizeof v); };
    const auto n=static_cast<std::uint32_t>(m.ch[0].size()),ch=static_cast<std::uint32_t>(m.ch.size()),bytes=n*ch*4;
    f.write("RIFF",4);put(36+bytes);f.write("WAVEfmt ",8);
    put(std::uint32_t{16});put(std::uint16_t{3});put(static_cast<std::uint16_t>(ch));put(std::uint32_t{kRate});put(std::uint32_t{kRate}*ch*4);
    put(static_cast<std::uint16_t>(ch*4));put(std::uint16_t{32});f.write("data",4);put(bytes);
    for(std::size_t i=0;i<n;++i)for(const auto& c:m.ch)put(c[i]);
}

struct Gun {
    const char* name;
    const wchar_t* file;
    float speed;          // m a frame
    bool grenade;         // heard so far as the launcher's thump, else as the autocannon's shot
    int interval,every,barrels;   // a barrel's wait, frames between the salvos, the barrels in one
};
void Queue(Mix& m,const wtevent::Event& e,float at,float distance,wtevent::Rotation& rotation) {
    wtevent::Heard h[wtevent::kMostLayers];
    const int n=wtevent::Hear(e,distance,h);
    for(int i=0;i<n;++i)
        if(h[i].gain>=0.001f)
            m.Voice(wav[h[i].clip][wtevent::Next(rotation,h[i].clip)],at+h[i].after,h[i].ratio,h[i].cutoff,h[i].play,
                    {h[i].gain,0.0f,1.0f,surround::SpreadAt(distance,e.size,e.least),h[i].sub});
}
constexpr int kSalvos=20;
Mix Before(const Gun& g,const surround::Layout& l,float distance,const Pcm& shot) {
    Mix m(l,5.0f);
    const vmix::Profile& pf=vmix::ProfileFor(g.grenade ? vmix::Bore::grenade : vmix::Bore::autocannon);
    const float gain=pf.share*vmix::Falloff(distance,pf.ref,1.0f);
    const float away=distance/vmix::kFarAt,cutoff=16000.0f*std::pow(1200.0f/16000.0f,away);   // jetaudio.h AirCutoff
    for(int s=0;s<kSalvos;++s)for(int b=0;b<g.barrels;++b)
        m.Voice(shot,static_cast<float>(s*g.every)/60.0f,1.0f,cutoff,0.0f,{gain,0.0f,1.0f,surround::SpreadAt(distance,vmix::kVehicleSize,0.0f),false});
    return m;
}
Mix After(const Gun& g,float mm,const surround::Layout& l,float distance,std::uint32_t seed) {
    Mix m(l,5.0f);
    autocannon::Burst burst{};
    wtevent::Rotation rotation{};
    rotation.seed^=seed*2654435761u;
    for(int f=0;f<240;++f) {
        const bool salvo=f%g.every==0 && f/g.every<kSalvos;
        const autocannon::Step s=autocannon::Next(burst,1.0f,salvo ? g.barrels : 0,static_cast<float>(g.interval));
        if(!s.round && !s.tail)continue;
        wtevent::Event e=s.round ? wtevent::Autocannon(mm,s.frames/60.0f) : wtevent::AutocannonTail(mm);
        e.db+=s.db;
        Queue(m,e,static_cast<float>(f)/60.0f,distance,rotation);
    }
    return m;
}
Pcm Synth(std::vector<float> v,float peak) {
    float most=1e-6f;
    for(float x:v)most=(std::max)(most,std::fabs(x));
    Pcm p;
    for(float x:v)p.s.push_back(static_cast<std::int16_t>(std::lround(x/most*peak*32767.0f)));
    return p;
}
}  // namespace

int main(int argc,char** argv) {
    if(argc!=3){std::printf("usage: autocannon_render WT_DIR OUT_DIR\n");return 2;}
    const std::filesystem::path in=argv[1],out=argv[2];
    std::filesystem::create_directories(out);
    for(const int c:{wt::k_m2_close,wt::k_m2_far,wt::k_shot_mid,wt::k_ex_sub,wt::k_dull_small,wt::k_tail_mid,wt::k_m2_last_close,wt::k_m2_last_far})
        for(int i=0;i<wt::kVariants[c];++i) {
            const std::filesystem::path p=in/(std::wstring(wt::kName[c])+L"_"+std::to_wstring(i+1)+L".wav");
            if(!Read(p,wav[c][i])){std::printf("cannot read %ls\n",p.c_str());return 2;}
        }
    const Pcm thump=Synth(vsynth::GrenadeShot(),kOldGrenadePeak),shot=Synth(vsynth::Autocannon(),kOldPeak);
    const Gun guns[]={{"gdf005",L"EDF6VC_GDF005_L.SGO",17.5f,true,6,6,2},
                      {"bmpt_he",L"EDF6VC_BMPT_L.SGO",16.0f,false,12,6,1},
                      {"bmpt_ap",L"EDF6VC_BMPT_AP_150.SGO",18.7f,false,12,6,1}};
    const surround::Layout stereo=surround::LayoutOf(surround::kStereo,2),five=surround::LayoutOf(surround::k51,6);
    int over=0;
    std::printf("%-8s %5s %5s %-6s | %6s %6s %7s | %6s %6s %6s %5s | %6s\n","gun","mm","m","mix","peak","pk5.1","LKFS","<200%","2kHz+%","10-90","half","voices");
    for(const Gun& g:guns)for(const float d:{3.0f,12.0f,50.0f,200.0f,600.0f}) {
        const float mm=punch::CalibreOf(g.file,g.speed);
        const double burst=static_cast<double>(kSalvos*g.every)/60.0,round=static_cast<double>(g.every)/60.0;
        for(int after=0;after<2;++after) {
            Mix m=after ? After(g,mm,stereo,d,0) : Before(g,stereo,d,g.grenade ? thump : shot);
            float peak=m.Peak(),peak5=(after ? After(g,mm,five,d,0) : Before(g,five,d,g.grenade ? thump : shot)).Peak();
            // The variants fall differently every burst: the highest of 12.
            if(after)for(std::uint32_t s=1;s<12;++s){peak=(std::max)(peak,After(g,mm,stereo,d,s).Peak());peak5=(std::max)(peak5,After(g,mm,five,d,s).Peak());}
            const Measure r=Of(m,burst,round);
            std::printf("%-8s %5.1f %5.0f %-6s | %6.3f %6.3f %7.1f | %6.1f %6.1f %6.1f %5.1f | %6d\n",g.name,mm,d,after ? "after" : "before",peak,peak5,r.loud,
                        r.low,r.high,r.attack,r.half,m.Most());
            if(after && (peak>1.0f || peak5>1.0f))++over;
            if(d==12.0f)Write(out/(std::string(g.name)+(after ? "_after.wav" : "_before.wav")),m);
        }
    }
    // One gun, its calibre alone changed; the mean of 12 bursts, 5.1's LFE with the rest.
    std::printf("\n%5s | %8s %9s %7s\n","mm","<100Hz%","<100Hz dB","LKFS");
    for(float mm=20.0f;mm<=40.0f;mm+=5.0f) {
        double deep=0,db=0,loud=0;
        for(std::uint32_t s=0;s<12;++s) {
            const Measure r=Of(After(guns[1],mm,five,12.0f,s),2.0,0.1);
            deep+=r.deep/12.0;db+=r.deepDb/12.0;loud+=r.loud/12.0;
        }
        std::printf("%5.0f | %8.1f %9.1f %7.1f\n",mm,deep,db,loud);
    }
    std::printf(over ? "%d mix(es) over full scale\n" : "every mix after within full scale\n",over);
    return over ? 1 : 0;
}
