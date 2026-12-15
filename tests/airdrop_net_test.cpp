// src/airdrop_protocol.h offline: the host's release of a carried container (AFAD), its matrix as the guest rebuilds it, the
// releases a guest keeps until its drop is made; and src/support_offline_logic.h: an offline request's deadline.
#include "../src/airdrop_protocol.h"
#include "../src/support_offline_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
// A native NetId as the room's registry writes one (bytes 20..23 zero: net_object_ref.h).
void NativeId(unsigned char* id,unsigned char seed) {
    std::memset(id,0,32);
    for(int i=0;i<20;++i)id[i]=static_cast<unsigned char>(seed+i);
    id[12]=5;id[13]=0;id[14]=0;id[15]=0;   // type 5 (a derived identity)
    for(int i=24;i<32;++i)id[i]=static_cast<unsigned char>(seed*3+i);
}
}  // namespace

int main() {
    using namespace crew::airdrop_net;
    // The message.
    Msg m{};
    NativeId(m.carrier,7);
    Check(crew::netref::IsNative(m.carrier),"the test id is a NetId");
    m.pos[0]=-336.0f;m.pos[1]=30.0f;m.pos[2]=-381.0f;m.heading[0]=0.6f;m.heading[1]=0.8f;
    unsigned char b[kWire];
    Check(Encode(m,b,sizeof(b)),"a release encodes");
    Check(Owned(b,sizeof(b)),"its magic");
    Msg d{};
    Check(Decode(b,sizeof(b),d),"and decodes");
    Check(!std::memcmp(d.carrier,m.carrier,32) && d.kind==kRelease && d.pos[0]==m.pos[0] && d.pos[1]==m.pos[1] && d.pos[2]==m.pos[2] &&
          d.heading[0]==m.heading[0] && d.heading[1]==m.heading[1],"as it was");
    for(std::size_t i=detail::kUsed;i<kWire;++i)Check(b[i]==0,"zero past what is used");
    Check(!Decode(b,sizeof(b)-1,d),"the wrong size");
    {unsigned char c[kWire];std::memcpy(c,b,kWire);c[4]=static_cast<unsigned char>(kVersion+1);Check(!Decode(c,kWire,d),"another version");}
    {unsigned char c[kWire];std::memcpy(c,b,kWire);c[0]^=1;Check(!Owned(c,kWire) && !Decode(c,kWire,d),"another magic");}
    {unsigned char c[kWire];std::memcpy(c,b,kWire);c[8]=2;Check(!Decode(c,kWire,d),"not a release");}
    {unsigned char c[kWire];std::memcpy(c,b,kWire);c[9+21]=1;Check(!Decode(c,kWire,d),"a carrier not a NetId (bytes 20..23)");}
    {Msg x=m;std::memset(x.carrier,0,32);Check(!Encode(x,b,sizeof(b)),"no carrier: not sent");
     crew::netref::MakePlayer(2,x.carrier);Check(!Encode(x,b,sizeof(b)),"a player is no carrier");
     x=m;x.heading[0]=1.0f;x.heading[1]=1.0f;Check(!Encode(x,b,sizeof(b)),"a heading not unit: not sent");
     x=m;x.pos[1]=std::numeric_limits<float>::quiet_NaN();Check(!Encode(x,b,sizeof(b)),"a position not finite: not sent");}
    Check(kWire<1024,"one payload");
    Check(kGuestWaitMs>airdrop::kCarryMs,"a guest waits past the host's longest carry before letting go on its own");
    Check(!GuestGivesUp(1000,1000+kGuestWaitMs) && GuestGivesUp(1000,1001+kGuestWaitMs),"a guest gives up once past the wait");
    Check(GuestGivesUp(5000,4999),"a clock behind the carry's start gives up at once (the unsigned difference it replaces)");

    // The matrix: what the host holds (CarryMatrix) is what the guest rebuilds from the message.
    const float heli[16]={0,0,-1,0, 0.1f,0.99f,0,0, 0.8f,-0.1f,0.6f,0, 120,160,-40,1};
    float held[16];
    airdrop::CarryMatrix(heli,held);
    Msg r{};
    NativeId(r.carrier,9);
    std::memcpy(r.pos,held+12,12);
    Check(HeadingOf(held,r.heading),"the held container's heading");
    Check(Encode(r,b,sizeof(b)) && Decode(b,sizeof(b),d),"its release on the wire");
    float rebuilt[16];
    ReleaseMatrix(d.pos,d.heading,rebuilt);
    bool same=true;
    for(int i=0;i<16;++i)same=same && std::fabs(rebuilt[i]-held[i])<1e-5f;
    Check(same,"the guest lets go with the host's very matrix");
    {const float vertical[16]={1,0,0,0, 0,0,-1,0, 0,-1,0,0, 0,0,0,1};float h[2];Check(!HeadingOf(vertical,h),"no level heading: none");}

    // Kept releases (a guest's, heard before its drop is made).
    Pending rows[kPending]{};
    Msg out{};
    Check(!Take(rows,m.carrier,1000,&out),"nothing kept");
    Keep(rows,m,1000);
    Msg other=m;NativeId(other.carrier,40);other.pos[0]=5.0f;
    Keep(rows,other,1100);
    Check(Take(rows,m.carrier,2000,&out) && out.pos[0]==m.pos[0],"its own release taken");
    Check(!Take(rows,m.carrier,2001,&out),"taken once");
    Check(!Take(rows,other.carrier,1100+kPendingMs,&out),"a stale one not taken");
    Check(!Take(rows,other.carrier,1100+kPendingMs+1,&out),"and let go");
    Keep(rows,m,10);Msg again=m;again.pos[0]=99.0f;Keep(rows,again,20);
    int used=0;for(const auto& p:rows)used+=p.used ? 1 : 0;
    Check(used==1 && Take(rows,m.carrier,30,&out) && out.pos[0]==99.0f,"one a carrier: the newer replaces it");
    for(int i=0;i<kPending+3;++i){Msg x=m;NativeId(x.carrier,static_cast<unsigned char>(60+i));Keep(rows,x,100+static_cast<std::uint64_t>(i));}
    used=0;for(const auto& p:rows)used+=p.used ? 1 : 0;
    Check(used==kPending,"full: the oldest replaced");
    {Msg x=m;NativeId(x.carrier,60);Check(!Take(rows,x.carrier,200,&out),"the oldest gone");
     NativeId(x.carrier,static_cast<unsigned char>(60+kPending+2));Check(Take(rows,x.carrier,200,&out),"the newest kept");}

    // The offline deadline.
    using namespace support_offline;
    Check(!Expired(0,10*kPlanLimitMs),"no request: never");
    Check(!Expired(5000,5000+kPlanLimitMs-1),"within the limit");
    Check(Expired(5000,5000+kPlanLimitMs),"at the limit: called off");
    Check(!Expired(5000,4000),"a clock behind (a new mission's): not");
    Check(kPlanLimitMs==120000,"the online planning's 120 s");

    std::printf("airdrop_net: %d checks ok\n",checks);
    return 0;
}
