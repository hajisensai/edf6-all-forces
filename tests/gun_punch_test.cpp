// The guns' effective calibre (src/gun_punch.h): the three sample vehicles' guns only, ordered and continuous.
#include "gun_punch.h"
#include <cmath>
#include <cstdio>

namespace {
int failed=0;
void Check(bool ok,const char* what) {
    if(!ok){++failed;std::printf("FAIL %s\n",what);}
}
bool Near(float a,float b,float by) { return std::fabs(a-b)<=by; }
}  // namespace

int main() {
    using namespace crew::punch;
    Check(Sample(L"EDF6VC_GDF005_L.SGO") && Sample(L"edf6vc_bmpt_ap_l.sgo") && Sample(L"EDF6VC_BMPT_R.SGO") && Sample(L"V_505TANK_CANNON01.SGO"),
          "the samples' guns, whatever the case");
    Check(BlackerGun(L"V_505TANK_DLC_CANNON01.SGO") && BlackerGun(L"v_505_tank_ai_cannon01.sgo") && !BlackerGun(L"EDF6VC_GDF005_L.SGO"),"every Blacker gun");
    Check(BlackerGun(L"EDF6VC_AP_20.SGO") && BlackerGun(L"edf6vc_he_20.sgo") && BlackerGun(L"EDF6VC_HEAT_15.SGO") && BlackerGun(L"EDF6VC_CANISTER_10.SGO") &&
              CalibreOf(L"EDF6VC_AP_20.SGO",25.0f)>80.0f && !Sample(L"EDF6VC_AC_AP_150.SGO") && !Sample(L"EDF6VC_GLM_4.SGO"),"its other rounds, not its missile");
    Check(!Sample(L"") && !Sample(L"EDF6VC_BMPT") && !Sample(L"V_403TANK_CANNON.SGO") && !Sample(L"EDF6VC_BMPT_ATAKA.SGO"),
          "no other weapon, the BMPT's missiles neither");
    Check(CalibreOf(L"V_403TANK_CANNON.SGO",20.0f)==0.0f,"no calibre outside the samples");
    Check(Near(Calibre(0.102f,850.0f),20.0f,0.5f) && Near(Calibre(0.39f,900.0f),31.4f,0.5f) && Near(Calibre(0.55f,900.0f),35.2f,0.5f) &&
              Near(Calibre(19.0f,900.0f),114.7f,1.0f),"the comment's calibres");
    bool up=true,smooth=true;
    float last=Calibre(0.05f,900.0f);
    for(float kg=0.05f;kg<60.0f;kg*=1.02f) {
        const float mm=Calibre(kg,900.0f);
        up=up && mm>=last;
        smooth=smooth && mm-last<=last*0.02f;
        last=mm;
    }
    Check(up && smooth,"heavier is larger, without a step");
    Check(Calibre(1.0f,1600.0f)>Calibre(1.0f,900.0f) && Calibre(1.0f,300.0f)==Calibre(1.0f,900.0f),"only a round over 900 m/s counts for more");
    if(failed)return 1;
    std::puts("gun_punch_test: ok");
    return 0;
}
