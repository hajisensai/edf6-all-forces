// The pure part of voxel_probe.cpp (tests/voxel_probe_logic_test.cpp checks it without the game): the test wall as a grid and as
// boxes, how far a Havok body's shape reaches, when somebody pushing at a wall has got as far as they will, and which of the
// probe's items may run at the same time.
#pragma once
#include "../../src/terrain_destruct_logic.h"
#include "../../src/thread_watch.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <vector>

namespace autopilot::voxelprobe {

// ---- Where a building's lowest storey is blown up ----
// A share of its place each, all of it covered: what stands in its middle is as good as its edges at holding it up.
constexpr int kFootAims=16;
struct FootAim { float x=0,z=0; };
constexpr FootAim FootAimAt(int n) noexcept {
    const int k=n*5%kFootAims;                   // not one beside the last
    return {(static_cast<float>(k%4)+0.5f)/4,(static_cast<float>(k/4)+0.5f)/4};
}

// When to ask for the flight that moves the origin, so that blocks are in the air as it does. A house that lost its feet is a second and more on
// its way down; the move comes within two thirds of one. True once.
struct MoveAsk {
    static constexpr int kMoving=3;
    static constexpr unsigned kLongest=60*15;
    bool asked=false;
    bool Due(int moving,unsigned since,bool spent) noexcept {
        if(asked || !(moving>=kMoving || since>=kLongest || (spent && moving>0)))return false;
        return asked=true;
    }
};

// ---- A picture's depth, back in the world ----
// Row vectors, as the game has them: clip = world * view * projection; `inverse` is of the two together. In doubles: a world place out of
// it is the difference of two numbers as large as the eye's own coordinates times that place's distance, and 4 km from the origin (where a
// flight has moved it) floats put a wall 0.1 m beside itself.
struct DepthPicture {
    int wide=0,high=0;
    float port[4]{};                             // the viewport: x, y, w, h
    double inverse[16]{},forward[16]{};
    std::vector<float> depth;
    // Of the game's two matrices. False: they cannot be undone.
    bool Take(const float* view,const float* projection) noexcept {
        double a[4][8]{};
        for(int i=0;i<4;++i) {
            for(int j=0;j<4;++j)for(int k=0;k<4;++k)a[i][j]+=static_cast<double>(view[4*i+k])*projection[4*k+j];
            for(int j=0;j<4;++j)forward[4*i+j]=a[i][j];
            a[i][4+i]=1;
        }
        for(int c=0;c<4;++c) {
            int p=c;
            for(int r=c+1;r<4;++r)if(std::fabs(a[r][c])>std::fabs(a[p][c]))p=r;
            if(!(std::fabs(a[p][c])>1e-15))return false;
            for(int k=0;k<8;++k)std::swap(a[c][k],a[p][k]);
            const double d=a[c][c];
            for(double& v:a[c])v/=d;
            for(int r=0;r<4;++r)if(r!=c){const double f=a[r][c];for(int k=0;k<8;++k)a[r][k]-=f*a[c][k];}
        }
        for(int r=0;r<4;++r)for(int c=0;c<4;++c)inverse[4*r+c]=a[r][4+c];
        return true;
    }
    // Where the ray of this pixel's middle is at that depth. False: nowhere (the sky, at infinity).
    // Between pixels too.
    bool At(double x,double y,double d,float* out) const noexcept {
        const double c[4]={(x+0.5-port[0])/port[2]*2-1,1-(y+0.5-port[1])/port[3]*2,d,1};
        double p[4];
        for(int k=0;k<4;++k)p[k]=c[0]*inverse[k]+c[1]*inverse[4+k]+c[2]*inverse[8+k]+c[3]*inverse[12+k];
        if(!(std::fabs(p[3])>1e-12))return false;
        for(int k=0;k<3;++k)out[k]=static_cast<float>(p[k]/p[3]);
        return std::isfinite(out[0]+out[1]+out[2]);
    }
    // The way through there, one metre of it. Not from a place on it and the eye: a place just before the eye is good for half a millimetre
    // 4 km from the origin, and a pixel is less.
    bool Ray(double x,double y,float* out) const noexcept {
        const double c[4]={(x+0.5-port[0])/port[2]*2-1,1-(y+0.5-port[1])/port[3]*2,0.5,1};
        double p[4];
        for(int k=0;k<4;++k)p[k]=c[0]*inverse[k]+c[1]*inverse[4+k]+c[2]*inverse[8+k]+c[3]*inverse[12+k];
        if(!(std::fabs(p[3])>1e-12) || !(std::fabs(inverse[11])>1e-12))return false;
        double way[3];
        for(int k=0;k<3;++k)way[k]=p[k]/p[3]-inverse[8+k]/inverse[11];
        const double n=std::sqrt(way[0]*way[0]+way[1]*way[1]+way[2]*way[2]);
        if(!(n>0) || !std::isfinite(n))return false;
        for(int k=0;k<3;++k)out[k]=static_cast<float>(way[k]/n);
        return true;
    }
    bool Drawn(int x,int y,float* out) const noexcept {
        return x>=0 && y>=0 && x<wide && y<high && At(x,y,depth[static_cast<std::size_t>(y)*static_cast<std::size_t>(wide)+static_cast<std::size_t>(x)],out);
    }
    // The pixel a place is seen through; its middle is whole numbers. False: it is not before the eye.
    bool Pixel(const float* p,double* x,double* y) const noexcept {
        double c[4];
        for(int k=0;k<4;++k)c[k]=p[0]*forward[k]+p[1]*forward[4+k]+p[2]*forward[8+k]+forward[12+k];
        if(!(c[3]>1e-6))return false;
        *x=(c[0]/c[3]+1)/2*port[2]+port[0]-0.5;*y=(1-c[1]/c[3])/2*port[3]+port[1]-0.5;
        return true;
    }
    bool Eye(float* out) const noexcept {        // the point every pixel's ray starts from: clip w is 0 there, x and y too
        if(!(std::fabs(inverse[11])>1e-12))return false;
        for(int k=0;k<3;++k)out[k]=static_cast<float>(inverse[8+k]/inverse[11]);
        return true;
    }
};
inline float Apart(const float* a,const float* b) noexcept { return std::sqrt((a[0]-b[0])*(a[0]-b[0])+(a[1]-b[1])*(a[1]-b[1])+(a[2]-b[2])*(a[2]-b[2])); }
// How far from `p`, seen through this pixel, the nearest thing drawn is, asked of the pixels up to `reach` metres round it, however many
// that is: from the middle out, a 70th of the way at a time, until no pixel further out can be nearer.
inline float NearestDrawn(const DepthPicture& d,int x,int y,const float* eye,const float* p,float reach) noexcept {
    float a[3],b[3],best=1e9f;
    if(!d.Ray(x,y,a) || !d.Ray(x+1,y,b))return best;
    const float angle=Apart(a,b);
    const float wide=(std::max)(angle*Apart(eye,p),1e-6f);      // m a pixel there
    const int most=std::clamp(static_cast<int>(std::ceil(reach/wide)),1,4096),step=(std::max)(1,most/70);
    const auto ask=[&](int i,int j){float q[3];if(d.Drawn(x+i,y+j,q))best=(std::min)(best,Apart(p,q));};
    for(int j=-1;j<=1;++j)for(int i=-1;i<=1;++i)ask(i,j);
    for(int r=step;r<=most && static_cast<float>(r)*wide*0.8f<best;r+=step)
        for(int k=-r;k<=r;k+=step){ask(k,-r);ask(k,r);ask(-r,k);ask(r,k);}
    return best;
}
// How far what is met through this pixel is from what is drawn. A pixel is as wide as it is: along a wall looked at nearly edge on, half of
// one is a hand's breadth of depth. So, too far through its middle, it is asked through its four quarters too, and the nearest counts: a
// wall that is met elsewhere than it is drawn is so through each of them. `met(dx, dy, point)`: what is met through there.
template<class F> float MetToDrawn(const DepthPicture& d,int x,int y,const float* eye,const float* p,float reach,float most,F&& met) {
    float best=NearestDrawn(d,x,y,eye,p,reach);
    for(int i=0;i<4 && best>most;++i) {
        float q[3];
        if(met(i&1 ? 0.45 : -0.45,i&2 ? 0.45 : -0.45,q))best=(std::min)(best,NearestDrawn(d,x,y,eye,q,reach));
    }
    return best;
}
// Where to look from at a place with nothing seen by it: the `n`th of the ways to it that are free for two metres at least, none near the one
// it was missed from (`from`, to that eye). `cast(a, b)`: how far along that the first of anything is met, below zero for nothing.
template<class Cast> bool AgainFrom(const float* place,const float* from,int n,float* eye,Cast&& cast) {
    for(const float up:{65.0f,45.0f,25.0f})for(int k=0;k<8;++k) {
        const float a=up/57.2958f,t=static_cast<float>(k)*0.785398f,way[3]={std::cos(a)*std::sin(t),std::sin(a),-std::cos(a)*std::cos(t)};
        if(way[0]*from[0]+way[1]*from[1]+way[2]*from[2]>0.9f)continue;
        float p[3],q[3];
        for(int i=0;i<3;++i){p[i]=place[i]+way[i]*0.02f;q[i]=place[i]+way[i]*5;}
        const float free=cast(p,q);
        if((free>=0 && free<2) || n--)continue;
        for(int i=0;i<3;++i)eye[i]=place[i]+way[i]*(free<0 ? 4.5f : free-0.5f);
        return true;
    }
    return false;
}
// From `p` to the nearest place anything is met at, up to `reach`. `cast(from, to)`: how far along that the first of it is met, below zero
// for nothing; `took()`: that one is the nearest so far. By the thirteen axes and diagonals; further than `most` by those, by a ball of
// lines: a slab that lies tilted has none of the thirteen square to its edge, and the steel that stands 0.31 m out of it was measured 0.5
// to 0.7 m from it. Every line all the way in: by the first of it alone, the underside of a slab over rubble was as far from it as the
// slab is thick (0.49 m for 0.00: voxel_yard_test nearest), for the rubble under it was the first from below, and its own top from above.
constexpr float kUnderCeiling=2.4f;              // m over the block's foot: in the ground floor, under the slab over it (2.5 to 3; voxel_yard_test strays)
constexpr int kBallLines=400;
template<class Cast,class Took> float NearestMet(const float* p,float best,float reach,float most,Cast&& cast,Took&& took) {
    const auto along=[&](float x,float y,float z) {
        const float n=std::sqrt(x*x+y*y+z*z),d[3]={x/n,y/n,z/n};
        float from[3],to[3];
        for(int a=0;a<3;++a){from[a]=p[a]+d[a]*reach;to[a]=p[a]-d[a]*reach;}
        float gone=0;
        for(int i=0;i<16;++i) {                     // one face after the other; what a line begins in, it does not meet
            const float at=cast(from,to);
            if(at<0)break;
            gone+=at;
            if(std::fabs(gone-reach)<best){best=std::fabs(gone-reach);took();}
            gone+=0.005f;
            if(gone>=reach)return;                  // past the place
            for(int a=0;a<3;++a)from[a]=p[a]+d[a]*(reach-gone);
        }
        const float on=cast(p,to);
        if(on>=0 && on<best){best=on;took();}
    };
    for(int i=0;i<27;++i)if(i!=13)along(static_cast<float>(i%3-1),static_cast<float>(i/3%3-1),static_cast<float>(i/9-1));
    if(best<=most)return best;
    for(int i=0;i<kBallLines;++i) {
        const float y=1-2*(static_cast<float>(i)+0.5f)/kBallLines,r=std::sqrt(1-y*y),turn=2.39996323f*static_cast<float>(i);
        along(r*std::cos(turn),y,r*std::sin(turn));
    }
    return best;
}
// ---- One pixel of the picture against the collision (§11) ----
// By where it is, never by how far the two are apart: `torn` is the grid's word (src/voxel_runtime.h VoxelTorn) or of
// the fallen block that was met, by its own cells (VoxelFallenTorn), on the ray or as the nearest thing to the place drawn (its steel stands
// 0.31 m out of a break, seen and never met: docs §6): a face of it that came down whole is held to what a whole wall is. Asked both ways: what is drawn there with nothing to be met near it, what is met there with nothing drawn near.
constexpr float kRoughFew=0.35f;                // of a break no more than one in a hundred is (voxel_judge.py BREAK_M)
constexpr float kFlatMost=0.15f,kRoughMost=0.5f;  // no single pixel is further apart: a sixth of a cell on the model's own faces, a cell at a break
// How near a place has to be found to look no further for a nearer one: what a hundredth may be past, not what a single one may. Looked for no
// further than under the latter, whatever lies between them stayed as far as the thirteen lines have it: 0.44 m for steel that is 0.33 m off
// (vxrun20's heap, p99 0.43 to 0.46 with nothing past 0.5; voxel_yard_test strays).
constexpr float Enough(bool torn) noexcept { return torn ? kRoughFew : kFlatMost; }
struct Pixel {
    bool before=false;                           // something else stands before the building
    bool drawn=false,met=false;                  // about the building, on this ray
    bool ground=false;                           // what is drawn is the ground
    bool mine=false;                             // what is met is what was asked about; nothing met on the ray: what is nearest to the place drawn is
    bool torn=false;
    bool covered=false;                          // something of the building's is drawn well before the place met: from here nobody sees that place
    float drawnToMet=0,metToDrawn=0;             // from the place drawn to the nearest place anything is met at; from the place met to the nearest drawn
};
struct Weighed { enum Kind { other,open,flat,rough } kind=other;float apart=0;bool bare=false,ghost=false; };   // bare: seen, not met; ghost: met, not seen
inline Weighed Weigh(const Pixel& p) noexcept {
    Weighed w;
    if(p.before)return w;
    if(!p.met && (!p.drawn || p.ground)){w.kind=Weighed::open;return w;}
    const float most=p.torn ? kRoughMost : kFlatMost;
    const float seen=p.drawn && !p.ground ? p.drawnToMet : 0.0f,met=p.met && p.mine && !(p.covered && seen<=most) ? p.metToDrawn : 0.0f;     // covered by what is met itself
    // Somebody else's, drawn and met in one place, or drawn elsewhere: not this building's to answer for. Drawn with nobody there is.
    if(!p.mine && seen<=most)return w;
    w.kind=p.torn ? Weighed::rough : Weighed::flat;
    w.apart=(std::max)(seen,met);w.bare=seen>most;w.ghost=met>most;
    return w;
}
// Things seen in a picture from one place, by pixel and how far from the eye (0: none of them), to be told by in the later ones from there.
constexpr float kSameThere=0.05f;                // m: at the same distance
struct SeenBefore {
    int wide=0,high=0;
    std::vector<float> away;
    void Begin(const DepthPicture& d) { wide=d.wide;high=d.high;away.assign(d.depth.size(),0.0f); }
    void Set(int x,int y,float seen) noexcept { away[static_cast<std::size_t>(y)*static_cast<std::size_t>(wide)+static_cast<std::size_t>(x)]=seen; }
    // One of them is drawn here still: at that distance, no more than `reach` pixels off.
    bool Still(const DepthPicture& d,int x,int y,float seen,int reach,float same=kSameThere) const noexcept {
        if(wide!=d.wide || high!=d.high)return false;
        for(int v=(std::max)(y-reach,0);v<=(std::min)(y+reach,high-1);++v)for(int u=(std::max)(x-reach,0);u<=(std::min)(x+reach,wide-1);++u) {
            const float was=away[static_cast<std::size_t>(v)*static_cast<std::size_t>(wide)+static_cast<std::size_t>(u)];
            if(was>0 && std::fabs(was-seen)<=same)return true;
        }
        return false;
    }
};
// ---- Whose a thing drawn is, by the building's own model ----
// Of which a branch over its wall, a wire or a sign is none, wherever the wind has it in this picture (city, 2026-12-24: told by pixel
// and distance, a branch was the building's again a pixel further on).
class Squares {                                  // places by the cube they are in
public:
    explicit Squares(float side) : side_(side) {}
    using Key=std::array<int,3>;
    Key Of(const float* p) const noexcept { return {static_cast<int>(std::floor(p[0]/side_)),static_cast<int>(std::floor(p[1]/side_)),static_cast<int>(std::floor(p[2]/side_))}; }
private:
    float side_;
};
// The way a face looks, of a length of its own, by three places seen on it: towards the eye that sees them, whichever way round they are given
// and whichever hand the frame has. (By their order alone every roof looked down: 2026-12-25, what lies in the sun was compared as shade.)
inline void FaceTo(const float* eye,const float* p,const float* q,const float* r,float* n) noexcept {
    float to=0;
    for(int a=0;a<3;++a) {
        const int b=(a+1)%3,c=(a+2)%3;
        n[a]=(q[b]-p[b])*(r[c]-p[c])-(q[c]-p[c])*(r[b]-p[b]);
        to+=n[a]*(eye[a]-p[a]);
    }
    if(to<0)for(int a=0;a<3;++a)n[a]=-n[a];
}
// From a place to a triangle: the nearest of its plane, inside it, or of its edges.
inline float ToTriangle(const float* p,const float* t) noexcept {
    const auto dot=[](const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; };
    float n[3],e[3][3],w[3][3],best=1e9f;
    for(int c=0;c<3;++c)for(int a=0;a<3;++a){e[c][a]=t[3*((c+1)%3)+a]-t[3*c+a];w[c][a]=p[a]-t[3*c+a];}
    for(int a=0;a<3;++a)n[a]=e[0][(a+1)%3]*e[1][(a+2)%3]-e[0][(a+2)%3]*e[1][(a+1)%3];
    const float area=std::sqrt(dot(n,n));
    bool in=area>1e-9f;
    for(int c=0;c<3;++c) {
        float side[3],off[3];
        for(int a=0;a<3;++a)side[a]=e[c][(a+1)%3]*w[c][(a+2)%3]-e[c][(a+2)%3]*w[c][(a+1)%3];
        in=in && dot(side,n)>=0;
        const float along=std::clamp(dot(w[c],e[c])/(std::max)(dot(e[c],e[c]),1e-12f),0.0f,1.0f);
        for(int a=0;a<3;++a)off[a]=w[c][a]-along*e[c][a];
        best=(std::min)(best,std::sqrt(dot(off,off)));
    }
    return in ? (std::min)(best,std::fabs(dot(w[0],n))/area) : best;
}
// Whether triangles are a building's by the box of its matter (m): no side of theirs further from that than this.
constexpr float kModelSlack=3;
inline bool OfThatSize(const std::vector<float>& corners,const float* low,const float* high) noexcept {
    if(corners.empty() || corners.size()%9)return false;
    for(std::size_t a=0;a<3;++a) {
        float l=corners[a],h=l;
        for(std::size_t i=a;i<corners.size();i+=3){if(!std::isfinite(corners[i]))return false;l=(std::min)(l,corners[i]);h=(std::max)(h,corners[i]);}
        if(std::fabs(l-low[a])>kModelSlack || std::fabs(h-high[a])>kModelSlack)return false;
    }
    return true;
}
class ModelFaces {                               // a building's own triangles, in its frame
public:
    static constexpr float kReach=0.05f;
    void Take(std::vector<float> corners) {
        corners_=std::move(corners);at_.clear();
        for(std::size_t i=0;i+9<=corners_.size();i+=9) {
            float low[3],high[3];
            for(int a=0;a<3;++a){const float* const c=corners_.data()+i+a;low[a]=(std::min)({c[0],c[3],c[6]})-kReach;high[a]=(std::max)({c[0],c[3],c[6]})+kReach;}
            const auto l=squares_.Of(low),h=squares_.Of(high);
            for(int x=l[0];x<=h[0];++x)for(int y=l[1];y<=h[1];++y)for(int z=l[2];z<=h[2];++z)at_[{x,y,z}].push_back(static_cast<std::uint32_t>(i));
        }
    }
    bool Any() const noexcept { return !at_.empty(); }
    bool Near(const float* p) const noexcept {
        const auto it=at_.find(squares_.Of(p));
        return it!=at_.end() && std::any_of(it->second.begin(),it->second.end(),[&](std::uint32_t i) { return ToTriangle(p,corners_.data()+i)<=kReach; });
    }
    // Whether what is under a place on it, that looks along `axis`, goes on 0.3 m to every side.
    bool Broad(const float* p,int axis) const noexcept {
        for(int k=1;k<3;++k)for(const float by:{-0.3f,0.3f}) {
            float q[3]={p[0],p[1],p[2]};
            q[(axis+k)%3]+=by;
            if(!Near(q))return false;
        }
        return true;
    }
    // Whether nothing of it is between the eye and a place on it.
    bool Seen(const float* eye,const float* p) const noexcept {
        float way[3];
        for(int a=0;a<3;++a)way[a]=p[a]-eye[a];
        const float most=1-2*kReach/(std::max)(std::sqrt(way[0]*way[0]+way[1]*way[1]+way[2]*way[2]),2*kReach);
        for(std::size_t i=0;i+9<=corners_.size();i+=9) {
            const float t=Crosses(eye,way,corners_.data()+i);
            if(t>0 && t<most)return false;
        }
        return true;
    }
private:
    // Where a line meets a triangle, of its own length; less than 0: nowhere.
    static float Crosses(const float* from,const float* way,const float* t) noexcept {
        float u[3],v[3],w[3],h[3],q[3];
        for(int a=0;a<3;++a){u[a]=t[3+a]-t[a];v[a]=t[6+a]-t[a];w[a]=from[a]-t[a];}
        const auto cross=[](const float* a,const float* b,float* out) noexcept { for(int k=0;k<3;++k)out[k]=a[(k+1)%3]*b[(k+2)%3]-a[(k+2)%3]*b[(k+1)%3]; };
        const auto dot=[](const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; };
        cross(way,v,h);
        const float d=dot(u,h);
        if(std::fabs(d)<1e-9f)return -1;
        const float s=dot(w,h)/d;
        cross(w,u,q);
        const float r=dot(way,q)/d;
        return s<0 || r<0 || s+r>1 ? -1.0f : dot(v,q)/d;
    }
    Squares squares_{1};
    std::vector<float> corners_;
    std::map<Squares::Key,std::vector<std::uint32_t>> at_;
};
// A flight asked of the driver: over once, when it says so of this one and not of what it was asked for before.
struct Flight {
    bool asked=false;
    void Ask() noexcept { asked=true; }
    bool Over(bool done) noexcept { return asked && done ? (asked=false,true) : false; }
};
// Where somebody else's things were before we touched anything; a thing is there still within a cube of it, and what is drawn in the air
// anywhere else is ours to answer for.
class Strangers {
public:
    void Add(const float* p) { at_.insert(squares_.Of(p)); }
    std::size_t Count() const noexcept { return at_.size(); }
    bool Near(const float* p) const noexcept {
        const auto c=squares_.Of(p);
        for(int i=0;i<27;++i)if(at_.count({c[0]+i%3-1,c[1]+i/3%3-1,c[2]+i/9-1}))return true;
        return false;
    }
private:
    Squares squares_{0.5f};
    std::set<Squares::Key> at_;
};
// Where a ray is inside the box; false: it misses it.
inline bool Within(const float* from,const float* dir,const float* low,const float* high,float* in,float* out) noexcept {
    *in=0;*out=1e9f;
    for(int a=0;a<3;++a) {
        if(std::fabs(dir[a])<1e-9f){if(from[a]<low[a] || from[a]>high[a])return false;continue;}
        const float s=(low[a]-from[a])/dir[a],t=(high[a]-from[a])/dir[a];
        *in=(std::max)(*in,(std::min)(s,t));*out=(std::min)(*out,(std::max)(s,t));
    }
    return *in<*out;
}

// ---- A wall of cells: one layer, `nx` by `ny`, its hole down to the floor ----
struct Box { float low[3],high[3]; };            // m, the body's frame
struct Grid {
    float corner[3]{},cell=0.5f;
    int nx=16,ny=16,holeX0=3,holeX1=13,holeY=8;
    bool Solid(int x,int y,bool holed) const noexcept {
        return x>=0 && y>=0 && x<nx && y<ny && !(holed && x>=holeX0 && x<holeX1 && y<holeY);
    }
    float HoleMiddle() const noexcept { return corner[0]+cell*static_cast<float>(holeX0+holeX1)/2; }
};
// Greedy: widest run along x, then as many rows as repeat it.
inline int WallBoxes(const Grid& w,bool holed,Box* out,int most) noexcept {
    bool used[32][32]{};
    int n=0;
    for(int y=0;y<w.ny;++y)for(int x=0;x<w.nx;++x) {
        if(used[y][x] || !w.Solid(x,y,holed))continue;
        int x1=x,y1=y+1;
        while(x1<w.nx && !used[y][x1] && w.Solid(x1,y,holed))++x1;
        const auto same=[&](int row){for(int i=x;i<x1;++i)if(used[row][i] || !w.Solid(i,row,holed))return false;return true;};
        while(y1<w.ny && same(y1))++y1;
        for(int j=y;j<y1;++j)for(int i=x;i<x1;++i)used[j][i]=true;
        if(n==most)return 0;
        out[n++]=Box{{static_cast<float>(x)*w.cell,static_cast<float>(y)*w.cell,0},{static_cast<float>(x1)*w.cell,static_cast<float>(y1)*w.cell,w.cell}};
    }
    return n;
}
// Where a segment first meets the wall's solid cells; -1: nowhere. The grid's own answer. `grow`: the wall's outline (the hole's
// edge too) moved out by so many m, in when negative. Only the outline: a face two solid cells share stays where it is, so that a
// segment through a seam inside the wall meets it whatever `grow` is.
inline float WallRay(const Grid& w,bool holed,const float* a,const float* b,float grow) noexcept {
    const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    const float length=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    float best=2;
    for(int y=0;y<w.ny;++y)for(int x=0;x<w.nx;++x) {
        if(!w.Solid(x,y,holed))continue;
        const auto free=[&](int dx,int dy){return w.Solid(x+dx,y+dy,holed) ? 0.0f : grow;};
        const float low[3]={w.corner[0]+static_cast<float>(x)*w.cell-free(-1,0),w.corner[1]+static_cast<float>(y)*w.cell-free(0,-1),w.corner[2]-grow};
        const float high[3]={w.corner[0]+static_cast<float>(x+1)*w.cell+free(1,0),w.corner[1]+static_cast<float>(y+1)*w.cell+free(0,1),w.corner[2]+w.cell+grow};
        float in=0,out=1;
        for(int k=0;k<3 && in<=out;++k) {
            if(std::fabs(d[k])<1e-9f){if(a[k]<low[k] || a[k]>high[k])out=-1;continue;}
            float t0=(low[k]-a[k])/d[k],t1=(high[k]-a[k])/d[k];
            if(t0>t1)std::swap(t0,t1);
            in=std::max(in,t0);out=std::min(out,t1);
        }
        if(in<=out)best=std::min(best,in);
    }
    return best>1 ? -1.0f : best*length;
}
constexpr float kEdge=0.02f;                     // this near the outline either answer is right: such a ray says nothing
struct WallAnswer { float distance;bool edge; };
inline WallAnswer AskWall(const Grid& w,bool holed,const float* a,const float* b) noexcept {
    const float grown=WallRay(w,holed,a,b,kEdge),shrunk=WallRay(w,holed,a,b,-kEdge);
    return {WallRay(w,holed,a,b,0),(grown<0)!=(shrunk<0) || std::fabs(grown-shrunk)>0.2f};
}
// The i-th test segment, from one side and the other in turn: `random(low, high)`.
template<class R> void WallSegment(const Grid& w,int i,R&& random,float* a,float* b) noexcept {
    const float side=(i&1) ? 1.0f : -1.0f,wide=w.cell*static_cast<float>(w.nx),tall=w.cell*static_cast<float>(w.ny);
    a[0]=w.corner[0]+random(-0.5f,wide+0.5f);a[1]=w.corner[1]+random(0.4f,tall+0.5f);a[2]=w.corner[2]+w.cell/2-side*3;
    b[0]=a[0]+random(-1.0f,1.0f);b[1]=a[1]+random(-0.3f,0.3f);b[2]=w.corner[2]+w.cell/2+side*3;
}

// ---- How far a body reaches ----
struct Extent {
    float low[3]{1e9f,1e9f,1e9f},high[3]{-1e9f,-1e9f,-1e9f};
    bool Any() const noexcept { return low[0]<=high[0]; }
    void Add(const float* lo,const float* hi) noexcept { for(int k=0;k<3;++k){low[k]=std::min(low[k],lo[k]);high[k]=std::max(high[k],hi[k]);} }
    void Add(const Extent& e) noexcept { if(e.Any())Add(e.low,e.high); }
};
// The world box of the shape's real vertices: `aabb(leaf shape, float transform[16], float out[8])` is asked of every leaf in its
// own place (the game's is exact there), never of a compound (that one turns its own box, which is larger). `body`: the body's
// transform, its columns at 0, 4, 8, its place at 12. False: a leaf is scaled or gives no box, so nothing may be said.
template<class R,class F> bool ShapeExtent(const unsigned char* shape,const float* body,R&& readable,F&& aabb,Extent* out) noexcept {
    namespace hk=terraindig::hk;
    hk::Pose pose;
    std::memcpy(pose.r,body,sizeof(pose.r));std::memcpy(pose.t,body+12,sizeof(pose.t));
    Extent all;
    bool whole=shape!=nullptr;
    hk::FindLeaves(shape,pose,readable,[&](const unsigned char* leaf,const hk::Pose& p) {
        alignas(16) const float m[16]={p.r[0],p.r[1],p.r[2],0,p.r[4],p.r[5],p.r[6],0,p.r[8],p.r[9],p.r[10],0,p.t[0],p.t[1],p.t[2],1};
        alignas(16) float box[8]{};
        if(p.scaled || !aabb(leaf,m,box)){whole=false;return;}
        for(int k=0;k<3;++k)if(!std::isfinite(box[k]) || !std::isfinite(box[4+k]) || box[k]>box[4+k]){whole=false;return;}
        all.Add(box,box+4);
    });
    if(!whole || !all.Any())return false;
    *out=all;
    return true;
}

// ---- A box that is turned, against one that is not ----
// How deep the first is in the other: the shortest way out of it, whichever way that is; below zero: apart. The world box of something
// that turned at a wall reaches into it with a corner that is not there.
struct TurnedBox { float middle[3]{},half[3]{},axis[3][3]{{1,0,0},{0,1,0},{0,0,1}}; };
// `body`: its transform as in ShapeExtent; `own`: the box of its shape in its own frame (ShapeExtent of no transform).
inline TurnedBox Turn(const Extent& own,const float* body) noexcept {
    TurnedBox t;
    for(int k=0;k<3;++k) {
        t.half[k]=(own.high[k]-own.low[k])/2;t.middle[k]=body[12+k];
        for(int a=0;a<3;++a){t.axis[a][k]=body[4*a+k];t.middle[k]+=body[4*a+k]*(own.low[a]+own.high[a])/2;}
    }
    return t;
}
inline float Deep(const TurnedBox& a,const Extent& b) noexcept {
    float best=1e9f;
    const auto along=[&](const float* n) noexcept {
        const float l=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
        if(l<1e-3f)return;
        float reach=0,apart=0;
        for(int k=0;k<3;++k) {
            reach+=a.half[k]*std::fabs(a.axis[k][0]*n[0]+a.axis[k][1]*n[1]+a.axis[k][2]*n[2])+(b.high[k]-b.low[k])/2*std::fabs(n[k]);
            apart+=n[k]*(a.middle[k]-(b.low[k]+b.high[k])/2);
        }
        best=(std::min)(best,(reach-std::fabs(apart))/l);
    };
    for(int i=0;i<3;++i) {
        const float unit[3]={i==0 ? 1.0f : 0.0f,i==1 ? 1.0f : 0.0f,i==2 ? 1.0f : 0.0f};
        along(unit);along(a.axis[i]);
        for(int k=0;k<3;++k) {
            const float* const e=a.axis[k];
            const float n[3]={unit[1]*e[2]-unit[2]*e[1],unit[2]*e[0]-unit[0]*e[2],unit[0]*e[1]-unit[1]*e[0]};
            along(n);
        }
    }
    return best;
}
// Where the upright line at x, z is inside the box. False: it misses it.
inline bool Upright(const TurnedBox& b,float x,float z,float* low,float* high) noexcept {
    float in=-1e9f,out=1e9f;
    for(int k=0;k<3;++k) {
        const float* const n=b.axis[k];
        const float off=(x-b.middle[0])*n[0]+(z-b.middle[2])*n[2];
        if(std::fabs(n[1])<1e-6f){if(std::fabs(off)>b.half[k])return false;continue;}
        const float s=(-b.half[k]-off)/n[1],t=(b.half[k]-off)/n[1];
        in=(std::max)(in,(std::min)(s,t));out=(std::min)(out,(std::max)(s,t));
    }
    if(!(in<out))return false;
    *low=b.middle[1]+in;*high=b.middle[1]+out;
    return true;
}
// How far the box is over what is under it, the least of a net of upright lines, each from its own underside: nought where it lies, on a
// slope too; below nought: so far in it. `under(x, from, z, &y)`: the first surface below. 1e9: nothing under any.
template<class F> float GapUnder(const TurnedBox& b,F&& under) {
    constexpr int kNet=9;
    float least=1e9f,wide[2]{};
    for(int k=0;k<3;++k){wide[0]+=b.half[k]*std::fabs(b.axis[k][0]);wide[1]+=b.half[k]*std::fabs(b.axis[k][2]);}
    for(int i=0;i<kNet*kNet;++i) {
        const float x=b.middle[0]+wide[0]*((static_cast<float>(i%kNet)+0.5f)*2/kNet-1),z=b.middle[2]+wide[1]*((static_cast<float>(i/kNet)+0.5f)*2/kNet-1);
        float low=0,high=0,y=0;
        if(Upright(b,x,z,&low,&high) && under(x,high+0.05f,z,&y))least=(std::min)(least,low-y);
    }
    return least;
}
// Where the lowest point of somebody whose foot is a ball of radius `r` comes to rest: what is higher beside the middle bears a round foot by
// its edge, and he stands over the middle with nothing wrong. `under(dx, dz, &y)`: the height there; false: nothing.
template<class F> float BallOn(float r,F&& under) {
    constexpr int kNet=17;
    float top=-1e9f;
    for(int i=0;i<kNet*kNet;++i) {
        const float x=r*(static_cast<float>(i%kNet)*2/(kNet-1)-1),z=r*(static_cast<float>(i/kNet)*2/(kNet-1)-1),d=x*x+z*z;
        float y=0;
        if(d<=r*r && under(x,z,&y))top=(std::max)(top,y+std::sqrt(r*r-d)-r);
    }
    return top;
}
// ---- Somebody pushed at a wall ----
// Their leading edge, tick by tick: how far it got at most, and since when it has got no further.
struct Press {
    float most=-std::numeric_limits<float>::infinity();
    unsigned still=0;
    void See(float edge) noexcept { if(edge>most+0.005f){most=edge;still=0;}else{most=std::max(most,edge);++still;} }
    // At the face and a second without a centimetre: that is as far as they get.
    bool Over(float face) const noexcept { return still>=60 && most>face-0.3f; }
};

// Whether a walk was one at the wall at all: the furthest its place ever was over or under the wall's foot, and beside its middle.
// Somebody 600 m under it walks as far as he likes and says nothing of it.
inline float Half(const Grid& w) noexcept { return w.cell*static_cast<float>(w.nx)/2; }
struct Astray {
    float off=0,aside=0;
    void See(const float* place,const Grid& w) noexcept {
        off=std::max(off,std::fabs(place[1]-w.corner[1]));
        aside=std::max(aside,std::fabs(place[0]-w.corner[0]-Half(w)));
    }
};
// The ground under somebody is the map's own, and stays so: a streamed one comes seconds after the player.
struct Footing {
    unsigned held=0;
    bool See(float place,float ground) noexcept { held=std::fabs(place-ground)<=1.5f ? held+1 : 0;return held>=60; }
};

// ---- What a body does, by its flags at +0x54 (docs/re/gravity-re.md) ----
constexpr std::uint32_t kIsStatic=1,kIsDynamic=2,kIsKeyframed=4;
// A wall stops what the solver moves. A keyframed part (it has the dynamic bit too) goes where it is told, through any wall: how
// far that one reaches says nothing of the wall.
constexpr bool AWallStops(std::uint32_t flags) noexcept { return (flags&kIsDynamic) && !(flags&(kIsStatic|kIsKeyframed)); }
// One building's fallen blocks this tick: what lies there for good is static, everything else may still move.
struct Blocks {
    int moving=0,lying=0;
    void See(std::uint32_t flags) noexcept { ++((flags&kIsStatic) ? lying : moving); }
};

// ---- One body let go over another ----
// `speed`: how fast the lower one went when the upper one's lowest vertex first came to its top (-1: not yet). `through`: the upper
// one was under that top with its middle well inside it.
struct Meeting {
    float speed=-1;bool through=false,on=false;
    void See(float gap,bool inside,float lower) noexcept {
        on=std::fabs(gap)<=0.1f;
        if(speed<0 && gap<=0.15f)speed=lower;
        if(inside && gap<-0.25f)through=true;
    }
};

// ---- A block put down on one that lies there ----
// Its lowest vertex against the surface it was let go over, tick by tick, and how far it is over what is under it where it is by now
// (`over`, GapUnder; 1e9: nothing of it is under it any more). On it: half a second on end within kOn of it, over it or in it, wherever on it
// that is: what slides down a block which lies aslant is borne by it all the way. `aside`: how far its middle is from where it was let go;
// past kOver the height of that place says nothing any more. `off`: it went over the edge before that.
// The first of what a line down from `y` meets that is not ours: the map's ground, under a building's floors, its rubble and what fell of it.
// `cast(from, &hit)`: the height met under there, false for nothing; `ours(hit)`.
constexpr int kThroughMost=100;
template<class H,class Cast,class Ours> float GroundBelow(float y,Cast&& cast,Ours&& ours) {
    H h;
    for(int i=0;i<kThroughMost && cast(y,&h);++i) {
        const float at=h.point[1];
        if(!ours(h))return at;
        y=(std::min)(y,at)-0.005f;               // off that surface, no further: a block may lie with its top a finger's breadth over the ground
    }
    return -10000.0f;
}
// ---- A place on a block to let something go over ----
// Whatever way the block lies it has one: the levellest of a net where all that is put (`side` wide) is over it, no steeper than `most` (m from
// its highest side to its lowest), as far over the ground as `raised` and with room over it. Looked down at from just over its own top: from
// higher the floor over it was met first and a block of 118 m3 had no place at all (vxrun16 to 19).
// And all under it is as those five say, corners and all: a wall 5 cm thick that stands up between them is one the thing is let go into, and
// there it hangs (vxrun23: 0.12 m over the place, its top 0.3 m under the wall's).
// `first(x, from, z, to, &y)`: whether the first thing met on the way down is the block, and where. `ground(x, from, z)`, `room(top)`.
struct Spot { float at[3]{},low=0; };            // on its highest side; and how high its lowest is: what lies there is no further down than that
struct SpotSeen { int met=0,level=0,high=0; };   // of the net's places: on it, level enough, high enough: why there was none
template<class First,class Ground,class Room> bool FindSpot(const Extent& e,float side,float most,float raised,First&& first,Ground&& ground,Room&& room,Spot* out,float* over,SpotSeen* seen) {
    constexpr int kNet=25;
    float slope=1e9f;
    const auto clear=[&](float x,float z,const float* y) {       // y: of the middle and its four sides
        constexpr int kFine=15;
        constexpr float kUp=0.04f,kRound=1.1f;   // what a worn face is off its plane; so much wider than what is put
        for(int i=0;i<kFine*kFine;++i) {
            const float u=(static_cast<float>(i%kFine)*2/(kFine-1)-1)*kRound,v=(static_cast<float>(i/kFine)*2/(kFine-1)-1)*kRound;
            float there=0;
            if(!first(x+u*side/2,e.high[1]+0.05f,z+v*side/2,e.low[1],&there) || there>(y[1]+y[2]+y[3]+y[4])/4+(y[1]-y[2])/2*u+(y[3]-y[4])/2*v+kUp)return false;
        }
        return true;
    };
    for(int i=0;i<kNet*kNet;++i) {
        const float x=e.low[0]+(e.high[0]-e.low[0])*(static_cast<float>(i%kNet)+0.5f)/kNet,z=e.low[2]+(e.high[2]-e.low[2])*(static_cast<float>(i/kNet)+0.5f)/kNet;
        float low=1e9f,high=-1e9f;
        bool all=true;
        float five[5]{};
        for(int c=0;c<5 && all;++c) {
            const float dx=c==1 ? side/2 : c==2 ? -side/2 : 0,dz=c==3 ? side/2 : c==4 ? -side/2 : 0;
            float y=0;
            all=first(x+dx,e.high[1]+0.05f,z+dz,e.low[1],&y);
            low=std::min(low,y);high=std::max(high,y);five[c]=y;
        }
        if(seen)seen->met+=all;
        if(!all || high-low>most)continue;
        const float up=low-ground(x,high+0.5f,z);
        if(seen){++seen->level;seen->high+=up>=raised;}
        *over=std::max(*over,up);
        const float top[3]={x,high,z};
        if(high-low>=slope || up<raised || !room(top) || !clear(x,z,five))continue;
        std::memcpy(out->at,top,sizeof top);out->low=low;slope=high-low;
    }
    return slope<1e8f;
}
struct PutDown {
    static constexpr float kUnder=0.3f,kOn=0.1f,kOver=0.15f;     // kOver: half of what is put; the place was looked at that far round
    static constexpr unsigned kLies=30;
    float surface=0,lowest=1e9f,gap=1e9f;
    float aside=0;
    unsigned lies=0,seen=0;                      // ticks: on end on it; looked at
    bool through=false,off=false;
    float deep=0;                                // the furthest into it since it left the place: one that slides on sinks no less than one that lies
    void See(float low,float aside_,float over) noexcept {
        if(through || off || On())return;
        ++seen;aside=aside_;
        if(aside<=kOver){lowest=std::min(lowest,low);through=low<surface-kUnder;}
        else if(over>1e8f)(deep<-kOn ? through : off)=true;     // nothing is under it now: over the edge, or in there and out below
        else deep=std::min(deep,over);
        gap=over;
        lies=std::fabs(gap)<=kOn ? lies+1 : 0;
    }
    bool On() const noexcept { return lies>=kLies; }
    bool Over() const noexcept { return through || off || On(); }
};

// ---- Something cut out of a front, to come down ----
// Rounds that break buildings, each worth one cell (half a metre): a saw, where a blast's edge is torn as its seed has it and its wave
// throws whoever is to stand under it. Places in the building's frame, its front at -z; the storeys of the sample's block are 3 m, a floor
// the lowest half metre of each from the second on.
struct Saw {
    float at[160][3]{};int n=0;
    void Line(const float* a,const float* b) noexcept {
        const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
        const int steps=static_cast<int>(std::lround((std::max)({std::fabs(d[0]),std::fabs(d[1]),std::fabs(d[2])})*2));
        for(int i=0;i<=steps && n<static_cast<int>(sizeof(at)/sizeof(at[0]));++i,++n)
            for(int k=0;k<3;++k)at[n][k]=a[k]+d[k]*static_cast<float>(i)/static_cast<float>((std::max)(steps,1));
    }
    // The wall from `low` to `high`, `half` m to either side of `x`, and the floors that end on it, `deep` m of them left on it.
    static Saw Out(float x,float front,float half,float low,float high,float deep) noexcept {
        Saw s;
        const float z=front+0.25f,l=x-half,r=x+half,back=z+deep;
        const auto line=[&](float ax,float ay,float az,float bx,float by,float bz) noexcept { const float a[3]={ax,ay,az},b[3]={bx,by,bz};s.Line(a,b); };
        line(l,high,z,r,high,z);
        if(low>3)line(l,low,z,r,low,z);          // over a floor: with it, or there is nothing under
        for(const float side:{l,r})line(side,low,z,side,high,z);
        for(float floor=2.75f;floor<high;floor+=3) {
            if(floor<low-0.1f)continue;
            line(l,floor,back,r,floor,back);
            if(deep>0.5f)for(const float side:{l,r})line(side,floor,z,side,floor,back);
        }
        return s;
    }
    // A small piece of the first floor with the wall on it: what the landing leaves of it is less than a block falls at.
    static Saw Ledge(float x,float front) noexcept { return Out(x,front,1.75f,2.75f,5.25f,2.5f); }
    // Half a room's floor with the front over it: twenty tons, of which the landing takes little. It stands on the ground as it stood above.
    static Saw Bay(float x,float front,float half) noexcept {
        Saw s=Out(x,front,half,2.75f,5.25f,5.0f);
        const float a[3]={x-half,2.25f,front+0.25f},b[3]={x+half,2.25f,front+0.25f};      // off the wall it stands on
        s.Line(a,b);
        return s;
    }
    // A tall narrow piece of the front, for whoever stands right under it.
    static Saw Panel(float x,float front) noexcept { return Out(x,front,1.25f,2.75f,8.25f,0.5f); }
};

// ---- A frame that took long: whose it can have been ----
// The time from one present to the next by what the two threads that make a frame were at, asked of the kernel every few milliseconds
// (thread_watch.h). `run`: either was on a processor: the game's, the stock's and every plugin's as much as ours, so what of it is ours is
// measured by itself, `own` (the runtime's tick and our draws, by the processor's time). `held`: the voxel worker was at work and either of
// them at a lock, which it may hold, or without a processor for as long as it had one itself (`ran`: ours cannot keep one from them for longer). `kept`: neither ran, one of them had all it needed but a processor,
// and no worker of ours was on one: somebody else's. `wait`: neither ran and both stood for something: another thread, which may be at work for
// what fell (the physics' own), or the graphics card; nobody's of ours only in a frame in which we had nothing under way (`busy`).
// What nobody saw is `unseen`.
struct FrameWas {
    double run=0,held=0,kept=0,wait=0,unseen=0,own=0;
    bool busy=false;
    double Ours() const noexcept { return own+held; }                              // of the threads', what is or may well be
    double Unsure() const noexcept { return unseen+(busy ? wait : 0); }            // and what cannot be told
    crew::threadwatch::Frame at{};               // the shares by thread, and the kernel's reasons
    // ran: the processor time all of our workers had in it, ms; not told: as much as it takes.
    void See(const crew::threadwatch::Look& l,double ms,double ran=1e300) noexcept {
        using crew::threadwatch::Is;
        if(ms<=0)return;
        crew::threadwatch::Account(at,l,ms);
        if(ms>crew::threadwatch::kMostGapMs || l.game==Is::kUnknown || l.render==Is::kUnknown){unseen+=ms;return;}
        busy=busy || l.at;
        const bool ready=l.game==Is::kReady || l.render==Is::kReady;
        if(l.at && (l.game==Is::kLock || l.render==Is::kLock))held+=ms;
        else if(l.game==Is::kRun || l.render==Is::kRun)run+=ms;
        else if(!ready)wait+=ms;
        else {
            const double ours=l.at && (l.worker==Is::kRun || l.worker==Is::kUnknown) ? (std::min)(ms,(std::max)(ran,0.0)) : 0;
            held+=ours;kept+=ms-ours;
        }
    }
};
// What of a stretch of the physics' step can be for bodies, ms: no more than the threads that make it (the game's and the engine's pool) had of
// the processor together, for the rest of it none of them ran. All of it with a worker of ours at work, which one of them may have stood for,
// and when nobody can tell (cpu under 0).
inline double StepCost(double wall,double cpu,bool worker) noexcept { return worker || !(cpu>=0) ? wall : (std::min)(wall,cpu); }

// ---- Who has the processors ----
// Out of one answer of NtQuerySystemInformation(SystemProcessInformation), 64 bit: whose threads ran at that moment, and how many of the
// game's stood ready and had no processor.
struct Taken {
    struct Of { char name[24]{};std::uint32_t pid=0;int threads=0,priority=0; };       // priority: the highest of those that ran
    static constexpr int kMost=6;
    int mine=0,others=0;                         // threads on a processor; mine: without those of the probe's own
    int starved=0,highest=0;                     // the game's that were ready and had none; the highest priority among them
    Of most[kMost];int named=0;                  // the others, the most threads first
};
template<std::size_t N> void NameOf(const unsigned char* at,std::size_t size,const unsigned char* process,char (&out)[N]) noexcept {
    std::uint64_t name;std::memcpy(&name,process+0x40,8);        // in the answer itself
    const std::uint64_t begins=reinterpret_cast<std::uintptr_t>(at);
    std::uint16_t length=0;std::memcpy(&length,process+0x38,2);
    if(name>=begins && name-begins+length<=size)for(std::size_t i=0;i<length/2u && i+1<N;++i) {
        const unsigned char c=at[name-begins+2*i],high=at[name-begins+2*i+1];
        out[i]=high || c<=' ' || c>'~' || c==',' || c==':' ? '_' : static_cast<char>(c);
    }
}
inline Taken WhoRuns(const unsigned char* at,std::size_t size,std::uint32_t self,std::initializer_list<std::uint32_t> but) {
    constexpr std::size_t kHead=0x100,kThread=0x50;
    const auto u32=[](const unsigned char* p) noexcept { std::uint32_t v;std::memcpy(&v,p,4);return v; };
    const auto u64=[](const unsigned char* p) noexcept { std::uint64_t v;std::memcpy(&v,p,8);return v; };
    Taken t;
    std::vector<Taken::Of> all;
    for(std::size_t from=0;from+kHead<=size;) {
        const unsigned char* const p=at+from;
        const std::uint32_t next=u32(p),threads=u32(p+4),pid=static_cast<std::uint32_t>(u64(p+0x50));
        Taken::Of o;o.pid=pid;
        for(std::uint32_t i=0;i<threads && from+kHead+(i+1)*kThread<=size;++i) {
            const unsigned char* const x=p+kHead+i*kThread;
            const std::uint32_t state=u32(x+0x44);
            if(!pid || (pid==self && std::find(but.begin(),but.end(),static_cast<std::uint32_t>(u64(x+0x30)))!=but.end()))continue;      // pid 0: idle
            if(pid==self && (state==1 || state==3 || state==7)){++t.starved;t.highest=(std::max)(t.highest,static_cast<int>(u32(x+0x38)));}      // thread_watch.h Of
            if(state!=2)continue;
            ++o.threads;o.priority=(std::max)(o.priority,static_cast<int>(u32(x+0x38)));
        }
        if(pid==self)t.mine+=o.threads;
        else if(o.threads){t.others+=o.threads;NameOf(at,size,p,o.name);all.push_back(o);}
        if(!next)break;
        from+=next;
    }
    std::stable_sort(all.begin(),all.end(),[](const Taken::Of& a,const Taken::Of& b){return a.threads>b.threads;});
    for(const Taken::Of& o:all)if(t.named<Taken::kMost)t.most[t.named++]=o;
    return t;
}

// What every process has had of the processors since it began, of such an answer; and who had how much of them between two, the most first.
// One that ended meanwhile is in neither: `cpu_others` of the row has it.
struct Had { std::uint64_t pid=0,made=0,ran=0;char name[24]{}; };          // made: when it began; ran: 100 ns
inline std::vector<Had> WhatRan(const unsigned char* at,std::size_t size) {
    std::vector<Had> all;
    for(std::size_t from=0;from+0x100<=size;) {
        const unsigned char* const p=at+from;
        const auto u64=[&](std::size_t k) noexcept { std::uint64_t v;std::memcpy(&v,p+k,8);return v; };
        Had h;h.pid=u64(0x50);h.made=u64(0x20);h.ran=u64(0x28)+u64(0x30);
        if(h.pid){NameOf(at,size,p,h.name);all.push_back(h);}            // 0: idle
        std::uint32_t next;std::memcpy(&next,p,4);
        if(!next)break;
        from+=next;
    }
    return all;
}
struct Share { char name[24]{};double cores=0; };
inline std::vector<Share> Shares(const std::vector<Had>& was,const std::vector<Had>& now,std::uint64_t self,double ms) {
    std::vector<Share> out;
    if(ms<=0)return out;
    for(const Had& h:now) {
        if(h.pid==self)continue;
        const auto before=std::find_if(was.begin(),was.end(),[&](const Had& w){return w.pid==h.pid && w.made==h.made;});
        const std::uint64_t ran=h.ran-(before!=was.end() ? before->ran : 0);
        if(!ran || was.empty())continue;
        const auto same=std::find_if(out.begin(),out.end(),[&](const Share& s){return !std::strcmp(s.name,h.name);});     // all of a name together
        Share& s=same!=out.end() ? *same : out.emplace_back();
        std::memcpy(s.name,h.name,sizeof s.name);s.cores+=static_cast<double>(ran)/1e4/ms;
    }
    std::stable_sort(out.begin(),out.end(),[](const Share& a,const Share& b){return a.cores>b.cores;});
    return out;
}

// Of a frame, the time in which other programs had the processors and that is what it went on for. Between two looks the machine itself
// counts how much its processors idled and how much the game had of them (cycles, exact to a few hundredths of one): they were full when
// less than one idled, and not all by the game when others had at least one. In that time `two` counts what the game or the render thread
// stood ready at both looks and neither ran, and `third` what both waited while some other thread of the game's stood ready without a
// processor, as the last asking of this frame had it (Taken::starved). While a worker of ours was on a processor, none of it.
// `step`: of the physics' step, what of either is in it: the game thread is in there and has not got on.
struct Robbed {
    double two=0,third=0,step=0,full=0;
    double idle=0,mine=0,ms=0;                   // processors' milliseconds; and of how long
    static bool Neither(const crew::threadwatch::Look& l) noexcept {
        using crew::threadwatch::Is;
        return l.game!=Is::kRun && l.render!=Is::kRun && l.game!=Is::kUnknown && l.render!=Is::kUnknown && !(l.at && (l.worker==Is::kRun || l.worker==Is::kUnknown));
    }
    static bool Ready(const crew::threadwatch::Look& l) noexcept { return l.game==crew::threadwatch::Is::kReady || l.render==crew::threadwatch::Is::kReady; }
    // `idled`, `ours`: processors' milliseconds since the last look, `took` ms ago; `span`: how much of that is this frame's, `inStep` its step's.
    void See(const crew::threadwatch::Look& last,const crew::threadwatch::Look& now,double idled,double ours,double took,double span,double inStep,int cores,bool starved) noexcept {
        if(took<=0 || span<=0 || idled<0 || ours<0)return;
        const double part=span/took;
        idle+=idled*part;mine+=ours*part;ms+=span;
        if(idled>=took || cores*took-idled-ours<took)return;
        full+=span;
        if(!Neither(last) || !Neither(now))return;
        if(Ready(last) && Ready(now))two+=span;
        else if(!Ready(last) && !Ready(now) && starved)third+=span;
        else return;
        step+=(std::min)(inStep,span);
    }
};

// ---- Which items run when ----
// An item starts once what it is after is over (or was not asked for) and nobody running, and nobody ready before it, uses what
// it uses. So the list's order is kept among those that share something, and the rest run side by side.
struct Plan { std::uint32_t uses,after; };       // bits of the shared things; bits of items by their place in the list
enum class Is : std::uint8_t { unwanted,waiting,running,over };
template<class PlanOf> void StartItems(PlanOf&& plan,Is* is,int n) noexcept {
    std::uint32_t open=0,taken=0;
    for(int i=0;i<n;++i)if(is[i]==Is::waiting || is[i]==Is::running){open|=1u<<i;if(is[i]==Is::running)taken|=plan(i).uses;}
    for(int i=0;i<n;++i) {
        if(is[i]!=Is::waiting || (plan(i).after&open))continue;
        if(!(plan(i).uses&taken))is[i]=Is::running;
        taken|=plan(i).uses;                     // also when it could not start: the next that wants it waits behind it
    }
}
inline bool AllOver(const Is* is,int n) noexcept { return std::none_of(is,is+n,[](Is s){return s==Is::waiting || s==Is::running;}); }

}  // namespace autopilot::voxelprobe
