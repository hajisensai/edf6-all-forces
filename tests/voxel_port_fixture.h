// A Port that is no game: it writes down what it is asked, counts every reference, says no when told to, and moves its
// dynamic bodies as a free fall would (tests/voxel_collision_test.cpp, tests/voxel_motion_test.cpp).
#pragma once
#include "voxel_collision.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace voxeltest {
using namespace crew::voxel;
namespace collisiongroup=crew::collisiongroup;

class Recorder : public Port {
public:
    struct Shape { int refs=1;std::vector<Block> boxes; };
    struct Made { Shape* shape=nullptr;Pose pose{};Motion motion{};Mass mass{};std::uint32_t filter=0;void* owner=nullptr;int type=0;bool fell=false; };  // 0 static 1 keyframed 2 dynamic
    std::map<Shape*,int> live;                  // the shapes there are
    std::map<std::uint32_t,Made> bodies;
    std::vector<std::string> said;
    bool stock=true;
    int refuseAt=-1,asked=0;                    // the call that is refused, of those that may be
    bool refuseShow=false,onlyReshape=false;    // the stock's cannot be put back; refuseAt counts the changes of shape alone
    int errors=0;                               // a shape or a body used that is not there
    int closed=0,late=0,freed=0;                // while closed (the game's thread): shapes asked for all the same, and shapes that went for good
    std::vector<Block> woken;
    double cost=0;int bodily=0;                 // ms that Havok takes for a body or its shape changed, and how many of these there were

    ~Recorder() override { for(auto& [s,n]:live)delete s; }
    std::uint32_t Refs() const { std::uint32_t n=0;for(const auto& [s,z]:live)n+=static_cast<std::uint32_t>(s->refs);return n; }
    int Count(const std::string& what) const { int n=0;for(const auto& s:said)n+=s==what;return n; }
    void Clear() { said.clear();woken.clear();asked=0;refuseAt=-1; }

    void Spend() noexcept {
        ++bodily;
        const auto to=std::chrono::steady_clock::now()+std::chrono::duration<double,std::milli>(cost);
        while(std::chrono::steady_clock::now()<to) {}
    }
    ShapeHandle MakeShape(const std::vector<Block>& boxes) noexcept override {
        said.push_back("shape");
        late+=closed;
        if(Refused() || boxes.empty() || boxes.size()>kMostBoxes)return {};
        auto* s=new Shape;s->boxes=boxes;live[s]=0;
        return {s};
    }
    void Release(ShapeHandle h) noexcept override { Drop(static_cast<Shape*>(h.shape)); }
    BodyHandle MakeStatic(ShapeHandle shape,const Pose& pose,const BodyLook& look) noexcept override {
        said.push_back("static");
        Spend();
        return Make(shape,pose,{},look.filter,look.owner,0);
    }
    BodyHandle MakeDynamic(ShapeHandle shape,const Pose& pose,const Mass& mass,const BodyLook& look,bool keyframed) noexcept override {
        said.push_back("dynamic");
        return Make(shape,pose,mass,FallenFilter(Fall::moving),look.owner,keyframed ? 1 : 2);
    }
    bool SetShape(BodyHandle body,ShapeHandle shape) noexcept override {
        said.push_back("reshape");
        Spend();
        Made* const b=Of(body);
        if(b==nullptr || Refused(true))return false;
        auto* const s=static_cast<Shape*>(shape.shape);
        if(live.count(s)==0){++errors;return false;}
        ++s->refs;Drop(b->shape);b->shape=s;
        return true;
    }
    void Destroy(BodyHandle body) noexcept override {
        said.push_back("destroy");
        if(lost.erase(body.id)!=0)return;
        if(Made* const b=Of(body)){Drop(b->shape);bodies.erase(body.id);}
    }
    bool Read(BodyHandle body,Pose* pose,Motion* motion) noexcept override {
        if(lost.count(body.id)!=0)return false;
        const Made* const b=Of(body);
        if(b==nullptr)return false;
        *pose=b->pose;*motion=b->motion;
        return true;
    }
    void SetMotion(BodyHandle body,const Motion& motion) noexcept override { said.push_back("motion");if(Made* b=Of(body))b->motion=motion; }
    void SetMass(BodyHandle body,const Mass& mass) noexcept override { said.push_back("mass");if(Made* b=Of(body))b->mass=mass; }
    void Freeze(BodyHandle body,const Pose& at) noexcept override {
        said.push_back("freeze");
        if(Made* b=Of(body)){b->type=0;b->pose=at;b->motion={};}
    }
    void Harden(BodyHandle body) noexcept override {
        said.push_back("harden");
        if(Made* b=Of(body)){if(b->type!=0)++errors;b->filter=FallenFilter(Fall::hard);}
    }
    bool Fallen(BodyHandle body) const noexcept override {
        const auto it=bodies.find(body.id);
        return it!=bodies.end() && it->second.fell;
    }
    void Keyframe(BodyHandle body,const Pose& target,float) noexcept override {
        said.push_back("keyframe");
        if(Made* b=Of(body)){if(b->type!=1)++errors;b->pose=target;}
    }
    bool ShowStock(const BodyLook&,bool shown) noexcept override {
        said.push_back(shown ? "show" : "hide");
        if(Refused() || (shown && refuseShow))return false;
        stock=shown && !lies;
        again=again || shown;
        return true;
    }
    struct Stands { void* owner=nullptr;std::uint32_t id=0;Pose pose{};Block box{}; };      // the stock's, one body each
    std::vector<Stands> stands;
    bool lies=false;                            // says they are back, and they are not
    float aside=0;                              // m they come back over where they were
    bool again=false;                           // they were put back once
    bool Off(const Stands& s) const noexcept { return !stock && s.owner==stands.front().owner; }       // the one building that is taken off
    bool Stock(const BodyLook& look,std::vector<StockBody>* out) noexcept override {
        out->clear();
        for(const Stands& s:stands)if(s.owner==look.owner)out->push_back({s.id,kStandingLayer,!Off(s),!Off(s)});
        return true;
    }
    bool Ray(const float from[3],const float to[3],RayMet* out) noexcept override {
        float best=2;
        const auto meet=[&](const Pose& pose,const std::vector<Block>& boxes,std::uint32_t id,void* owner) {
            const auto local=[&](const float p[3],float out[3]) {
                const float q[4]={-pose.rotation[0],-pose.rotation[1],-pose.rotation[2],pose.rotation[3]};
                const float v[3]={p[0]-pose.position[0],p[1]-pose.position[1],p[2]-pose.position[2]};
                const float t[3]={2*(q[1]*v[2]-q[2]*v[1]),2*(q[2]*v[0]-q[0]*v[2]),2*(q[0]*v[1]-q[1]*v[0])};
                for(int i=0;i<3;++i)out[i]=v[i]+q[3]*t[i]+q[(i+1)%3]*t[(i+2)%3]-q[(i+2)%3]*t[(i+1)%3];
            };
            float la[3],lb[3];
            local(from,la);local(to,lb);
            for(const Block& box:boxes) {
                float at=best;
                if(!Meets(box,la,lb,&at) || at>=best)continue;
                best=at;out->body=id;out->owner=owner;
                for(int i=0;i<3;++i)out->point[i]=from[i]+(to[i]-from[i])*at;
            }
        };
        for(const Stands& s:stands)if(!Off(s)){Pose at=s.pose;at.position[1]+=again ? aside : 0.0f;meet(at,{s.box},s.id,s.owner);}
        for(const auto& [id,b]:bodies)if(b.type==0 && !b.fell && b.shape)meet(b.pose,b.shape->boxes,id,b.owner);
        return best<=1;
    }
    void SetOwner(BodyHandle body,void* owner) noexcept override { if(Made* b=Of(body))b->owner=owner;else ++errors; }
    void WakeNear(const float low[3],const float high[3]) noexcept override {
        Block b;for(int a=0;a<3;++a){b.low[a]=low[a];b.high[a]=high[a];}
        woken.push_back(b);
    }
    // Havok lost the body: it fell out of the world.
    void Lose(BodyHandle body) { if(Made* b=Of(body)){Drop(b->shape);bodies.erase(body.id);lost[body.id]=1;} }

private:
    std::map<std::uint32_t,int> lost;
    std::uint32_t next=0;
    bool Refused(bool reshape=false) noexcept { return (!onlyReshape || reshape) && asked++==refuseAt; }
    Made* Of(BodyHandle h) noexcept {
        const auto it=bodies.find(h.id);
        if(it==bodies.end()){++errors;return nullptr;}
        return &it->second;
    }
    void Drop(Shape* s) noexcept {
        if(live.count(s)==0){++errors;return;}
        if(--s->refs==0){live.erase(s);delete s;freed+=closed;}
    }
    BodyHandle Make(ShapeHandle shape,const Pose& pose,const Mass& mass,std::uint32_t filter,void* owner,int type) noexcept {
        if(Refused())return {};
        auto* const s=static_cast<Shape*>(shape.shape);
        if(live.count(s)==0){++errors;return {};}
        ++s->refs;
        bodies[next]={s,pose,{},mass,filter,owner,type,mass.kg>0};
        return {next++};
    }
};
}  // namespace voxeltest
