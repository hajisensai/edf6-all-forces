// src/preview_camera.h: the preview's placement in a design rect and its camera presets.
#include "../src/preview_camera.h"
#include <cstdio>
#include <cstdint>
#include <initializer_list>

using namespace crew::roompreview;

static int checks=0,failed=0;
static void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failed;std::printf("FAIL %s\n",what);}
}
static bool Near(float a,float b,float eps=1e-3f) { return std::fabs(a-b)<eps; }

static void Ndcs() {
    const Ndc full=NdcOf({0,0,kDesignW,kDesignH});
    Check(Near(full.x,0) && Near(full.y,0),"the whole screen's centre is NDC 0,0");
    const Ndc right=NdcOf({1440,0,480,1080});
    Check(Near(right.x,0.75f) && Near(right.y,0),"the right quarter's centre is x 0.75");
    const Ndc top=NdcOf({0,0,1920,540});
    Check(Near(top.y,0.5f),"the top half's centre is y 0.5 (y up)");
}

// The stock placement checks the projection: MENUMODELSETTING camera_pos[0] = (1.1, -0.9, -3.5) with fov 0.6 at 16:9
// lands at NDC x ~0.57 (the soldier right of the HQ menu, as the game shows it).
static void StockProjection() {
    const float p[3]={1.1f,-0.9f,-3.5f};
    const Ndc n=Project(p,16.f/9.f);
    Check(Near(n.x,0.572f,0.005f),"camera_pos[0] projects to x ~0.57");
    Check(n.y<0 && n.y>-0.9f,"camera_pos[0] is below the centre (the feet)");
}

static void Placement() {
    const float aspect=16.f/9.f;
    const ViewRect rects[]={{1200,120,600,840},{0,0,1920,1080},{100,600,300,300},{800,100,200,900}};
    const ModelFrame frames[]={{1.8f,0.9f},{7.f,1.4f},{18.f,2.f}};
    for(const ViewRect& r:rects)for(const ModelFrame& f:frames)for(int p=0;p<=kCameraPresetCount;++p)for(float stand:{0.f,1.f,-2.5f}) {
        const ViewCamera flat{0.3f,0,0.8f,0,true};
        const ViewCamera& c=p<kCameraPresetCount ? kCameraPresets[p] : flat;
        const Matrix4 m=Place(r,c,f,stand,aspect);
        Check(reinterpret_cast<std::uintptr_t>(&m)%16==0,"the matrix is 16-byte aligned (movaps)");
        // The aimed point (the pivot) lands on the rect's centre.
        const float pivot[3]={0,f.centreY+c.lift*f.size,0};
        float s[2];
        ScreenOf(m,pivot,aspect,s);
        Check(Near(s[0],r.x+r.w*0.5f,0.05f) && Near(s[1],r.y+r.h*0.5f,0.05f),"the pivot projects to the rect's centre");
        // Rotation is orthonormal (no scale: the model is not distorted).
        for(int i=0;i<3;++i)for(int j=0;j<3;++j) {
            float d=0;
            for(int k=0;k<3;++k)d+=m.m[i][k]*m.m[j][k];
            Check(Near(d,i==j ? 1.f : 0.f),"the rotation is orthonormal");
        }
        Check(m.m[0][3]==0 && m.m[1][3]==0 && m.m[2][3]==0 && m.m[3][3]==1,"the last column is (0,0,0,1)");
        Check(m.m[3][2]<0,"the model stands in front of the camera (-Z)");
        // The model's height fills camera.distance^-1 of the rect at pitch 0 (the vertical extent at the centre's depth).
        if(c.pitch==0.f && c.lift==0.f) {
            float top[3]={0,f.centreY+f.size*0.5f,0},bottom[3]={0,f.centreY-f.size*0.5f,0},a[2],b[2];
            ScreenOf(m,top,aspect,a);ScreenOf(m,bottom,aspect,b);
            Check(Near((b[1]-a[1])*c.distance,r.h,0.5f),"the model's size fills the rect's height / distance");
        }
    }
}

static void Presets() {
    Check(PresetOf(CameraPreset::free).followStand,"自由 follows the stand's yaw");
    for(CameraPreset p:{CameraPreset::front,CameraPreset::side,CameraPreset::top,CameraPreset::closeUp})
        Check(!PresetOf(p).followStand,"the fixed presets are absolute");
    Check(Near(PresetOf(CameraPreset::side).yaw-PresetOf(CameraPreset::front).yaw,1.5707963f),"侧面 is 正面 turned 90 degrees");
    Check(PresetOf(CameraPreset::top).pitch>1.f,"俯视 looks down");
    Check(PresetOf(CameraPreset::closeUp).distance<PresetOf(CameraPreset::front).distance && PresetOf(CameraPreset::closeUp).lift>0,
          "特写 is closer and aims above the centre");
    // Following the stand: the stand's yaw turns the model as the game's own matrix does (row0 (c,0,-s), row2 (s,0,c)).
    const ViewCamera flat{0,0,1,0,true};
    const Matrix4 m=Place({0,0,1920,1080},flat,{},0.7f,16.f/9.f);
    Check(Near(m.m[0][0],std::cos(0.7f)) && Near(m.m[0][2],-std::sin(0.7f)) && Near(m.m[2][0],std::sin(0.7f)),
          "pitch 0 is the game's own yaw matrix");
    // Pitch > 0 brings the model's top toward the camera (+Z): seen from above.
    const ViewCamera down{0,0.5f,1,0,false};
    const Matrix4 t=Place({0,0,1920,1080},down,{},0,16.f/9.f);
    Check(t.m[1][2]>0,"pitch > 0 tilts the top toward the camera");
}

// The squad in a row: four equal columns, each soldier's feet under its column's centre and in the viewport's lower half,
// left to right; a click finds its column.
static void Squad() {
    const ViewRect r{638,130,634,340};
    float prev=-1;
    for(int i=0;i<kSquadMost;++i){
        const ViewRect c=SquadRectOf(r,kSquadMost,i);
        Check(Near(c.w,r.w/4) && Near(c.x,r.x+c.w*static_cast<float>(i)) && c.h==r.h,"a quarter of the width each");
        for(int k=0;k<kCameraPresetCount;++k){
            float feet[2];
            FeetOf(c,kCameraPresets[k],16.f/9.f,feet);
            Check(feet[0]>=c.x && feet[0]<c.x+c.w,"the feet in the column");
            if(k==static_cast<int>(CameraPreset::closeUp))Check(feet[1]>r.y+r.h,"特写: the feet below the viewport (no ring)");
            else Check(feet[1]>r.y+r.h*0.5f && feet[1]<=r.y+r.h,"the feet in the viewport's lower half");
            if(k==1){Check(Near(feet[0],c.x+c.w*0.5f,4.f),"front view: the feet under the column's centre (perspective: a few px)");Check(feet[0]>prev,"left to right");prev=feet[0];}
        }
        Check(SquadSlotAt(r,kSquadMost,c.x+c.w*0.5f,r.y+10)==i,"a click in the column picks its soldier");
    }
    Check(SquadSlotAt(r,4,r.x-1,r.y+10)==-1 && SquadSlotAt(r,4,r.x+5,r.y+r.h+1)==-1,"outside the viewport: none");
    Check(SquadSlotAt(r,2,r.x+r.w*0.75f,r.y+1)==1 && SquadRectOf(r,2,2).w==0,"two soldiers: halves; past the count empty");
    Check(Near(SquadRectOf(r,9,3).w,r.w/4),"more than four: four columns");
}

// 自由 turned by hand: the free preset until moved, then absolute from the yaw the view drew the model with; pitch and
// distance held in their ranges; YawOf reads back the yaw Place built.
static void FreeLooks() {
    using namespace crew::roompreview;
    FreeLook l;
    const ViewCamera c0=CameraOf(l);
    Check(!l.moved && c0.followStand && c0.yaw==kCameraPresets[0].yaw && c0.pitch==kCameraPresets[0].pitch,"unmoved: the free preset");
    const ViewRect r{638,130,634,340};
    for(float yaw:{0.f,0.7f,-2.5f,3.0f}) {
        ViewCamera c=kCameraPresets[1];
        c.yaw=yaw;c.pitch=0.4f;
        Check(Near(YawOf(Place(r,c,ModelFrame{},0.f,16.f/9.f)),yaw),"YawOf reads Place's yaw back (pitched too)");
    }
    Turn(&l,0,0,1.f);
    Check(!l.moved,"no turn: still the preset");
    Turn(&l,0.2f,0.f,1.f);
    ViewCamera c=CameraOf(l);
    Check(l.moved && !c.followStand && Near(c.yaw,1.2f) && Near(c.pitch,kCameraPresets[0].pitch) &&
          Near(c.distance,kCameraPresets[0].distance),"the first turn: from the stand's yaw, absolute after");
    Turn(&l,0.1f,0.f,-3.f);
    Check(Near(CameraOf(l).yaw,1.3f),"later turns: the stand's yaw no longer counts");
    Turn(&l,0,5.f,0);
    Check(Near(l.pitch,kLookPitchMax),"pitch held at its top");
    Turn(&l,0,-10.f,0);
    Check(Near(l.pitch,kLookPitchMin),"pitch held at its bottom");
    Turn(&l,6.f,0,0);
    Check(l.yaw>-3.1416f && l.yaw<=3.1416f,"yaw wrapped");
    const float d=l.distance;
    Zoom(&l,1,0);
    Check(Near(l.distance,d*kLookZoomStep),"a notch away: closer");
    Zoom(&l,-1,0);
    Check(Near(l.distance,d),"a notch back: as far again");
    Zoom(&l,40,0);
    Check(Near(l.distance,kLookDistanceMin),"held at the nearest");
    Zoom(&l,-40,0);
    Check(Near(l.distance,kLookDistanceMax),"held at the farthest");
    FreeLook z;
    Zoom(&z,1,0.5f);
    Check(z.moved && Near(z.yaw,0.5f) && Near(z.distance,kCameraPresets[0].distance*kLookZoomStep),"zoom first: from the stand too");
}

static void GroundHullPanel() {
    const ViewRect rect{592,176,744,680};
    const VehicleBounds hull{{-13.f,-1.f,-20.f},{9.f,6.f,17.f}};
    for(const float aspect:{4.f/3.f,16.f/9.f,21.f/9.f}){
        for(int preset=0;preset<4;++preset){
            const auto placement=PlaceVehicle(rect,kCameraPresets[preset],hull,0.78f,aspect);
            for(int corner=0;corner<8;++corner){
                float point[3],screen[2];
                for(int axis=0;axis<3;++axis)point[axis]=(corner&(1<<axis)) ? hull.hi[axis] : hull.lo[axis];
                ScreenOf(placement,point,aspect,screen);
                Check(screen[0]>=rect.x && screen[0]<=rect.x+rect.w &&
                      screen[1]>=rect.y && screen[1]<=rect.y+rect.h,"ground hull fits the preview panel");
            }
        }
    }
}

int main() {
    GroundHullPanel();
    FreeLooks();
    Ndcs();
    StockProjection();
    Placement();
    Presets();
    Squad();
    std::printf("preview_camera_test: %d/%d checks passed\n",checks-failed,checks);
    return failed ? 1 : 0;
}
