// The autopilot's key hold (tests/autopilot/key_hold.h) offline: a key the driver lets go of before the game's frame read
// it stays down until a whole frame (four keyboard reads) has, down at once, and pressed again meanwhile one press.
#include "key_hold.h"
#include "run_token.h"

#include <cstdio>

namespace {
int failures=0;
void Check(bool ok,const char* what) {
    std::printf("%s: %s\n",ok ? "ok" : "FAILED",what);
    if(!ok)++failures;
}
}  // namespace

int main() {
    constexpr auto token="0123456789abcdef0123456789ABCDEF";
    constexpr auto other="1123456789abcdef0123456789ABCDEF";
    Check(autopilot::ThisRun(token,token),"matching launch and run file");
    Check(!autopilot::ThisRun("",token),"no launch environment");
    Check(!autopilot::ThisRun(other,token),"different launch");
    Check(!autopilot::ThisRun(token,""),"no run file");
    Check(!autopilot::ThisRun("","") && !autopilot::ThisRun("abc","abc"),"missing or short pair");
    const std::string bad="x123456789abcdef0123456789ABCDEF";
    Check(!autopilot::ThisRun(bad,bad),"non-hex pair");
    const std::string extra=std::string(token)+"\n";
    Check(!autopilot::ThisRun(extra,extra),"extra bytes");
    const std::string keys=std::string(token)+" 0d 20";
    Check(std::string_view(autopilot::Payload(keys,token))=="0d 20","only key codes reach the parser");
    Check(!autopilot::Payload(keys,other) && !autopilot::Payload("quit",token),"stale and untagged input");
    Check(!*autopilot::Payload(token,token),"authenticated release");
    autopilot::RejectedLines rejected;
    Check(rejected.First(keys) && rejected.First("quit") && !rejected.First(keys),"report each rejection once");
    using autopilot::Hold;
    using autopilot::KeyHold;
    {   // a frame of 17 s: the driver's 300 ms hold starts and ends with no read between
        KeyHold k;
        Check(Hold(k,true,100),"down at once");
        Check(Hold(k,false,100),"let go with no read since: still down");
        Check(autopilot::Waiting(k),"waiting for the frame");
        Check(Hold(k,false,103),"three reads: still down (a whole frame not yet past)");
        Check(!Hold(k,false,104),"four reads: up");
        Check(!autopilot::Waiting(k),"no longer waiting");
    }
    {   // a normal frame rate: held over many reads, up when let go
        KeyHold k;
        Hold(k,true,10);
        Check(Hold(k,true,40),"held");
        Check(!Hold(k,false,40),"up at once once a frame read it");
    }
    {   // pressed again while waiting: one longer press (the game never saw it up), up after
        KeyHold k;
        Hold(k,true,7);Hold(k,false,7);
        Check(Hold(k,true,8),"pressed again: still down");
        Check(Hold(k,false,9),"let go again before four reads: down");
        Check(!Hold(k,false,11),"four reads since the first press: up");
    }
    {   // never held: stays up whatever the reads
        KeyHold k;
        Check(!Hold(k,false,0) && !Hold(k,false,50),"never held: up");
    }
    if(failures){std::printf("%d failed\n",failures);return 1;}
    std::printf("key_hold: all passed\n");
    return 0;
}
