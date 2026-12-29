// Voxel buildings: the rules of what fell (voxel_motion.h): how it may move, what a landing breaks, what it becomes, where the
// ground is. Nothing of the game, no clock, no random number (tests/voxel_motion_test.cpp).
#include "voxel_motion.h"
#include "voxel_core_detail.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>

namespace crew::voxel {
namespace {

using Point=std::array<float,3>;

float Dot(const float a[3],const float b[3]) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
void Cross(const float a[3],const float b[3],float out[3]) noexcept {
    out[0]=a[1]*b[2]-a[2]*b[1];out[1]=a[2]*b[0]-a[0]*b[2];out[2]=a[0]*b[1]-a[1]*b[0];
}
void Back(const float q[4],const float v[3],float out[3]) noexcept {   // Turn by its inverse
    const float inverse[4]{-q[0],-q[1],-q[2],q[3]};
    Turn(inverse,v,out);
}
void Product(const float a[4],const float b[4],float out[4]) noexcept {   // b first, then a
    out[0]=a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1];
    out[1]=a[3]*b[1]+a[1]*b[3]+a[2]*b[0]-a[0]*b[2];
    out[2]=a[3]*b[2]+a[2]*b[3]+a[0]*b[1]-a[1]*b[0];
    out[3]=a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2];
}
void Scale(float v[3],float by) noexcept { for(int a=0;a<3;++a)v[a]*=by; }
bool Limit(float v[3],float most) noexcept {
    const float square=Dot(v,v);
    if(!(square>most*most))return false;
    Scale(v,most/std::sqrt(square));
    return true;
}
// Of the points on a line along `axis`, the two outermost. A corner of the hull is outermost on every line through it, so
// doing this along all three axes keeps every one of them.
void KeepEnds(std::vector<Int3>& points,int axis) {
    const auto key=[axis](const Int3& p) noexcept {
        return axis==0 ? std::make_tuple(p.y,p.z,p.x) : axis==1 ? std::make_tuple(p.x,p.z,p.y) : std::make_tuple(p.x,p.y,p.z);
    };
    std::sort(points.begin(),points.end(),[&](const Int3& a,const Int3& b) noexcept { return key(a)<key(b); });
    const auto line=[&](std::size_t a,std::size_t b) noexcept {
        const auto x=key(points[a]),y=key(points[b]);
        return std::get<0>(x)==std::get<0>(y) && std::get<1>(x)==std::get<1>(y);
    };
    std::size_t n=0;
    std::vector<Int3> kept;
    kept.reserve(points.size());
    for(std::size_t i=0;i<points.size();i=n) {
        for(n=i+1;n<points.size() && line(i,n);)++n;
        kept.push_back(points[i]);
        if(n-i>1 && !(points[n-1]==points[i]))kept.push_back(points[n-1]);
    }
    points.swap(kept);
}
// A pose's turn as integers over their norm, as voxel_structure.cpp Lay has it, and a height floored the same way: the row
// asked for here is the row the cell is put in there.
struct Lattice {
    std::int64_t norm=0,row[3][3]{};
    explicit Lattice(const PackedPose& pose) noexcept {
        const std::int64_t x=pose.rotation[0],y=pose.rotation[1],z=pose.rotation[2],w=pose.rotation[3];
        norm=x*x+y*y+z*z+w*w;
        const std::int64_t m[3][3]{{w*w+x*x-y*y-z*z,2*(x*y-w*z),2*(x*z+w*y)},{2*(x*y+w*z),w*w-x*x+y*y-z*z,2*(y*z-w*x)},
                                   {2*(x*z-w*y),2*(y*z+w*x),w*w-x*x-y*y+z*z}};
        for(int a=0;a<3;++a)for(int b=0;b<3;++b)row[a][b]=m[a][b];
    }
    std::int64_t Doubled(int a,const std::int64_t p[3],std::int32_t shift) const noexcept {   // x 2 x norm
        return row[a][0]*p[0]+row[a][1]*p[1]+row[a][2]*p[2]+2*static_cast<std::int64_t>(shift)*norm;
    }
};
template<class F> void EachSolid(const Grid& grid,F&& f) {
    std::size_t i=0;
    for(std::int32_t y=0;y<grid.size.y;++y)for(std::int32_t z=0;z<grid.size.z;++z)for(std::int32_t x=0;x<grid.size.x;++x,++i)
        if(IsSolid(grid.cells[i]))f(i,x,y,z);
}

// A box turned into the world, and whether two of them are clear of each other: a separating axis. Touching is clear.
struct Turned { float middle[3],axis[3][3],half[3]; };
void TurnBox(const Pose& pose,const float low[3],const float high[3],Turned* out) noexcept {
    float middle[3];
    for(int k=0;k<3;++k) {
        middle[k]=(low[k]+high[k])/2;
        out->half[k]=(high[k]-low[k])/2;
        const float unit[3]{k==0 ? 1.0f : 0.0f,k==1 ? 1.0f : 0.0f,k==2 ? 1.0f : 0.0f};
        Turn(pose.rotation,unit,out->axis[k]);
    }
    Place(pose,middle,out->middle);
}
bool Clear(const Turned& x,const Turned& y) noexcept {
    const float between[3]{y.middle[0]-x.middle[0],y.middle[1]-x.middle[1],y.middle[2]-x.middle[2]};
    const auto clear=[&](const float axis[3]) noexcept {
        const float square=Dot(axis,axis);
        if(square<1e-6f)return false;           // two edges the same way: the faces' axes say it
        float reach=0;
        for(int k=0;k<3;++k)reach+=x.half[k]*std::abs(Dot(axis,x.axis[k]))+y.half[k]*std::abs(Dot(axis,y.axis[k]));
        return std::abs(Dot(axis,between))>=reach-1e-3f*std::sqrt(square);
    };
    for(int k=0;k<3;++k)if(clear(x.axis[k]) || clear(y.axis[k]))return true;
    for(int i=0;i<3;++i)for(int k=0;k<3;++k) {
        float axis[3];
        Cross(x.axis[i],y.axis[k],axis);
        if(clear(axis))return true;
    }
    return false;
}
// The same of what lies askew: every face of the two and every pair of edges.
bool Clear(const Prism& x,const Pose& pose,const Turned& y) noexcept {
    float corners[2*kCorners][3],middle[3]{};
    for(int c=0;c<x.count;++c) {
        Place(pose,x.corners[c],corners[c]);
        for(int a=0;a<3;++a)middle[a]+=corners[c][a]/static_cast<float>(x.count);
    }
    const auto clear=[&](const float axis[3]) noexcept {
        const float square=Dot(axis,axis);
        if(square<1e-6f)return false;
        const float at=Dot(axis,y.middle);
        float half=0,low=std::numeric_limits<float>::max(),high=-low;
        for(int k=0;k<3;++k)half+=y.half[k]*std::abs(Dot(axis,y.axis[k]));
        for(int c=0;c<x.count;++c){const float d=Dot(axis,corners[c])-at;low=std::min(low,d);high=std::max(high,d);}
        const float touching=1e-3f*std::sqrt(square);
        return low>=half-touching || high<=-half+touching;
    };
    for(int k=0;k<3;++k)if(clear(y.axis[k]))return true;
    for(int k=0;k<x.sides;++k) {
        float axis[3];
        Turn(pose.rotation,x.planes[k],axis);
        if(clear(axis))return true;
    }
    const int n=x.count/2;
    for(int c=0;c<=n;++c) {                     // the edges round the surface, then the one along its depth
        float edge[3];
        for(int a=0;a<3;++a)edge[a]=c<n ? corners[(c+1)%n][a]-corners[c][a] : corners[n][a]-corners[0][a];
        const float length=std::sqrt(Dot(edge,edge));
        if(!(length>0))continue;
        for(float& v:edge)v/=length;
        for(int k=0;k<3;++k) {
            float axis[3];
            Cross(edge,y.axis[k],axis);
            if(clear(axis))return true;
        }
    }
    return false;
}
}  // namespace

// ---- The form ----
void Turn(const float q[4],const float v[3],float out[3]) noexcept {
    float t[3],u[3];
    Cross(q,v,t);
    for(int a=0;a<3;++a)t[a]*=2;
    Cross(q,t,u);
    for(int a=0;a<3;++a)out[a]=v[a]+q[3]*t[a]+u[a];
}
void Place(const Pose& pose,const float point[3],float out[3]) noexcept {
    float turned[3];
    Turn(pose.rotation,point,turned);
    for(int a=0;a<3;++a)out[a]=pose.position[a]+turned[a];
}
PackedPose Pack(const Pose& building,const Pose& body) noexcept {
    PackedPose out;
    float apart[3],at[3],q[4];
    for(int a=0;a<3;++a)apart[a]=body.position[a]-building.position[a];
    Back(building.rotation,apart,at);
    out.position={static_cast<std::int32_t>(std::lround(at[0]*kUnit)),static_cast<std::int32_t>(std::lround(at[1]*kUnit)),
                  static_cast<std::int32_t>(std::lround(at[2]*kUnit))};
    const float inverse[4]{-building.rotation[0],-building.rotation[1],-building.rotation[2],building.rotation[3]};
    Product(inverse,body.rotation,q);
    const float length=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
    for(int a=0;a<4;++a)out.rotation[a]=static_cast<std::int16_t>(std::lround(length>0 ? q[a]/length*32767.0f : a==3 ? 32767.0f : 0.0f));
    return out;
}
Pose Unpack(const Pose& building,const PackedPose& at) noexcept {
    Pose out;
    const float p[3]{static_cast<float>(at.position.x)/kUnit,static_cast<float>(at.position.y)/kUnit,static_cast<float>(at.position.z)/kUnit};
    Place(building,p,out.position);
    float q[4]{static_cast<float>(at.rotation[0]),static_cast<float>(at.rotation[1]),static_cast<float>(at.rotation[2]),static_cast<float>(at.rotation[3])};
    const float length=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
    if(!(length>0))q[3]=1;
    else for(float& v:q)v/=length;
    Product(building.rotation,q,out.rotation);
    return out;
}

Form FormOf(const Grid& grid) {
    Form out;
    out.blocks=Blocks(grid);
    out.mass=MassOf(grid);
    if(!(out.mass.kg>0))return {};
    out.kg=static_cast<float>(out.mass.kg);
    for(int a=0;a<3;++a)out.centre[a]=static_cast<float>(out.mass.centre[a]);
    for(int a=0;a<6;++a)out.inertia[a]=static_cast<float>(out.mass.inertia[a]/out.mass.kg);
    const std::int32_t cell[3]{grid.cell.x,grid.cell.y,grid.cell.z},origin[3]{grid.origin.x,grid.origin.y,grid.origin.z};
    for(int a=0;a<3;++a)out.cell[a]=static_cast<float>(cell[a])/kUnit;
    EachSolid(grid,[&](std::size_t,std::int32_t x,std::int32_t y,std::int32_t z) {
        if(IsSolid(grid.At(x-1,y,z)) && IsSolid(grid.At(x+1,y,z)) && IsSolid(grid.At(x,y-1,z)) && IsSolid(grid.At(x,y+1,z)) &&
           IsSolid(grid.At(x,y,z-1)) && IsSolid(grid.At(x,y,z+1)))return;
        out.cells.push_back({static_cast<float>(2*origin[0]+(2*x+1)*cell[0])/(2*kUnit),static_cast<float>(2*origin[1]+(2*y+1)*cell[1])/(2*kUnit),
                             static_cast<float>(2*origin[2]+(2*z+1)*cell[2])/(2*kUnit)});
    });
    std::vector<Int3> points;
    points.reserve(out.blocks.size()*8);
    for(const Block& b:out.blocks) {
        const Prism prism=PrismOf(b);
        for(int c=0;c<prism.count;++c) {
            std::int32_t p[3];
            for(int a=0;a<3;++a)p[a]=static_cast<std::int32_t>(std::lround(prism.corners[c][a]*kUnit));
            points.push_back({p[0],p[1],p[2]});
        }
    }
    for(int axis=0;axis<3;++axis)KeepEnds(points,axis);
    out.corners.reserve(points.size());
    for(const Int3& p:points)out.corners.push_back({static_cast<float>(p.x)/kUnit,static_cast<float>(p.y)/kUnit,static_cast<float>(p.z)/kUnit});
    return out;
}
void Extent(const Form& form,const Pose& pose,float* low,float* high) noexcept {
    const float up[3]{0,1,0};
    float axis[3];
    Back(pose.rotation,up,axis);                // the world's up in the body's frame
    float lowest=std::numeric_limits<float>::max(),highest=-lowest;
    for(const Point& p:form.corners) {
        const float h=Dot(axis,p.data());
        lowest=std::min(lowest,h);highest=std::max(highest,h);
    }
    if(form.corners.empty())lowest=highest=0;
    *low=pose.position[1]+lowest;
    *high=pose.position[1]+highest;
}

// ---- How it may move ----
bool Tame(const Flight& flight,const Form& form,const Pose& pose,Motion* m) noexcept {
    bool cut=false;
    for(float* v:{m->linear,m->angular})for(int a=0;a<3;++a)if(!std::isfinite(v[a])) {
        for(int b=0;b<3;++b)v[b]=0;
        cut=true;
    }
    cut=Limit(m->linear,kMostFall) || cut;
    cut=Limit(m->angular,kMostSpin) || cut;
    float centre[3];
    Place(pose,form.centre,centre);

    // Every corner: its rise now may carry it as far as the top the building had. What goes down is left alone, the rest is
    // scaled as one, so that the body does not turn another way than it did.
    const float down=std::min(m->linear[1],0.0f),up=m->linear[1]-down;
    float share=1;
    for(const Point& p:form.corners) {
        float at[3];
        Place(pose,p.data(),at);
        const float turning=m->angular[2]*(at[0]-centre[0])-m->angular[0]*(at[2]-centre[2]),rise=up+turning;
        if(rise<=0)continue;
        const float room=flight.topAtStart-at[1],most=(room>0 ? std::sqrt(2*kGravity*room) : 0.0f)-down;
        if(rise*share>most)share=most/rise;
    }
    if(share<1) {
        m->linear[1]=down+up*share;
        Scale(m->angular,share);
        cut=true;
    }

    float spin[3],moment[3];
    Back(pose.rotation,m->angular,spin);
    const float* const i=form.inertia;
    moment[0]=i[0]*spin[0]+i[3]*spin[1]+i[4]*spin[2];
    moment[1]=i[3]*spin[0]+i[1]*spin[1]+i[5]*spin[2];
    moment[2]=i[4]*spin[0]+i[5]*spin[1]+i[2]*spin[2];
    const float has=(Dot(m->linear,m->linear)+Dot(spin,moment))/2,may=kGravity*std::max(flight.centreAtStart-centre[1],0.0f);
    if(has>may) {
        const float by=std::sqrt(may/has);
        Scale(m->linear,by);Scale(m->angular,by);
        cut=true;
    }
    return cut;
}

// ---- A landing ----
bool LandingOf(const Form& form,const Pose& pose,const Motion& before,const Motion& now,float seconds,Landing* out) noexcept {
    float lost[3]{before.linear[0]-now.linear[0],before.linear[1]-kGravity*seconds-now.linear[1],before.linear[2]-now.linear[2]};
    const float speed=std::sqrt(Dot(lost,lost));
    if(!(speed>=kLandingSpeed) || !std::isfinite(speed) || form.cells.empty())return false;
    Scale(lost,1/speed);
    float way[3];
    Back(pose.rotation,lost,way);
    float furthest=-std::numeric_limits<float>::max();
    for(const Point& p:form.cells)furthest=std::max(furthest,Dot(way,p.data()));
    const float same=std::min({form.cell[0],form.cell[1],form.cell[2]})/2;
    float middle[3]{};
    std::uint32_t count=0;
    for(const Point& p:form.cells)if(Dot(way,p.data())>=furthest-same) {
        for(int a=0;a<3;++a)middle[a]+=p[a];
        ++count;
    }
    Scale(middle,1/static_cast<float>(count));
    float least=std::numeric_limits<float>::max();
    for(const Point& p:form.cells)if(Dot(way,p.data())>=furthest-same) {
        const float apart[3]{p[0]-middle[0],p[1]-middle[1],p[2]-middle[2]},d=Dot(apart,apart);
        if(d<least){least=d;for(int a=0;a<3;++a)out->point[a]=p[a];}
    }
    out->speed=speed;
    out->kg=form.kg;
    return true;
}
bool BreakBy(const Landing& landing,const Grid& grid,Carve* out) noexcept {
    constexpr float kLeastSpeed=4.0f;           // m/s: from 0.5 m up a piece of masonry stays whole
    constexpr float kCrush=250000.0f;           // J a cubic metre of the building takes to come apart
    constexpr float kLeast=0.25f,kMost=3.0f;    // m
    if(!(landing.speed>=kLeastSpeed) || !(landing.kg>0) || !std::isfinite(landing.kg*landing.speed) || !detail::Usable(grid))return false;
    const float energy=landing.kg*landing.speed*landing.speed/2;
    const float reach=std::min(std::cbrt(energy/kCrush*3/(4*3.14159265f)),kMost);
    if(reach<kLeast)return false;
    out->kind=CarveKind::impact;
    out->centre={static_cast<std::int32_t>(std::lround(landing.point[0]*kUnit)),static_cast<std::int32_t>(std::lround(landing.point[1]*kUnit)),
                 static_cast<std::int32_t>(std::lround(landing.point[2]*kUnit))};
    for(std::uint16_t& r:out->reach)r=0;
    out->reach[0]=static_cast<std::uint16_t>(std::lround(reach*16));
    // Twice a cell's health at the least speed: gone to 0.7 of the reach, worn to its edge.
    out->damage=static_cast<std::uint16_t>(std::lround(std::min(landing.speed/kLeastSpeed*2*kWhole,8.0f*kWhole)));
    return true;
}

// ---- What becomes of it ----
Rest RestOf(std::uint32_t cells,std::uint32_t fits,std::uint32_t stays,bool somebodyNear,std::uint32_t lying,const Limits& limits) noexcept {
    const bool full=lying>=limits.lying;
    const std::uint64_t gone=cells>stays ? cells-stays : 0;
    if(!somebodyNear && fits*std::uint64_t{full ? 4u : 2u}>cells && (gone<limits.leastLying || gone*(full ? 2 : kMostGone)<=cells))return Rest::heap;
    return cells<limits.leastLying ? Rest::gone : Rest::lie;
}
std::size_t PickLying(const std::vector<LyingRow>& rows,const Limits& limits) noexcept {
    std::size_t out=kNoLying;
    if(rows.size()<=limits.lying)return out;
    for(std::size_t i=0;i<rows.size();++i)if(!rows[i].somebodyNear && (out==kNoLying || rows[i].cells<rows[out].cells))out=i;
    return out;
}
bool AtRest(const Flight& flight,const Limits& limits) noexcept {
    return flight.still>=kStillFrames || flight.frames>=limits.mostFrames;
}
bool Apart(const Form& a,const Pose& poseA,const Form& b,const Pose& poseB) noexcept {
    const auto bounds=[](const Form& form,const Pose& pose,Turned* out) noexcept {
        if(form.corners.empty())return false;
        float low[3],high[3];
        for(int k=0;k<3;++k)low[k]=high[k]=form.corners.front()[k];
        for(const Point& p:form.corners)for(int k=0;k<3;++k){low[k]=std::min(low[k],p[k]);high[k]=std::max(high[k],p[k]);}
        TurnBox(pose,low,high,out);
        return true;
    };
    Turned x,y;
    return !bounds(a,poseA,&x) || !bounds(b,poseB,&y) || Clear(x,y);
}
bool Inside(const Form& form,const Pose& pose,const Somebody& somebody) noexcept { return Inside(form.blocks,pose,somebody,kElbow); }
bool Inside(const std::vector<Block>& blocks,const Pose& pose,const Somebody& somebody,float elbow) noexcept {
    float low[3],high[3];
    for(int a=0;a<3;++a){low[a]=somebody.low[a]-elbow;high[a]=somebody.high[a]+elbow;}
    Turned they;
    TurnBox({},low,high,&they);
    // Their bounds in the body's frame first: most blocks are nowhere near.
    float around[3],middle[3];
    const float apart[3]{they.middle[0]-pose.position[0],they.middle[1]-pose.position[1],they.middle[2]-pose.position[2]};
    Back(pose.rotation,apart,middle);
    for(int k=0;k<3;++k) {
        const float unit[3]{k==0 ? 1.0f : 0.0f,k==1 ? 1.0f : 0.0f,k==2 ? 1.0f : 0.0f};
        float axis[3];
        Turn(pose.rotation,unit,axis);
        around[k]=std::abs(axis[0])*they.half[0]+std::abs(axis[1])*they.half[1]+std::abs(axis[2])*they.half[2];
    }
    for(const Block& b:blocks) {
        bool off=false;
        for(int k=0;k<3;++k)off=off || b.low[k]>=middle[k]+around[k] || b.high[k]<=middle[k]-around[k];
        if(off)continue;
        Turned block;
        TurnBox(pose,b.low,b.high,&block);
        if(!Clear(block,they) && !(b.forms && Clear(PrismOf(b),pose,they)))return true;
    }
    return false;
}
std::vector<std::size_t> PickResting(const std::vector<MovingRow>& moving,const Limits& limits) {
    std::vector<std::uint8_t> rests(moving.size());
    for(std::size_t i=0;i<moving.size();++i)rests[i]=AtRest(moving[i].flight,limits);
    for(bool changed=true;changed;) {
        changed=false;
        for(std::size_t i=0;i<moving.size();++i)if(rests[i]!=0)
            for(std::size_t k=0;k<moving.size();++k)if(k!=i && rests[k]==0 && !Apart(*moving[i].form,moving[i].pose,*moving[k].form,moving[k].pose)) {
                rests[i]=0;changed=true;break;
            }
    }
    std::vector<std::size_t> out;
    for(std::size_t i=0;i<rests.size();++i)if(rests[i]!=0)out.push_back(i);
    return out;
}
std::vector<Leave> Admit(const std::vector<std::uint32_t>& cells,std::uint32_t moving,std::uint32_t movingOfThis,const Limits& limits) {
    std::vector<Leave> out(cells.size(),Leave::chips);
    std::vector<std::size_t> order;
    for(std::size_t i=0;i<cells.size() && i<kMostIslands;++i)if(cells[i]>=limits.leastCells)order.push_back(i);
    std::stable_sort(order.begin(),order.end(),[&](std::size_t a,std::size_t b) noexcept { return cells[a]>cells[b]; });
    for(const std::size_t i:order) {
        const bool room=moving<limits.moving && movingOfThis<limits.movingOfOne;
        out[i]=room ? Leave::fall : Leave::drop;
        if(room){++moving;++movingOfThis;}
    }
    return out;
}

// ---- The ground ----
Buried BuriedOf(const Grid& body,const HeightAt& height) {
    Buried out;
    if(!detail::Usable(body) || !body.Formed())return out;
    std::vector<std::int32_t> ground(static_cast<std::size_t>(body.size.x)*static_cast<std::size_t>(body.size.z),kNoHeight);
    std::vector<std::uint8_t> asked(ground.size(),0);
    std::map<std::int32_t,std::vector<std::uint32_t>> cuts;
    Grid one;                                    // the body with nothing in it but the cell that is asked about
    Pieces parts;
    EachSolid(body,[&](std::size_t i,std::int32_t x,std::int32_t y,std::int32_t z) {
        const std::size_t column=static_cast<std::size_t>(x)+static_cast<std::size_t>(z)*static_cast<std::size_t>(body.size.x);
        if(asked[column]==0) {
            asked[column]=1;
            ground[column]=height(body.origin.x+x*body.cell.x+body.cell.x/2,body.origin.z+z*body.cell.z+body.cell.z/2);
        }
        if(ground[column]==kNoHeight)return;
        const std::int64_t foot=static_cast<std::int64_t>(body.origin.y)+static_cast<std::int64_t>(y)*body.cell.y,in=ground[column]-foot;
        if(in<=kInGround)return;
        bool stays=2*in>body.cell.y;
        const auto level=static_cast<std::int32_t>(foot+(in+kCutStep-1)/kCutStep*kCutStep);
        if(!stays && detail::FormOf(body,{x,y,z},body.cells[i])>=0) {
            if(one.cells.empty()){one=body;for(Cell& c:one.cells)c=Emptied(c);}
            one.cells[i]=body.cells[i];
            Solids(one,ChunkOf(body.Chunks(),{x/kChunk,y/kChunk,z/kChunk}),parts);
            one.cells[i]=Emptied(one.cells[i]);
            stays=!parts.slabs.empty() || std::any_of(parts.bricks.begin(),parts.bricks.end(),[&](const Brick& b) { return b.high.y<=level; });
        }
        if(stays)out.stay.push_back(static_cast<std::uint32_t>(i));
        else cuts[level].push_back(static_cast<std::uint32_t>(i));
    });
    for(auto& [level,cells]:cuts)out.cuts.push_back({level,std::move(cells)});
    return out;
}

Buried BuriedOf(const Grid& piece,const Grid& body,const Buried& of) {
    Buried out;
    if(!of.Any() || !detail::Usable(piece) || !detail::Usable(body) || !(piece.cell==body.cell))return out;
    const Int3 by{(body.origin.x-piece.origin.x)/piece.cell.x,(body.origin.y-piece.origin.y)/piece.cell.y,(body.origin.z-piece.origin.z)/piece.cell.z};
    const auto its=[&](const std::vector<std::uint32_t>& cells) {
        std::vector<std::uint32_t> mine;
        for(const std::uint32_t i:cells) {
            const auto n=static_cast<std::int32_t>(i);
            const Int3 c{n%body.size.x+by.x,n/(body.size.x*body.size.z)+by.y,n/body.size.x%body.size.z+by.z};
            if(c.x<0 || c.y<0 || c.z<0 || c.x>=piece.size.x || c.y>=piece.size.y || c.z>=piece.size.z)continue;
            const std::size_t at=piece.Index(c.x,c.y,c.z);
            if(IsSolid(piece.cells[at]))mine.push_back(static_cast<std::uint32_t>(at));
        }
        return mine;
    };
    out.stay=its(of.stay);
    for(const GroundCut& c:of.cuts)if(auto cells=its(c.cells);!cells.empty())out.cuts.push_back({c.level,std::move(cells)});
    return out;
}

Grid Without(const Grid& body,const std::vector<std::uint32_t>& stay) {
    Grid out=body;
    for(const std::uint32_t i:stay)if(i<out.cells.size())out.cells[i]=Emptied(out.cells[i]);
    return out;
}

GroundRest RestRow(const Grid& standing,const Grid& body,const PackedPose& at,const std::vector<std::uint32_t>& lostGround,
                   const HeightAt& height) {
    GroundRest out;
    const Lattice turned(at);
    if(!detail::Usable(standing) || !detail::Usable(body) || turned.norm==0)return out;
    constexpr double kAgainst=32;               // 1/256 m: 12 cm: a block at rest on rough ground touches it here and there
    const double scale=2.0*static_cast<double>(turned.norm);
    const auto part=[&](int a) noexcept { return std::abs(static_cast<double>(turned.row[1][a]))/scale; };
    const double half=part(0)*body.cell.x+part(1)*body.cell.y+part(2)*body.cell.z;     // of a turned cell, straight down
    std::vector<std::uint8_t> against(static_cast<std::size_t>(standing.size.y),0);
    std::int64_t touching=-1;
    double least=std::numeric_limits<double>::max();
    std::uint32_t cells=0;
    EachSolid(body,[&](std::size_t,std::int32_t x,std::int32_t y,std::int32_t z) {
        ++cells;
        const std::int64_t p[3]{2*static_cast<std::int64_t>(body.origin.x)+(2*x+1)*static_cast<std::int64_t>(body.cell.x),
                                2*static_cast<std::int64_t>(body.origin.y)+(2*y+1)*static_cast<std::int64_t>(body.cell.y),
                                2*static_cast<std::int64_t>(body.origin.z)+(2*z+1)*static_cast<std::int64_t>(body.cell.z)};
        const std::int64_t up=turned.Doubled(1,p,at.position.y);
        const std::int64_t row=detail::FloorDiv(up-2*static_cast<std::int64_t>(standing.origin.y)*turned.norm,2*standing.cell.y*turned.norm);
        if(row<0 || row>=standing.size.y)return;
        const auto level=[&](int a,std::int32_t shift) noexcept {
            return static_cast<std::int32_t>(std::lround(static_cast<double>(turned.Doubled(a,p,shift))/scale));
        };
        const std::int32_t ground=height(level(0,at.position.x),level(2,at.position.z));
        if(ground==kNoHeight)return;
        const double gap=static_cast<double>(up)/scale-half-ground;
        if(gap>kAgainst)return;
        against[static_cast<std::size_t>(row)]=1;
        if(gap<least){least=gap;touching=row;}
    });
    if(touching<0) {
        out.fits=Fits(standing,body,at,lostGround,kNoGround);
        return out;
    }
    out.row=static_cast<std::int16_t>(touching);
    out.fits=Fits(standing,body,at,lostGround,out.row);
    if(out.fits!=0)return out;
    for(const std::int64_t row:{touching-1,touching+1}) {
        if(row<0 || row>=standing.size.y || against[static_cast<std::size_t>(row)]==0)continue;
        const std::uint32_t fits=Fits(standing,body,at,lostGround,static_cast<std::int32_t>(row));
        if(fits>out.fits)out={static_cast<std::int16_t>(row),fits};
    }
    return out;
}

bool DropRow(const Grid& standing,const std::vector<std::uint32_t>& cells,const HeightAt& height,std::int16_t* row) {
    *row=kNoGround;
    if(!detail::Usable(standing))return false;
    const std::size_t layer=static_cast<std::size_t>(standing.size.x)*static_cast<std::size_t>(standing.size.z);
    std::vector<std::uint8_t> asked(layer,0);
    std::int64_t low=std::numeric_limits<std::int64_t>::max(),high=std::numeric_limits<std::int64_t>::min();
    for(const std::uint32_t i:cells)if(i<standing.cells.size() && asked[i%layer]==0) {
        asked[i%layer]=1;
        const auto x=static_cast<std::int32_t>(i%layer%static_cast<std::size_t>(standing.size.x)),z=static_cast<std::int32_t>(i%layer/static_cast<std::size_t>(standing.size.x));
        const std::int32_t h=height(standing.origin.x+x*standing.cell.x+standing.cell.x/2,standing.origin.z+z*standing.cell.z+standing.cell.z/2);
        if(h==kNoHeight)return false;
        low=std::min<std::int64_t>(low,h);high=std::max<std::int64_t>(high,h);
    }
    if(low>high || high-low>standing.cell.y)return false;
    *row=GroundRow(standing,static_cast<std::int32_t>((low+high)/2));
    return *row!=kNoGround;
}

}  // namespace crew::voxel
