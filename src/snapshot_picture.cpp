// The picture frame from the snapshots (snapshot_picture.h).
#include "snapshot_picture.h"
#include "worker_pool.h"
#include <cmath>
#include <cstring>
#include <immintrin.h>

namespace crew::snapshot {
namespace {
constexpr float kMeshReach=3.f;                     // a mesh's reach past its bones
constexpr float kCascade[3]={40.f,160.f,600.f};     // the shadow volumes' radii, centred as far ahead of the eye
constexpr float kSun[3]={0.4243f,-0.8f,0.4243f};
std::int64_t Now() noexcept { LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart; }
float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }

// a + (b - a) * t on a bone's twelve floats. The angle between two steps is small (more is a cut), so the matrices are
// blended as they are; the shrink of the axes is below (angle^2)/8.
void BlendBone(const float* a,const float* b,__m128 t,const float* shift,float* out) noexcept {
    const __m128 a0=_mm_loadu_ps(a),a1=_mm_loadu_ps(a+4);
    const __m128 a2=_mm_add_ps(_mm_loadu_ps(a+8),_mm_setr_ps(0.f,shift[0],shift[1],shift[2]));
    _mm_storeu_ps(out,_mm_add_ps(a0,_mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(b),a0),t)));
    _mm_storeu_ps(out+4,_mm_add_ps(a1,_mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(b+4),a1),t)));
    _mm_storeu_ps(out+8,_mm_add_ps(a2,_mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(b+8),a2),t)));
}
}

void Picture::SetViews(const FrameView& view) {
    haveCamera_=false;
    const auto* cam=view.cur->Data<CameraRow>(Section::Cameras);
    if(!cam || !view.cur->Rows(Section::Cameras))return;
    float world[16];
    std::memcpy(world,cam->world,sizeof world);
    float fov=cam->fov;
    const auto* old=view.prev ? view.prev->Data<CameraRow>(Section::Cameras) : nullptr;
    if(old && view.prev->Rows(Section::Cameras) && old->view==cam->view) {
        float moved=0;
        for(int i=0;i<3;++i){const float d=world[12+i]-old->world[12+i]-shift_[i];moved+=d*d;}
        if(moved<100.f && Dot(world+8,old->world+8)>0.54f) {
            for(int i=0;i<16;++i) {
                const float from=old->world[i]+(i>=12 && i<15 ? shift_[i-12] : 0.f);
                world[i]=from+(world[i]-from)*alpha_;
            }
            fov=old->fov+(fov-old->fov)*alpha_;
        }
    }
    auto& v=camera_;
    std::memcpy(v.right,world,12);std::memcpy(v.up,world+4,12);std::memcpy(v.ahead,world+8,12);std::memcpy(v.eye,world+12,12);
    if(!(fov>0.05f && fov<3.f))fov=1.f;
    const float half=fov*0.5f,side=std::atan(std::tan(half)*(16.f/9.f));
    v.sideX=std::cos(side);v.sideZ=std::sin(side);v.topY=std::cos(half);v.topZ=std::sin(half);
    v.reach=6000.f;
    haveCamera_=true;
}

std::uint32_t Picture::Views(const float* centre,float radius,float& distance) const noexcept {
    const auto& v=camera_;
    const float d[3]={centre[0]-v.eye[0],centre[1]-v.eye[1],centre[2]-v.eye[2]};
    const float x=std::fabs(Dot(d,v.right)),y=std::fabs(Dot(d,v.up)),z=Dot(d,v.ahead);
    distance=std::sqrt(Dot(d,d));
    std::uint32_t views=0;
    if(z>-radius && z<v.reach+radius && x*v.sideX-z*v.sideZ<=radius && y*v.topY-z*v.topZ<=radius)views=1;
    // A shadow volume is a cylinder along the sun round a sphere ahead of the eye.
    for(int i=0;i<3;++i) {
        float r[3];
        for(int k=0;k<3;++k)r[k]=d[k]-v.ahead[k]*kCascade[i];
        const float along=Dot(r,kSun),off=Dot(r,r)-along*along,reach=kCascade[i]+radius;
        if(off<=reach*reach && std::fabs(along)<=2.f*kCascade[i]+radius)views|=2u<<i;
    }
    return views;
}

void Picture::PlaceScenery(const float* eye) {
    // Placed once, over the ground round where the first frame looked from: uneven, denser near the middle.
    scenery_.resize(sceneryCount_);
    std::uint32_t seed=0x2F6E2B1u;
    const auto next=[&] {
        seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
        return static_cast<float>(seed>>8)*(1.f/16777216.f);
    };
    for(auto& b:scenery_) {
        const float away=1400.f*std::sqrt(next())*(0.3f+0.7f*next()),turn=6.2831853f*next();
        b.centre[0]=eye[0]+away*std::cos(turn);b.centre[1]=eye[1]+10.f*next();b.centre[2]=eye[2]+away*std::sin(turn);
        b.radius=3.f+17.f*next();
        b.mesh=0x2000u+static_cast<std::uint32_t>(400.f*next()*next());
    }
}

void Picture::CullRoots(void* self,std::uint32_t begin,std::uint32_t end) noexcept {
    auto& p=*static_cast<Picture*>(self);
    for(auto i=begin;i<end;++i) {
        const auto& r=p.rows_[i];
        // Where it is at the end of the step: it moves less than its margin within one.
        p.rowViews_[i]=r.flags&kHidden ? 0 :
            static_cast<std::uint8_t>(p.Views(r.centre,r.radius+kMeshReach,p.rowDistance_[i]));
    }
}
void Picture::CullScenery(void* self,std::uint32_t begin,std::uint32_t end) noexcept {
    auto& p=*static_cast<Picture*>(self);
    for(auto i=begin;i<end;++i)p.boxViews_[i]=static_cast<std::uint8_t>(p.Views(p.scenery_[i].centre,p.scenery_[i].radius,p.boxDistance_[i]));
}
void Picture::Blend(void* self,std::uint32_t begin,std::uint32_t end) noexcept {
    auto& p=*static_cast<Picture*>(self);
    const __m128 t=_mm_set1_ps(p.alpha_);
    for(auto i=begin;i<end;++i) {
        const auto& v=p.visible_[i];
        const auto& r=p.rows_[v.row];
        const auto* cur=p.cur_+r.poseOffset;
        auto* out=p.bones_.data()+v.bones;
        if(!v.old)std::memcpy(out,cur,sizeof(BoneRow)*r.poseCount);
        else {
            const auto* old=p.prev_+v.old->poseOffset;
            for(std::uint32_t b=0;b<r.poseCount;++b)BlendBone(old[b].m,cur[b].m,t,p.shift_,out[b].m);
        }
    }
}
void Picture::Write(void* self,std::uint32_t begin,std::uint32_t end) noexcept {
    auto& p=*static_cast<Picture*>(self);
    for(auto i=begin;i<end;++i) {
        const auto& d=p.packets_[i];
        auto& out=p.instances_[i];
        out.pose=d.pose;out.source=d.source;out.pad[0]=out.pad[1]=0;
        if(d.source&kScenery) {
            const auto& b=p.scenery_[d.source&~kScenery];
            const float m[12]={1,0,0,0,1,0,0,0,1,b.centre[0],b.centre[1],b.centre[2]};
            std::memcpy(out.world,m,sizeof m);
        } else std::memcpy(out.world,p.bones_[d.pose].m,sizeof out.world);
    }
}

void Picture::Sort() {
    // Three passes of eleven bits: view and mesh group equal states, depth runs front to back inside.
    sorting_.resize(packets_.size());
    static constexpr std::uint32_t kDigit=2048;
    std::uint32_t at[3][kDigit]{};
    for(const auto& p:packets_){++at[0][p.key&2047];++at[1][(p.key>>11)&2047];++at[2][p.key>>22];}
    for(int pass=0;pass<3;++pass) {
        std::uint32_t sum=0;
        for(auto& n:at[pass]){const auto c=n;n=sum;sum+=c;}
        for(const auto& p:packets_)sorting_[at[pass][(p.key>>(11*pass))&2047]++]=p;
        packets_.swap(sorting_);
    }
}

bool Picture::Make(const FrameView& view) {
    using workers::Lane;
    using workers::ParallelFor;
    counts_={};
    packets_.clear();groups_.clear();visible_.clear();
    if(!view) {
        bones_.clear();instances_.clear();scenery_.clear();times_={};
        return true;
    }
    const auto& cur=*view.cur;
    int faults=0;
    rows_=cur.Data<RootRow>(Section::Roots);
    const auto count=rows_ ? cur.Rows(Section::Roots) : 0;
    cur_=cur.Data<BoneRow>(Section::Poses);curBones_=cur.Rows(Section::Poses);
    prev_=view.prev ? view.prev->Data<BoneRow>(Section::Poses) : nullptr;
    prevBones_=prev_ ? view.prev->Rows(Section::Poses) : 0;
    alpha_=view.alpha;
    for(int i=0;i<3;++i)shift_[i]=view.prev ? static_cast<float>(view.prev->Header().origin[i]-cur.Header().origin[i]) : 0.f;
    index_.Build(view.prev);
    SetViews(view);
    counts_.roots=count;
    times_.acquired=Now();
    if(!haveCamera_ || !cur_) {
        bones_.clear();instances_.clear();
        times_.culled=times_.blended=times_.packed=times_.acquired;
        return true;
    }

    if(sceneryCount_) {
        const auto& origin=cur.Header().origin;
        if(scenery_.empty())PlaceScenery(camera_.eye);
        else for(int k=0;k<3;++k)if(sceneryOrigin_[k]!=origin[k]) {
            // The picture thread owns this cache. Do not mutate it from
            // the simulation's origin callback or assume it drew view.prev.
            const double delta=sceneryOrigin_[k]-origin[k];
            for(auto& b:scenery_)b.centre[k]=static_cast<float>(b.centre[k]+delta);
        }
        std::memcpy(sceneryOrigin_,origin,sizeof sceneryOrigin_);
    }
    rowViews_.resize(count);rowDistance_.resize(count);
    boxViews_.resize(scenery_.size());boxDistance_.resize(scenery_.size());
    faults+=ParallelFor(Lane::Frame,count,512,&CullRoots,this);
    faults+=ParallelFor(Lane::Frame,static_cast<std::uint32_t>(scenery_.size()),1024,&CullScenery,this);
    std::uint32_t bones=0;
    for(std::uint32_t i=0;i<count;++i) {
        const auto& r=rows_[i];
        if(!rowViews_[i] || !r.poseCount || r.poseOffset+static_cast<std::uint64_t>(r.poseCount)>curBones_)continue;
        const RootRow* old=nullptr;
        if(alpha_<1.f && !(r.flags&(kNew|kCut))) {
            old=index_.Find(r);
            // Another skeleton (a changed model): as it is.
            if(old && (old->poseCount!=r.poseCount || old->poseOffset+static_cast<std::uint64_t>(old->poseCount)>prevBones_))old=nullptr;
        }
        visible_.push_back({i,bones,rowViews_[i],old,rowDistance_[i]});
        bones+=r.poseCount;
        counts_.blended+=old!=nullptr;
    }
    bones_.resize(bones);
    counts_.visible=static_cast<std::uint32_t>(visible_.size());counts_.bones=bones;
    times_.culled=Now();

    faults+=ParallelFor(Lane::Frame,counts_.visible,24,&Blend,this);
    times_.blended=Now();

    const auto depth=[](float d) {
        const float at=d*16.f;
        return at>=65535.f ? 65535u : static_cast<std::uint32_t>(at);
    };
    for(const auto& v:visible_)for(std::uint32_t w=0;w<kViews;++w)if(v.views>>w&1)for(std::uint32_t k=0;k<kDrawsPerModel;++k)
        packets_.push_back({w<<30|((rows_[v.row].meshRow*kDrawsPerModel+k)&0x3FFFu)<<16|depth(v.distance),v.row,v.bones});
    for(std::uint32_t i=0;i<scenery_.size();++i)for(std::uint32_t w=0;w<kViews;++w)if(boxViews_[i]>>w&1)
        packets_.push_back({w<<30|(scenery_[i].mesh&0x3FFFu)<<16|depth(boxDistance_[i]),kScenery|i,0});
    Sort();
    instances_.resize(packets_.size());
    faults+=ParallelFor(Lane::Frame,static_cast<std::uint32_t>(packets_.size()),1024,&Write,this);
    for(std::uint32_t i=0;i<packets_.size();++i) {
        const auto state=packets_[i].key>>16;
        if(groups_.empty() || (groups_.back().view<<14|groups_.back().mesh)!=state)groups_.push_back({state>>14,state&0x3FFFu,i,0});
        ++groups_.back().count;
    }
    counts_.packets=static_cast<std::uint32_t>(packets_.size());
    counts_.groups=static_cast<std::uint32_t>(groups_.size());
    times_.packed=Now();
    return faults==0;
}
}  // namespace crew::snapshot
