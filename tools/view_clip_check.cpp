// The view distance's clip planes (src/view_clip.h) checked offline: raising the near pass (ViewDistance 3000, the
// map's MapViewDistance 6000, the 10000 limit) never takes a distance away from the far pass, which alone draws the
// far-only scenery. The case that broke (2026-10-06): the simulator mission on NW_HENDEN, whose far mountain ring
// ig_FarMt_Henden_Out (Chunk02.cpk, far-only) rises from 1500 m out to 7 km (its slopes reach 243 m at 2500 m); the
// old rule moved the far pass's start to ViewDistance-500 = 2500 m, cutting the slopes nearer than that, and the rest
// of the ring hung in the sky as a band. The stock clip sets: NW_HENDEN_FINECLOUD.MAE sets _farClipZ 1000 and
// _distantFarClipZ 20000 and no _distantNearClipZ (the LightEnv default 500, 0x1648D0); other MAEs 35000 far.
//   cmake --build build --target view_clip_check && build\view_clip_check.exe      (exit code 1 on a failure)
#include "../src/view_clip.h"
#include <cstdio>
#include <limits>

namespace {
int failures=0;
void Check(bool ok,const char* what,double a=0.0,double b=0.0) {
    if(ok)return;
    ++failures;
    std::printf("FAIL %s (%g, %g)\n",what,a,b);
}
}  // namespace

int main() {
    using viewclip::Clip;
    int cases=0;
    const Clip stocks[]={{1000.0f,500.0f,20000.0f},{1000.0f,500.0f,35000.0f},{1500.0f,700.0f,20000.0f}};
    const float wants[]={3000.0f,6000.0f,10000.0f};
    for(const Clip& stock:stocks) {
        for(float want:wants) {
            Clip c=stock;
            Check(viewclip::Raise(c,want),"raised",stock.farClip,want);
            Check(c.farClip==want,"near pass reaches the view distance",c.farClip,want);
            Check(c.distantNear==stock.distantNear,"far pass start kept",c.distantNear,stock.distantNear);
            Check(c.distantFar>=want,"far pass end no nearer than the near one's",c.distantFar,want);
            // Every distance the stock far pass drew (far-only scenery), it still draws.
            for(float d=stock.distantNear;d<=stock.distantFar;d+=50.0f) {
                ++cases;
                if(viewclip::FarPassDraws(stock,d))Check(viewclip::FarPassDraws(c,d),"far-only scenery still drawn",d,want);
            }
            // No gap between the passes: past the near pass's end the far pass draws.
            Check(c.distantNear<=c.farClip,"the passes meet",c.distantNear,c.farClip);
            ++cases;
        }
    }
    // NW_HENDEN's far mountain ring with ViewDistance 3000: its slopes from 1500 m (where it rises) out.
    {
        Clip c{1000.0f,500.0f,20000.0f};
        viewclip::Raise(c,3000.0f);
        for(float d=1500.0f;d<=7100.0f;d+=100.0f) { ++cases; Check(viewclip::FarPassDraws(c,d),"Henden ring drawn",d); }
    }
    // Never lowered; an unread (zero) clip left alone.
    {
        Clip c{8000.0f,500.0f,20000.0f};
        Check(!viewclip::Raise(c,3000.0f) && c.farClip==8000.0f,"never lowered",c.farClip);
        Clip z{0.0f,0.0f,0.0f};
        Check(!viewclip::Raise(z,3000.0f) && z.farClip==0.0f,"zero left alone",z.farClip);
        cases+=2;
    }
    // Umbra matrix firewall: valid world matrix passes, NaN/Inf/huge axis/huge centre blocked.
    {
        float good[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 1200.0f,50.0f,-800.0f,1};
        Check(!viewclip::UmbraMatrixBad(good),"valid Umbra matrix accepted");
        float nanM[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, std::numeric_limits<float>::quiet_NaN(),0,0,1};
        Check(viewclip::UmbraMatrixBad(nanM),"NaN centre blocked");
        float bigAxis[16]={2.0e5f,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        Check(viewclip::UmbraMatrixBad(bigAxis),"huge axis blocked");
        float bigCentre[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,2.0e5f,0,1};
        Check(viewclip::UmbraMatrixBad(bigCentre),"huge centre blocked");
        Check(!viewclip::UmbraMatrixBad(bigCentre,viewclip::kUmbraMaxAxis,3.0e5f),"centre within widened world bound accepted");
        Check(viewclip::UmbraMatrixBad(nullptr),"null matrix blocked");
        const float inf=std::numeric_limits<float>::infinity();
        const float qnan=std::numeric_limits<float>::quiet_NaN();
        for(int idx=0;idx<16;++idx) {
            float mInf[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 1200.0f,50.0f,-800.0f,1};
            mInf[idx]=(idx&1) ? -inf : inf;
            Check(viewclip::UmbraMatrixBad(mInf),"Inf lane blocked",idx);
            mInf[idx]=qnan;
            Check(viewclip::UmbraMatrixBad(mInf),"NaN lane blocked",idx);
            cases+=2;
        }
        float edgeOk[16]={-1.0e5f,0,0,1.0e20f, 0,1.0e5f,0,-1.0e20f, 0,0,-1.0e5f,1.0e20f, -1.0e5f,1.0e5f,0,-1.0e20f};
        Check(!viewclip::UmbraMatrixBad(edgeOk),"boundary finite values including large w accepted");
        Check(!viewclip::UmbraMatrixBad(edgeOk,FLT_MAX,FLT_MAX),"FLT_MAX limit accepts finite matrix");
        cases+=8;
    }
    // Building cull extension & wide-angle FOV protection.
    {
        Check(viewclip::BuildingCullFar(1050.0f,20000.0f,false)==20000.0f,"no-dist building extends to want");
        Check(viewclip::BuildingCullFar(1050.0f,50000.0f,false)==30000.0f,"capped at kBuildingCullCap");
        Check(viewclip::BuildingCullFar(600.0f,20000.0f,true)==20000.0f,"major structure extends");
        Check(viewclip::BuildingCullFar(120.0f,20000.0f,true)==120.0f,"small prop keeps stock cull");
        Check(viewclip::BuildingCullFar(1050.0f,0.0f,false)==1050.0f,"ViewDistance off keeps stock cull");
        Check(viewclip::UnitCullSq(400.0f*400.0f,20000.0f)==20000.0f*20000.0f,"positive unit cull sq raised");
        Check(viewclip::UnitCullSq(-1.0f,20000.0f)==-1.0f,"far-only sentinel -1 untouched");
        Check(viewclip::FovCullScale(1.35f,20000.0f)==1.0f,"wide-angle fovScale clamped to 1");
        Check(viewclip::FovCullScale(0.4f,20000.0f)==0.4f,"zoom-in fovScale kept");
        Check(viewclip::FovCullScale(1.35f,0.0f)==1.35f,"fovScale untouched when ViewDistance off");
        cases+=10;
    }
    // Trees keep their card until it is about a pixel and a half high, never past the view or below the stock distance.
    {
        Check(viewclip::TreeCullFar(1000.0f,20.0f,12000.0f)==12000.0f,"tall tree reaches the view distance");
        Check(viewclip::TreeCullFar(1000.0f,20.0f,3000.0f)==3000.0f,"tall tree stops at the view distance");
        Check(viewclip::TreeCullFar(400.0f,1.8f,12000.0f)==1.8f*600.0f,"bush reaches by its height");
        Check(viewclip::TreeCullFar(1000.0f,1.0f,12000.0f)==1000.0f,"never nearer than stock");
        Check(viewclip::TreeCullFar(1000.0f,20.0f,0.0f)==1000.0f,"ViewDistance off keeps the stock tree distance");
        Check(viewclip::TreeCullFar(1000.0f,std::numeric_limits<float>::quiet_NaN(),12000.0f)==1000.0f,"bad height keeps stock");
        cases+=6;
    }
    std::printf("view_clip_check: %d cases, %d failures\n",cases,failures);
    return failures ? 1 : 0;
}
