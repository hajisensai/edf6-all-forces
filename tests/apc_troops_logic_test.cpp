// apc_troops_logic.h: which container vehicle is the X-Morph APC, and where its squad stands.
#include "../src/apc_troops_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace crew::apc_troops;
namespace {
int checks=0;
void Check(bool ok,const char* why) { ++checks;if(!ok){std::fprintf(stderr,"FAIL: %s\n",why);std::exit(1);} }
bool Near(float a,float b) { return std::fabs(a-b)<1e-4f; }

void Names() {
    Check(IsApcSgo(L"app:/object/EDF6VC_XM_MEDIUM_APC.SGO"),"the call's container path");
    Check(IsApcSgo(L"app:/Object/edf6vc_xm_medium_apc.sgo"),"case does not matter");
    Check(IsApcSgo(L"EDF6VC_XM_MEDIUM_APC.SGO"),"a bare file name");
    Check(IsApcSgo(L"C:\\x\\EDF6VC_XM_MEDIUM_APC.SGO"),"a back-slashed path");
    Check(!IsApcSgo(L"app:/object/EDF6VC_CALL_XM_MEDIUM_APC.SGO"),"the call weapon is not the hull");
    Check(!IsApcSgo(L"app:/object/EDF6VC_XM_MEDIUM_APC.SGO.bak"),"a longer name");
    Check(!IsApcSgo(L"app:/object/EDF6VC_XM_MEDIUM_AP.SGO"),"a shorter name");
    Check(!IsApcSgo(L"app:/object/EDF6VC_XM_MEDIUM_APC_X.SGO"),"another file");
    Check(!IsApcSgo(L"app:/object/v509_transportbox.sgo"),"the container itself");
    Check(!IsApcSgo(nullptr) && !IsApcSgo(L""),"none");
}

void Exits() {
    const float pos[3]={100,5,200};
    const float north[3]={0,0,1};
    Exit e{};
    Check(ExitAt(pos,north,0,&e),"its rear door");
    // Behind it (-z), 7.45 m from its centre, a file across x, 1.5 m apart, centred on its centre line.
    for(unsigned i=0;i<kSquad;++i) {
        Check(Near(e.at[i][2],200-(kHalfLength+kDoorGap)) && Near(e.at[i][1],5),"each at its rear, on the hull's level");
        if(i)Check(Near(std::fabs(e.at[i][0]-e.at[i-1][0]),kSpacing),"1.5 m apart");
    }
    Check(Near(e.at[0][0]+e.at[kSquad-1][0],200.0f),"centred on its centre line");
    Check(Near(e.heading[0],0) && Near(e.heading[2],-1),"facing away from it");
    Check(Near(e.target[2],200-(kHalfLength+kDoorGap+kMarch)) && Near(e.target[0],100),"walking straight out");
    // Its right is +x when it faces +z (support_dispatch.cpp Matrix row 0 = (h.z, 0, -h.x)): exit 2 on +x, exit 1 on -x.
    Check(ExitAt(pos,north,1,&e) && Near(e.at[0][0],100-(kHalfWidth+kDoorGap)) && Near(e.heading[0],-1),"its left side");
    Check(ExitAt(pos,north,2,&e) && Near(e.at[0][0],100+(kHalfWidth+kDoorGap)) && Near(e.heading[0],1),"its right side");
    // A tilted, unnormalised forward: only its level part counts.
    const float tilted[3]={3,2,0};
    Check(ExitAt(pos,tilted,0,&e) && Near(e.at[1][0],100-(kHalfLength+kDoorGap)) && Near(e.heading[0],-1) && Near(e.heading[1],0),
          "a hull on a slope");
    const float up[3]={0,1,0};
    Check(!ExitAt(pos,up,0,&e),"a hull on its nose has no rear");
    Check(!ExitAt(pos,north,kExits,&e) && !ExitAt(nullptr,north,0,&e),"no such exit");
}
}  // namespace

int main() {
    Names();Exits();
    std::printf("apc troops logic: %d checks passed\n",checks);
}
