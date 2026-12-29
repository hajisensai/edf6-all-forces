// The walking mechs' jump, its pure part (src/mech_jump_logic.h; docs/re/mech-jump-re.md).
#include "../src/mech_jump_logic.h"
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
using namespace crew::mech_jump;

// A drive at `x` (m along z) at `ms`, going full ahead, grounded, toward a goal at `goal`.
NpcSample At(float z,std::uint64_t ms,float goalY=0,float goalZ=100,bool grounded=true,float throttle=1.0f) {
    NpcSample s;s.pos[2]=z;s.goal[1]=goalY;s.goal[2]=goalZ;s.hasGoal=true;s.grounded=grounded;s.throttle=throttle;s.ms=ms;
    return s;
}
}  // namespace

int main() {
    // The history word: bit 0 is this frame's press, the rest (bit 1 the last frame's) kept.
    Check(WithPress(0x2u,true)==0x3u && WithPress(0x3u,false)==0x2u && WithPress(0,false)==0,"history bit 0 alone");

    // Who presses: the local player wherever it is; the running machine's NPC driver; every other copy replays.
    Check(SourceOf(true,false,false,true)==Source::player,"a local player in seat 0 presses even on a copy");
    Check(SourceOf(false,true,true,true)==Source::npc && SourceOf(false,true,true,false)==Source::npc,"the authority's NPC");
    Check(SourceOf(false,false,true,true)==Source::none,"the authority's empty / dummy-driven mech: no press");
    Check(SourceOf(false,true,false,true)==Source::remote && SourceOf(false,false,false,true)==Source::remote,
          "a copy replays its runner's presses");
    Check(SourceOf(false,false,false,false)==Source::none,"offline, not running it: nothing");
    Check(Sends(Source::player) && Sends(Source::npc) && !Sends(Source::remote) && !Sends(Source::none),
          "only the pressing machine sends (no echo)");

    // The stock keyboard row takes exactly its routed jump, independent of stale plugin keys.
    const auto down=[]() noexcept {return true;};
    const auto up=[]() noexcept {return false;};
    Check(PlayerPress(false,2,0x01,0,up),"combat jump pulse even without a held VK");
    Check(!PlayerPress(false,2,0x42,0x42,down),"B, L3 and an old held key cannot trigger a keyboard jump");
    Check(!PlayerPress(false,0,0x01,0x01,up) && PlayerPress(false,0,0,0,down),"other seat rows use the configured key");
    Check(!PlayerPress(true,2,0x01,0x04,down) && PlayerPress(true,2,0x04,0x04,up),"pad keeps its own mask");

    // A held press jumps once.
    Edge e;
    Check(e.Rise(true) && !e.Rise(true) && !e.Rise(false) && e.Rise(true),"rising edges only");

    const NpcParams p;
    {   // Walking freely on the level: never jumps.
        NpcState s;bool any=false;
        for(std::uint64_t t=0;t<5000;t+=33)any|=NpcStep(s,At(static_cast<float>(t)*0.005f,t),p)!=Why::none;
        Check(!any,"free walk: no jump");
    }
    {   // Held up (going full ahead, not moving) for stallMs: jumps once, then the cooldown.
        NpcState s;Why w=Why::none;std::uint64_t at=0;
        for(std::uint64_t t=0;t<=2000 && w==Why::none;t+=33){w=NpcStep(s,At(5,t),p);at=t;}
        Check(w==Why::stalled && at>=p.stallMs && at<p.stallMs+100,"held up: jumps after stallMs");
        bool again=false;
        for(std::uint64_t t=at+33;t<at+p.cooldownMs;t+=33)again|=NpcStep(s,At(5,t),p)!=Why::none;
        Check(!again,"no second jump inside the cooldown");
        Why later=Why::none;
        for(std::uint64_t t=at+p.cooldownMs;t<at+p.cooldownMs+p.stallMs+200 && later==Why::none;t+=33)later=NpcStep(s,At(5,t),p);
        Check(later==Why::stalled,"still held up after the cooldown: jumps again");
    }
    {   // Not meaning to go (low throttle) or in the air: a standstill is no stall.
        NpcState s;bool any=false;
        for(std::uint64_t t=0;t<3000;t+=33)any|=NpcStep(s,At(5,t,0,100,true,0.2f),p)!=Why::none;
        for(std::uint64_t t=3000;t<6000;t+=33)any|=NpcStep(s,At(5,t,0,100,false),p)!=Why::none;
        Check(!any,"idle or airborne: no jump");
    }
    {   // A ledge up near: jumps; far: not yet. A drop near: jumps; a small step down: not.
        NpcState s;
        Check(NpcStep(s,At(0,0,3.0f,30),p)==Why::none,"a ledge 30 m away: not yet");
        Check(NpcStep(s,At(0.2f,33,3.0f,10),p)==Why::rise,"a ledge 3 m up within reach");
        NpcState d;
        Check(NpcStep(d,At(0,0,-5.0f,8),p)==Why::drop,"a 5 m drop within reach");
        NpcState small;
        Check(NpcStep(small,At(0,0,-2.0f,8),p)==Why::none && NpcStep(small,At(0,0,1.0f,8),p)==Why::none,"small steps walked");
        NpcState air;
        Check(NpcStep(air,At(0,0,3.0f,10,false),p)==Why::none,"no ledge jump in the air");
        NpcState nog;NpcSample g=At(0,0,3.0f,10);g.hasGoal=false;
        Check(NpcStep(nog,g,p)==Why::none,"no goal: no ledge");
    }
    {   // A non-finite position resets the state (no wild speed); a non-finite goal is ignored.
        NpcState s;NpcStep(s,At(0,0),p);
        NpcSample bad=At(0,33);bad.pos[0]=std::numeric_limits<float>::quiet_NaN();
        Check(NpcStep(s,bad,p)==Why::none && !s.have,"NaN pos resets");
        NpcState g;NpcSample ng=At(0,0,3.0f,10);ng.goal[1]=std::numeric_limits<float>::infinity();
        Check(NpcStep(g,ng,p)==Why::none,"inf goal ignored");
    }

    // The wire.
    Press m;m.head.sender=7;m.head.sequence=1;m.head.controller=3;m.reason=static_cast<std::uint32_t>(Why::drop);
    Press out;
    Check(Valid(m) && Decode(&m,sizeof(m),out) && out.reason==3 && out.head.controller==3,"a press round trip");
    Check(!Decode(&m,sizeof(m)-1,out) && !Decode(&m,sizeof(m)+1,out) && !Decode(nullptr,sizeof(m),out),"sizes");
    Press bad=m;bad.reason=4;Check(!Valid(bad),"unknown reason");
    bad=m;bad.reserved=1;Check(!Valid(bad),"nonzero reserved");
    bad=m;bad.head.version=2;Check(!Valid(bad),"another version");
    bad=m;bad.head.sequence=0;Check(!Valid(bad),"reserved sequence");
    bad=m;bad.head.magic=0x5A55464Au;Check(!Valid(bad),"another kind");

    // The receiver's gate: a copy admits each press once, in order, from the current driver; never on the runner.
    crew::object_net::Gate gate;
    Check(!gate.Admit(m.head,true,true,3),"the running machine ignores presses for its own mech");
    Check(!gate.Admit(m.head,true,false,4),"another driver's press");
    Check(gate.Admit(m.head,true,false,3) && !gate.Admit(m.head,true,false,3),"once");
    Press next=m;next.head.sequence=2;
    Check(gate.Admit(next.head,true,false,3) && !gate.Admit(m.head,true,false,3),"in order");

    std::printf("mech_jump: %d checks passed\n",checks);
    return 0;
}
