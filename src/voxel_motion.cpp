// Voxel buildings: one block that fell, in Havok's world (voxel_motion.h). Its rules are voxel_motion_rules.cpp's.
//
// What moves the host's block is decided in one place, Begin's `keyframed`: false, and Havok does, Step reads what came of it
// and holds it to the rules. True is a guest's, which follows the host's.
#include "voxel_motion.h"
#include <cmath>
#include <utility>

namespace crew::voxel {
namespace {
float Length(const float v[3]) noexcept { return std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]); }
// The velocity of a point of a body, by that of its centre.
void PointMoves(const Motion& m,const Pose& pose,const float centre[3],const float point[3],float out[3]) noexcept {
    const float apart[3]{point[0]-centre[0],point[1]-centre[1],point[2]-centre[2]};
    float arm[3];
    Turn(pose.rotation,apart,arm);
    out[0]=m.linear[0]+m.angular[1]*arm[2]-m.angular[2]*arm[1];
    out[1]=m.linear[1]+m.angular[2]*arm[0]-m.angular[0]*arm[2];
    out[2]=m.linear[2]+m.angular[0]*arm[1]-m.angular[1]*arm[0];
}
}  // namespace

Falling::~Falling() { if(Valid(body_))port_.Destroy(body_); }

bool Falling::Begin(std::shared_ptr<const Form> form,ShapeHandle shape,const Pose& at,const BodyLook& look,float topAtStart,bool keyframed) noexcept {
    if(!Valid(body_) && Valid(shape) && form && form->kg>0)body_=port_.MakeDynamic(shape,at,form->mass,look,keyframed);
    else form.reset();
    if(Valid(shape))port_.Release(shape);       // the body has its own reference
    if(!form || !Valid(body_))return false;
    float centre[3];
    Place(at,form->centre,centre);
    form_=std::move(form);
    flight_=Flight{topAtStart,centre[1],0,0};
    pose_=at;motion_={};
    stillAt_=at;
    for(int a=0;a<3;++a)stillAt_.position[a]=centre[a]+1;   // nowhere it is: the first step says where
    keyframed_=keyframed;fall_=Fall::moving;
    return true;
}

bool Falling::Reshape(std::shared_ptr<const Form> form,ShapeHandle shape) noexcept {
    const bool done=Valid(body_) && Valid(shape) && form && form->kg>0 && port_.SetShape(body_,shape);
    if(Valid(shape))port_.Release(shape);
    if(!done)return false;
    if(!Lying()) {
        port_.SetMass(body_,form->mass);
        PointMoves(motion_,pose_,form_->centre,form->centre,motion_.linear);
        if(!keyframed_)port_.SetMotion(body_,motion_);
    }
    // The centre is elsewhere in the body now, and so is what it may have won since it left.
    float was[3],now[3];
    Place(pose_,form_->centre,was);Place(pose_,form->centre,now);
    flight_.centreAtStart+=now[1]-was[1];
    for(int a=0;a<3;++a)stillAt_.position[a]+=now[a]-was[a];
    form_=std::move(form);
    return true;
}

bool Falling::Step(float seconds,std::vector<Landing>* landings) noexcept {
    if(!Valid(body_))return false;
    if(Lying())return true;
    Pose pose;
    Motion now;
    if(!port_.Read(body_,&pose,&now)) {
        port_.Destroy(body_);
        body_={};
        return false;
    }
    pose_=pose;
    if(keyframed_){motion_=now;return true;}
    Landing landing;
    if(landings!=nullptr && LandingOf(*form_,pose_,motion_,now,seconds,&landing))try { landings->push_back(landing); } catch(...) {}
    if(Tame(flight_,*form_,pose_,&now))port_.SetMotion(body_,now);
    motion_=now;
    ++flight_.frames;
    // By where it is, not by the speed of a step: blocks that lean on each other are never quite without one, and go nowhere.
    float centre[3],off[3];
    Place(pose_,form_->centre,centre);
    float turned=0;
    for(int a=0;a<3;++a)off[a]=centre[a]-stillAt_.position[a];
    for(int a=0;a<4;++a)turned+=pose_.rotation[a]*stillAt_.rotation[a];
    const bool there=Length(off)<=kStillMoves && 2*std::acos(std::min(std::abs(turned),1.0f))<=kStillTurns;
    if(!there){for(int a=0;a<3;++a)stillAt_.position[a]=centre[a];for(int a=0;a<4;++a)stillAt_.rotation[a]=pose_.rotation[a];}
    flight_.still=there ? flight_.still+1 : 0;
    return true;
}

void Falling::Follow(const Pose& target,float seconds) noexcept {
    if(Valid(body_) && keyframed_ && !Lying() && seconds>0)port_.Keyframe(body_,target,seconds);
}

void Falling::Lie(const Pose& at) noexcept {
    if(!Valid(body_) || Lying())return;
    port_.Freeze(body_,at);
    pose_=at;
    fall_=Fall::soft;
    motion_={};
}

bool Falling::Harden(const std::vector<Somebody>& there) noexcept {
    if(!Valid(body_) || fall_!=Fall::soft)return Hard();
    for(const Somebody& s:there)if(Inside(*form_,pose_,s))return false;
    port_.Harden(body_);
    fall_=Fall::hard;
    return true;
}

void Falling::Shift(const float offset[3]) noexcept {
    for(int a=0;a<3;++a){pose_.position[a]+=offset[a];stillAt_.position[a]+=offset[a];}
    flight_.topAtStart+=offset[1];
    flight_.centreAtStart+=offset[1];
}

}  // namespace crew::voxel
