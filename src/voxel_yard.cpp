// voxel_yard.h: the damaged buildings and their frame.
#include "voxel_yard.h"
#include "thread_cpu.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <numeric>

namespace crew::voxel {
namespace {

constexpr int kMostAnew=3;                      // so many tries in a row and nothing of it ever stood: the building is not one for us
constexpr double kAskReloaded=2;                // s after it came in: what a block lies on may still be on its way in
constexpr float kInWall=0.25f;                  // of somebody's half size about his middle: that much of him in a wall that is new is no leaning on it
constexpr float kElbowHeap=0.5f;                // m kept clear of people where rubble goes
constexpr float kLongDrop=60.0f;               // m a block let go of when its building goes may come down
constexpr float kStruckSpeed=2.0f;              // m/s a moving block hurts from
constexpr float kStruckAgain=0.5f;              // s before the same block hurts again
constexpr std::int32_t kStray=kUnit*64;         // a hit a guest tells of is on the building, or near it
constexpr float kLoose=0.35f;                   // m: a block that lies this near to where something solid went is asked whether it still lies
constexpr double kLongJobMs=100;               // of the worker: the log says which building's, and what of it took so long
constexpr float kMostHalf=8,kMostTall=16;     // m: who is bigger finds no way out on foot through any hole
constexpr double kReviewMs=0.25;                // a tick for those questions; at least one

void Add(Bounds* b,const float p[3]) noexcept { for(int a=0;a<3;++a){b->low[a]=(std::min)(b->low[a],p[a]);b->high[a]=(std::max)(b->high[a],p[a]);} }
bool Touch(const Bounds& a,const Bounds& b,float room) noexcept {
    for(int k=0;k<3;++k)if(a.low[k]>b.high[k]+room || b.low[k]>a.high[k]+room)return false;
    return true;
}
Bounds Turned(const Pose& pose,const float low[3],const float high[3]) noexcept {
    Bounds out;
    for(int i=0;i<8;++i) {
        const float c[3]={i&1 ? high[0] : low[0],i&2 ? high[1] : low[1],i&4 ? high[2] : low[2]};
        float w[3];
        Place(pose,c,w);Add(&out,w);
    }
    return out;
}
Bounds BoundsOf(const Form& form,const Pose& pose) noexcept {
    Bounds out;
    for(const auto& c:form.corners){float w[3];Place(pose,c.data(),w);Add(&out,w);}
    return out;
}
void Back(const Pose& pose,const float world[3],float out[3]) noexcept {
    const float d[3]={world[0]-pose.position[0],world[1]-pose.position[1],world[2]-pose.position[2]};
    const float conj[4]={-pose.rotation[0],-pose.rotation[1],-pose.rotation[2],pose.rotation[3]};
    Turn(conj,d,out);
}
void Times(const float a[4],const float b[4],float out[4]) noexcept {
    out[0]=a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1];
    out[1]=a[3]*b[1]-a[0]*b[2]+a[1]*b[3]+a[2]*b[0];
    out[2]=a[3]*b[2]+a[0]*b[1]-a[1]*b[0]+a[2]*b[3];
    out[3]=a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2];
}
Pose Between(const Pose& a,const Pose& b,float t) noexcept {
    Pose p;
    float dot=0,n=0;
    for(int k=0;k<4;++k)dot+=a.rotation[k]*b.rotation[k];
    for(int k=0;k<3;++k)p.position[k]=a.position[k]+(b.position[k]-a.position[k])*t;
    for(int k=0;k<4;++k){p.rotation[k]=a.rotation[k]+((dot<0 ? -b.rotation[k] : b.rotation[k])-a.rotation[k])*t;n+=p.rotation[k]*p.rotation[k];}
    n=std::sqrt(n);
    if(!(n>1e-6f))return b;
    for(float& r:p.rotation)r/=n;
    return p;
}
// The solid cell of `g` nearest to `p` (cells of its lattice within `most` each way): the distance to its middle, m.
float NearestCell(const Grid& g,Int3 p,int most) noexcept {
    const auto at=[](std::int32_t v,std::int32_t o,std::int32_t s) noexcept { return static_cast<std::int32_t>(std::floor(static_cast<double>(v-o)/s)); };
    const Int3 c{at(p.x,g.origin.x,g.cell.x),at(p.y,g.origin.y,g.cell.y),at(p.z,g.origin.z,g.cell.z)};
    float best=1e30f;
    for(int y=-most;y<=most;++y)for(int z=-most;z<=most;++z)for(int x=-most;x<=most;++x) {
        if(!IsSolid(g.At(c.x+x,c.y+y,c.z+z)))continue;
        const auto gap=[](std::int32_t v,std::int32_t o,std::int32_t s,std::int32_t n) noexcept { return static_cast<float>(v-(o+s*n+s/2))/kUnit; };
        const float d[3]={gap(p.x,g.origin.x,g.cell.x,c.x+x),gap(p.y,g.origin.y,g.cell.y,c.y+y),gap(p.z,g.origin.z,g.cell.z,c.z+z)};
        best=(std::min)(best,std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]));
    }
    return best;
}
// How far down from a point (local m) a body's matter begins: 0, the point is in it; `most`, none so near.
float Down(Met& of,const Pose& pose,const float point[3],float most) {
    const float low[3]={point[0],point[1]-most,point[2]};
    float from[3],to[3],at=1;
    Back(pose,point,from);Back(pose,low,to);
    return of.Ray(from,to,&at) ? at*most : most;
}
Met& MetOf(std::unique_ptr<Met>* kept,const std::shared_ptr<const Grid>& grid) {
    if(!*kept || (*kept)->Of()!=grid)*kept=std::make_unique<Met>(grid);
    return **kept;
}
// The undersides of a turned body, a piece no longer than a cell each: f(the point its lowest corner is level with, under its middle).
// Of its boxes, not its cells: it lies on what it is met with.
template<class F> void EachUnder(const Form& form,const Pose& pose,const F& f) {
    float up[3]{};                              // of each of its axes, the way up
    for(int a=0;a<3;++a){float axis[3]{},w[3];axis[a]=1;Turn(pose.rotation,axis,w);up[a]=w[1];}
    // One that lies askew: each of its faces that looks down, as triangles round its middle no longer than a cell.
    const auto askew=[&](const Block& b) {
        const Prism prism=PrismOf(b);
        const int n=prism.count/2;
        float at[2*kCorners][3];
        for(int c=0;c<prism.count;++c)Place(pose,prism.corners[c],at[c]);
        const float longest=*std::max_element(form.cell,form.cell+3);
        for(int side=0;side<prism.sides;++side) {
            float out[3];
            Turn(pose.rotation,prism.planes[side],out);
            if(out[1]>-1e-3f)continue;
            const float* round[kCorners];
            int corners=0;
            if(side<2)for(;corners<n;++corners)round[corners]=at[side*n+corners];
            else for(const int c:{side-2,(side-1)%n,n+(side-1)%n,n+side-2})round[corners++]=at[c];
            float middle[3]{};
            for(int c=0;c<corners;++c)for(int a=0;a<3;++a)middle[a]+=round[c][a]/static_cast<float>(corners);
            for(int c=0;c<corners;++c) {
                const float* const p=round[c],* const q=round[(c+1)%corners];
                const auto length=[](const float* u,const float* v) noexcept { return std::hypot(u[0]-v[0],u[1]-v[1],u[2]-v[2]); };
                const int parts=(std::max)(1,static_cast<int>(std::ceil((std::max)({length(p,q),length(p,middle),length(q,middle)})/longest-0.01f)));
                const auto put=[&](int i,int j,float to[3]) noexcept {        // i of parts towards p, j towards q
                    for(int a=0;a<3;++a)to[a]=middle[a]+((p[a]-middle[a])*static_cast<float>(i)+(q[a]-middle[a])*static_cast<float>(j))/static_cast<float>(parts);
                };
                for(int i=0;i<parts;++i)for(int j=0;i+j<parts;++j)for(int half=0;half<(i+j+1<parts ? 2 : 1);++half) {
                    float t[3][3],under[3];
                    put(i+half,j+half,t[0]);put(i+1,j,t[1]);put(i,j+1,t[2]);
                    for(int a=0;a<3;++a)under[a]=(t[0][a]+t[1][a]+t[2][a])/3;
                    under[1]=(std::min)({t[0][1],t[1][1],t[2][1]});
                    f(under);
                }
            }
        }
    };
    for(const Block& b:form.blocks) {
        if(b.forms){askew(b);continue;}
        int n[3];float part[3],half=0;
        for(int a=0;a<3;++a) {
            n[a]=(std::max)(1,static_cast<int>(std::ceil((b.high[a]-b.low[a])/form.cell[a]-0.01f)));
            part[a]=(b.high[a]-b.low[a])/static_cast<float>(n[a]);
            half+=std::fabs(up[a])*part[a]/2;
        }
        for(int y=0;y<n[1];++y)for(int z=0;z<n[2];++z)for(int x=0;x<n[0];++x) {
            const int i[3]={x,y,z};
            bool down=false;                    // on a side of the box that looks down
            for(int a=0;a<3;++a)down=down || (up[a]>1e-3f && i[a]==0) || (up[a]<-1e-3f && i[a]==n[a]-1);
            if(!down)continue;
            float m[3],p[3];
            for(int a=0;a<3;++a)m[a]=b.low[a]+part[a]*(static_cast<float>(i[a])+0.5f);
            Place(pose,m,p);
            p[1]-=half;
            f(p);
        }
    }
}

}  // namespace

Int3 ToBuilding(const Pose& building,const float point[3]) noexcept {
    float at[3];
    Back(building,point,at);
    const auto u=[](float v) noexcept { return static_cast<std::int32_t>(std::lround(std::clamp(v,-4000.0f,4000.0f)*kUnit)); };
    return {u(at[0]),u(at[1]),u(at[2])};
}

float FallTo(const Form& form,const Pose& pose,float most,const Below& below) {
    float fall=most;
    EachUnder(form,pose,[&](const float p[3]) { if(fall>0)fall=(std::min)(fall,below(p,fall)); });
    return fall;
}

namespace {
constexpr float kUnder=0.25f,kEdge=0.25f;       // m: Carried's, and so LowerTo's
constexpr double kLongSoft=3;                   // s it lies and nobody is stopped by it: the log says who keeps it so
constexpr float kInFloor=1.0f;                  // m: what is that far in the ground still lies on it, not under it
}
Lowering::Lowering(const Form& form,const Pose& pose,float most) : most_(most),fall_(most) {
    constexpr std::size_t kMostPoints=1024;     // a big block's are thinned out
    EachUnder(form,pose,[&](const float p[3]) { all_.push_back({{p[0],p[1],p[2]},0}); });
    const std::size_t step=all_.size()/kMostPoints+1;
    std::size_t n=0;
    for(std::size_t i=0;i<all_.size();i+=step)all_[n++]=all_[i];
    all_.resize(n);
    Place(pose,form.centre,centre_);
}
bool Lowering::Ask(const Below& below,int points) {
    for(int k=0;k<points && next_<all_.size();++k,++next_)all_[next_].down=below(all_[next_].p,most_);
    if(next_<all_.size())return false;
    std::sort(all_.begin(),all_.end(),[](const Point& a,const Point& b) { return a.down<b.down; });
    Bounds under;                               // of what bears it by then
    for(const Point& q:all_) {
        if(q.down>=most_)break;
        fall_=q.down;                           // never under its weight: on the lowest thing there is
        Add(&under,q.p);
        if(centre_[0]>=under.low[0]-kEdge && centre_[0]<=under.high[0]+kEdge && centre_[2]>=under.low[2]-kEdge && centre_[2]<=under.high[2]+kEdge)break;
    }
    return true;
}
float LowerTo(const Form& form,const Pose& pose,float most,const Below& below) {
    Lowering l(form,pose,most);
    while(!l.Ask(below,256)){}
    return l.Fall();
}

bool Carried(const Form& form,const Pose& pose,const Below& below) {
    Bearing b(form,pose);
    while(!b.Ask(below,256)){}
    return b.Carried();
}

Bearing::Bearing(const Form& form,const Pose& pose,float most) : at_(pose),fall_((std::max)(most,kUnder)) {
    EachUnder(form,pose,[&](const float p[3]) { all_.push_back({{p[0],p[1],p[2]}}); });
    Place(pose,form.centre,centre_);
    // From all over it, not a box after the other: what is carried is known to be after a few.
    step_=(std::max<std::size_t>)(1,all_.size()*5/8);
    while(std::gcd(step_,all_.size())>1)++step_;
}
bool Bearing::Ask(const Below& below,int points) {
    for(int k=0;k<points && !carried_ && next_<all_.size();++k,++next_) {
        const float* const p=all_[next_*step_%all_.size()].p;
        const float down=below(p,(std::max)(fall_,kUnder));
        fall_=(std::min)(fall_,down);
        if(!(down<kUnder))continue;
        for(int a=0;a<2;++a) {
            low_[a]=any_ ? (std::min)(low_[a],p[2*a]) : p[2*a];
            high_[a]=any_ ? (std::max)(high_[a],p[2*a]) : p[2*a];
        }
        any_=true;
        carried_=centre_[0]>=low_[0]-kEdge && centre_[0]<=high_[0]+kEdge && centre_[2]>=low_[1]-kEdge && centre_[2]<=high_[1]+kEdge;
    }
    return carried_ || next_>=all_.size();
}

// ---------------------------------------------------------------------------------------------------- what is kept
struct Yard::Place {
    Placement at;
    float low[3]{},high[3]{};                   // the building's frame, m
    std::int32_t bottom=0;                      // 1/256 m
    Bounds world;
};
struct Yard::Lump {                             // a block that fell
    BodyId id=0;
    std::shared_ptr<const Grid> grid;
    std::shared_ptr<const Form> form;
    std::unique_ptr<Met> met;                   // of `grid`, once somebody asks
    std::shared_ptr<Surface> surface;std::uint32_t planned=0,shown=0;
    std::shared_ptr<const SurfaceDraws> draws;
    std::unique_ptr<Falling> body;
    ShapeHandle shape{};                        // till it begins
    Pose start{};
    float top=0;
    std::uint32_t cells=0;                      // solid
    double askAt=0;                             // its bed is looked at not before then
    bool lies=false;                            // it begins lying
    bool asked=false;                           // the host has an event for it on its way: at rest, awake, gone
    bool lost=false;                            // no body, and none to come: not drawn, not met
    bool loose=false;                           // host: something solid near it went since it was laid down: does it still lie on anything?
    // Where it was when what lies on it was last asked, or had come to lie, whichever is the later: let go whole it is gone from there once it
    // has left, by all it went since, however many times it was let go and lay down again (Left). false: whoever lies there was told.
    bool lay=false;Bounds layAt;
    bool Left(const Bounds& now) noexcept {
        for(int a=0;a<3 && lay;++a)if(std::fabs(now.low[a]-layAt.low[a])>=kUnder || std::fabs(now.high[a]-layAt.high[a])>=kUnder){lay=false;return true;}
        return false;
    }
    void LaidAt(const Bounds& at) noexcept { if(!lay){lay=true;layAt=at;} }
    std::unique_ptr<Bearing> bearing;           // that question, while it is being asked
    // Guest: the host's last word, and how long to be there.
    Pose target{};float left=0;bool told=false,descending=false;
    float struck=0;
    bool heldSaid=false;                        // that somebody in it keeps it soft
    double stillAt=0;                           // since when it has not moved: it is seen to lie, and nobody is stopped by it yet
    Pose Now() const noexcept { return body ? body->Now() : start; }
};
struct Yard::Descent {                          // host: a block on its way down where nothing of the building is streamed in
    Pose at{};
    float to=0;                                 // its height when it lies
    float speed=0,struck=0;
    std::uint16_t frames=0;
    bool landed=false,waits=false;              // it came down hard once; what that breaks off it is still to be worked out
    bool asked=false;                           // Lump::asked
};
// Where all of them come to lie, a few points a tick (Plan): none of them moves meanwhile.
struct Yard::Planning {
    struct One { BodyId body;std::shared_ptr<const Form> form;std::shared_ptr<const Grid> grid;Bounds box;Pose rest;std::unique_ptr<Met> met; };
    std::vector<One> all;                       // the lowest first
    std::size_t next=0;
    std::unique_ptr<Lowering> asked;            // of `next`
};
struct Yard::Asker { Girth who;std::shared_ptr<const Grid> of;std::shared_ptr<const Exits> exits; };        // exits null: the worker is at them
struct Yard::House {
    BuildingKey key=0;
    // Its object is gone and is made again right away, the room's origin having moved: ours are what they were, with no object to answer for.
    bool between=false;
    // dead: the stock's from here on. leaving: and ours is still there, or its stock is still off.
    bool here=false,dead=false,leaving=false;
    bool stood=false;                           // something of ours did, once
    bool asked=false;                           // it was hit, once
    bool mended=false;                          // dead, and what is met of it is whole again
    Place place;
    std::vector<Carve> raw;                     // host: hits not yet events
    std::vector<net::Event> rests;              // host: settles and wakes
    std::vector<std::uint32_t> foot;            // Result::foot, of `state`
    std::vector<net::Event> todo;               // guest: events not yet worked out
    std::vector<net::Event> given;              // those of the Job that is out: again, if nothing comes of it
    std::shared_ptr<Works> works;
    bool out=false;std::uint32_t outEpoch=0,epoch=0;       // apart: what comes back is void
    bool stale=false;                           // out, and the building went and came meanwhile: its word counts, its shapes are nobody's
    std::vector<net::Bytes> base;               // guest: the host's whole state, to be taken up
    bool replaced=false;
    bool over=false;                            // guest: another run's, till this one's host says what it is
    bool fetched=false,fetching=false;          // guest: its state was asked for anew, once; and is not here yet: events till then are in it
    bool want=false;                            // to be made anew though nothing hit it
    std::uint32_t seq=0;                        // of `state`
    std::uint64_t hash=0;
    net::BuildingState state;                   // as far as the worker is
    std::map<BodyId,std::shared_ptr<const Form>> forms;    // of its fallen
    Footings footings;                          // of these same body numbers, retained across a local rebuild
    std::unique_ptr<Collider> collider;
    BodyLook look{};bool looked=false;
    std::vector<std::uint8_t> shed;             // of its origin's other parts: those that came down
    bool bare=false;                            // the collider began without the stock's
    bool veiled=false;double veiledAt=0;        // the stock's bodies are off and none of ours are there: the collider has it from Begin on
    bool blank=false;                           // the stock's is not drawn, though there is nothing of ours to draw yet
    std::uint32_t sets=0;                       // of shapes given to the collider: its versions (a grid's may go back: Replace)
    std::unique_ptr<Result> ready;
    int waited=0;
    std::shared_ptr<Thinned> thin;              // of `ready`: its chunks without what somebody is in
    std::uint32_t thinOut=0;int thinned=0;      // asked for, 0: not; how often
    // Drawn and not met yet: somebody was where the new matter is. The whole shape of the chunk, for when he has gone.
    struct Soft { ShapeHandle shape{};std::uint32_t boxes=0;Block bounds{};std::vector<Block> blocks;std::vector<std::uint32_t> cells;bool first=false; };
    std::map<ChunkId,Soft> soft;
    std::shared_ptr<const Grid> grid;           // what stands there: met and shown
    std::unique_ptr<Met> met;                   // of `grid`, once somebody asks
    std::shared_ptr<Surface> surface;std::uint32_t planned=0,shown=0;
    std::shared_ptr<const SurfaceDraws> draws;
    int anew=0;                                 // tries that failed in a row
    double retry=0;                             // not before then
    std::map<BodyId,Lump> lumps;
    // Host, while it is not here (Away): its blocks on their way down, what each block is met with, and which guest says what hits it.
    std::map<BodyId,Descent> falls;
    std::map<BodyId,std::unique_ptr<Met>> mets;
    std::unique_ptr<Planning> planning;
    std::vector<BodyId> unsure;                 // of those that lie: still to be asked whether they do, the last with `bearing`
    std::unique_ptr<Bearing> bearing;
    bool plan=false,review=false;               // where they come down is to be worked out (again); what lies may lie on nothing now
    std::uint32_t witness=0;double witnessAt=0;
    std::shared_ptr<const Litter> litter;       // what lies about here: kept while it is not
    struct Strewn { std::shared_ptr<Surface> surface;std::uint32_t planned=0,shown=0;std::shared_ptr<const SurfaceDraws> draws; };
    std::map<int,Strewn> strewn;                // its bands
    bool unlittered=false;                      // a surface of `litter` came to nothing: what is drawn is older
    bool sweep=false;                           // the ground under it is another
    Account account;bool told=true;             // of the last step; told: the log has it
    std::shared_ptr<const Heights> heights;
    std::shared_ptr<Heights> sounding;          // the same, not all of it asked yet
    void Unsound() noexcept { heights.reset();sounding.reset(); }
    bool ground=false;                          // the terrain near it changed
    double cameAt=0;
    std::vector<Asker> askers;                  // while it is not here: each size of who asked (RoomIn)
    bool gone=false;
    // To come down, whoever asked, taken on by us: the stock's object says destroyed (`flagged`: we wrote that) only once ours alone
    // stand. One that says so before is the stock's own fall, and none of ours. `demolished`: the event that fells it is still to come.
    bool condemned=false,demolished=false,flagged=false;
    std::vector<Int3> overloaded;int crushIn=0;
    float sinceHit=0;
    std::uint64_t bytes=0;

    bool Taken() const noexcept { return collider && collider->Taken(); }
    bool Any() const noexcept { return seq!=0 || Taken() || out || ready || want || condemned || fetching || !raw.empty() || !rests.empty() || !todo.empty() || !base.empty(); }
};
struct Yard::Held { std::map<ChunkId,House::Soft> chunks; };
// All the ground under it: every column of it is to go.
Carve Razed(const Yard::Place& p) noexcept {
    Carve c;
    c.kind=CarveKind::undermine;
    c.centre.x=static_cast<std::int32_t>((p.low[0]+p.high[0])/2*kUnit);c.centre.z=static_cast<std::int32_t>((p.low[2]+p.high[2])/2*kUnit);
    c.reach[0]=static_cast<std::uint16_t>(std::clamp((p.high[0]-p.low[0]+p.high[2]-p.low[2]+4)*16,0.0f,65535.0f));
    return c;
}

double SteadyMs() noexcept { return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

Yard::Yard(Port& port,Screen& screen,World& world,Wire& wire,Post post,double (*clock)() noexcept) :
    port_(port),screen_(screen),world_(world),wire_(wire),post_(std::move(post)),clock_(clock),ledger_(*this) {}
Yard::~Yard() { End(); }

void Yard::Begin(net::RunKey key,double now) {
    End();
    live_=true;fault_=false;now_=now;course_={};slowSaid_=0;
    host_=world_.Host();
    ledger_.Begin(key,now);
}

void Yard::End() noexcept {
    for(auto& [key,h]:houses_)if(!Drop(*h,false))Drop(*h,true);
    if(!houses_.empty() || table_)screen_.Publish(none_);
    houses_.clear();places_.clear();told_.clear();
    ledger_.Reset();
    live_=fault_=table_=full_=lyingKnown_=false;
}

Yard::House* Yard::Of(BuildingKey key,bool make) {
    const auto it=houses_.find(key);
    if(it!=houses_.end())return it->second.get();
    const auto p=places_.find(key);
    if(!make)return nullptr;
    auto h=std::make_unique<House>();
    h->key=key;
    if(p!=places_.end()){h->here=true;h->place=p->second;}
    return houses_.emplace(key,std::move(h)).first->second.get();
}

void Yard::Row(const House& h,std::uint32_t seq,std::uint64_t hash,const char* why) noexcept {
    char line[160];
    std::snprintf(line,sizeof(line),"VOXEL ledger key=%llx seq=%u hash=%016llx why=%s",static_cast<unsigned long long>(h.key),seq,
                  static_cast<unsigned long long>(hash),why);
    try { world_.Say(line); } catch(...) {}
}

// ---------------------------------------------------------------------------------------------------- in and out of the world
// Every way a thing solid is taken away or made smaller goes by here, whoever's it was: the blocks next to it may lie on it.
void Yard::Loosen(const Bounds& where) noexcept {
    for(auto& [key,h]:houses_)for(auto& [id,b]:h->lumps)
        if(b.body && !b.loose && Touch(BoundsOf(b.body->Shape(),b.body->Now()),where,kLoose))b.loose=true;
}

bool Yard::Unveil(House& h) noexcept {
    if(h.veiled && !port_.ShowStock(h.look,true))return false;
    h.veiled=h.blank=false;
    table_=true;
    return true;
}

void Yard::Veil(House& h) {
    std::string none;
    if(!Live() || h.dead || h.gone || h.fetching || h.veiled || h.Taken() || (h.seq==0 && h.base.empty()))return;
    if(h.place.at.origin->Ask(&none)!=Readback::ready || !world_.Look(h.place.at,&h.look,&none))return;
    h.looked=true;
    if(!port_.ShowStock(h.look,false))return;               // it stays whole till ours are made
    h.veiled=h.blank=true;h.veiledAt=now_;
    Table();
}

bool Yard::Drop(House& h,bool gone) noexcept {
    if(h.veiled && !Unveil(h) && !gone)return false;
    h.veiled=h.blank=false;
    if(h.collider && !h.collider->Drop(!gone)) {
        if(!gone)return false;
        h.collider->Drop(false);
    }
    Strip(h);
    return true;
}

bool Yard::Return(House& h) noexcept { return (!h.Taken() || h.collider->Return(ticks_)) && Drop(h,false); }

void Yard::Near(const float low[3],const float high[3],std::vector<Somebody>* there) {
    const double from=Ms();
    world_.Near(low,high,there);
    took_.near_+=Ms()-from;
}
// What a change leaves behind (a grid of a building is some hundred thousand cells) is the worker's to let go of: the memory goes back to
// the system page by page. The surfaces stay the render's (Surface::Retire).
void Yard::Discard(std::unique_ptr<Result> r,std::shared_ptr<const Grid> was) noexcept {
    if(!r)return;
    r->surface.reset();r->strewn.clear();
    for(Result::Body& b:r->bodies)b.surface.reset();
    try {
        struct Old { std::unique_ptr<Result> r;std::shared_ptr<const Grid> was; };
        const auto old=std::make_shared<Old>();
        old->r=std::move(r);old->was=std::move(was);
        post_([old]() -> After { old->r.reset();old->was.reset();return {}; },{});
    } catch(...) {}
}
void Yard::Unready(House& h) noexcept { h.ready.reset();h.thin.reset();h.thinOut=0;h.thinned=0;h.waited=0; }

void Yard::Unstand(House& h) noexcept {
    h.collider->Drop(false);
    Strip(h);
    h.looked=true;                              // the look was taken while they were on
    h.veiled=h.blank=h.bare;h.veiledAt=now_;
}

void Yard::Strip(House& h) noexcept {
    for(const auto& [id,b]:h.lumps)if(b.body)Loosen(BoundsOf(b.body->Shape(),b.body->Now()));
    if(h.collider)Loosen(h.place.world);
    lyingKnown_=false;
    for(auto& [id,b]:h.lumps)if(Valid(b.shape))port_.Release(b.shape);
    h.lumps.clear();
    for(auto& [chunk,s]:h.soft)if(Valid(s.shape))port_.Release(s.shape);
    h.soft.clear();
    h.collider.reset();
    Unready(h);
    h.grid.reset();h.surface.reset();h.draws.reset();h.met.reset();
    h.strewn.clear();
    h.planned=h.shown=0;
    h.looked=false;
    table_=true;
}

// What a Job in hand was to do, when nothing comes of that Job: hits, blocks at rest, all of it told to come down. To be done again, first.
void Yard::Undo(House& h) {
    std::vector<net::Event>& to=Host() ? h.rests : h.todo;
    to.insert(to.begin(),h.given.begin(),h.given.end());
    h.given.clear();
}

void Yard::Again(House& h,const char* why) {
    course_.why=why;
    ++h.anew;
    if(!h.stood && h.anew>=kMostAnew && (Host() || h.condemned)){Shut(h,why);return;}
    if(h.Taken() && !h.collider->Alone())Unstand(h);
    ++course_.again;
    Undo(h);
    Unready(h);
    h.works.reset();h.want=true;++h.epoch;
    h.retry=now_+(h.anew<=1 ? 0.0 : (std::min)(kMostRetry,std::ldexp(1.0,(std::min)(h.anew,8))));
    char line[256];
    std::snprintf(line,sizeof(line),"VOXEL again key=%llx seq=%u: %s: made anew (try %d); what stands is what is drawn",
                  static_cast<unsigned long long>(h.key),h.seq,why,h.anew);
    world_.Say(line);
}

void Yard::Redraw() noexcept {
    for(auto& [key,h]:houses_) {
        const bool some=h->draws || h->surface || h->ready || h->works;
        h->draws.reset();h->surface.reset();
        for(auto& [n,s]:h->strewn)s.draws.reset();
        for(auto& [id,b]:h->lumps)b.draws.reset();
        if(!some || h->dead)continue;
        Undo(*h);Unready(*h);
        h->works.reset();h->want=true;++h->epoch;
    }
    table_=true;
    course_.why="another device";
}

void Yard::Fail(House& h,const char* why,bool never) {
    if(h.dead){Unready(h);h.works.reset();h.given.clear();h.retry=now_+kMostRetry/10;return;}
    if(Host()) {
        if(never && !h.stood)Shut(h,why);
        else Again(h,why);
        return;
    }
    if(h.fetched){Again(h,why);return;}
    h.fetched=h.fetching=true;
    if(h.Taken() && !h.collider->Alone())Unstand(h);
    Unready(h);
    h.works.reset();h.todo.clear();h.given.clear();h.base.clear();h.want=false;h.anew=0;++h.epoch;
    ledger_.Refetch(h.key);
    char line[256];
    std::snprintf(line,sizeof(line),"VOXEL apart key=%llx: %s: its whole state is asked of the host",static_cast<unsigned long long>(h.key),why);
    world_.Say(line);
}

void Yard::Close(BuildingKey key) noexcept {
    try {
        House* const h=Of(key,true);
        if(!h->dead)Shut(*h,Host() ? "no message holds it, or the stock has felled it" : "the host's word");
    } catch(...) { Abandon("out of memory"); }
}

void Yard::Shut(House& h,const char* why) noexcept {
    const bool was=h.Taken() && h.collider->Alone();
    h.dead=true;h.mended=false;++h.epoch;
    Unready(h);
    h.works.reset();h.raw.clear();h.rests.clear();h.todo.clear();h.given.clear();h.base.clear();h.want=false;h.retry=0;
    if(h.Taken() && !was)Unstand(h);
    h.leaving=h.here && !h.gone && (was || h.veiled);
    if(!h.leaving)Drop(h,h.gone);
    char line[256];
    std::snprintf(line,sizeof(line),"VOXEL %s key=%llx: %s: %s",was ? "given back" : "refused",static_cast<unsigned long long>(h.key),why,
                  h.gone ? "nothing of it stood any more" : h.leaving ? "the stock's comes back when nobody is in its way" : "the stock's building stands");
    try {
        if(!was){++course_.refused;course_.why=why;}
        world_.Say(line);
        if(Host() && !fault_)ledger_.Close(h.key);
    } catch(...) {}
}

// Each tick, till the stock's is there. Ours are as they are drawn meanwhile, and nobody loses what he stands on or has a wall close
// about him. With the picture gone, all of it is drawn whole at once, so what is met is made whole too, but for where somebody is.
void Yard::Leave(House& h) noexcept {
    try {
        const auto anybody=[&](const Bounds& b,float room) {
            float low[3],high[3];
            for(int a=0;a<3;++a){low[a]=b.low[a]-room;high[a]=b.high[a]+room;}
            std::vector<Somebody> there;
            Near(low,high,&there);
            return !there.empty();
        };
        const bool stands=h.Taken();
        if(stands && h.collider->Returning()) {
            if(h.draws){h.draws.reset();table_=true;}        // the stock's have had their step: from the tick they are met, they are drawn
            h.leaving=!Return(h);
            return;
        }
        const bool down=stands && h.condemned && std::none_of(h.grid->cells.begin(),h.grid->cells.end(),[](Cell c) { return IsSolid(c) && MaterialOf(c)!=Material::rubble; });
        if(h.condemned && !down) {              // the stock's collapse is next (Fell): nothing to close about anybody
            if(now_>=h.retry && !(h.leaving=!Return(h)))return;
            h.retry=now_+1;
            return;
        }
        for(auto it=h.lumps.begin();it!=h.lumps.end();) {
            Lump& b=it->second;
            const Bounds at=b.body ? BoundsOf(b.body->Shape(),b.body->Now()) : Bounds{};
            if(b.body && b.body->Lying() && anybody(at,kElbow)){++it;continue;}
            if(Valid(b.shape))port_.Release(b.shape);
            const bool stood=b.body!=nullptr;
            it=h.lumps.erase(it);
            table_=true;lyingKnown_=false;
            if(stood)Loosen(at);
        }
        if(stands && !h.soft.empty())Firm(h);
        if(!h.lumps.empty() || anybody(h.place.world,kElbow)) {
            if(stands && !screen_.Ready() && !h.mended)Mend(h);
            return;
        }
        if(now_<h.retry)return;
        if(down){h.gone=true;h.condemned=false;Drop(h,true);h.leaving=false;return;}
        h.leaving=!Return(h);
        h.retry=now_+1;                         // it cannot be put back: ours stands as it is, met and drawn
    } catch(...) {}                             // no memory: the next tick
}

// The bodies of the whole building, as the picture has it. What is new of them is asked about like all that is new (Clear, Firm).
void Yard::Mend(House& h) {
    std::string none;
    if(!h.ready && !h.out && now_>=h.retry && h.grid && h.place.at.origin && h.place.at.origin->Ask(&none)==Readback::ready) {
        Job job;
        job.works=std::make_shared<Works>();
        job.whole=job.bare=true;
        job.source=h.place.at.origin->Take();
        job.now=h.grid;
        for(const auto& [chunk,s]:h.soft)job.soft[chunk]=s.cells;
        Give(h,std::move(job));
    }
    bool one=false;
    if(h.ready)Show(h,&one);
}

void Yard::Abandon(const char* why) noexcept {
    if(!live_ || fault_)return;
    fault_=true;
    for(auto& [key,h]:houses_)if(!h->dead)Shut(*h,why);
    try { world_.Say(std::string("VOXEL off: ")+why+"; every building is the stock's again, whole, for this mission"); } catch(...) {}
    for(auto& [key,h]:houses_)if(h->leaving)Leave(*h);
    try { Table(); } catch(...) { screen_.Publish(none_); }
}

bool Yard::Empty() const noexcept { return std::none_of(houses_.begin(),houses_.end(),[](const auto& h) { return h.second->leaving; }); }

bool Yard::PlaceOf(const Placement& at,Place* out) {
    if(!at.origin)return false;
    const Origin::Box& box=at.origin->Where();
    Place p;
    p.at=at;
    for(int a=0;a<3;++a){p.low[a]=box.low[a];p.high[a]=box.high[a];}
    p.high[1]+=1;
    p.bottom=box.bottom;
    p.world=Turned(at.pose,p.low,p.high);
    *out=std::move(p);
    return true;
}

bool Yard::Away(const House& h) const noexcept { return Host() && !h.here && !h.dead && h.place.at.origin!=nullptr; }

Pose Yard::Now(const House& h,const net::FallenBody& f) const noexcept {
    if(const auto b=h.lumps.find(f.at.body);b!=h.lumps.end() && b->second.body)return b->second.Now();
    if(const auto d=h.falls.find(f.at.body);d!=h.falls.end())return d->second.at;
    return Unpack(h.place.at.pose,f.at.pose);
}

void Yard::In(const Placement& at) {
    Place p;
    if(!live_ || !PlaceOf(at,&p))return;
    places_[at.building]=p;
    if(House* const h=Of(at.building,false);h && h->between && Rehome(*h,p)){ledger_.Here(at.building);return;}
    if(House* const h=Of(at.building,false)) {
        h->between=false;
        if(h->here && (h->Taken() || h->veiled))Drop(*h,true);                       // laid again without having been taken away
        h->here=true;h->place=p;h->Unsound();h->askers.clear();
        if(h->out)h->stale=true;
        else h->works.reset();                                         // of its state alone, or of bodies that are gone
        h->want=!h->fetching && (h->seq!=0 || !h->base.empty());
        h->sinceHit=kFreezeAfter;
    }
    if(House* const h=Of(at.building,false)){h->flagged=h->leaving=false;h->cameAt=now_;h->shed.clear();}      // an object of its own
    ledger_.Here(at.building);
    if(House* const h=Of(at.building,false))Veil(*h);
}

// The same building, another object of the stock's: its own bodies off, ours its. False: it is not to be had so, all of it is to be made anew.
bool Yard::Rehome(House& h,const Place& p) {
    BodyLook look;
    std::string none;
    const Pose& was=h.place.at.pose;
    bool same=!h.dead && h.Taken() && h.collider->Alone() && !h.collider->Returning() && p.at.origin==h.place.at.origin;
    for(int a=0;a<3;++a)same=same && std::fabs(p.at.pose.position[a]-was.position[a])<0.01f;
    for(int a=0;a<4;++a)same=same && std::fabs(p.at.pose.rotation[a]-was.rotation[a])<1e-4f;
    if(!same || !world_.Look(p.at,&look,&none) || !port_.ShowStock(look,false))return false;
    Pose kept=was;                              // what ours stand by, to the bit
    h.place=p;h.place.at.pose=kept;
    Whose(h,look);
    h.between=false;
    table_=true;
    return true;
}
void Yard::Whose(House& h,const BodyLook& look) noexcept {
    h.look=look;
    h.collider->Rehome(look);
    for(auto& [id,b]:h.lumps)if(b.body)b.body->Rehome(look);
}

void Yard::Out(BuildingKey key,bool again) {
    House* const h=Of(key,false);
    if(again && h && h->here && !h->dead && !h->between && h->Taken() && h->collider->Alone() && !h->collider->Returning()) {
        h->between=true;
        h->place.at.object=nullptr;h->place.at.renderObject=nullptr;
        places_[key].at=h->place.at;
        BodyLook look=h->look;
        look.owner=nullptr;
        Whose(*h,look);
        Table();
        return;
    }
    if(const auto p=places_.find(key);p!=places_.end()){Loosen(p->second.world);places_.erase(p);}
    if(!h || !h->here)return;
    h->between=false;
    // Still on its way down when it goes from here: a guest may see it land. It goes on from where it is (Lower).
    for(net::FallenBody& f:h->state.fallen)if(const auto b=h->lumps.find(f.at.body);b!=h->lumps.end() && !f.lying) {
        const Pose now=b->second.Now();
        f.at.pose=Pack(h->place.at.pose,now);
        if(!Host() || h->dead)continue;
        Descent d;
        d.at=now;d.asked=b->second.asked;
        if(b->second.body)d.speed=(std::max)(0.0f,-b->second.body->Moving().linear[1]);
        h->falls[f.at.body]=d;
    }
    h->plan=true;
    if(!Drop(*h,false))Drop(*h,true);
    h->here=h->want=h->leaving=false;
    h->place.at.object=nullptr;h->place.at.renderObject=nullptr;     // the stock's go with it; where it stands is kept
    if(!Host())h->raw.clear();
    Shelve(*h);
    if(!h->dead && !h->Any())houses_.erase(key);
    Table();
}

// Where each block on its way down comes to lie. The lowest first: each comes down onto those that did before it, never into one.
void Yard::Plan(House& h) {
    h.plan=false;
    const bool away=Away(h);
    h.planning=std::make_unique<Planning>();
    auto& all=h.planning->all;
    for(auto it=h.falls.begin();it!=h.falls.end();) {
        const bool falls=std::any_of(h.state.fallen.begin(),h.state.fallen.end(),[&](const net::FallenBody& f) { return f.at.body==it->first && !f.lying; });
        it=falls ? std::next(it) : h.falls.erase(it);
    }
    for(const net::FallenBody& f:h.state.fallen) {
        const auto form=h.forms.find(f.at.body);
        if(f.lying || form==h.forms.end())continue;
        auto d=h.falls.find(f.at.body);
        if(d==h.falls.end()) {
            if(!away)continue;
            Descent n;
            n.at=Now(h,f);
            d=h.falls.emplace(f.at.body,n).first;
        }
        if(d->second.asked)continue;
        if(h.raw.empty())d->second.waits=false;
        all.push_back({f.at.body,form->second,f.grid,BoundsOf(*form->second,d->second.at),d->second.at,nullptr});
    }
    std::sort(all.begin(),all.end(),[](const Planning::One& a,const Planning::One& b) { return a.box.low[1]!=b.box.low[1] ? a.box.low[1]<b.box.low[1] : a.body<b.body; });
}
bool Yard::Planned(House& h) {
    Planning& p=*h.planning;
    while(p.next<p.all.size()) {
        Planning::One& o=p.all[p.next];
        const auto d=h.falls.find(o.body);
        if(d!=h.falls.end()) {
            const float most=(std::max)(0.0f,o.box.low[1]-h.place.world.low[1])+kLongDrop;
            const float low[3]={o.box.low[0],o.box.low[1]-most-1,o.box.low[2]};
            const Below there=Under(low,o.box.high,nullptr);
            const Below mine=[&](const float q[3],float reach) {
                float down=there(q,reach);
                for(std::size_t k=0;k<p.next && down>0;++k)down=Down(MetOf(&p.all[k].met,p.all[k].grid),p.all[k].rest,q,down);
                return down;
            };
            if(!p.asked)p.asked=std::make_unique<Lowering>(*o.form,o.rest,most);
            bool known=false;
            do known=p.asked->Ask(mine,kSoundBatch);
            while(!known && Ms()-tick_<kTickStopMs);
            if(!known)return false;
            // With no ground known under it, to where its building stood on some: never on down.
            const float down=p.asked->Fall();
            o.rest.position[1]-=down<most ? down : (std::max)(0.0f,o.box.low[1]-Foot(h));
            d->second.to=o.rest.position[1];
        }
        p.asked.reset();
        ++p.next;
        if(p.next<p.all.size() && Ms()-tick_>=kTickStopMs)return false;
    }
    h.planning.reset();
    return true;
}

// A building that is not here needs its cells out in the open only while something happens to it: till the last of it has come down, or each
// block that does would have all of it read anew.
void Yard::Shelve(House& h) noexcept {
    if(!h.here && !h.out && h.rests.empty() && h.raw.empty() && h.falls.empty())h.works.reset();
}

// Host: the blocks of a building that is not here, straight down, as fast as they fall; and laid where they come to lie.
void Yard::Lower(House& h,float seconds) {
    if(h.plan){Plan(h);Shelve(h);}
    if(h.planning && !Planned(h))return;
    for(auto it=h.falls.begin();it!=h.falls.end();) {
        Descent& d=it->second;
        const BodyId id=it->first;
        const auto f=std::find_if(h.state.fallen.begin(),h.state.fallen.end(),[&](const net::FallenBody& b) { return b.at.body==id; });
        const auto form=h.forms.find(id);
        const auto lump=h.lumps.find(id);
        if(f==h.state.fallen.end() || form==h.forms.end() || (lump!=h.lumps.end() && lump->second.body)){it=h.falls.erase(it);continue;}
        ++it;
        if(d.asked || d.waits)continue;
        ++d.frames;
        if(d.at.position[1]>d.to) {
            d.speed+=kGravity*seconds;
            d.at.position[1]=(std::max)(d.to,d.at.position[1]-d.speed*seconds);
            Strike(h,*form->second,d.at,d.speed,&d.struck);
            d.struck-=seconds;
            if(d.at.position[1]>d.to)continue;
            const float speed=d.speed;
            d.speed=0;
            if(!d.landed) {                      // what it lost it lost here: once, whatever it is let down by after that
                d.landed=true;
                const Bounds box=BoundsOf(*form->second,d.at);
                float centre[3];
                voxel::Place(d.at,form->second->centre,centre);
                centre[1]=box.low[1];
                Landing l;
                Back(d.at,centre,l.point);l.speed=speed;l.kg=form->second->kg;
                Carve c;
                if(BreakBy(l,*f->grid,&c)) {
                    c.body=id;c.seed=static_cast<std::uint32_t>(id)*2654435761u+h.seq;
                    const std::size_t was=h.raw.size();
                    Hit(h,c);
                    d.waits=h.raw.size()!=was;
                    if(d.waits)continue;
                }
            }
        }
        const std::uint32_t lying=Lying();
        h.rests.push_back(Rested(h,id,*form->second,d.at));
        d.asked=true;
        if(lying<=limits_.lying)continue;
        std::vector<LyingRow> rows;             // one too many
        std::vector<const net::FallenBody*> of;
        for(const net::FallenBody& b:h.state.fallen)if(b.lying) {
            LyingRow r;
            for(const Cell c:b.grid->cells)r.cells+=IsSolid(c) ? 1u : 0u;
            const auto own=h.forms.find(b.at.body);
            std::vector<Somebody> there;
            if(own!=h.forms.end()){const Bounds at=BoundsOf(*own->second,Now(h,b));Near(at.low,at.high,&there);}
            r.somebodyNear=!there.empty() || std::any_of(h.rests.begin(),h.rests.end(),[&](const net::Event& e) { return e.carve.body==b.at.body; });
            rows.push_back(r);of.push_back(&b);
        }
        Limits mine=limits_;
        mine.lying=rows.empty() ? 0 : static_cast<std::uint32_t>(rows.size()-1);
        if(const std::size_t i=PickLying(rows,mine);i!=kNoLying) {
            net::Event e;
            e.carve.building=h.key;e.carve.body=of[i]->at.body;e.carve.kind=CarveKind::settle;e.carve.rest=static_cast<std::uint8_t>(Rest::gone);
            e.at=of[i]->at;
            h.rests.push_back(e);
        }
    }
}

// Host, not here: something went. A block that lies on what is no more there falls on. So many points of them at a time, while there is time.
// The first of a tick, and more as long as neither their own share nor the whole tick's is gone: what else it was busy with counts.
bool Yard::Reviewing() const noexcept { return reviewed_==0 || (reviewed_<kReviewMs && Ms()-tick_<kTickStopMs); }

void Yard::Review(House& h) {
    if(h.review) {
        h.review=false;
        h.bearing.reset();h.unsure.clear();
        for(const net::FallenBody& f:h.state.fallen)if(f.lying)h.unsure.push_back(f.at.body);
    }
    while(!h.unsure.empty() && Reviewing()) {
        const double from=Ms(),begun=reviewed_;
        const BodyId id=h.unsure.back();
        const auto f=std::find_if(h.state.fallen.begin(),h.state.fallen.end(),[&](const net::FallenBody& b) { return b.at.body==id; });
        const auto form=h.forms.find(id);
        if(f==h.state.fallen.end() || !f->lying || form==h.forms.end()){h.bearing.reset();h.unsure.pop_back();continue;}
        if(!h.bearing)h.bearing=std::make_unique<Bearing>(*form->second,Now(h,*f));
        const Bounds box=BoundsOf(*form->second,h.bearing->At());
        const Below there=Under(box.low,box.high,&*f);
        bool known=false;
        do{known=h.bearing->Ask(there,kSoundBatch);reviewed_=begun+(std::max)(Ms()-from,1e-6);} while(!known && Reviewing());
        if(!known)return;
        const bool lies=h.bearing->Carried();
        h.bearing.reset();h.unsure.pop_back();
        if(lies)continue;
        net::Event e;
        e.carve.building=h.key;e.carve.body=id;e.carve.kind=CarveKind::impact;
        h.rests.push_back(e);
    }
}

void Yard::Shift(const float offset[3]) noexcept {
    const auto move=[&](Place& p) noexcept {
        for(int a=0;a<3;++a){p.at.pose.position[a]+=offset[a];p.world.low[a]+=offset[a];p.world.high[a]+=offset[a];}
    };
    for(auto& [key,p]:places_)move(p);
    for(auto& [key,h]:houses_) {
        if(!h->here && !h->place.at.origin)continue;
        move(h->place);
        if(h->planning){h->planning.reset();h->plan=true;}
        if(!h->unsure.empty())h->review=true;
        for(auto& [id,d]:h->falls){for(int a=0;a<3;++a)d.at.position[a]+=offset[a];d.to+=offset[1];}
        if(!h->here)continue;
        if(h->collider)h->collider->Shift(offset);
        for(auto& [id,b]:h->lumps) {
            if(b.body)b.body->Shift(offset);
            for(int a=0;a<3;++a){b.start.position[a]+=offset[a];b.target.position[a]+=offset[a];}
            b.top+=offset[1];
            for(int a=0;a<3;++a){b.layAt.low[a]+=offset[a];b.layAt.high[a]+=offset[a];}
            if(b.bearing) {                     // it asks of places of the old frame: from the start, by the new one
                b.bearing.reset();
                b.loose=b.loose || (b.body && b.body->Lying());
            }
        }
        if(h->seq!=0 && h->Taken() && h->state.standing)Row(*h,h->seq,net::HashOfState(h->state),"origin");
    }
}

bool Yard::Marked(BuildingKey key) const noexcept {
    const auto it=houses_.find(key);
    return it!=houses_.end() && !it->second->dead && it->second->seq!=0;
}

std::uint64_t Yard::Marks() const noexcept {
    std::uint64_t sum=0;
    for(const auto& [key,h]:houses_)if(!h->dead && h->seq!=0) {
        std::uint64_t x=key+0x9E3779B97F4A7C15ull;  // splitmix64: a sum of these, whatever the order
        x=(x^x>>30)*0xBF58476D1CE4E5B9ull;x=(x^x>>27)*0x94D049BB133111EBull;
        sum+=x^x>>31;
    }
    return sum;
}

namespace {
// Where one can be in a grid: places half a metre apart or less, and the ways from each to the next, on foot, up a step, down any height. They
// are the grid's own, whoever asks: a level at every cell's top, so that a man stands on the floor and not somewhat over it.
class Walk {
public:
    using Place=std::array<std::int32_t,3>;
    static constexpr float kStep=0.5f,kFrom=0.5f;       // m: a step sideways or up; what of him has to get through begins that far up
    Walk(const Grid& g,const Girth& of) : g_(g),half_(of.half),tall_(of.tall),from_{g.origin.x,g.origin.y,g.origin.z},cell_{g.cell.x,g.cell.y,g.cell.z},size_{g.size.x,g.size.y,g.size.z} {
        for(int a=0;a<3;++a) {
            const float cell=static_cast<float>(cell_[a])/kUnit;
            const auto to=static_cast<std::int32_t>(std::ceil(cell/kStep));
            low_[a]=static_cast<float>(from_[a])/kUnit;high_[a]=low_[a]+static_cast<float>(size_[a])*cell;
            pitch_[a]=cell/static_cast<float>(to);
            first_[a]=a==1 ? 0 : -static_cast<std::int32_t>(half_/pitch_[a])-1;            // from right beside it to right beside it, and over it
            n_[a]=size_[a]*to-2*first_[a]+1;
        }
    }
    // For who asks of every place, however broad: how many cells are solid from the grid's corner up to each.
    void Count() {
        sums_.assign(static_cast<std::size_t>(size_[0]+1)*static_cast<std::size_t>(size_[1]+1)*static_cast<std::size_t>(size_[2]+1),0);
        for(std::int32_t y=0;y<size_[1];++y)for(std::int32_t z=0;z<size_[2];++z) {
            std::uint32_t row=0;
            for(std::int32_t x=0;x<size_[0];++x) {
                row+=IsSolid(g_.At(x,y,z)) ? 1u : 0u;
                sums_[Sum(x+1,y+1,z+1)]=row+sums_[Sum(x+1,y,z+1)]+sums_[Sum(x+1,y+1,z)]-sums_[Sum(x+1,y,z)];
            }
        }
    }
    std::size_t Places() const noexcept { return static_cast<std::size_t>(n_[0])*static_cast<std::size_t>(n_[1])*static_cast<std::size_t>(n_[2]); }
    std::size_t Of(const Place& c) const noexcept {
        return (static_cast<std::size_t>(c[1])*static_cast<std::size_t>(n_[2])+static_cast<std::size_t>(c[2]))*static_cast<std::size_t>(n_[0])+static_cast<std::size_t>(c[0]);
    }
    Place At(std::size_t i) const noexcept {
        const auto x=static_cast<std::size_t>(n_[0]),z=static_cast<std::size_t>(n_[2]);
        return {static_cast<std::int32_t>(i%x),static_cast<std::int32_t>(i/x/z),static_cast<std::int32_t>(i/x%z)};
    }
    void Feet(const Place& c,float p[3]) const noexcept { for(int a=0;a<3;++a)p[a]=low_[a]+static_cast<float>(first_[a]+c[static_cast<std::size_t>(a)])*pitch_[a]; }
    // around(place) for those round somebody's feet, no more than a step from them each way: a wall and he do not fit between two of them.
    // False: he is not in the grid at all.
    template<class F> bool Round(const float feet[3],F&& around) const {
        std::int32_t from[3],to[3];
        for(int a=0;a<3;++a) {
            if(!std::isfinite(feet[a]) || feet[a]<low_[a]-half_ || feet[a]>high_[a]+half_)return false;
            const float at=(feet[a]-low_[a])/pitch_[a];
            from[a]=static_cast<std::int32_t>(a==1 ? std::floor(at) : std::ceil(at-1.001f))-first_[a];
            to[a]=static_cast<std::int32_t>(std::floor(at+(a==1 ? 1.0f : 1.001f)))-first_[a];
        }
        for(std::int32_t y=from[1];y<=to[1];++y)for(std::int32_t z=from[2];z<=to[2];++z)for(std::int32_t x=from[0];x<=to[0];++x)
            if(const Place c{x,y,z};Is(c))around(c);
        return true;
    }
    bool Left(const Place& c) const noexcept { return c[0]==0 || c[0]==n_[0]-1 || c[2]==0 || c[2]==n_[2]-1 || c[1]==n_[1]-1; }     // beside it or over it: he is out
    // Whether he gets through there: nothing is in the way, or (`reach`, m) only what a blast right at it breaks.
    bool Free(const Place& c,const float* reach=nullptr) const noexcept {
        float l[3],u[3];
        Body(c,l,u);
        return !Solid(l,u,reach);
    }
    template<class F> void InTheWay(const Place& c,F&& cell) const {        // cell(the middle of each solid one that is where he would be, m)
        float l[3],u[3];
        Body(c,l,u);
        Cells(l,u,[&](std::int32_t x,std::int32_t y,std::int32_t z,Cell) {
            const std::int32_t at[3]={x,y,z};
            float mid[3];
            for(int k=0;k<3;++k)mid[k]=(static_cast<float>(from_[k])+(static_cast<float>(at[k])+0.5f)*static_cast<float>(cell_[k]))/kUnit;
            cell(mid);
            return false;
        });
    }
    // way(the next place, whether it is on the level), of the places one gets to from there; or `to` it, on foot from where.
    template<class F> void Ways(const Place& c,F&& way) const { Each(c,false,way); }
    template<class F> void WaysTo(const Place& c,F&& way) const { Each(c,true,way); }
private:
    bool Is(const Place& c) const noexcept { return c[0]>=0 && c[1]>=0 && c[2]>=0 && c[0]<n_[0] && c[1]<n_[1] && c[2]<n_[2]; }
    template<class F> void Each(const Place& c,bool to,F&& way) const {
        constexpr int kWays[6][3]={{1,0,0},{-1,0,0},{0,0,1},{0,0,-1},{0,-1,0},{0,1,0}};
        for(const auto& w:kWays) {
            const Place next{c[0]+w[0],c[1]+w[1],c[2]+w[2]};
            if(!Is(next))continue;
            const bool up=to ? w[1]<0 : w[1]>0;
            if(w[1]!=0 && (up ? !Held(to ? next : c) : Ground(to ? next : c)))continue;
            way(next,w[1]==0);
        }
    }
    bool Ground(const Place& c) const noexcept { return static_cast<float>(c[1])*pitch_[1]<=kStep; }       // the earth is there
    // Something is right under him, or so little lower that a step up from here is one from there.
    bool Held(const Place& c) const noexcept {
        if(Ground(c))return true;
        float p[3];
        Feet(c,p);
        const float under[3]={p[0]-half_,p[1]-(kStep-pitch_[1])-1.0f/16,p[2]-half_},sole[3]={p[0]+half_,p[1]-1.0f/kUnit,p[2]+half_};
        return Solid(under,sole);
    }
    void Body(const Place& c,float l[3],float u[3]) const noexcept {
        float q[3];
        Feet(c,q);
        for(int k=0;k<3;++k){l[k]=q[k]+(k==1 ? kFrom : -half_);u[k]=q[k]+(k==1 ? tall_ : half_);}
    }
    bool Solid(const float l[3],const float u[3],const float* reach=nullptr) const noexcept {
        if(!sums_.empty() && !reach) {
            std::int32_t a[3],b[3];
            Span(l,u,a,b);
            for(int k=0;k<3;++k)if(a[k]>b[k])return false;
            const auto to=[&](std::int32_t x,std::int32_t y,std::int32_t z) { return sums_[Sum(x,y,z)]; };
            const std::uint32_t in=to(b[0]+1,b[1]+1,b[2]+1)-to(a[0],b[1]+1,b[2]+1)-to(b[0]+1,a[1],b[2]+1)-to(b[0]+1,b[1]+1,a[2])
                                   +to(a[0],a[1],b[2]+1)+to(a[0],b[1]+1,a[2])+to(b[0]+1,a[1],a[2])-to(a[0],a[1],a[2]);
            return in!=0;
        }
        return Cells(l,u,[&](std::int32_t,std::int32_t,std::int32_t,Cell v) { return !(reach && reach[static_cast<std::size_t>(MaterialOf(v))]>=kLeastHole); });
    }
    void Span(const float l[3],const float u[3],std::int32_t a[3],std::int32_t b[3]) const noexcept {
        for(int k=0;k<3;++k) {
            a[k]=(std::max)(0,static_cast<std::int32_t>(std::floor((l[k]*kUnit-static_cast<float>(from_[k]))/static_cast<float>(cell_[k]))));
            b[k]=(std::min)(size_[k]-1,static_cast<std::int32_t>(std::floor((u[k]*kUnit-static_cast<float>(from_[k]))/static_cast<float>(cell_[k]))));
        }
    }
    std::size_t Sum(std::int32_t x,std::int32_t y,std::int32_t z) const noexcept {
        return (static_cast<std::size_t>(y)*static_cast<std::size_t>(size_[2]+1)+static_cast<std::size_t>(z))*static_cast<std::size_t>(size_[0]+1)+static_cast<std::size_t>(x);
    }
    template<class F> bool Cells(const float l[3],const float u[3],F&& found) const {       // the solid ones, till one is found
        std::int32_t a[3],b[3];
        Span(l,u,a,b);
        for(std::int32_t y=a[1];y<=b[1];++y)for(std::int32_t z=a[2];z<=b[2];++z)for(std::int32_t x=a[0];x<=b[0];++x) {
            const Cell v=g_.At(x,y,z);
            if(IsSolid(v) && found(x,y,z,v))return true;
        }
        return false;
    }
    static constexpr float kLeastHole=0.3f;      // m: what a blast breaks is worth one there
    const Grid& g_;
    float half_=0,tall_=0;
    std::int32_t from_[3],cell_[3],size_[3],first_[3]{},n_[3]{};
    float low_[3]{},high_[3]{},pitch_[3]{};
    std::vector<std::uint32_t> sums_;
};
}  // namespace

Girth GirthOf(float half,float tall) noexcept {
    if(!(half>Girth{}.half) && !(tall>Girth{}.tall))return {};
    const auto up=[](float v,float least) { return (std::max)(least,std::ceil(v*4-0.01f)/4); };
    return {up(half,Girth{}.half),up(tall,Girth{}.tall)};
}

// Once from outside in, against the ways: whoever comes to a place that is out gets out.
Exits::Exits(std::shared_ptr<const Grid> standing,const Girth& who) : of_(std::move(standing)),who_(who) {
    Walk walk(*of_,who_);
    walk.Count();
    open_.assign(walk.Places(),false);
    std::vector<bool> seen(walk.Places(),false);
    std::vector<std::size_t> next;
    const auto see=[&](std::size_t i,const Walk::Place& c) {
        if(seen[i])return;
        seen[i]=true;
        if(walk.Free(c)){open_[i]=true;next.push_back(i);}
    };
    for(std::size_t i=0;i<open_.size();++i)if(const Walk::Place c=walk.At(i);walk.Left(c))see(i,c);
    while(!next.empty()) {
        const std::size_t i=next.back();
        next.pop_back();
        walk.WaysTo(walk.At(i),[&](const Walk::Place& from,bool) { see(walk.Of(from),from); });
    }
}

bool Exits::From(const float feet[3]) const {
    const Walk walk(*of_,who_);
    bool out=false;
    return !walk.Round(feet,[&](const Walk::Place& c) { out=out || open_[walk.Of(c)]; }) || out;
}

bool WayOut(const Grid& g,const float feet[3],const float reach[kMaterials],float at[3],const Girth& who) {
    const Walk walk(g,who);
    // Fewest steps through what is solid, those only on the level, and none through what a blast leaves standing.
    constexpr std::uint32_t kNever=~0u;
    std::vector<std::uint32_t> walls(walk.Places(),kNever);
    std::vector<std::size_t> before(walk.Places());
    std::deque<std::size_t> next;
    const auto begin=[&](bool all) {
        return walk.Round(feet,[&](const Walk::Place& c) {
            const std::size_t i=walk.Of(c);
            if((!all || next.empty()) && walk.Free(c,all ? reach : nullptr)){walls[i]=0;before[i]=i;next.push_back(i);}
        });
    };
    if(!begin(false))return false;
    if(next.empty())begin(true);                // in the thick of it
    if(next.empty())return false;
    std::size_t end=next[0];
    bool found=false;
    while(!next.empty() && !found) {
        const std::size_t i=next.front();
        next.pop_front();
        const Walk::Place c=walk.At(i);
        if(walk.Left(c)){end=i;found=true;break;}
        walk.Ways(c,[&](const Walk::Place& to,bool level) {
            const std::size_t k=walk.Of(to);
            if(walls[k]<=walls[i])return;
            const bool open=walk.Free(to);
            if(!open && (!level || walls[k]<=walls[i]+1 || !walk.Free(to,reach)))return;
            walls[k]=walls[i]+(open ? 0 : 1);before[k]=i;
            if(open)next.push_front(k);else next.push_back(k);
        });
    }
    if(!found)return false;
    std::vector<std::size_t> way{end};
    while(before[way.back()]!=way.back())way.push_back(before[way.back()]);
    std::reverse(way.begin(),way.end());
    // What is in his way at the first wall on it; none: where he comes out.
    const auto wall=[&](std::size_t k) { return k>0 && walls[way[k]]>walls[way[k-1]]; };
    std::size_t first=1;
    while(first<way.size() && !wall(first))++first;
    if(first>=way.size())first=way.size()-1;
    std::size_t last=first;
    while(last+1<way.size() && wall(last) && wall(last+1))++last;
    float a[3],b[3],mid[3],best=1e30f;
    walk.Feet(walk.At(way[first]),a);walk.Feet(walk.At(way[last]),b);
    for(int k=0;k<3;++k)at[k]=mid[k]=(a[k]+b[k])/2+(k==1 ? (Walk::kFrom+who.tall)/2 : 0.0f);
    // The middle of a cell that is still there: what one blast leaves of a corner, the next one is put at.
    for(std::size_t i=first;i<=last;++i)walk.InTheWay(walk.At(way[i]),[&](const float cell[3]) {
        float d=0;
        for(int k=0;k<3;++k)d+=(cell[k]-mid[k])*(cell[k]-mid[k]);
        if(d<best){best=d;std::copy_n(cell,3,at);}
    });
    return true;
}

bool Yard::WayOutOf(BuildingKey key,const float feet[3],const float reach[kMaterials],float at[3],const Girth& who) {
    const auto p=places_.find(key);
    if(!Live() || p==places_.end() || !p->second.at.origin)return false;
    const House* const h=Of(key,false);
    float in[3],mid[3];
    Back(p->second.at.pose,feet,in);
    if(h && h->seq!=0 && h->state.standing){if(!WayOut(*h->state.standing,in,reach,mid,who))return false;}
    else {                                      // whole: as its origin has it
        std::string why;
        if(p->second.at.origin->Ask(&why)!=Readback::ready)return false;
        Grid whole;
        if(!p->second.at.origin->Take()(&whole,&why) || !WayOut(whole,in,reach,mid,who))return false;
    }
    voxel::Place(p->second.at.pose,mid,at);
    return true;
}

Room Yard::RoomIn(BuildingKey key,const float feet[3],const Girth& who) {
    House* const h=Of(key,false);
    if(!Live() || !h || h->dead || h->seq==0 || !h->state.standing || !h->place.at.origin)return Room::none;
    if(who.half>kMostHalf || who.tall>kMostTall)return Room::shut;
    const auto stale=[&](const Asker& a) { return a.of!=h->state.standing; };
    h->askers.erase(std::remove_if(h->askers.begin(),h->askers.end(),stale),h->askers.end());
    auto a=std::find_if(h->askers.begin(),h->askers.end(),[&](const Asker& o) { return o.who.half==who.half && o.who.tall==who.tall; });
    if(a==h->askers.end()) {        // of what stands no more, or never asked: one flood of it for each size, by the worker
        h->askers.push_back({who,h->state.standing,nullptr});
        post_([this,key,who,of=h->state.standing]() -> After {
            auto e=std::make_shared<const Exits>(of,who);
            return [this,key,who,e]{
                if(House* const o=Of(key,false))for(Asker& k:o->askers)if(k.of==e->Of() && k.who.half==who.half && k.who.tall==who.tall)k.exits=e;
            };
        },nullptr);
        return Room::asked;
    }
    if(!a->exits)return Room::asked;
    float p[3];
    Back(h->place.at.pose,feet,p);
    return a->exits->From(p) ? Room::open : Room::shut;
}

bool Yard::Stands(BuildingKey key) const noexcept {
    const auto it=houses_.find(key);
    return it!=houses_.end() && it->second->Taken() && it->second->collider->Alone() && !it->second->gone;
}

bool Yard::Felled(const Place& p,const House* h) const noexcept { return (!h || (!h->Taken() && h->seq==0 && !h->flagged)) && world_.Destroyed(p.at); }

bool Yard::Idle(BuildingKey key) const noexcept {
    const auto it=houses_.find(key);
    return it==houses_.end() || (!it->second->out && !it->second->ready);
}

// ---------------------------------------------------------------------------------------------------- hits
bool Yard::Ours(BuildingKey key) const noexcept {
    const auto p=places_.find(key);
    if(!Live() || p==places_.end())return false;
    const auto it=houses_.find(key);
    const House* const h=it==houses_.end() ? nullptr : it->second.get();
    return (!h || !h->dead) && !Felled(p->second,h);
}

bool Yard::Stock(BuildingKey key) const noexcept {
    const auto it=houses_.find(key);
    return !Ours(key) && (it==houses_.end() || !it->second->leaving);
}

void Yard::Take(BuildingKey key,Carve c) {
    if(Host()){Hit(*Of(key,true),c);return;}
    if(!Ours(key))return;
    std::vector<Carve>& all=told_[key];
    c.building=key;
    Await(all,c);
}

void Yard::Tell() {
    if(told_.empty() || now_<tellAt_)return;
    tellAt_=now_+net::kHitSeconds;
    for(auto it=told_.begin();it!=told_.end();) {
        std::vector<Carve>& all=it->second;
        bool said=true;
        while(said && !all.empty()) {
            if(Host()){for(const Carve& c:all)if(c.kind!=CarveKind::undermine)Hit(*Of(it->first,true),c);all.clear();break;}      // the host is this machine now
            std::vector<Carve> now,rest=all;
            Coalesce(rest,&now);
            said=ledger_.Hits(it->first,now);
            if(said)all=std::move(rest);
        }
        it=all.empty() ? told_.erase(it) : std::next(it);
    }
}

// One guest's word counts at a time: every guest who has the building hears the same blast. Another's, when that one says nothing more.
bool Yard::Heard(std::uint32_t peer,BuildingKey key,const std::vector<Carve>& hits) {
    if(!Live() || places_.count(key)!=0)return true;                   // it is here: what hits it this machine hears itself
    House* h=Of(key,false);
    if(h && h->dead)return true;
    if(!h || !h->place.at.origin) {
        Placement at;
        Place p;
        if(!world_.Site(key,&at) || !PlaceOf(at,&p))return false;
        h=Of(key,true);
        h->place=std::move(p);
    }
    if(h->witness!=peer && h->witness!=0 && now_-h->witnessAt<kWitness)return true;
    h->witness=peer;h->witnessAt=now_;
    for(const Carve& c:hits) {
        if(c.kind==CarveKind::undermine) {      // where, this machine's own ground says (Undermined)
            if(h->seq==0 && !h->works)h->want=true;
            h->Unsound();h->ground=true;
            continue;
        }
        bool on=true;
        if(c.body==kStanding) {
            const std::int32_t at[3]={c.centre.x,c.centre.y,c.centre.z};
            for(int a=0;a<3;++a)on=on && at[a]>=static_cast<std::int32_t>(h->place.low[a]*kUnit)-kStray && at[a]<=static_cast<std::int32_t>(h->place.high[a]*kUnit)+kStray;
        } else on=std::any_of(h->state.fallen.begin(),h->state.fallen.end(),[&](const net::FallenBody& f) { return f.at.body==c.body; });
        if(on)Hit(*h,c);
    }
    return true;
}

void Yard::Raze(BuildingKey key) {
    House* const h=Of(key,false);
    if(h && Away(*h) && !h->condemned)h->condemned=h->demolished=true;
}

void Yard::Hit(House& h,Carve c) {
    if(h.dead || !(h.here || Away(h)))return;
    if(!h.asked){h.asked=true;++course_.asked;}
    c.building=h.key;
    Await(h.raw,c);
    h.sinceHit=0;
}

std::uint32_t Yard::Blast(const float centre[3],const float reach[kMaterials],std::uint32_t seed,bool strong) {
    if(!Live())return 0;
    Carve c;
    c.kind=CarveKind::blast;c.seed=seed;
    float most=0;
    for(std::size_t m=1;m<kMaterials;++m) {
        most=(std::max)(most,reach[m]);
        c.reach[m]=static_cast<std::uint16_t>(std::lround(std::clamp(reach[m],0.0f,4000.0f)*16));
    }
    if(!(most>0))return 0;
    std::uint32_t hit=0;
    const auto off=[&](const Bounds& b) noexcept {
        float d=0;
        for(int a=0;a<3;++a){const float g=centre[a]-std::clamp(centre[a],b.low[a],b.high[a]);d+=g*g;}
        return std::sqrt(d);
    };
    for(const auto& [key,p]:places_) {
        if(!(strong || p.at.frail) || off(p.world)>most || Felled(p,Of(key,false)) || world_.Invincible(p.at))continue;
        c.body=kStanding;c.centre=ToBuilding(p.at.pose,centre);
        Take(key,c);++hit;
    }
    for(auto& [key,h]:houses_)for(auto& [id,b]:h->lumps) {             // those may have slid out of their building's box
        if(!b.body || !(strong || h->place.at.frail) || off(BoundsOf(b.body->Shape(),b.body->Now()))>most)continue;
        c.body=id;c.centre=ToBuilding(b.body->Now(),centre);
        Take(key,c);++hit;
    }
    return hit;
}

void Yard::Round(BuildingKey key,const float point[3],std::uint16_t damage,bool fallen) {
    if(!Ours(key) || damage==0)return;
    const House* const h=Of(key,false);
    Carve c;
    c.kind=CarveKind::round;c.damage=damage;c.reach[0]=4;              // a quarter of a metre
    c.centre=ToBuilding(places_.at(key).at.pose,point);
    if(fallen) {
        if(!h)return;
        float best=1e29f;
        for(const auto& [id,b]:h->lumps) {
            if(!b.body)continue;
            const Int3 at=ToBuilding(b.body->Now(),point);
            const float d=NearestCell(*b.grid,at,2);
            if(d<best){best=d;c.body=id;c.centre=at;}
        }
        if(c.body==kStanding)return;            // of a block that went in this very frame
    } else if(world_.Invincible(places_.at(key).at))return;
    Take(key,c);
}

std::uint32_t Yard::Melt(const float point[3],std::uint16_t damage) {
    if(!Live())return 0;
    constexpr float kBeside=0.5f;               // m: the face it is on may be a cell in
    const auto in=[&](const Bounds& b) noexcept {
        for(int a=0;a<3;++a)if(point[a]<b.low[a]-kBeside || point[a]>b.high[a]+kBeside)return false;
        return true;
    };
    std::vector<std::pair<BuildingKey,bool>> hit;
    for(const auto& [key,p]:places_) {
        if(!in(p.world) || !Ours(key) || world_.Invincible(p.at))continue;
        const House* const h=Of(key,false);
        if(!h || !h->grid || NearestCell(*h->grid,ToBuilding(p.at.pose,point),2)<=kBeside*2)hit.emplace_back(key,false);
    }
    for(const auto& [key,h]:houses_)
        if(std::any_of(h->lumps.begin(),h->lumps.end(),[&](const auto& b) { return b.second.body && in(BoundsOf(b.second.body->Shape(),b.second.Now())); }))hit.emplace_back(key,true);
    for(const auto& [key,fallen]:hit)Round(key,point,damage,fallen);
    return static_cast<std::uint32_t>(hit.size());
}

void Yard::Impact(BuildingKey key,const float point[3],const Carve& blow) {
    if(!Host() || !Ours(key) || world_.Invincible(places_.at(key).at))return;
    House& h=*Of(key,true);
    Carve c=blow;
    c.body=kStanding;c.centre=ToBuilding(h.place.at.pose,point);
    Hit(h,c);
}

void Yard::GroundChanged(const float low[2],const float high[2]) {
    if(!Live())return;
    Loosen({{low[0],-1e30f,low[1]},{high[0],1e30f,high[1]}});
    for(const auto& [key,p]:places_) {
        const auto out=[&](float by) noexcept { return p.world.low[0]-by>high[0] || p.world.high[0]+by<low[0] || p.world.low[2]-by>high[1] || p.world.high[2]+by<low[1]; };
        if(out(kLitterReach) || world_.Invincible(p.at))continue;
        House* h=Of(key,false);
        if(out(0)) {                            // beside it: only what lies about there goes along
            if(h && h->litter){h->Unsound();h->sweep=true;}
            continue;
        }
        if(!h && Felled(p,nullptr))continue;
        if(!h) {                                // whole till now: only a hole that reaches under its foundations is one for us
            const float foot=p.at.pose.position[1]+static_cast<float>(p.bottom)/kUnit;
            std::vector<GroundPoint> all;
            for(float x=p.world.low[0];x<=p.world.high[0];x+=1)for(float z=p.world.low[2];z<=p.world.high[2];z+=1)all.push_back({x,z});
            world_.Ground(p.at.pose.position[1],all.data(),all.size());
            if(std::none_of(all.begin(),all.end(),[&](const GroundPoint& g) { return g.is==GroundKnown::yes && g.dug && g.height<foot; }))continue;
            if(!Host()){Carve c;c.kind=CarveKind::undermine;Take(key,c);continue;}     // the host may have none of it here
            h=Of(key,true);
            h->want=true;
        }
        h->Unsound();
        h->ground=true;h->sweep=h->litter!=nullptr;
    }
    for(auto& [key,h]:houses_) {
        const Bounds& b=h->place.world;
        if(!Away(*h) || b.low[0]>high[0] || b.high[0]<low[0] || b.low[2]>high[1] || b.high[2]<low[1])continue;
        h->Unsound();
        h->ground=h->review=h->plan=true;
    }
}

bool Yard::Demolish(BuildingKey key) {
    const auto p=places_.find(key);
    if(!live_ || p==places_.end())return false;
    House* h=Of(key,false);
    if(h && h->leaving){h->condemned=true;return true;}                // the stock's, as soon as it is back (Leave, Fell)
    if(fault_ || (h && h->dead) || Felled(p->second,h))return false;
    if(Host() && (!h || !h->Any())) {           // whole: its stock's to fell, on every machine
        Of(key,true)->dead=true;
        ledger_.Close(key);
        return false;
    }
    h=Of(key,true);
    if(!h->condemned && !h->gone) {
        h->condemned=h->demolished=true;        // a guest's comes down by its host's word
        ledger_.Fate(key);                      // and whose it is to fell, too; the host may have none of it here
        Flag(*h);
    }
    return true;
}
// The parts that are not the grid's, once ours stand there and what held them is gone.
void Yard::Shed(House& h,const std::vector<std::uint32_t>& loose) noexcept {
    const auto parts=h.place.at.origin ? h.place.at.origin->Parts() : nullptr;
    if(!parts)return;
    if(h.shed.size()!=parts->rest.size())h.shed.assign(parts->rest.size(),0);
    bool some=false;
    for(const std::uint32_t i:loose)if(i<h.shed.size() && h.shed[i]==0){h.shed[i]=1;some=true;world_.Shed(h.place.at,parts->rest[i].part);}
    if(some && std::find(h.shed.begin(),h.shed.end(),std::uint8_t{0})==h.shed.end())world_.Shed(h.place.at,World::kEveryPart);
}
// The stock's object says destroyed from when nothing but ours is there to come down.
void Yard::Flag(House& h) noexcept {
    if(!h.condemned || h.flagged || !h.Taken() || !h.collider->Alone())return;
    world_.Gone(h.place.at);
    h.flagged=true;
}
// One that was to come down and is the stock's after all: its own collapse.
void Yard::Fell(House& h) noexcept {
    if(!h.dead || !h.condemned || !h.here || h.gone || h.leaving)return;
    h.condemned=false;
    world_.Fell(h.place.at);
    char line[96];
    std::snprintf(line,sizeof(line),"VOXEL felled key=%llx: by the stock",static_cast<unsigned long long>(h.key));
    world_.Say(line);
}

// ---------------------------------------------------------------------------------------------------- the ground
Below Yard::Under(const float low[3],const float high[3],const void* but,bool stopped) const {
    struct Part { Met* met;Pose pose; };
    struct Whole { Pose pose;Block box; };
    auto parts=std::make_shared<std::vector<Part>>();
    auto wholes=std::make_shared<std::vector<Whole>>();
    Bounds box;
    Add(&box,low);Add(&box,high);
    for(const auto& [key,h]:houses_) {
        if(!h->here && !Away(*h))continue;
        // As its state has it where nothing of ours stands: it is not streamed in, or on its way in.
        const std::shared_ptr<const Grid>& grid=h->grid ? h->grid : h->state.standing;
        if(grid && Touch(h->place.world,box,2))parts->push_back({&MetOf(&h->met,grid),h->place.at.pose});
        if(!h->grid)
            for(const net::FallenBody& f:h->state.fallen) {
                const auto form=h->forms.find(f.at.body);
                if(&f==but || !f.lying || form==h->forms.end() || h->lumps.count(f.at.body)!=0 || std::any_of(h->rests.begin(),h->rests.end(),[&](const net::Event& e) { return e.carve.body==f.at.body; }))continue;
                const Pose at=Now(*h,f);
                if(Touch(BoundsOf(*form->second,at),box,1))parts->push_back({&MetOf(&h->mets[f.at.body],f.grid),at});
            }
        for(auto& [id,b]:h->lumps)
            if(&b!=but && b.body && (stopped ? b.body->Lying() || b.asked || AtRest(b.body->State(),limits_) : b.body->Lying() && !b.asked) && Touch(BoundsOf(b.body->Shape(),b.body->Now()),box,1))parts->push_back({&MetOf(&b.met,b.grid),b.body->Now()});
    }
    for(const auto& [key,p]:places_) {          // one that is whole is solid to its outline
        const auto it=houses_.find(key);
        if(!Touch(p.world,box,0) || (it!=houses_.end() && (it->second->grid || it->second->state.standing)) || Felled(p,it==houses_.end() ? nullptr : it->second.get()))continue;
        Whole w{p.at.pose,{}};
        for(int a=0;a<3;++a){w.box.low[a]=p.low[a];w.box.high[a]=p.high[a];}
        w.box.high[1]-=1;
        wholes->push_back(w);
    }
    return [this,parts,wholes](const float p[3],float most) {
        float y=0,d=most;
        if(world_.Floor(p[0],p[2],p[1]-most,p[1]+kInFloor,&y))d=std::clamp(p[1]-y,0.0f,most);
        for(const Part& q:*parts)if(d>0)d=Down(*q.met,q.pose,p,d);
        for(const Whole& w:*wholes) {
            if(!(d>0))break;
            const float to[3]={p[0],p[1]-d,p[2]};
            float a[3],b[3],at=1;
            Back(w.pose,p,a);Back(w.pose,to,b);
            if(Meets(w.box,a,b,&at))d*=at;
        }
        return d;
    };
}

// What its building stood on: the lowest of the ground asked for round it, its cells' own foot where none was known. Local m.
float Yard::Foot(const House& h) const noexcept {
    std::int32_t least=kNoHeight;
    if(h.heights)for(const std::int32_t y:h.heights->rows)if(y!=kNoHeight && (least==kNoHeight || y<least))least=y;
    return least==kNoHeight ? h.place.world.low[1] : (std::max)(h.place.world.low[1],h.place.at.pose.position[1]+static_cast<float>(least)/kUnit);
}
bool Yard::Sunk(const House& h,const Form& form,const Pose& at) const {
    const Bounds box=BoundsOf(form,at);
    float centre[3],y=0;
    voxel::Place(at,form.centre,centre);
    return box.high[1]<h.place.world.low[1]-kInFloor && !world_.Floor(centre[0],centre[2],box.low[1]-kLongDrop,box.high[1],&y);
}

// Some thousands of rays for a big building: a share of them a tick (Sounded), and nothing is decided of it till they are all in.
bool Yard::Sounded(House& h,double until) {
    if(h.heights)return true;
    const double from=Ms();
    if(!h.sounding) {
        Sound(h);
        if(h.here && !h.works && !h.ready){std::shared_ptr<const std::vector<StockMesh>> early;Model(h,&early);}     // asked now, it is read by then
    }
    while(!h.heights && (sounded_==0 || Ms()-tick_<until)){SoundSome(h);if(sounded_==0)sounded_=1e-6;}
    sounded_+=Ms()-from;
    return h.heights!=nullptr;
}

std::shared_ptr<const Heights> Yard::GroundOf(House& h) {
    if(!h.heights && !h.sounding)Sound(h);
    while(!h.heights)SoundSome(h);
    return h.heights;
}

void Yard::Sound(House& h) {
    auto g=std::make_shared<Heights>();
    const Place& p=h.place;
    const std::int32_t room=(kMargin+2)*kMostCell;
    const auto unit=[](float v) noexcept { return static_cast<std::int32_t>(std::floor(v*kUnit)); };
    const std::int32_t wide=unit(p.high[0]-p.low[0])+2*room,deep=unit(p.high[2]-p.low[2])+2*room;
    // Points half a metre apart; of a very big building farther, so that a hit never costs a frame.
    g->step=(std::max)({kLeastCell,wide/96,deep/96});
    g->x=unit(p.low[0])-room;g->z=unit(p.low[2])-room;
    g->wide=wide/g->step+2;g->deep=deep/g->step+2;
    g->rows.reserve(static_cast<std::size_t>(g->wide)*static_cast<std::size_t>(g->deep));
    h.sounding=std::move(g);
}

Readback Yard::Model(House& h,std::shared_ptr<const std::vector<StockMesh>>* out) {
    const double from=Ms();
    const Readback r=screen_.Model(h.place.at,out);
    asked_+=Ms()-from;
    return r;
}

void Yard::SoundSome(House& h) {
    Heights* const g=h.sounding.get();
    const Place& p=h.place;
    const std::size_t wide=static_cast<std::size_t>(g->wide),all=wide*static_cast<std::size_t>(g->deep);
    GroundPoint asked[kSoundBatch];
    std::size_t some=0;
    for(std::size_t r=g->rows.size();some<std::size(asked) && r<all;++r,++some) {
        const float at[3]={static_cast<float>(g->x+static_cast<std::int32_t>(r%wide)*g->step)/kUnit,0,static_cast<float>(g->z+static_cast<std::int32_t>(r/wide)*g->step)/kUnit};
        float w[3];
        voxel::Place(p.at.pose,at,w);
        asked[some]={w[0],w[2]};
    }
    world_.Ground(p.at.pose.position[1],asked,some);
    for(std::size_t i=0;i<some;++i) {
        const GroundPoint& a=asked[i];
        const bool known=a.is==GroundKnown::yes;
        ++g->is[static_cast<std::size_t>(a.is)];
        g->dug.push_back(known && a.dug);
        g->rows.push_back(known ? static_cast<std::int32_t>(std::lround((a.height-p.at.pose.position[1])*kUnit)) : kNoHeight);
    }
    if(g->rows.size()>=all)h.heights=std::move(h.sounding);
}

// The columns whose ground is under the building's foot now, as discs the event can carry: the deepest in first, the rest in the
// frames after.
void Yard::Undermined(House& h) {
    const Grid* const stands=h.here ? h.grid.get() : h.state.standing.get();
    if(!h.ground || !stands)return;
    h.ground=false;
    const Grid& g=*stands;
    const auto heights=GroundOf(h);
    const std::size_t layer=static_cast<std::size_t>(g.size.x)*static_cast<std::size_t>(g.size.z);
    std::vector<std::uint8_t> kind(layer,0);    // 1: stands on ground there is, 2: on none
    bool any=false;
    const auto middle=[&](std::size_t c) noexcept {
        return Int3{g.origin.x+static_cast<std::int32_t>(c%static_cast<std::size_t>(g.size.x))*g.cell.x+g.cell.x/2,0,
                    g.origin.z+static_cast<std::int32_t>(c/static_cast<std::size_t>(g.size.x))*g.cell.z+g.cell.z/2};
    };
    for(const std::uint32_t c:h.foot) {
        if(c>=layer)continue;
        const Int3 at=middle(c);
        const std::int32_t y=heights->At(at.x,at.z);
        const bool sunk=y!=kNoHeight && y<g.origin.y && heights->Dug(at.x,at.z);
        kind[c]=sunk ? 2 : 1;any=any || sunk;
    }
    if(!any)return;
    double reach=0;
    const std::size_t best=Deepest(kind,g.size.x,g.size.z,g.cell.x,g.cell.z,&reach);
    Carve c;
    c.kind=CarveKind::undermine;c.centre=middle(best);
    c.reach[0]=static_cast<std::uint16_t>((std::max)(1.0,std::floor(reach/16)-1));       // 1/16 m; short of the column that stands
    net::Event e;e.carve=c;e.carve.building=h.key;
    h.rests.push_back(e);h.sinceHit=0;
    h.ground=true;                              // looked at again when this is in
}

// ---------------------------------------------------------------------------------------------------- the ledger's side
bool Yard::Apply(const net::Event& e) {
    if(Host())return true;                      // it is the worker's own, on its way back
    House* const h=Of(e.carve.building,true);
    if(h->dead || h->fetching)return true;
    if(!h->here)return false;
    if(h->demolished && e.carve.kind==CarveKind::undermine && e.carve.reach[0]>=Razed(h->place).reach[0]){h->demolished=false;ledger_.Fated(e.carve.building);}
    h->todo.push_back(e);
    h->sinceHit=0;
    return true;
}
bool Yard::Replace(BuildingKey key,std::uint32_t seq,const std::vector<net::Bytes>& bodies) {
    House* const h=Of(key,true);
    if(h->dead)return true;
    if(!h->here)return false;
    h->base=bodies;h->replaced=true;h->want=true;h->fetching=h->over=false;
    h->seq=seq;
    h->todo.clear();h->given.clear();Unready(*h);h->works.reset();++h->epoch;
    return true;
}
// What a job in hand makes of a building was asked in the other role: it is void. What it was to do is done again, or said to who hosts now.
// A block on its way down is made anew too, with a body as this machine's now is (Show).
void Yard::Turn(double now) noexcept {
    if(!live_ || world_.Host()==host_)return;
    try {
        host_=!host_;now_=now;
        std::size_t open=0;
        for(auto& [key,h]:houses_) {
            h->witness=0;h->stale=false;
            if(h->dead)continue;
            const bool was=h->out && h->epoch==h->outEpoch;
            std::vector<net::Event> mine=was ? std::move(h->given) : std::vector<net::Event>{};     // else it is in `state`, or void already
            h->given.clear();
            if(was){++h->epoch;h->works.reset();}
            for(auto& [id,b]:h->lumps)b.told=b.asked=false;
            h->anew=0;h->retry=0;h->over=false;
            if(host_) {
                open+=h->fetching ? 1 : 0;
                mine.insert(mine.end(),h->todo.begin(),h->todo.end());
                h->todo.clear();h->fetched=h->fetching=false;
                for(net::Event& e:mine){e.leaves=0;h->rests.push_back(e);}
                h->ground=h->review=h->plan=h->seq!=0 || !h->base.empty();
            } else {
                const auto hit=[&,k=key](const Carve& c) { if(h->here && (c.kind==CarveKind::blast || c.kind==CarveKind::round))Take(k,c); };
                for(const net::Event& e:mine)hit(e.carve);
                for(const Carve& c:h->raw)hit(c);
                h->raw.clear();h->rests.clear();h->overloaded.clear();h->crushIn=0;
                for(net::FallenBody& f:h->state.fallen)if(!f.lying)f.at.pose=Pack(h->place.at.pose,Now(*h,f));
                h->falls.clear();
            }
            h->want=h->want || h->seq!=0 || !h->base.empty();
            if(h->want && !h->out)h->works.reset();
        }
        ledger_.Turned(now);
        for(const auto& [key,h]:houses_) {
            if(host_ && h->dead)ledger_.Close(key);             // here it is the stock's: so it is for the room
            else if(!host_ && h->demolished && !h->dead)ledger_.Fate(key);
        }
        char line[160];
        std::snprintf(line,sizeof line,"VOXEL turned: this machine %s, %zu buildings, %zu of them waited for the last host's state",host_ ? "hosts now: what it has is the room's" : "hosts no more",houses_.size(),open);
        world_.Say(line);
    } catch(...) { Abandon("out of memory"); }
}
std::uint32_t Yard::Own(BuildingKey key,std::uint32_t seq,const std::vector<net::Bytes>& bodies,const std::vector<net::Event>& after) {
    House* h=Of(key,false);
    if(h && h->dead)return 0;
    if(seq==0 && after.empty())return h ? h->seq : 0;
    if(!h || !h->place.at.origin) {             // it was never here
        Placement at;
        Place p;
        if(!world_.Site(key,&at) || !PlaceOf(at,&p))return 0;
        h=Of(key,true);
        h->place=std::move(p);
    }
    if(seq!=0) {
        h->base=bodies;h->replaced=true;h->seq=seq;
        h->rests.clear();h->works.reset();++h->epoch;
        h->state={};h->falls.clear();h->footings.clear();
    }
    for(net::Event e:after){e.leaves=0;h->rests.push_back(e);}
    h->want=true;
    return h->seq;
}
bool Yard::Known(BuildingKey key) const noexcept {
    Placement at;
    return places_.count(key)!=0 || world_.Site(key,&at);
}
bool Yard::Spare(BuildingKey key) const noexcept {
    const auto it=houses_.find(key);
    return it==houses_.end() || it->second->dead || !it->second->Any();
}
// What it has is of a run that is over: it stays as it is, drawn and met, till the host of this one says what each is (Replace, Whole). Whole in
// between, whoever is in a hole would have its wall close about him, only to be shot open again. The stock's own again may be had anew.
void Yard::Over() noexcept {
    try {
        told_.clear();
        for(auto it=houses_.begin();it!=houses_.end();) {
            House& h=*it->second;
            if(h.leaving){++it;continue;}
            if(h.dead){if(!Drop(h,false))Drop(h,true);it=houses_.erase(it);continue;}
            h.over=true;h.demolished=false;h.raw.clear();
            ++it;
        }
        Table();
    } catch(...) { Abandon("out of memory"); }
}
// Nothing of it is broken in this run. What stands stands on, met as drawn, till all of it is made whole: nobody has a wall close about him.
void Yard::Whole(BuildingKey key) noexcept {
    try {
        const auto it=houses_.find(key);
        if(it==houses_.end() || it->second->dead)return;
        House& h=*it->second;
        if(!(h.Taken() && h.collider->Alone()) && !h.veiled) {
            if(!Drop(h,false))Drop(h,true);
            houses_.erase(it);
        } else {
            Unready(h);
            h.works.reset();h.raw.clear();h.rests.clear();h.todo.clear();h.given.clear();h.base.clear();h.overloaded.clear();h.forms.clear();
            h.state={};h.foot.clear();h.footings.clear();h.seq=0;h.hash=0;h.crushIn=0;++h.epoch;
            h.over=h.fetched=h.fetching=h.condemned=h.demolished=false;h.falls.clear();
            h.replaced=h.want=true;h.anew=0;h.retry=0;
        }
        Table();
    } catch(...) { Abandon("out of memory"); }
}
void Yard::Poses(BuildingKey key,const std::vector<net::BodyPose>& poses) {
    House* const h=Of(key,false);
    if(!h || !h->here)return;
    for(const net::BodyPose& p:poses) {
        const auto b=h->lumps.find(p.body);
        if(b==h->lumps.end())continue;
        b->second.target=Unpack(h->place.at.pose,p.pose);
        b->second.descending=p.motion.linear[1]<0;
        b->second.left=net::kPoseSeconds;b->second.told=true;
    }
}
bool Yard::StateOf(BuildingKey key,std::uint32_t* seq,std::vector<net::Bytes>* bodies) const {
    const auto it=houses_.find(key);
    if(it==houses_.end() || it->second->dead || it->second->seq==0 || !it->second->base.empty() || !it->second->state.standing)return false;
    const House& h=*it->second;
    net::BuildingState s=h.state;
    for(net::FallenBody& f:s.fallen)f.at.pose=Pack(h.place.at.pose,Now(h,f));
    *seq=h.seq;
    if(!net::Pack(s,bodies))bodies->clear();     // there is one, and no message holds it
    return true;
}
void Yard::Hashes(std::vector<net::HashRow>* rows) const {
    for(const auto& [key,h]:houses_)if(!h->dead && !h->fetching && !h->over && h->seq!=0 && h->base.empty() && h->state.standing)rows->push_back({key,h->seq,h->hash});
}
float Yard::Distance(std::uint32_t peer,BuildingKey key) const noexcept {
    const auto it=houses_.find(key);
    return it==houses_.end() ? 0.0f : wire_.Distance(peer,it->second->place.at.pose.position);
}
void Yard::Receive(std::uint32_t peer,const void* bytes,std::size_t size,double now) { Turn(now);ledger_.Receive(peer,bytes,size,now); }

// ---------------------------------------------------------------------------------------------------- the worker's turn
std::uint32_t Yard::Moving(const House* but) const noexcept {
    std::uint32_t n=0;
    for(const auto& [key,h]:houses_)if(h.get()!=but)for(const net::FallenBody& f:h->state.fallen)n+=f.lying ? 0u : 1u;
    return n;
}

// One more building than there is room for: another goes back to its state and its bodies alone. What stands there stands on.
void Yard::Freeze() {
    std::vector<TakenRow> rows;
    std::vector<House*> of;
    for(auto& [key,h]:houses_) {
        if(!h->works)continue;
        TakenRow r;
        r.nearest=world_.Player(h->place.at.pose.position);
        r.sinceHit=h->sinceHit;
        r.moving=h->out || h->ready || !h->raw.empty() || !h->rests.empty() || !h->todo.empty();
        for(const auto& [id,b]:h->lumps)r.moving+=b.body && b.body->Lying() ? 0u : 1u;
        r.moving+=static_cast<std::uint32_t>(h->falls.size());
        rows.push_back(r);of.push_back(h.get());
    }
    const std::size_t i=PickToFreeze(rows);
    if(i>=rows.size()) {
        if(!full_)world_.Say("VOXEL full: "+std::to_string(rows.size())+" damaged buildings in memory, none far enough to let go; the next one's hits wait");
        full_=true;
        return;
    }
    full_=false;
    of[i]->works.reset();
    char line[96];
    std::snprintf(line,sizeof(line),"VOXEL frozen key=%llx at %.0f m",static_cast<unsigned long long>(of[i]->key),static_cast<double>(rows[i].nearest));
    world_.Say(line);
}

// What the building itself has to say, asked just before a job goes out and never while one is: so it is of what stands there, and
// goes with that very job, however many hits come in every frame.
void Yard::Decide(House& h) {
    if(!h.rests.empty())return;
    if(Away(h)) {
        if(!h.state.standing)return;
        Review(h);
    } else {
        if(!h.here || !h.Taken() || !h.collider->Alone())return;
        Settle(h);
    }
    Undermined(h);
    if(h.crushIn!=1)return;
    h.crushIn=0;
    for(std::size_t i=0;i<h.overloaded.size() && i<kMostCarves;++i) {
        net::Event e;
        e.carve.building=h.key;e.carve.kind=CarveKind::crush;e.carve.centre=h.overloaded[i];e.carve.reach[0]=5;
        h.rests.push_back(e);h.sinceHit=0;
    }
    h.overloaded.clear();
}

void Yard::Dispatch(House& h) {
    if(h.between)return;
    if(h.dead || h.out || h.ready || now_<h.retry)return;
    if(h.here && !h.Taken() && !h.flagged && world_.Destroyed(h.place.at)){Shut(h,"the stock has felled it");return;}     // before any of ours stood
    const bool host=Host(),ours=h.here || Away(h);       // ours: hits on it count
    const bool fresh=!h.raw.empty() || !h.rests.empty() || !h.todo.empty() || h.want || !h.base.empty() || h.sweep;
    if((host ? ours : h.here && fresh) && !Sounded(h,kSoundUntilMs))return;
    if(sounded_>0 && Ms()-tick_>kTickStopMs)return;             // that took this tick's share: it is known now, and the rest is the next one's
    if(host){const double from=Ms();const threadcpu::Stretch on;Decide(h);const double took=Ms()-from;decided_+=took;decidedCpu_+=took*on.Share();}
    const bool work=!h.raw.empty() || !h.rests.empty() || !h.todo.empty() || h.want || !h.base.empty() || (host && h.demolished) || (h.sweep && h.here);
    if(!work || (!ours && h.rests.empty()))return;
    Job job;
    job.shown=h.here;
    if(!h.works) {
        // What it is made of may be made this very while (voxel_prebake.h): the stock's stands, is met and drawn, and the hits wait.
        std::string none;
        const Readback made=h.place.at.origin ? h.place.at.origin->Ask(&none) : Readback::refused;
        if(made==Readback::waiting)return;
        if(made==Readback::refused){Fail(h,none.empty() ? "nothing says what it is made of" : none.c_str(),true);return;}
        if(fresh_ && Ms()-tick_>kTickStopMs)return;         // its model is copied, its stock bodies looked at: another's turn next tick
        fresh_=true;
        std::size_t taken=0;
        for(const auto& [key,o]:houses_)taken+=o->works!=nullptr;
        if(taken>=kMostTaken){Freeze();taken=0;for(const auto& [key,o]:houses_)taken+=o->works!=nullptr;}
        if(taken>=kMostTaken)return;
        auto works=std::make_shared<Works>();
        if(h.here) {
            const Readback inside=screen_.Fracture(&works->inside);
            if(inside==Readback::waiting)return;
            if(inside==Readback::refused){Fail(h,"no fracture material",true);return;}
            const Readback read=Model(h,&works->meshes);
            if(read==Readback::waiting)return;
            if(read==Readback::refused){Fail(h,"its model was refused",true);return;}
            if(!h.looked && !h.Taken()) {
                std::string why;
                if(!world_.Look(h.place.at,&h.look,&why)){world_.Say("VOXEL look: "+why);Fail(h,"it has no collision of its own to stand in for",true);return;}
                h.looked=true;
            }
        }
        h.works=std::move(works);
        job.whole=true;
        if(!h.base.empty())job.kept=h.base;
        else if(h.seq!=0) {
            net::BuildingState s=h.state;
            for(net::FallenBody& f:s.fallen)f.at.pose=Pack(h.place.at.pose,Now(h,f));
            if(!net::Pack(s,&job.kept)){h.works.reset();if(host)Shut(h,"its state cannot be kept");else Fail(h,"its state cannot be kept");return;}
            job.footings=h.footings;
        }
        job.source=h.place.at.origin->Take();
    }
    // Where its blocks are by now: the worker's pieces of them begin there, and what is kept of it says so.
    for(net::FallenBody& f:h.works->state.fallen)if(!f.lying)f.at.pose=Pack(h.place.at.pose,Now(h,f));
    h.want=h.sweep=false;
    job.works=h.works;
    job.floor=h.heights;
    if(job.whole)job.litter=h.litter;
    job.unlittered=h.unlittered;h.unlittered=false;
    job.host=host;
    job.limits=limits_;
    job.now=h.grid;
    if(h.here && h.place.at.origin)job.parts=h.place.at.origin->Parts();
    for(const auto& [chunk,s]:h.soft)job.soft[chunk]=s.cells;
    if(host) {
        job.events=std::move(h.rests);
        h.rests.clear();
        std::vector<Carve> now;
        if(ours)Coalesce(h.raw,&now);
        for(const Carve& c:now){net::Event e;e.carve=c;job.events.push_back(e);}
        if(h.demolished && ours){net::Event e;e.carve=Razed(h.place);job.events.push_back(e);h.demolished=false;h.sinceHit=0;}
        job.moving=Moving(&h);job.lying=Lying();
        job.ground=ours ? GroundOf(h) : h.heights;
        if(ours) {
            std::vector<Somebody> there;
            const float room=2.0f;
            float low[3],high[3];
            for(int a=0;a<3;++a){low[a]=h.place.world.low[a]-room;high[a]=h.place.world.high[a]+room;}
            Near(low,high,&there);
            const auto add=[&](const float l[3],const float u[3]) {
                Block b;
                Bounds in;
                for(int i=0;i<8;++i) {
                    const float c[3]={i&1 ? u[0] : l[0],i&2 ? u[1] : l[1],i&4 ? u[2] : l[2]};
                    float at[3];
                    Back(h.place.at.pose,c,at);Add(&in,at);
                }
                for(int a=0;a<3;++a){b.low[a]=in.low[a];b.high[a]=in.high[a];}
                job.people.push_back(b);
            };
            for(const Somebody& s:there)add(s.low,s.high);
            for(const auto& [key,o]:houses_)for(const auto& [id,b]:o->lumps)if(b.body && !b.body->Lying()) {
                const Bounds at=BoundsOf(b.body->Shape(),b.body->Now());
                if(Touch(at,h.place.world,room))add(at.low,at.high);
            }
        }
    } else {
        job.events=std::move(h.todo);
        h.todo.clear();
    }
    h.given=job.events;
    Give(h,std::move(job));
}

void Yard::Give(House& h,Job&& job) {
    h.out=true;h.epoch=h.outEpoch=++serial_;
    const auto held=std::make_shared<Job>(std::move(job));
    std::function<void()> first;
    if(held->whole)first=[held] { Prepare(*held); };
    post_([this,key=h.key,epoch=h.epoch,port=&port_,screen=&screen_,held]() -> After {
        auto r=std::make_shared<std::unique_ptr<Result>>(
            Work(*port,std::move(*held),[screen](std::shared_ptr<Surface> s,SurfaceJob&& j) { screen->Queue(std::move(s),std::move(j)); }));
        return [this,key,epoch,r] { Done(std::move(*r),key,epoch); };
    },std::move(first));
}

void Yard::Done(std::unique_ptr<Result> r,BuildingKey key,std::uint32_t epoch) {
    House* const h=Of(key,false);
    if(!h || !h->out || h->outEpoch!=epoch)return;
    h->out=false;
    if(h->epoch!=epoch)return;
    worst_.workerMs=(std::max)(worst_.workerMs,r->ms);
    if(r->ms>=kLongJobMs) {
        char line[224];
        std::snprintf(line,sizeof(line),"VOXEL job key=%llx ms=%.0f whole=%d events=%zu cells=%u source=%.0f cut=%.0f carve=%.0f shapes=%.0f plans=%.0f",static_cast<unsigned long long>(key),r->ms,r->whole,r->events.size(),
                      r->account.was,r->spent.source,r->spent.cut,r->spent.events,r->spent.shapes,r->spent.plans);
        world_.Say(line);
    }
    if(!r->refused.empty()){Fail(*h,r->refused.c_str());return;}
    if(!h->dead){Word(*h,*r);Ended(*h,*r);}
    h->given.clear();
    if(h->dead && !h->leaving)return;
    if(h->stale) {
        h->stale=false;
        h->works.reset();
        h->want=h->seq!=0;
        return;
    }
    if(h->here && r->shown){Unready(*h);h->ready=std::move(r);h->ready->given=++serial_;}
    else if(!h->here)Shelve(*h);
}

// Host: the last of one that is not here has gone. One that is here says so when it is seen (Show).
void Yard::Ended(House& h,const Result& r) noexcept {
    if(!Host() || h.here || h.dead || h.gone || r.standing!=0 || !h.state.standing || !h.state.fallen.empty())return;
    h.gone=true;
    world_.Nothing(h.key);
}
// What the worker says is so from now on: numbered and sent, or, a guest's, as it was sent.
void Yard::Word(House& h,Result& r) {
    if(!r.state.standing || r.hashes.size()!=r.events.size())return;
    if(r.whole) {
        h.base.clear();
        if(h.seq!=0)Row(h,h.seq,r.before,"reload");
    }
    // Every block's life in the log, by number: what it was of when it came off, what a landing or a hit left of it, how it ended.
    const auto life=[&](const char* what,BodyId id,std::uint32_t cells) {
        char line[96];
        std::snprintf(line,sizeof(line),"VOXEL block key=%llx body=%u %s cells=%u",static_cast<unsigned long long>(h.key),static_cast<unsigned>(id),what,cells);
        world_.Say(line);
    };
    const auto in=[](const net::BuildingState& s,BodyId id) { return std::any_of(s.fallen.begin(),s.fallen.end(),[&](const net::FallenBody& f) { return f.at.body==id; }); };
    for(const Result::Body& n:r.bodies) {
        if(!in(r.state,n.id))continue;
        const auto had=h.lumps.find(n.id);
        if(!in(h.state,n.id))life(r.whole ? "back" : "fell",n.id,n.cells);
        else if(had!=h.lumps.end() && had->second.cells!=n.cells)life("broke",n.id,n.cells);
    }
    for(const net::FallenBody& f:h.state.fallen) {
        const bool rested=std::any_of(r.rested.begin(),r.rested.end(),[&](const Result::Rested& b) { return b.id==f.at.body && b.as!=Rest::lie; });
        const auto had=h.lumps.find(f.at.body);
        if(!rested && !in(r.state,f.at.body))life("ended",f.at.body,had!=h.lumps.end() ? had->second.cells : 0u);
    }
    h.account=r.account;h.told=h.told && r.events.empty();
    if(!r.shown && !r.events.empty())h.litter.reset();      // nobody saw it come down: made of what is missing when the building is back
    h.state=r.state;h.forms=r.forms;h.hash=r.hash;h.bytes=r.bytes;h.foot=r.foot;
    h.footings=std::move(r.footings);
    h.plan=true;                                // what this step let go of comes down (Lower), and what fell has another way to go
    for(const net::Event& e:r.events)h.review=h.review || !(Wakes(e.carve) || (e.carve.kind==CarveKind::settle && e.carve.rest==static_cast<std::uint8_t>(Rest::lie)));
    for(auto it=h.mets.begin();it!=h.mets.end();)
        it=std::any_of(h.state.fallen.begin(),h.state.fallen.end(),[&](const net::FallenBody& f) { return f.at.body==it->first; }) ? std::next(it) : h.mets.erase(it);
    for(const Result::Rested& b:r.rested) {
        char line[128];
        std::snprintf(line,sizeof(line),"VOXEL rest key=%llx body=%u as=%s cells=%u fits=%u stays=%u near=%d",static_cast<unsigned long long>(h.key),static_cast<unsigned>(b.id),
                      b.as==Rest::heap ? "heap" : b.as==Rest::lie ? "lie" : "gone",b.cells,b.fits,b.stays,b.somebody);
        world_.Say(line);
    }
    for(std::size_t i=0;i<r.events.size();++i) {
        net::Event& e=r.events[i];
        e.carve.building=h.key;
        if(Host()) {
            // While it commits, whoever asks is told of the state the whole step leads to: none does before the last of them.
            if(!ledger_.Commit(&e)){Shut(h,"no message holds what happened to it");return;}
        }
        h.seq=e.carve.seq;
        Row(h,h.seq,r.hashes[i],"commit");
    }
    h.overloaded=r.overloaded;
    if(h.overloaded.empty())h.crushIn=0;
    else if(h.crushIn==0)h.crushIn=kCrushDelayFrames;        // the delay is from when the first was: hits do not put it off
}

// ---------------------------------------------------------------------------------------------------- shown and met
void Yard::StandUp(House& h,Lump& b) {
    b.body=std::make_unique<Falling>(port_,h.key,b.id);
    const ShapeHandle shape=b.shape;
    b.shape={};
    if(!Valid(shape) || !b.body->Begin(b.form,shape,b.start,h.look,b.top,!Host())){b.body.reset();b.lost=true;b.asked=false;return;}
    if(b.lies){b.stillAt=now_;b.heldSaid=false;b.body->Lie(b.start);Harden(b);}
    const Bounds at=BoundsOf(b.body->Shape(),b.start);
    screen_.GrowCull(h.place.at.renderObject,at.low,at.high);
}

// Soft, it stops blocks and nothing else: people walk through what they see lying there. So it is asked in the very call that lays
// it down, and from then on every frame, until nobody is in it.
void Yard::Harden(Lump& b) {
    if(!b.body || !b.body->Lying() || b.body->Hard())return;
    const Bounds at=BoundsOf(b.body->Shape(),b.body->Now());
    float low[3],high[3];
    for(int a=0;a<3;++a){low[a]=at.low[a]-kElbow;high[a]=at.high[a]+kElbow;}
    std::vector<Somebody> there;
    Near(low,high,&there);
    if(!b.body->Harden(there)) {
        if(b.heldSaid || now_-b.stillAt<kLongSoft)return;
        b.heldSaid=true;
        for(const Somebody& s:there)if(Inside(b.body->Shape(),b.body->Now(),s)) {
            char line[192];
            std::snprintf(line,sizeof(line),"VOXEL soft body=%u after=%.2f s: people and vehicles pass through it, body=%x is in it, %.2f,%.2f,%.2f..%.2f,%.2f,%.2f",static_cast<unsigned>(b.id),
                          now_-b.stillAt,s.body,s.low[0],s.low[1],s.low[2],s.high[0],s.high[1],s.high[2]);
            try { world_.Say(line); } catch(...) {}
            break;
        }
        return;
    }
    world_.Changed(at.low,at.high);
    char line[96];
    std::snprintf(line,sizeof(line),"VOXEL hard body=%u after=%.2f s",static_cast<unsigned>(b.id),now_-b.stillAt);
    try { world_.Say(line); } catch(...) {}
}

// Nobody is walled in. What is new to be met, and somebody is in it, is held back, cell by cell: the worker makes the chunk without the
// cells about him, asked here again when it is back. True: what `ready` has now may be met, and `held` is what waits (Firm).
bool Yard::Clear(House& h,bool first,Held* held) {
    Result& r=*h.ready;
    const Grid& g=*r.state.standing;
    std::map<ChunkId,std::vector<std::uint32_t>> in,about;
    for(const ChunkShape& c:r.shapes.chunks) {
        const auto a=r.added.find(c.chunk);
        if(a==r.added.end() || !Valid(c.shape))continue;
        const Bounds at=Turned(h.place.at.pose,c.bounds.low,c.bounds.high);
        std::vector<Somebody> there;
        Near(at.low,at.high,&there);
        const bool waited=h.soft.count(c.chunk)!=0;
        const auto beside=[&](const Somebody& s,float room,std::vector<std::uint32_t>* out) {
            Bounds box;
            for(int i=0;i<8;++i) {
                const float w[3]={i&1 ? s.high[0]+room : s.low[0]-room,i&2 ? s.high[1]+room : s.low[1]-room,i&4 ? s.high[2]+room : s.low[2]-room};
                float p[3];
                Back(h.place.at.pose,w,p);Add(&box,p);
            }
            for(const std::uint32_t i:a->second.cells) {
                const auto wide=static_cast<std::uint32_t>(g.size.x),layer=wide*static_cast<std::uint32_t>(g.size.z);
                const Int3 n{static_cast<std::int32_t>(i%wide),static_cast<std::int32_t>(i/layer),static_cast<std::int32_t>(i%layer/wide)};
                const std::int32_t from[3]={g.origin.x+n.x*g.cell.x,g.origin.y+n.y*g.cell.y,g.origin.z+n.z*g.cell.z},size[3]={g.cell.x,g.cell.y,g.cell.z};
                bool meets=true;
                for(int k=0;k<3;++k)meets=meets && static_cast<float>(from[k])/kUnit<box.high[k] && static_cast<float>(from[k]+size[k])/kUnit>box.low[k];
                if(meets)out->push_back(i);
            }
        };
        for(const Somebody& s:there) {
            // Ours fill what the stock's hull left open: before that he may lean on a wall that is new only to us.
            Somebody m=s;
            if(first)for(int k=0;k<3;++k){const float mid=(s.low[k]+s.high[k])/2,half=(s.high[k]-s.low[k])/2*kInWall;m.low[k]=mid-half;m.high[k]=mid+half;}
            if(!Inside(a->second.fresh,h.place.at.pose,m,first ? 0 : kElbow) && !(waited && Inside(a->second.soft,h.place.at.pose,s,kElbow)))continue;
            beside(s,kElbow,&in[c.chunk]);beside(s,kThinRoom,&about[c.chunk]);
        }
    }
    for(auto* const m:{&in,&about})for(auto& [chunk,cells]:*m){std::sort(cells.begin(),cells.end());cells.erase(std::unique(cells.begin(),cells.end()),cells.end());}
    if(in.empty())return true;
    if(h.thinOut!=0)return false;
    const bool fits=h.thin && std::all_of(in.begin(),in.end(),[&](const auto& c) {
        const auto t=h.thin->chunks.find(c.first);
        return t!=h.thin->chunks.end() && std::includes(t->second.cells.begin(),t->second.cells.end(),c.second.begin(),c.second.end());
    });
    if(!fits && h.thinned<kMostThin) {
        ++h.thinned;h.thin.reset();
        h.thinOut=++serial_;
        post_([this,key=h.key,of=h.thinOut,port=&port_,grid=r.state.standing,cells=std::move(about)]() -> After {
            auto t=Thin(*port,*grid,cells);
            return [this,key,of,t]{ if(House* const o=Of(key,false);o && o->thinOut==of){o->thinOut=0;o->thin=t;} };
        },nullptr);
        return false;
    }
    for(ChunkShape& c:r.shapes.chunks) {
        if(in.count(c.chunk)==0)continue;
        House::Soft& soft=held->chunks[c.chunk];
        soft.shape=c.shape;soft.boxes=c.boxes;soft.bounds=c.bounds;
        if(fits) {
            Thinned::Chunk& t=h.thin->chunks[c.chunk];
            soft.cells=std::move(t.cells);soft.blocks=std::move(t.held);
            c.shape=t.shape;c.boxes=t.boxes;t.shape={};
            continue;
        }
        Added& n=r.added[c.chunk];
        soft.cells=std::move(n.cells);
        soft.blocks=std::move(n.fresh);soft.blocks.insert(soft.blocks.end(),n.soft.begin(),n.soft.end());
        c.shape=n.bare;c.boxes=n.boxes;n.bare={};
    }
    return true;
}

// The first bodies, a few a frame beside the stock's; when a physics step has had them all the stock's go, and what follows in that
// very call is the picture. True: ours alone stand.
bool Yard::Stand(House& h,bool* one) {
    Result& r=*h.ready;
    if(!h.collider) {
        Held held;
        if(!Clear(h,true,&held))return false;
        ShapeSet set=std::move(r.shapes);
        r.shapes={};
        set.version=++h.sets;
        for(auto& [chunk,s]:held.chunks)h.soft[chunk]=std::move(s);
        h.collider=std::make_unique<Collider>(port_);
        h.bare=h.veiled;h.veiled=false;
        if(!h.collider->Begin(r.state.standing->Chunks(),h.place.at.pose,h.look,std::move(set),h.bare)){Unstand(h);Fail(h,"Havok refused its bodies");return false;}
    }
    if(!h.collider->Filled()) {
        filled_=true;
        const auto more=[&] { return Ms()-tick_<kTakeBudgetMs; };       // one share for all that come in a frame
        if(*one && !more())return false;
        *one=true;
        if(!h.collider->Fill(more)){Unstand(h);Fail(h,"Havok refused its bodies");return false;}
        if(!h.collider->Alone())return false;    // no physics step has had them yet
    }
    if(!h.collider->Step()){Unstand(h);Fail(h,"the stock's bodies could not be taken off");return false;}
    if(!h.stood && h.collider->Alone()){h.stood=true;++course_.stood;}
    return h.collider->Alone();
}

// What was held back for somebody who stood in it: solid in the frame he is out of it.
void Yard::Firm(House& h) {
    for(auto it=h.soft.begin();it!=h.soft.end();) {
        House::Soft& s=it->second;
        if(!Valid(s.shape)){++it;continue;}     // refused once: it comes with all the rest, made anew
        const Bounds at=Turned(h.place.at.pose,s.bounds.low,s.bounds.high);
        std::vector<Somebody> there;
        Near(at.low,at.high,&there);
        if(std::any_of(there.begin(),there.end(),[&](const Somebody& p) { return Inside(s.blocks,h.place.at.pose,p,kElbow); })){++it;continue;}
        const double from=Ms();
        ShapeSet set;
        set.version=++h.sets;
        set.chunks.push_back(ChunkShape{it->first,s.shape,s.boxes,s.bounds});
        s.shape={};
        if(!h.collider->Commit(std::move(set))){Fail(h,"Havok refused a change of its bodies");return;}
        it=h.soft.erase(it);
        world_.Changed(at.low,at.high);
        worst_.commitMs=(std::max)(worst_.commitMs,Ms()-from);
    }
}

bool Yard::Show(House& h,bool* one) {
    Result& r=*h.ready;
    enum { building,built,failed };
    int is=built;
    // What only lies about is a picture and no more: that the building waits for nothing else, and is not made anew for it.
    const auto bare=[&](const char* why) {
        r.strewn.clear();
        r.unlittered=true;
        char line[128];
        std::snprintf(line,sizeof(line),"VOXEL litter key=%llx seq=%u: %s, what lies about is as it was",static_cast<unsigned long long>(h.key),h.seq,why);
        world_.Say(line);
    };
    const auto any=[&](const auto& is) { return std::any_of(r.strewn.begin(),r.strewn.end(),[&](const Result::Strewn& s) { return screen_.Built(*s.surface)<s.planned && is(s); }); };
    if(any([&](const Result::Strewn& s) { return screen_.Failed(*s.surface)>=s.planned; }))bare("its surface failed");
    const auto look=[&](const std::shared_ptr<Surface>& s,std::uint32_t planned) {
        if(!s || planned==0 || screen_.Built(*s)>=planned)return;
        is=(std::max)(is==built ? static_cast<int>(building) : is,screen_.Failed(*s)>=planned ? static_cast<int>(failed) : static_cast<int>(building));
    };
    look(r.surface,r.planned);
    for(const Result::Body& b:r.bodies)look(b.surface,b.planned);
    if(is==built && h.waited+1>=kMostWaitFrames && any([](const Result::Strewn&) { return true; }))bare("its surface is not built");
    for(const Result::Strewn& s:r.strewn)look(s.surface,s.planned);
    if(is==failed){++worst_.failedSurfaces;Again(h,"its surface failed");return false;}
    if(is==building) {
        worst_.mostWaited=(std::max)(worst_.mostWaited,static_cast<std::uint32_t>(++h.waited));
        if(h.waited==kLongWaitFrames) {
            char line[128];
            std::snprintf(line,sizeof(line),"VOXEL waits key=%llx seq=%u: its surfaces are not built in %d frames",static_cast<unsigned long long>(h.key),h.seq,h.waited);
            world_.Say(line);
        }
        if(h.waited>=kMostWaitFrames)Again(h,"its surfaces are not built");
        return false;
    }
    const bool first=!h.Taken() || !h.collider->Alone();
    if(first && h.here) {                       // when Stand says so its draws are given in that very tick: what they are drawn by is known by then
        std::shared_ptr<const std::vector<StockMesh>> seen;
        const Readback read=Model(h,&seen);
        if(read==Readback::waiting)return false;
        if(read==Readback::refused){Fail(h,"its model was refused",true);return false;}
    }
    if(first && !Stand(h,one))return false;
    if(!first && *one && Ms()-tick_>kTickStopMs)return false;
    Held held;
    if(!first && r.shaped && !Clear(h,false,&held))return false;

    // From here to the end nothing waits: one call, between two physics steps.
    const double from=Ms();
    const std::shared_ptr<const Grid> gone=h.grid;
    *one=true;
    h.anew=0;h.retry=0;
    if(!first && r.shaped) {
        ShapeSet set=std::move(r.shapes);
        r.shapes={};
        set.version=++h.sets;
        std::vector<ChunkId> chunks;
        for(const ChunkShape& c:set.chunks)chunks.push_back(c.chunk);
        // What was there till now goes with the result (Discard): the worker frees it.
        if(!h.collider->Commit(std::move(set),&r.shapes)) {
            for(auto& [chunk,s]:held.chunks)if(Valid(s.shape))port_.Release(s.shape);
            Fail(h,"Havok refused a change of its bodies");
            return false;
        }
        for(const ChunkId c:chunks)if(const auto was=h.soft.find(c);was!=h.soft.end()){if(Valid(was->second.shape))r.shapes.chunks.push_back(ChunkShape{c,was->second.shape,was->second.boxes,was->second.bounds});h.soft.erase(was);}
        for(auto& [chunk,s]:held.chunks)h.soft[chunk]=std::move(s);
    }
    const double met=Ms();
    took_.met+=met-from;
    lyingKnown_=false;
    if(h.dead) {                                // Mend's: nothing of it is drawn, and its blocks are Leave's
        h.grid=r.state.standing;h.mended=true;
        world_.Changed(h.place.world.low,h.place.world.high);
        Unready(h);
        return true;
    }
    bool flips=false;
    const auto flip=[&](const std::shared_ptr<Surface>& s,std::uint32_t planned,std::uint32_t* shown,std::shared_ptr<const SurfaceDraws>* draws) {
        if(!s || planned==0 || *shown==planned)return;
        *draws=screen_.Flip(*s);*shown=planned;flips=true;
    };
    if(h.replaced){
        for(auto& [id,b]:h.lumps)if(Valid(b.shape))port_.Release(b.shape);
        h.lumps.clear();h.replaced=h.fetched=false;
    }
    Shed(h,r.loose);
    if(r.lost)Loosen(Turned(h.place.at.pose,r.gone.low,r.gone.high));
    if(r.whole && !first)Loosen(h.place.world);
    h.grid=r.state.standing;
    if(h.blank){Loosen(h.place.world);h.blank=false;table_=true;}
    if(r.surface) {
        if(h.surface!=r.surface)h.shown=0;       // its versions are of another object: what is drawn stays till this one is flipped
        h.surface=r.surface;h.planned=r.planned;
        flip(h.surface,h.planned,&h.shown,&h.draws);
    }
    if(r.unlittered){h.litter=r.litter;h.unlittered=true;}      // drawn from the start the next time anything is
    if(!r.strewn.empty()) {
        h.litter=r.litter;
        for(const Result::Strewn& s:r.strewn) {
            House::Strewn& t=h.strewn[s.band];
            if(t.surface!=s.surface)t.shown=0;
            t.surface=s.surface;t.planned=s.planned;
            flip(t.surface,t.planned,&t.shown,&t.draws);
        }
        const Grid& g=*h.litter->bands.at(0).grid;      // the higher ones are inside the building's own box
        const float low[3]{static_cast<float>(g.origin.x)/kUnit,static_cast<float>(g.origin.y)/kUnit,static_cast<float>(g.origin.z)/kUnit};
        const float high[3]{low[0]+static_cast<float>(g.size.x*g.cell.x)/kUnit,low[1]+static_cast<float>(g.size.y*g.cell.y)/kUnit,low[2]+static_cast<float>(g.size.z*g.cell.z)/kUnit};
        const Bounds at=Turned(h.place.at.pose,low,high);
        screen_.GrowCull(h.place.at.renderObject,at.low,at.high);
    }
    const double seen=Ms();
    const float top=h.place.at.pose.position[1]+r.topBefore;
    const auto kept=[&](BodyId id) -> const net::FallenBody* {
        for(const net::FallenBody& f:r.state.fallen)if(f.at.body==id)return &f;
        return nullptr;
    };
    for(Result::Body& n:r.bodies) {
        const net::FallenBody* const f=kept(n.id);
        if(!f)continue;
        ShapeHandle shape=n.shape;
        n.shape={};
        const auto had=h.lumps.find(n.id);
        if(had!=h.lumps.end()) {
            Lump& b=had->second;
            // It lost something: what lies on it is asked, and it too, what it lay on may be what went. Let go as it was it is as solid
            // as before, where it was: said to have gone, blocks that lean on each other let each other go in turn for good.
            if(b.body && b.cells==n.cells && b.body->Lying() && !f->lying)b.LaidAt(BoundsOf(b.body->Shape(),b.body->Now()));
            else if(b.body && b.cells!=n.cells){Loosen(BoundsOf(b.body->Shape(),b.body->Now()));b.lay=false;}
            b.grid=n.grid;b.form=r.forms[n.id];b.cells=n.cells;b.bearing.reset();
            if(b.surface!=n.surface)b.shown=0;
            b.surface=n.surface;b.planned=n.planned;
            flip(b.surface,b.planned,&b.shown,&b.draws);
            if(!b.body){if(Valid(b.shape))port_.Release(b.shape);b.shape=shape;}
            else if(n.woken || (b.body->Lying() && !f->lying) || (!f->lying && b.body->Keyframed()==Host())) {
                const Pose at=b.body->Now();
                const Bounds e=BoundsOf(b.body->Shape(),at);
                b.body.reset();
                b.shape=shape;b.start=at;b.top=e.high[1]+0.05f;b.lies=false;b.asked=false;
            } else if(!Valid(shape)){b.body.reset();b.lost=true;}
            else if(!b.body->Reshape(b.form,shape)){b.body.reset();b.lost=true;}
            continue;
        }
        Lump b;
        b.id=n.id;b.grid=n.grid;b.form=r.forms[n.id];b.surface=n.surface;b.planned=n.planned;b.shape=shape;b.top=top;b.lies=f->lying;b.cells=n.cells;
        if(r.whole && f->lying){b.loose=true;b.askAt=h.cameAt+kAskReloaded;}       // what it lay on may have gone while it was away
        if(r.whole)b.start=Now(h,*f);
        else if(const auto parent=h.lumps.find(n.from);n.from!=kStanding && parent!=h.lumps.end())b.start=parent->second.Now();
        else b.start=h.place.at.pose;
        h.falls.erase(n.id);
        flip(b.surface,b.planned,&b.shown,&b.draws);
        h.lumps.emplace(n.id,std::move(b));
    }
    for(auto it=h.lumps.begin();it!=h.lumps.end();) {
        const net::FallenBody* const f=kept(it->first);
        if(!f) {
            if(Valid(it->second.shape))r.shapes.chunks.push_back(ChunkShape{0,it->second.shape,1,{}});       // the worker's to free
            Bounds was;
            const bool stood=it->second.body!=nullptr;
            if(stood)was=BoundsOf(it->second.body->Shape(),it->second.body->Now());
            it=h.lumps.erase(it);
            if(stood)Loosen(was);
            continue;
        }
        Lump& b=it->second;
        if(f->lying) {
            const Pose at=Unpack(h.place.at.pose,f->at.pose);
            if(!b.body){b.start=at;b.lies=true;b.told=false;b.left=0;}
            else if(!b.body->Lying()) {
                if(b.stillAt==0)b.stillAt=now_;
                const Bounds was=BoundsOf(b.body->Shape(),b.body->Now());
                const float down=b.body->Now().position[1]-at.position[1];
                b.body->Lie(at);b.told=false;b.left=0;b.heldSaid=false;Harden(b);     // the host's last word of that fall is no way for the next
                const Bounds lies=BoundsOf(b.body->Shape(),b.body->Now()),before=b.layAt;
                if(b.Left(lies))Loosen(before);
                if(down>=kUnder)Loosen(was);    // what lies on it where it had stopped lies on nothing now
                b.LaidAt(lies);
            }
            b.asked=false;
        }
        ++it;
    }
    for(auto& [id,b]:h.lumps)if(!b.body && !b.lost)StandUp(h,b);
    took_.blocks+=Ms()-seen;
    table_=true;
    if(r.grew){const Bounds at=Turned(h.place.at.pose,r.grown.low,r.grown.high);screen_.GrowCull(h.place.at.renderObject,at.low,at.high);}
    if(first || r.lost || r.grew)world_.Changed(h.place.world.low,h.place.world.high);
    if(r.standing==0 && r.state.fallen.empty() && !h.gone){h.gone=h.flagged=true;world_.Gone(h.place.at);if(Host())world_.Nothing(h.key);}
    Flag(h);
    Discard(std::move(h.ready),gone);
    Unready(h);
    flipped_+=flips;
    worst_.commitMs=(std::max)(worst_.commitMs,Ms()-from);
    return true;
}

// ---------------------------------------------------------------------------------------------------- what falls
void Yard::Move(House& h,float seconds) {
    if(!h.Taken() || !h.collider->Alone())return;        // before that it is Show's
    if(!h.soft.empty()){Firm(h);if(h.dead)return;}
    const bool host=Host();
    Bounds fly;bool flies=false;
    for(auto& [id,b]:h.lumps) {
        if(!b.body){if(!b.lost)StandUp(h,b);continue;}      // no physics step has had it yet
        if(b.body->Lying()) {
            Harden(b);
            continue;
        }
        if(!host && b.told) {
            const Pose& at=b.body->Now();
            Pose next=Between(at,b.target,b.left>seconds ? seconds/b.left : 1.0f);
            // Stream-out planning can repeat the last height even with a
            // downward speed. Leave one tick of the descent for that next
            // word. Never lead the host, alter a turn, or delay Lie().
            if(b.descending && seconds>0 && at.position[1]>b.target.position[1])
                next.position[1]=at.position[1]+(b.target.position[1]-at.position[1])*(seconds/(b.left+seconds));
            b.body->Follow(next,seconds);
            b.left=(std::max)(0.f,b.left-seconds);
        }
        std::vector<Landing> landings;
        const double from=Ms();
        const bool there=b.body->Step(seconds,&landings);
        took_.step+=Ms()-from;
        if(!there) {   // out of the world
            const Bounds was=BoundsOf(b.body->Shape(),b.body->Now());
            b.body.reset();b.lost=true;b.asked=false;
            Loosen(was);
            table_=true;
            continue;
        }
        table_=true;
        if(host && b.body->State().frames%kStillFrames==0 && Sunk(h,b.body->Shape(),b.body->Now())) {
            const Pose now=b.body->Now();
            char line[160];
            std::snprintf(line,sizeof(line),"VOXEL sunk key=%llx body=%u at=%.2f,%.2f,%.2f: under the ground, %.1f m below its building's foot",static_cast<unsigned long long>(h.key),static_cast<unsigned>(id),
                          now.position[0],now.position[1],now.position[2],h.place.world.low[1]-BoundsOf(b.body->Shape(),now).high[1]);
            world_.Say(line);
            b.start=now;b.body.reset();b.lost=true;b.asked=false;
            continue;
        }
        if(b.body->State().still<=1)b.stillAt=now_;
        const Bounds at=BoundsOf(b.body->Shape(),b.body->Now());
        if(const Bounds before=b.layAt;b.Left(at))Loosen(before);
        Add(&fly,at.low);Add(&fly,at.high);flies=true;
        if(!host)continue;
        for(const Landing& l:landings) {
            Carve c;
            if(!BreakBy(l,*b.grid,&c))continue;
            c.body=id;c.seed=static_cast<std::uint32_t>(id)*2654435761u+h.seq;
            Hit(h,c);
            float point[3];
            voxel::Place(b.body->Now(),l.point,point);
            for(const auto& [key,p]:places_) {   // and what it came down on, when that is another building
                if(key==h.key)continue;
                bool in=true;
                for(int a=0;a<3;++a)in=in && point[a]>=p.world.low[a]-0.5f && point[a]<=p.world.high[a]+0.5f;
                if(in)Impact(key,point,c);
            }
        }
        b.struck-=seconds;
        const Motion m=b.body->Moving();
        Strike(h,b.body->Shape(),b.body->Now(),std::sqrt(m.linear[0]*m.linear[0]+m.linear[1]*m.linear[1]+m.linear[2]*m.linear[2]),&b.struck);
    }
    if(flies) {                                 // once for all of them: each asks the game's memory about the building's three renders
        const double from=Ms();
        screen_.GrowCull(h.place.at.renderObject,fly.low,fly.high);
        took_.cull+=Ms()-from;
    }
}

void Yard::Strike(const House& h,const Form& form,const Pose& at,float speed,float* struck) {
    if(speed<kStruckSpeed || *struck>0)return;
    const Bounds box=BoundsOf(form,at);
    std::vector<Somebody> there;
    Near(box.low,box.high,&there);
    for(const Somebody& s:there)if(Inside(form,at,s)) {
        const float point[3]={(s.low[0]+s.high[0])/2,(s.low[1]+s.high[1])/2,(s.low[2]+s.high[2])/2};
        world_.Struck(h.key,point,form.kg,speed);
        *struck=kStruckAgain;
    }
}

std::uint32_t Yard::Lying() const noexcept {
    std::uint32_t n=0;
    for(const auto& [key,h]:houses_)for(const net::FallenBody& f:h->state.fallen)n+=f.lying ? 1u : 0u;
    return n;
}

// A block at rest there: what becomes of it the worker says.
net::Event Yard::Rested(const House& h,BodyId id,const Form& form,const Pose& at) {
    net::Event e;
    e.at.body=id;e.at.pose=Pack(h.place.at.pose,at);
    const Bounds box=BoundsOf(form,at);
    float low[3],high[3];
    for(int a=0;a<3;++a){low[a]=box.low[a]-kElbowHeap;high[a]=box.high[a]+kElbowHeap;}
    std::vector<Somebody> there;
    Near(low,high,&there);
    e.carve.building=h.key;e.carve.body=id;e.carve.kind=CarveKind::settle;
    e.carve.rest=there.empty() ? kRestAsked : kRestAskedNear;
    return e;
}

void Yard::Settle(House& h) {
    const auto say=[&](const net::Event& e) {
        h.rests.push_back(e);
        const auto b=h.lumps.find(e.carve.body);
        if(b!=h.lumps.end()){b->second.asked=true;b->second.loose=false;b->second.bearing.reset();}     // what goes from now on counts again
    };
    const auto gone=[&](BodyId id,const Pose& pose) {
        net::Event e;
        e.carve.building=h.key;e.carve.body=id;e.carve.kind=CarveKind::settle;e.carve.rest=static_cast<std::uint8_t>(Rest::gone);
        e.at.body=id;e.at.pose=Pack(h.place.at.pose,pose);
        say(e);
    };
    std::vector<MovingRow> rows;
    std::vector<Lump*> of;
    bool still=false;
    for(auto& [id,b]:h.lumps) {
        if(b.lost && !b.asked){gone(id,b.start);continue;}
        if(!b.body || b.body->Lying() || b.asked)continue;
        rows.push_back({&b.body->Shape(),b.body->Now(),b.body->State()});
        of.push_back(&b);
        still=still || AtRest(b.body->State(),limits_);
        if(!AtRest(b.body->State(),limits_))b.bearing.reset();
    }
    const std::size_t mine=rows.size();
    if(still)for(auto& [key,o]:houses_)if(o.get()!=&h)for(auto& [id,b]:o->lumps)      // none comes to rest on another building's that still moves
        if(b.body && !b.body->Lying() && !b.asked)rows.push_back({&b.body->Shape(),b.body->Now(),b.body->State()});
    if(!lyingKnown_) {
        lying_.clear();
        for(auto& [key,o]:houses_)for(auto& [id,b]:o->lumps)if(b.body && b.body->Lying())lying_.push_back({o.get(),&b});
        lyingKnown_=true;
    }
    std::vector<LyingRow> lying;
    std::vector<std::pair<House*,Lump*>> whose;
    for(const LyingOne& o:lying_) {
        LyingRow l;
        l.cells=o.lump->cells;
        whose.emplace_back(o.house,o.lump);
        lying.push_back(l);
        if(whose.size()>limits_.lying+8)break;
    }
    // How it lies: so many points at a time, while there is time (reviewed_). True: `b.bearing` says.
    const auto bears=[&](Lump& b,float most,bool stopped) {
        if(!Reviewing())return false;
        const double from=Ms(),begun=reviewed_;
        if(!b.bearing)b.bearing=std::make_unique<Bearing>(b.body->Shape(),b.body->Now(),most);
        Bounds way=BoundsOf(b.body->Shape(),b.bearing->At());
        way.low[1]-=most;
        const Below there=Under(way.low,way.high,&b,stopped);
        bool known=false;
        do{known=b.bearing->Ask(there,kSoundBatch);reviewed_=begun+(std::max)(Ms()-from,1e-6);} while(!known && Reviewing());
        return known;
    };
    if(still)for(const std::size_t i:PickResting(rows,limits_)) {
        if(i>=mine)continue;
        Lump& b=*of[i];
        Pose at=b.body->Now();
        if(b.body->State().still<kStillFrames) { // its time is up, wherever it is: never in the air
            if(!bears(b,kLongDrop,true))continue;
            at=b.bearing->At();
            const float down=b.bearing->Fall(),foot=(std::max)(0.0f,BoundsOf(b.body->Shape(),at).low[1]-Foot(h));
            const bool carried=b.bearing->Carried();
            if(!carried)at.position[1]-=down<kLongDrop ? down : foot;          // no ground known under it: to where its building stood on some
            const Motion m=b.body->Moving();
            float centre[3];
            voxel::Place(b.body->Now(),b.body->Shape().centre,centre);     // over where it began it is cut to a standstill (Tame): what the ground pushes out of itself
            char line[224];
            std::snprintf(line,sizeof(line),"VOXEL late key=%llx body=%u at=%.2f,%.2f,%.2f carried=%d down=%.2f speed=%.3f spin=%.3f still=%u rose=%.2f",static_cast<unsigned long long>(h.key),static_cast<unsigned>(b.id),
                          b.bearing->At().position[0],b.bearing->At().position[1],b.bearing->At().position[2],carried,b.bearing->At().position[1]-at.position[1],std::sqrt(m.linear[0]*m.linear[0]+m.linear[1]*m.linear[1]+m.linear[2]*m.linear[2]),
                          std::sqrt(m.angular[0]*m.angular[0]+m.angular[1]*m.angular[1]+m.angular[2]*m.angular[2]),b.body->State().still,centre[1]-b.body->State().centreAtStart);
            world_.Say(line);
        }
        say(Rested(h,b.id,b.body->Shape(),at));
    }
    if(lying.size()>limits_.lying) {
        for(std::size_t i=0;i<lying.size();++i) {
            const Bounds box=BoundsOf(whose[i].second->body->Shape(),whose[i].second->Now());
            std::vector<Somebody> there;
            Near(box.low,box.high,&there);
            lying[i].somebodyNear=!there.empty() || whose[i].second->asked || whose[i].first!=&h;
        }
        if(const std::size_t i=PickLying(lying,limits_);i!=kNoLying)gone(whose[i].second->id,whose[i].second->Now());
    }
    for(auto& [id,b]:h.lumps) {                 // a block that lies on what is no more there falls on
        if(!(b.loose || b.bearing) || !b.body || !b.body->Lying() || b.asked || now_<b.askAt)continue;
        if(!Reviewing())break;           // the rest next time
        if(b.loose)b.bearing.reset();
        b.loose=false;
        if(!bears(b,0,false))break;             // where it was left off, next time
        const bool lies=b.bearing->Carried();
        b.bearing.reset();
        if(lies)continue;
        net::Event e;
        e.carve.building=h.key;e.carve.body=id;e.carve.kind=CarveKind::impact;
        h.rests.push_back(e);
        b.asked=true;
    }
}

void Yard::Table() {
    static const std::shared_ptr<const SurfaceDraws> none,nothing=std::make_shared<const SurfaceDraws>();
    table_=false;
    auto t=std::make_shared<DrawTable>();
    for(const auto& [key,h]:houses_) {
        const std::shared_ptr<const SurfaceDraws>& draws=h->Taken() && h->draws ? h->draws : h->blank ? nothing : none;
        if(!draws)continue;
        DrawBuilding b;
        b.building=key;b.renderObject=h->place.at.renderObject;b.at=h->place.at.pose;
        if(h->place.at.origin)b.parts=h->place.at.origin->Parts();
        DrawBody standing;
        standing.building=key;standing.draws=draws;
        b.bodies.push_back(standing);
        const Pose& p=h->place.at.pose;
        const float conj[4]={-p.rotation[0],-p.rotation[1],-p.rotation[2],p.rotation[3]};
        if(h->Taken() && h->draws)for(const auto& [n,s]:h->strewn)if(s.draws) {
            DrawBody d;
            d.building=key;d.body=static_cast<BodyId>(kLitterBody-n);d.draws=s.draws;
            b.bodies.push_back(d);
        }
        for(const auto& [id,l]:h->lumps) {
            if(!l.draws || l.lost)continue;
            const Pose at=l.Now();
            DrawBody d;
            d.building=key;d.body=id;d.draws=l.draws;
            Times(conj,at.rotation,d.rotation);
            Back(p,at.position,d.offset);
            b.bodies.push_back(d);
        }
        t->push_back(std::move(b));
    }
    table_=!screen_.Publish(std::move(t));
}

void Yard::Tick(float seconds,double now) {
    if(!live_)return;
    now_=now;
    Turn(now);
    ++ticks_;
    world_.Frame();
    lyingKnown_=fresh_=filled_=false;
    sounded_=asked_=decided_=decidedCpu_=0;took_={};
    const double t=tick_=Ms();
    const threadcpu::Stretch had;
    const int working=world_.Working();
    if(!screen_.Ready())Abandon("the draws failed");
    if(const std::uint32_t device=screen_.Device();device!=device_){device_=device;Redraw();}
    took_.ready=Ms()-t;
    if(fault_) {
        for(auto& [key,h]:houses_){if(h->leaving)Leave(*h);Fell(*h);}
        if(table_)Table();
        return;
    }
    ledger_.Tick(now);
    took_.ledger=Ms()-t-took_.ready;
    Tell();
    const double told=Ms();
    took_.tell=told-t-took_.ready-took_.ledger;
    if(told-t>=kSlowCpuMs)took_.hear=(told-t)*had.Share();
    for(auto& [key,h]:houses_) {
        h->sinceHit+=seconds;
        if(h->leaving)Leave(*h);
        if(h->dead){Fell(*h);continue;}
        if(h->veiled && now_-h->veiledAt>=kMostVeiled) {
            std::vector<Somebody> there;
            Near(h->place.world.low,h->place.world.high,&there);
            if(there.empty() && Unveil(*h)) {
                char line[128];
                std::snprintf(line,sizeof(line),"VOXEL veiled key=%llx: ours are not made in %.1f s, the stock's stands there meanwhile",static_cast<unsigned long long>(key),kMostVeiled);
                world_.Say(line);
            }
        }
        Move(*h,seconds);
        if(!Host() || h->dead || !(h->here || Away(*h)))continue;
        if((h->plan || !h->falls.empty()) && Sounded(*h,kTickStopMs))Lower(*h,seconds);
        std::vector<net::BodyPose> poses;
        for(const auto& [id,b]:h->lumps)if(b.body && !b.body->Lying() && !b.asked) {
            net::BodyPose p;
            p.body=id;p.frame=static_cast<std::uint16_t>(b.body->State().frames);p.pose=Pack(h->place.at.pose,b.body->Now());p.motion=b.body->Moving();
            poses.push_back(p);
        }
        for(const auto& [id,d]:h->falls)if(!d.asked) {
            net::BodyPose p;
            p.body=id;p.frame=d.frames;p.pose=Pack(h->place.at.pose,d.at);p.motion.linear[1]=-d.speed;
            poses.push_back(p);
        }
        if(!poses.empty())ledger_.Poses(key,poses,now);
        if(h->crushIn>1)--h->crushIn;
        // All of it has come to rest: where its cells went.
        if(!h->told && !h->out && !h->ready && h->raw.empty() && h->rests.empty() && h->crushIn==0 &&
           std::all_of(h->state.fallen.begin(),h->state.fallen.end(),[](const net::FallenBody& f) { return f.lying; })) {
            h->told=true;
            const Account& a=h->account;
            char line[320];
            std::array<std::uint32_t,kGroundWhys> is{};
            if(h->heights)is=h->heights->is;
            std::snprintf(line,sizeof(line),"VOXEL volume key=%llx was=%u stands=%u blocks=%u/%zu rubble=%u lost=%u shot=%u dust=%u litter=%u ground=%zu/%zu nowhere=%u unread=%u bare=%u below=%u level=%u",static_cast<unsigned long long>(key),a.was,a.stands,a.blocks,h->state.fallen.size(),a.rubble,a.lost,a.shot,a.dust,a.litter,
                          h->heights ? h->heights->Known() : std::size_t{0},h->heights ? h->heights->rows.size() : std::size_t{0},is[1],is[2],is[3],is[4],is[5]);
            world_.Say(line);
        }
    }
    reviewed_=0;
    const double moved=Ms();
    // What is ready, within the budget; at least one. The longest that waits first, so none is passed over for good.
    std::vector<House*> turn;
    for(auto& [key,h]:houses_)if(h->ready && !h->between)turn.push_back(h.get());
    std::stable_sort(turn.begin(),turn.end(),[](const House* a,const House* b) { return a->ready->given<b->ready->given; });
    bool one=false;
    for(House* const h:turn)Show(*h,&one);
    const double shown=Ms();
    // A change of what stands can take most of a tick by itself: what the next one is made of is asked in the tick after. Nobody
    // waits for good: with nothing asked, what is ready runs out.
    if(!one || Ms()-t<=kTickStopMs) {
        for(auto& [key,h]:houses_)if(h->blank)Dispatch(*h);            // what is not there at all comes before what is
        for(auto& [key,h]:houses_)Dispatch(*h);
    }
    const double given=Ms();
    if(table_)Table();
    const double all=Ms()-t;
    const double cpu=all*had.Share();
    worst_.tickMs=(std::max)(worst_.tickMs,all);worst_.decideMs=(std::max)(worst_.decideMs,decidedCpu_);
    double& wall=filled_ ? worst_.takeMs : worst_.plainMs;
    double& ours=filled_ ? worst_.takeCpuMs : worst_.plainCpuMs;
    wall=(std::max)(wall,all);ours=(std::max)(ours,cpu);
    if((all>=kSlowMs || cpu>(filled_ ? kTakeBudgetMs : kSlowCpuMs)) && slowSaid_<kSlowRows) {    // which part of it: a frame that long is felt
        ++slowSaid_;
        char line[512];
        std::snprintf(line,sizeof(line),"VOXEL slow tick=%.2f cpu=%.2f taking=%d hear=%.2f move=%.2f show=%.2f give=%.2f table=%.2f ground=%.2f asked=%.2f decide=%.2f commit=%.2f fresh=%d ready=%zu houses=%zu near=%.2f step=%.2f cull=%.2f met=%.2f blocks=%.2f hear_cpu=%.2f draws=%.2f ledger=%.2f tell=%.2f working=%d,%d",all,cpu,filled_,told-t,moved-told,shown-moved,given-shown,
                      Ms()-given,sounded_,asked_,decided_,worst_.commitMs,fresh_,turn.size(),houses_.size(),took_.near_,took_.step,took_.cull,took_.met,took_.blocks,took_.hear,took_.ready,took_.ledger,took_.tell,working,world_.Working());    // before, after: one of them may have held the engine's heap
        world_.Say(line);
    }
}

Totals Yard::Count() noexcept {
    Totals t=worst_;
    worst_={};
    for(const auto& [key,h]:houses_) {
        t.kept+=h->seq!=0 && !h->Taken() && !h->dead ? 1u : 0u;
        t.cpuBytes+=h->bytes;
        if(!h->Taken())continue;
        ++t.taken;
        t.alone+=h->collider->Alone() ? 1u : 0u;
        const auto add=[&](const std::shared_ptr<Surface>& s) noexcept {
            if(!s)return;
            const SurfaceStats g=s->Stats();
            t.gpuBytes+=g.bytes;t.gpuMs=(std::max)(t.gpuMs,g.gpuMs);
        };
        add(h->surface);
        for(const auto& [id,b]:h->lumps){add(b.surface);if(b.body)++(b.body->Lying() ? t.lying : t.moving);}
    }
    return t;
}

bool Yard::Ray(BuildingKey key,const float from[3],const float to[3],float* distance) const noexcept {
    const auto it=houses_.find(key);
    if(it==houses_.end() || !it->second->grid)return false;
    float at=1;
    try {
        if(!MetOf(&it->second->met,it->second->grid).Ray(from,to,&at))return false;
    } catch(...) { return false; }
    float d=0;
    for(int a=0;a<3;++a)d+=(to[a]-from[a])*(to[a]-from[a]);
    *distance=at*std::sqrt(d);
    return true;
}

namespace {
bool TornIn(const Grid& g,Met& met,const float from[3],const float to[3]) {
    float way=0,at=1;
    for(int a=0;a<3;++a)way+=(to[a]-from[a])*(to[a]-from[a]);
    way=std::sqrt(way);
    const auto beside=[&](float t) noexcept {
        const auto cell=[&](int a,std::int32_t o,std::int32_t s) noexcept { return static_cast<std::int32_t>(std::floor(((from[a]+(to[a]-from[a])*t)*kUnit-static_cast<float>(o))/static_cast<float>(s))); };
        const Int3 c{cell(0,g.origin.x,g.cell.x),cell(1,g.origin.y,g.cell.y),cell(2,g.origin.z,g.cell.z)};
        for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x) {
            const Cell v=g.At(c.x+x,c.y+y,c.z+z);
            if(IsSolid(v) ? MaterialOf(v)==Material::rubble : VoidOf(v)==Void::carved)return true;
        }
        return false;
    };
    if(met.Ray(from,to,&at))return beside(at);
    constexpr float kStep=0.25f;                // m: half the finest cell
    for(float d=0;d<way;d+=kStep)if(beside(d/way))return true;
    return beside(1);
}
}  // namespace

bool Yard::Torn(BuildingKey key,const float from[3],const float to[3]) const noexcept {
    const auto it=houses_.find(key);
    if(it==houses_.end() || !it->second->grid)return false;
    // Beside a piece of what lies about, too: rubble, though no block of ours.
    if(it->second->litter)for(const auto& [n,b]:it->second->litter->bands) {
        if(it->second->strewn.count(n)==0)continue;
        const Grid& g=*b.grid;
        const auto cell=[](float v,std::int32_t o,std::int32_t s) noexcept { return static_cast<std::int32_t>(std::floor((v*kUnit-static_cast<float>(o))/static_cast<float>(s))); };
        const Int3 c{cell(to[0],g.origin.x,g.cell.x),cell(to[1],g.origin.y,g.cell.y),cell(to[2],g.origin.z,g.cell.z)};
        for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)if(IsSolid(g.At(c.x+x,c.y+y,c.z+z)))return true;
    }
    try { return TornIn(*it->second->grid,MetOf(&it->second->met,it->second->grid),from,to); } catch(...) { return false; }
}

bool Yard::Torn(BodyHandle fallen,const float from[3],const float to[3]) const noexcept {
    for(const auto& [key,h]:houses_)for(auto& [id,b]:h->lumps) {
        if(!b.body || b.body->Body().id!=fallen.id || !b.grid)continue;
        float a[3],c[3];
        Back(b.body->Now(),from,a);Back(b.body->Now(),to,c);
        try { return TornIn(*b.grid,MetOf(&b.met,b.grid),a,c); } catch(...) { return false; }
    }
    return false;
}

}  // namespace crew::voxel
