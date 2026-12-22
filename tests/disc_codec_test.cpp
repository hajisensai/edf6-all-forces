// The shared disc's codec (src/disc_codec.h): the network budget, what music keeps, a lost packet, bytes that are not AAC.
// Windows without the Media Foundation AAC transforms (N editions, a bare Server): skipped, 77.
#include "../src/disc_codec.h"
#include "../src/disc_wire.h"
#include <objbase.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

namespace {
int failures=0;
void Check(bool ok,const char* why) { if(!ok){std::printf("FAIL %s\n",why);++failures;} }
constexpr double kPi=3.14159265358979323846;
constexpr int kFrames=240;

// The level of one tone in a channel, 0..1 of full scale.
double Level(const std::vector<short>& pcm,int channel,double hz,int from,int n) {
    double re=0,im=0;
    for(int i=0;i<n;++i) {
        const double s=pcm[static_cast<std::size_t>((from+i)*2+channel)]/32768.0,a=2*kPi*hz*i/disc_codec::kRate;
        re+=s*std::cos(a);im+=s*std::sin(a);
    }
    return 2*std::sqrt(re*re+im*im)/n;
}
}  // namespace

int main() {
    using namespace disc_codec;
    if(FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)))return 1;
    {
    Encoder encoder;
    Decoder decoder;
    HRESULT hr=encoder.Open();
    if(SUCCEEDED(hr))hr=decoder.Open();
    if(hr==REGDB_E_CLASSNOTREG || hr==E_NOTIMPL){std::printf("no AAC transforms here (0x%08lX)\n",static_cast<unsigned long>(hr));return 77;}
    Check(SUCCEEDED(hr),"transforms open");
    if(FAILED(hr)){std::printf("0x%08lX\n",static_cast<unsigned long>(hr));return 1;}

    // Left 440 Hz and 12 kHz, right 3 kHz, with noise bursts: a beat over held notes.
    std::mt19937 rng(7);
    std::vector<Packet> packets;
    std::size_t bytes=0;
    unsigned biggest=0;
    long long at=0;
    for(int f=0;f<kFrames;++f) {
        Pcm pcm;
        for(int i=0;i<kSamples;++i,++at) {
            const double t=static_cast<double>(at)/kRate;
            const double burst=f>=120 && f%12<2 ? (static_cast<int>(rng()%2001)-1000)/1000.0*0.35 : 0;
            pcm[i*2]=static_cast<short>(32767*(0.25*std::sin(2*kPi*440*t)+0.1*std::sin(2*kPi*12000*t)+burst));
            pcm[i*2+1]=static_cast<short>(32767*(0.25*std::sin(2*kPi*3000*t)+burst));
        }
        Check(SUCCEEDED(encoder.Put(pcm)),"frame taken");
        Packet p;
        while((hr=encoder.Take(&p))==S_OK) {
            bytes+=p.size+disc_wire::kSoundHeader;
            if(p.size>biggest)biggest=p.size;
            packets.push_back(p);
        }
        Check(hr==S_FALSE,"no packet over the message size");
    }
    const double rate=static_cast<double>(bytes)*kRate/kSamples/kFrames;
    std::printf("%zu packets, %.0f bytes/s with headers, biggest %u\n",packets.size(),rate,biggest);
    Check(packets.size()+4>=kFrames,"a packet a frame");
    Check(rate<=disc_wire::kBudget,"inside version 1's 18200 bytes/s a listener");

    std::vector<short> heard;
    int silent=0;
    for(const Packet& p:packets) {
        Pcm pcm;
        if(!decoder.Decode(p.data,p.size,pcm))++silent;
        heard.insert(heard.end(),pcm,pcm+kSamples*kChannels);
    }
    Check(silent<=2,"every packet but the first ones gives its frame");
    const int from=30*kSamples,n=60*kSamples;
    const double low=Level(heard,0,440,from,n),high=Level(heard,0,12000,from,n),right=Level(heard,1,3000,from,n),leak=Level(heard,1,440,from,n);
    std::printf("440 Hz %.3f, 12 kHz %.3f, right 3 kHz %.3f, 440 Hz in the right %.4f, silent %d\n",low,high,right,leak,silent);
    Check(std::fabs(low-0.25)<0.01 && std::fabs(right-0.25)<0.01,"level kept");
    Check(high>0.09,"12 kHz kept (version 1 had nothing above 8 kHz)");
    Check(leak<0.005,"stereo kept");

    // Every tenth packet lost, the one before it played again (disc_output.cpp): no hole, and the rest at their level.
    decoder.Restart();
    heard.clear();
    for(std::size_t i=0;i<100;++i) {
        const Packet& p=packets[i%10==9 ? i-1 : i];
        Pcm pcm;
        decoder.Decode(p.data,p.size,pcm);
        heard.insert(heard.end(),pcm,pcm+kSamples*kChannels);
    }
    double least=1;
    for(int f=30;f<90;++f)least=std::fmin(least,Level(heard,1,3000,f*kSamples,kSamples));
    std::printf("with every tenth packet lost the quietest frame is %.3f of 0.250\n",least);
    Check(least>0.1,"no hole where a packet is lost");
    Check(Level(heard,0,440,42*kSamples,6*kSamples)>0.24,"level kept between lost packets");

    // Anything may come from the room.
    int garbage=0;
    for(int i=0;i<3000;++i) {
        Packet p=packets[rng()%packets.size()];
        if(i%3==0)for(unsigned k=0;k<p.size;++k)p.data[k]=static_cast<unsigned char>(rng());
        else if(i%3==1)p.size=1+rng()%p.size;
        else p.data[rng()%p.size]^=static_cast<unsigned char>(1u<<(rng()%8));
        Pcm pcm;
        garbage+=decoder.Decode(p.data,p.size,pcm);
    }
    decoder.Restart();
    int after=0;
    for(std::size_t i=0;i<20;++i){Pcm pcm;after+=decoder.Decode(packets[i].data,packets[i].size,pcm);}
    std::printf("%d of 3000 damaged packets decoded, %d of 20 good ones after them\n",garbage,after);
    Check(after>=18,"good packets decode after damaged ones");
    }
    CoUninitialize();
    std::printf("disc_codec: %d failures\n",failures);
    return failures ? 1 : 0;
}
