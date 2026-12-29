// How much of a cell there is (src/voxel_forms.h) and what the collision is made of then (src/voxel_core.h Solids): boxes and
// slabs where the model's surfaces are, whatever the cells' lines; what stood on or beside the stock's building stays where it is.
#include "voxel_forms.h"
#include "voxel_core_fixture.h"
#include <array>
#include <cmath>
#include <cstring>
#include <string>

namespace {
using namespace voxeltest;
constexpr std::int32_t M=kUnit;
constexpr double kNear=0.05*kUnit;              // plan §11

using Bricks=std::vector<Brick>;
struct Model {
    std::vector<Triangle> own;
    // Seen from where `out` points; all of a model's faces are wound alike.
    void Quad(Int3 out,Int3 a,Int3 b,Int3 c,Int3 d) {
        const std::int64_t e[3]{b.x-a.x,b.y-a.y,b.z-a.z},f[3]{c.x-a.x,c.y-a.y,c.z-a.z};
        if((e[1]*f[2]-e[2]*f[1])*out.x+(e[2]*f[0]-e[0]*f[2])*out.y+(e[0]*f[1]-e[1]*f[0])*out.z<0)std::swap(b,d);
        own.push_back({a,b,c});own.push_back({a,c,d});
    }
    // The sides of a box, seen from outside; `faces`: x X y Y z Z.
    void Box(Int3 l,Int3 h,const char* faces="xXyYzZ") {
        for(const char* f=faces;*f;++f)switch(*f) {
        case 'x': Quad({-1,0,0},{l.x,l.y,l.z},{l.x,l.y,h.z},{l.x,h.y,h.z},{l.x,h.y,l.z});break;
        case 'X': Quad({1,0,0},{h.x,l.y,l.z},{h.x,h.y,l.z},{h.x,h.y,h.z},{h.x,l.y,h.z});break;
        case 'y': Quad({0,-1,0},{l.x,l.y,l.z},{h.x,l.y,l.z},{h.x,l.y,h.z},{l.x,l.y,h.z});break;
        case 'Y': Quad({0,1,0},{l.x,h.y,l.z},{l.x,h.y,h.z},{h.x,h.y,h.z},{h.x,h.y,l.z});break;
        case 'z': Quad({0,0,-1},{l.x,l.y,l.z},{l.x,h.y,l.z},{h.x,h.y,l.z},{h.x,l.y,l.z});break;
        case 'Z': Quad({0,0,1},{l.x,l.y,h.z},{h.x,l.y,h.z},{h.x,h.y,h.z},{l.x,h.y,h.z});break;
        default: break;
        }
    }
};

// A grid of half metres over the model: solid where a surface is, the inside's within `room` (cells).
Grid Over(const Model& m,Int3 size,Int3 origin,Int3 low={},Int3 high={}) {
    Grid g=Blank(size,{128,128,128},origin);
    for(std::int32_t y=0;y<size.y;++y)for(std::int32_t z=0;z<size.z;++z)for(std::int32_t x=0;x<size.x;++x) {
        const Int3 l{origin.x+x*128,origin.y+y*128,origin.z+z*128};
        for(const Triangle& t:m.own) {          // by bounds: the models are of quads along the axes, or made for this
            const auto meets=[&](std::int32_t a,std::int32_t b,std::int32_t c,std::int32_t from) { return std::min({a,b,c})<from+128 && std::max({a,b,c})>=from; };
            if(!meets(t[0].x,t[1].x,t[2].x,l.x) || !meets(t[0].y,t[1].y,t[2].y,l.y) || !meets(t[0].z,t[1].z,t[2].z,l.z))continue;
            Put(g,{x,y,z},Solid(Material::masonry,y==0));
            break;
        }
        if(!IsSolid(g.At(x,y,z)) && x>=low.x && x<high.x && y>=low.y && y<high.y && z>=low.z && z<high.z)Put(g,{x,y,z},Empty(Void::inside));
    }
    return g;
}
bool Formed(Grid* g,const Model& m) {
    std::vector<unsigned char> known;
    const auto forms=FormsOf(*g,m.own,&known);
    if(forms==nullptr)return false;
    const auto again=FormsKnown(*g,m.own,known.data(),known.size());
    Check(again!=nullptr && again->hash==forms->hash && EncodeForms(*again)==EncodeForms(*forms),"of what is known, the same forms");
    g->formsHash=forms->hash;
    return Attach(g,forms);
}
using V=std::array<double,3>;
double Dot(const V& p,const V& q) { return p[0]*q[0]+p[1]*q[1]+p[2]*q[2]; }
V Cross(const V& p,const V& q) { return {p[1]*q[2]-p[2]*q[1],p[2]*q[0]-p[0]*q[2],p[0]*q[1]-p[1]*q[0]}; }
V Less(const V& p,const V& q) { return {p[0]-q[0],p[1]-q[1],p[2]-q[2]}; }
// A slab as what lies under all of some planes: normal (of length 1) and how far.
struct Prism { std::vector<V> corners;std::vector<std::pair<V,double>> planes;double volume=0; };
Prism PrismOf(const Plate& p,Int3 at) {
    Prism out;
    const V o{double(at.x),double(at.y),double(at.z)};
    for(std::size_t c=0;c<p.corners;++c)out.corners.push_back({o[0]+p.at[c][0],o[1]+p.at[c][1],o[2]+p.at[c][2]});
    V deep{};
    deep[p.axis]=p.depth;
    const std::size_t n=p.corners;
    for(std::size_t c=0;c<n;++c)out.corners.push_back({out.corners[c][0]+deep[0],out.corners[c][1]+deep[1],out.corners[c][2]+deep[2]});
    V middle{};
    for(const V& c:out.corners)for(std::size_t a=0;a<3;++a)middle[a]+=c[a]/static_cast<double>(2*n);
    const auto plane=[&](const V& from,V normal) {
        const double length=std::sqrt(Dot(normal,normal));
        for(double& v:normal)v/=length;
        if(Dot(Less(middle,from),normal)>0)for(double& v:normal)v=-v;
        out.planes.push_back({normal,Dot(from,normal)});
    };
    V across{};
    for(std::size_t c=1;c+1<n;++c) {
        const V some=Cross(Less(out.corners[c],out.corners[0]),Less(out.corners[c+1],out.corners[0]));
        for(std::size_t a=0;a<3;++a)across[a]+=some[a];
    }
    out.volume=std::abs(Dot(across,deep))/2;
    plane(out.corners[0],across);
    plane(out.corners[n],across);
    for(std::size_t c=0;c<n;++c)plane(out.corners[c],Cross(Less(out.corners[(c+1)%n],out.corners[c]),deep));
    return out;
}
struct Solid_ { Bricks boxes;std::vector<Prism> prisms;std::size_t size() const { return boxes.size()+prisms.size(); } };
Solid_ All(const Grid& g) {
    Solid_ out;
    Pieces some;
    const Int3 n=g.Chunks();
    for(ChunkId c=0;c<static_cast<ChunkId>(n.x*n.y*n.z);++c) {
        Check(Solids(g,c,some),"a formed grid has its boxes");
        Check(MakingOf(some)<=kMakingMost,"no more pieces than are made in time");
        out.boxes.insert(out.boxes.end(),some.bricks.begin(),some.bricks.end());
        for(const Slab& s:some.slabs)out.prisms.push_back(PrismOf(g.forms->plates[s.plate],s.at));
    }
    return out;
}
double Volume(const Brick& b) { return static_cast<double>(b.high.x-b.low.x)*(b.high.y-b.low.y)*(b.high.z-b.low.z)/(256.0*256.0*256.0); }
double Volume(const Solid_& all) {
    double v=0;
    for(const Brick& b:all.boxes)v+=Volume(b);
    for(const Prism& p:all.prisms)v+=p.volume/(256.0*256.0*256.0);
    return v;
}
// How far along a way from `at` the first of them is; 1e9: none.
double Meet(const Solid_& all,const V& at,const V& dir) {
    double best=1e9;
    for(const Brick& b:all.boxes) {
        const double low[3]{double(b.low.x),double(b.low.y),double(b.low.z)},high[3]{double(b.high.x),double(b.high.y),double(b.high.z)};
        double from=0,to=1e9;
        for(std::size_t a=0;a<3;++a) {
            if(dir[a]==0){if(at[a]<=low[a] || at[a]>=high[a])from=1e10;continue;}
            const double p=(low[a]-at[a])/dir[a],q=(high[a]-at[a])/dir[a];
            from=std::max(from,std::min(p,q));to=std::min(to,std::max(p,q));
        }
        if(from<to)best=std::min(best,from);
    }
    for(const Prism& s:all.prisms) {
        double from=0,to=1e9;
        for(const auto& [normal,off]:s.planes) {
            const double way=Dot(normal,dir),left=off-Dot(normal,at);
            if(std::abs(way)<1e-9){if(left<0)from=1e10;continue;}
            if(way>0)to=std::min(to,left/way); else from=std::max(from,left/way);
        }
        if(from<to)best=std::min(best,from);
    }
    return best;
}
double Meet(const Model& m,const V& at,const V& dir) {
    double best=1e9;
    for(const Triangle& t:m.own) {
        const V a{double(t[0].x),double(t[0].y),double(t[0].z)},e{t[1].x-a[0],t[1].y-a[1],t[1].z-a[2]},f{t[2].x-a[0],t[2].y-a[1],t[2].z-a[2]};
        const V h=Cross(dir,f);
        const double det=Dot(e,h);
        if(std::abs(det)<1e-9)continue;
        const V s{at[0]-a[0],at[1]-a[1],at[2]-a[2]},q=Cross(s,e);
        const double u=Dot(s,h)/det,v=Dot(dir,q)/det,w=Dot(f,q)/det;
        if(u>=0 && v>=0 && u+v<=1 && w>=0)best=std::min(best,w);
    }
    return best;
}
// How deep a box is in what there is, at most: what a body there would be pushed by.
double Deep(const Solid_& all,const V& low,const V& high) {
    double most=0;
    for(const Brick& b:all.boxes) {
        const double d=std::min({high[0]-b.low.x,b.high.x-low[0],high[1]-b.low.y,b.high.y-low[1],high[2]-b.low.z,b.high.z-low[2]});
        most=std::max(most,d);
    }
    const V middle{(low[0]+high[0])/2,(low[1]+high[1])/2,(low[2]+high[2])/2},half{(high[0]-low[0])/2,(high[1]-low[1])/2,(high[2]-low[2])/2};
    for(const Prism& s:all.prisms) {
        double least=1e9;
        for(const auto& [n,off]:s.planes)least=std::min(least,off-Dot(n,middle)+std::abs(n[0])*half[0]+std::abs(n[1])*half[1]+std::abs(n[2])*half[2]);
        for(std::size_t a=0;a<3;++a) {
            double from=1e9,to=-1e9;
            for(const V& c:s.corners){from=std::min(from,c[a]);to=std::max(to,c[a]);}
            least=std::min({least,high[a]-from,to-low[a]});
        }
        most=std::max(most,least);
    }
    return most;
}

// A house whose faces are nowhere near the cells' lines: 10.3 x 6.4 x 8.2 m, with a parapet 0.2 m thick, a window's recess 0.15 m
// deep, a door 1 m wide and a passage of 1.2 m through it behind.
constexpr Int3 kLow{37,-128,45},kHigh{37+2637,1578,45+2099};
constexpr std::int32_t kDoorX=700,kDoorTop=520;
Model House() {
    Model m;
    const Int3 l=kLow,h=kHigh;
    m.Box(l,h,"xX");
    // the front (z), with the door's opening and the recess
    m.Quad({0,0,-1},{l.x,l.y,l.z},{l.x,h.y,l.z},{kDoorX,h.y,l.z},{kDoorX,l.y,l.z});
    m.Quad({0,0,-1},{kDoorX,kDoorTop,l.z},{kDoorX,h.y,l.z},{kDoorX+M,h.y,l.z},{kDoorX+M,kDoorTop,l.z});
    const Int3 a{1500,700,l.z},b{1900,1100,l.z+38};
    m.Quad({0,0,-1},{kDoorX+M,l.y,l.z},{kDoorX+M,h.y,l.z},{a.x,h.y,l.z},{a.x,l.y,l.z});
    m.Quad({0,0,-1},{b.x,l.y,l.z},{b.x,h.y,l.z},{h.x,h.y,l.z},{h.x,l.y,l.z});
    m.Quad({0,0,-1},{a.x,l.y,l.z},{a.x,a.y,l.z},{b.x,a.y,l.z},{b.x,l.y,l.z});
    m.Quad({0,0,-1},{a.x,b.y,l.z},{a.x,h.y,l.z},{b.x,h.y,l.z},{b.x,b.y,l.z});
    m.Quad({0,0,-1},{a.x,a.y,b.z},{a.x,b.y,b.z},{b.x,b.y,b.z},{b.x,a.y,b.z});
    m.Quad({1,0,0},{a.x,a.y,a.z},{a.x,b.y,a.z},{a.x,b.y,b.z},{a.x,a.y,b.z});
    m.Quad({-1,0,0},{b.x,a.y,a.z},{b.x,a.y,b.z},{b.x,b.y,b.z},{b.x,b.y,a.z});
    m.Quad({0,1,0},{a.x,a.y,a.z},{a.x,a.y,b.z},{b.x,a.y,b.z},{b.x,a.y,a.z});
    m.Quad({0,-1,0},{a.x,b.y,a.z},{b.x,b.y,a.z},{b.x,b.y,b.z},{a.x,b.y,b.z});
    // the back, with the passage's end, and the passage's sides and ceiling
    m.Quad({0,0,1},{l.x,l.y,h.z},{kDoorX,l.y,h.z},{kDoorX,h.y,h.z},{l.x,h.y,h.z});
    m.Quad({0,0,1},{kDoorX,kDoorTop,h.z},{kDoorX+M,kDoorTop,h.z},{kDoorX+M,h.y,h.z},{kDoorX,h.y,h.z});
    m.Quad({0,0,1},{kDoorX+M,l.y,h.z},{h.x,l.y,h.z},{h.x,h.y,h.z},{kDoorX+M,h.y,h.z});
    m.Quad({1,0,0},{kDoorX,l.y,l.z},{kDoorX,kDoorTop,l.z},{kDoorX,kDoorTop,h.z},{kDoorX,l.y,h.z});
    m.Quad({-1,0,0},{kDoorX+M,l.y,l.z},{kDoorX+M,l.y,h.z},{kDoorX+M,kDoorTop,h.z},{kDoorX+M,kDoorTop,l.z});
    m.Quad({0,-1,0},{kDoorX,kDoorTop,l.z},{kDoorX+M,kDoorTop,l.z},{kDoorX+M,kDoorTop,h.z},{kDoorX,kDoorTop,h.z});
    // the roof 0.7 m under the parapet's top
    const std::int32_t roof=h.y-180,t=51;
    m.Quad({0,1,0},{l.x+t,roof,l.z+t},{l.x+t,roof,h.z-t},{h.x-t,roof,h.z-t},{h.x-t,roof,l.z+t});
    const Int3 il{l.x+t,roof,l.z+t},ih{h.x-t,h.y,h.z-t};
    m.Quad({1,0,0},{il.x,roof,il.z},{il.x,h.y,il.z},{il.x,h.y,ih.z},{il.x,roof,ih.z});
    m.Quad({-1,0,0},{ih.x,roof,il.z},{ih.x,roof,ih.z},{ih.x,h.y,ih.z},{ih.x,h.y,il.z});
    m.Quad({0,0,1},{il.x,roof,il.z},{ih.x,roof,il.z},{ih.x,h.y,il.z},{il.x,h.y,il.z});
    m.Quad({0,0,-1},{il.x,roof,ih.z},{il.x,h.y,ih.z},{ih.x,h.y,ih.z},{ih.x,roof,ih.z});
    m.Quad({0,1,0},{l.x,h.y,l.z},{l.x,h.y,h.z},{il.x,h.y,h.z},{il.x,h.y,l.z});
    m.Quad({0,1,0},{ih.x,h.y,l.z},{ih.x,h.y,h.z},{h.x,h.y,h.z},{h.x,h.y,l.z});
    m.Quad({0,1,0},{il.x,h.y,l.z},{il.x,h.y,il.z},{ih.x,h.y,il.z},{ih.x,h.y,l.z});
    m.Quad({0,1,0},{il.x,h.y,ih.z},{il.x,h.y,h.z},{ih.x,h.y,h.z},{ih.x,h.y,ih.z});
    return m;
}
Grid HouseGrid(const Model& m) {
    Grid g=Over(m,{26,16,22},{-256,-128,-256});
    // The rooms: what is within the walls and not the passage.
    for(std::int32_t y=0;y<16;++y)for(std::int32_t z=0;z<22;++z)for(std::int32_t x=0;x<26;++x) {
        const Int3 c=Centre(g,{x,y,z});
        if(IsSolid(g.At(x,y,z)) || c.x<kLow.x || c.x>kHigh.x || c.z<kLow.z || c.z>kHigh.z || c.y<kLow.y || c.y>kHigh.y-180)continue;
        if(c.x>kDoorX && c.x<kDoorX+M && c.y<kDoorTop)continue;
        Put(g,{x,y,z},Empty(Void::inside));
    }
    return g;
}

void AsDrawn(const Grid& g,const Model& m) {
    const Solid_ all=All(g);
    Rng rng{1223};
    int hits=0;
    double most=0;
    const V directions[]{{0,-1,0},{1,0,0},{-1,0,0},{0,0,1},{0,0,-1}};
    for(const V& d:directions)for(int k=0;k<4000;++k) {
        V at;
        for(std::size_t a=0;a<3;++a) {
            const std::int32_t low=a==0 ? kLow.x : a==1 ? 0 : kLow.z,high=a==0 ? kHigh.x : a==1 ? kHigh.y : kHigh.z;
            at[a]=d[a]!=0 ? (d[a]>0 ? low-200.0 : high+200.0) : low+rng.Below(high-low)+0.5;
        }
        const double want=Meet(m,at,d),got=Meet(all,at,d);
        if(want>1e8)continue;
        ++hits;
        // An edge is where the surfaces are a box to 1/256 m; beside one the way may take the other side of it.
        const auto beside=[&] {
            for(std::size_t a=0;a<3;++a)if(d[a]==0)for(const double s:{-13.0,13.0}) {
                V p=at;
                p[a]+=s;
                if(std::abs(Meet(m,p,d)-want)>kNear)return true;
            }
            return false;
        };
        if(std::abs(got-want)>kNear && !beside())most=std::max(most,std::abs(got-want));
    }
    std::printf("voxel_forms: %d ways to the house, the boxes %.1f mm off at most, %zu of them\n",hits,most*1000/kUnit,all.size());
    Check(hits>15000 && most<=kNear,"a flat place is met with where it is drawn");
}

// Nothing gets in between two boxes: ways at every slant, and a person 0.6 m wide.
void NoGaps(const Grid& g,const Model& m) {
    const Solid_ all=All(g);
    Rng rng{99};
    int through=0,ways=0;
    for(int k=0;k<20000;++k) {
        const V to{kLow.x+20.0+rng.Below(kHigh.x-kLow.x-40),50.0+rng.Below(1200),kLow.z+20.0+rng.Below(kHigh.z-kLow.z-40)};
        const double turn=rng.Below(6283)/1000.0,up=(rng.Below(1200)-200)/1000.0;
        const V at{to[0]+6000*std::cos(turn),to[1]+6000*up,to[2]+6000*std::sin(turn)},d{to[0]-at[0],to[1]-at[1],to[2]-at[2]};
        const double want=Meet(m,at,d);
        if(want>1)continue;
        ++ways;
        const double length=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
        if((Meet(all,at,d)-want)*length>4*kSheet)++through;           // past the surface by more than a sheet at a slant
    }
    std::printf("voxel_forms: %d slanting shots, %d went further than the wall\n",ways,through);
    Check(ways>10000 && through*1000<=ways,"no shot gets in between two boxes");       // a graze of an edge within 1/20 m
    int in=0;
    for(double y=0;y<1000;y+=40)for(double s=kLow.x+80.0;s<kHigh.x-80;s+=20) {
        if(s>kDoorX-90 && s<kDoorX+M+90 && y<kDoorTop)continue;
        const double z=kLow.z+100.0;            // 0.3 m each way about a place behind the front: held by it
        if(Deep(all,{s-77,y,z-77},{s+77,y+460,z+77})<=0)++in;
    }
    Check(in==0,"nobody stands in the wall");
}

void Openings(const Grid& g) {
    const Solid_ all=All(g);
    double low=-1e9,high=1e9,top=1e9;
    for(double z=kLow.z+8.0;z<kHigh.z;z+=16)for(double y=8;y<kDoorTop-20;y+=16) {
        const V mid{kDoorX+M/2.0,y,z};
        low=std::max(low,-Meet(all,mid,{-1,0,0}));
        high=std::min(high,Meet(all,mid,{1,0,0}));
        top=std::min(top,y+Meet(all,mid,{0,1,0}));
    }
    std::printf("voxel_forms: the passage is %.3f m wide of 1.000, %.3f high of %.3f\n",(high-low)/kUnit,top/kUnit,kDoorTop/256.0);
    Check(high-low>=M-1 && top>=kDoorTop-kNear,"a passage is as wide and as high as it is drawn");
    Check(Deep(all,{kDoorX+M/2.0-77,0,kLow.z-100.0},{kDoorX+M/2.0+77,460,kHigh.z+100.0})<=0,"a person 0.6 m wide goes through");
}

// Whoever stood on the stock's building or against it when the voxels took over is not moved: the stock's surfaces are the model's.
void Takeover(const Grid& g) {
    const Solid_ all=All(g);
    const Grid cells=[&] { Grid c=g;c.formsHash=0;c.forms=nullptr;return c; }();
    const Solid_ whole=All(cells);
    double most=0,before=0;
    const auto stands=[&](const V& low,const V& high) { most=std::max(most,Deep(all,low,high));before=std::max(before,Deep(whole,low,high)); };
    const double roof=kHigh.y-180,t=51;
    for(double x=kLow.x+t;x<kHigh.x-t-154;x+=37)for(double z=kLow.z+t;z<kHigh.z-t-154;z+=41)stands({x,roof,z},{x+154,roof+460,z+154});     // on the roof, up to the parapet
    for(double x=kLow.x;x<kHigh.x-154;x+=29) {
        stands({x,0,kLow.z-154.0},{x+154,460,double(kLow.z)});                                                   // his back to the front
        stands({x,0,double(kHigh.z)},{x+154,460,kHigh.z+154.0});
    }
    for(double z=kLow.z;z<kHigh.z-154;z+=29)stands({kLow.x-154.0,0,z},{double(kLow.x),460,z+154});
    stands({kHigh.x+0.0,30,200},{kHigh.x+3*256.0,700,200+7*256.0});                                             // a tank against the side
    for(double x=kLow.x;x<kHigh.x;x+=31)stands({x,double(kHigh.y),kLow.z+0.0},{x+51,kHigh.y+460.0,kLow.z+51.0});  // on the parapet
    std::printf("voxel_forms: at the takeover a body is %.3f m in the boxes at most (as whole cells: %.3f)\n",most/kUnit,before/kUnit);
    Check(before>kNear,"whole cells would push it: the case is one");
    Check(most<=kNear,"nobody is pushed by the takeover");
}

// A roof that lies askew: where it is drawn, whichever way one comes to it.
Grid Slope() {
    Model m;
    const std::int32_t w=2048,d=1300,rise=700,eaves=640;
    m.Quad({0,1,0},{0,eaves,0},{0,eaves,d},{w,eaves+rise,d},{w,eaves+rise,0});
    m.Quad({-1,0,0},{0,0,0},{0,0,d},{0,eaves,d},{0,eaves,0});
    m.Quad({1,0,0},{w,0,0},{w,eaves+rise,0},{w,eaves+rise,d},{w,0,d});
    for(const std::int32_t z:{0,d}) {
        Triangle a{Int3{0,0,z},Int3{w,0,z},Int3{w,eaves+rise,z}},b{Int3{0,0,z},Int3{w,eaves+rise,z},Int3{0,eaves,z}};
        if(z==0){std::swap(a[1],a[2]);std::swap(b[1],b[2]);}      // seen from outside
        m.own.push_back(a);m.own.push_back(b);
    }
    Grid g=Blank({20,14,15},{128,128,128},{-256,0,-256});
    for(std::int32_t y=0;y<14;++y)for(std::int32_t z=0;z<15;++z)for(std::int32_t x=0;x<20;++x) {
        const Int3 l{g.origin.x+x*128,y*128,g.origin.z+z*128};
        const auto top=[&](std::int32_t at) { return eaves+rise*std::clamp(at,0,w)/w; };
        if(l.x+128<=0 || l.x>w || l.z+128<=0 || l.z>d || l.y>top(l.x+128))continue;
        const bool shell=l.x<=0 || l.x+128>w || l.z<=0 || l.z+128>d || l.y+128>=top(l.x);
        Put(g,{x,y,z},shell ? Solid(Material::masonry,y==0) : Empty(Void::inside));
    }
    Check(Formed(&g,m),"a slope's forms");
    const Solid_ all=All(g);
    double over=-1e9,under=-1e9;
    for(std::int32_t x=30;x<w-30;x+=7)for(std::int32_t z=30;z<d-30;z+=61) {
        const double drawn=eaves+static_cast<double>(rise)*x/w,got=3000-Meet(all,{x+0.5,3000,z+0.5},{0,-1,0});
        over=std::max(over,got-drawn);under=std::max(under,drawn-got);
    }
    std::printf("voxel_forms: a roof of 19 degrees: at most %.3f m over it, %.3f under\n",over/kUnit,under/kUnit);
    Check(over<=kNear && under<=kNear,"a slope is where it is drawn");
    Check(!all.prisms.empty() && all.size()<2500,"of slabs, not of steps");
    double mass=0;
    for(const Brick& b:all.boxes)mass+=Volume(b);
    Check(mass<Volume(all) && std::abs(MassOf(g).kg-10.0*StrengthOf(Material::masonry).density*Volume(all))<=0.01*MassOf(g).kg,"slabs weigh something too");
    return g;
}

// A round tower with a cone on it: no face of the wall is along the cells' axes.
void Tower() {
    constexpr int kSides=24;
    Model m;
    std::array<Int3,kSides> ring{};
    const std::int32_t high=1500,tip=2100,r=900;
    for(int k=0;k<kSides;++k) {
        const double turn=(k+0.3)*6.283185307179586/kSides;
        ring[static_cast<std::size_t>(k)]={static_cast<std::int32_t>(std::lround(r*std::cos(turn))),0,static_cast<std::int32_t>(std::lround(r*std::sin(turn)))};
    }
    for(std::size_t k=0;k<kSides;++k) {
        const Int3 a=ring[k],b=ring[(k+1)%kSides];
        m.Quad({a.x+b.x,0,a.z+b.z},a,b,{b.x,high,b.z},{a.x,high,a.z});
        m.own.push_back({Int3{b.x,high,b.z},Int3{a.x,high,a.z},Int3{0,tip,0}});
    }
    Grid g=Blank({18,18,18},{128,128,128},{-1152,0,-1152});
    const auto in=[&](Int3 p) {
        const double far_=std::sqrt(double(p.x)*p.x+double(p.z)*p.z);
        return p.y<=high ? far_<r : far_*(tip-high)<r*double(tip-p.y);
    };
    for(std::int32_t y=0;y<18;++y)for(std::int32_t z=0;z<18;++z)for(std::int32_t x=0;x<18;++x) {
        int some=0;
        for(int k=0;k<125;++k)some+=in({-1152+x*128+k%5*32,y*128+k/25*32,-1152+z*128+k/5%5*32});
        if(some==125)Put(g,{x,y,z},Empty(Void::inside)); else if(some>0)Put(g,{x,y,z},Solid(Material::masonry,y==0));
    }
    Check(Formed(&g,m),"a tower's forms");
    const Solid_ all=All(g);
    Rng rng{5};
    int ways=0,far_=0;
    double most=0;
    for(int k=0;k<6000;++k) {
        const bool down=k%3==0;
        const double turn=rng.Below(6283)/1000.0;
        const V at=down ? V{rng.Below(1700)-850+0.5,4000,rng.Below(1700)-850+0.5} : V{3000*std::cos(turn),30.0+rng.Below(1400)+0.5,3000*std::sin(turn)};
        const V dir=down ? V{0,-1,0} : V{-std::cos(turn),0,-std::sin(turn)};
        const double want=Meet(m,at,dir),got=Meet(all,at,dir);
        if(want>1e8)continue;
        ++ways;
        const double off=std::abs(got-want);
        if(off>kNear)++far_; else most=std::max(most,off);
    }
    std::printf("voxel_forms: %d ways to the round tower, %d of them over 0.05 m off (one %.3f), %zu pieces\n",ways,far_,most/kUnit,all.size());
    Check(ways>5000 && far_*1000<=ways,"a round wall is where it is drawn");
}

// Slabs with four square corners as boxes that lie askew: the same place.
void Leans(const Grid& g) {
    int some=0,none=0;
    double most=0;
    for(const Plate& p:g.forms->plates) {
        Leaning l;
        if(!Lean(p,&l)){++none;continue;}
        ++some;
        const Prism s=PrismOf(p,{});
        for(int k=0;k<8;++k) {                  // the box's surface: no corner further than rounding and the shear of the depth
            V c{};
            for(std::size_t a=0;a<3;++a)c[a]=l.middle[a]+(k&1 ? 1 : -1)*l.half[0]*l.axes[0][a]+(k&2 ? 1 : -1)*l.half[1]*l.axes[1][a]+(k&4 ? 1 : -1)*l.half[2]*l.axes[2][a];
            double near=1e9;
            for(const V& q:s.corners)near=std::min(near,std::sqrt(Dot(Less(c,q),Less(c,q))));
            most=std::max(most,near);
        }
    }
    Check(some>0 && most<=kSheet,"a slab with square corners is a box");
    Plate skew;
    skew.axis=1;skew.corners=4;skew.depth=-kSheet;
    const std::int16_t at[4][3]{{0,0,0},{100,20,0},{130,20,100},{30,0,100}};
    std::memcpy(skew.at,at,sizeof at);
    Leaning l;
    Check(!Lean(skew,&l),"one without is none");
}

// A chunk that takes too long to make: no forms, and so no building of voxels.
void Many() {
    const auto formed=[](std::int32_t pitch) {
        Model m;
        for(std::int32_t y=0;y+14<=2048;y+=pitch)for(std::int32_t z=0;z+14<=2048;z+=pitch)m.Box({60,y,z},{100,y+14,z+14});
        Grid g=Over(m,{3,16,16},{0,0,0});
        const bool ok=Formed(&g,m);
        if(ok)std::printf("voxel_forms: %zu teeth in a chunk, %zu pieces\n",m.own.size()/12,All(g).size());
        return ok;
    };
    Check(formed(45) && !formed(30),"a chunk that is made in time, one that is not");
}

// Too much for a chunk if followed to the last rib: three walls of corrugated iron, 10/256 m deep. In time all the same, and the
// ribs' height off at most.
void Ribs() {
    Model m;
    constexpr std::int32_t kPitch=84;
    for(std::int32_t x=64;x<1200;x+=400)for(std::int32_t z=0;z+kPitch<=2048;z+=kPitch) {
        const std::int32_t at[5]{z,z+42,z+54,z+72,z+kPitch},off[5]{0,0,10,10,0};
        for(int k=0;k<4;++k) {
            m.Quad({1,0,0},{x+200+off[k],0,at[k]},{x+200+off[k],2048,at[k]},{x+200+off[k+1],2048,at[k+1]},{x+200+off[k+1],0,at[k+1]});
            m.Quad({-1,0,0},{x-off[k],0,at[k]},{x-off[k],2048,at[k]},{x-off[k+1],2048,at[k+1]},{x-off[k+1],0,at[k+1]});
        }
    }
    Grid g=Over(m,{14,16,16},{0,0,0});
    Check(Formed(&g,m),"walls of ribs are made in time");
    if(!g.Formed() || g.forms==nullptr)return;
    const Solid_ all=All(g);
    double most=0;
    for(double y=3.5;y<2040;y+=337)for(double z=3.5;z<2010;z+=9)
        for(const double way:{-1.,1.})most=std::max(most,std::abs(Meet(all,{600-900*way,y,z},{way,0,0})-Meet(m,{600-900*way,y,z},{way,0,0})));
    std::printf("voxel_forms: ribs %.3f m off at most, %zu pieces\n",most/kUnit,all.boxes.size()+all.prisms.size());
    Check(most<=kNear,"no further off than anything else");
}

// A sheet that is seen from both sides (a sign, a fence) is there, and thin; a cell the model shows nothing of is not.
void Thin() {
    Model m;
    m.Quad({0,0,-1},{100,0,60},{100,900,60},{1500,900,60},{1500,0,60});
    Grid g=Over(m,{16,9,3},{0,0,-128});
    Put(g,{14,1,1},Solid(Material::concrete));
    Check(Formed(&g,m),"a sheet's forms");
    const Solid_ all=All(g);
    double thick=0;
    for(double x=110;x<1490;x+=13)for(double y=5;y<890;y+=17) {
        const double from=Meet(all,{x,y,-400},{0,0,1})-400,to=400-Meet(all,{x,y,400},{0,0,-1});
        if(from>1e8 || from>60 || to<60){Check(false,"a hole in a sheet");return;}
        thick=std::max(thick,to-from);
    }
    Check(thick<=kNear+1,"a sheet is thin");
    Check(Meet(all,{14*128+64.0,192,-400},{0,0,1})>1e8,"what nobody sees is not in the way");
    Check(g.forms->Of({14,1,1})>=0,"it has a form all the same: an empty one");
}

// A balcony's rail: more bars in a cell than it is divided for, or bars that are drawn as thin as paper. Each stops a shot, none of the
// gaps does, nobody goes through or falls past it, and what held it takes it along. `how` its cells are: matter, air, a room.
void Rail(std::int32_t wide,std::int32_t deep,std::int32_t pitch,int how) {
    constexpr std::int32_t from=600,floor=51,top=220,rail=12,end=1280;
    Model m;
    m.Box({0,-100,0},{end,floor,700});
    m.Box({0,top-rail,from-2},{end,top,from+20});
    std::vector<std::int32_t> bars;
    for(std::int32_t x=20;x+wide<end-20;x+=pitch) {
        bars.push_back(x);
        m.Box({x,floor,from+4},{x+wide,top-rail,from+4+deep},deep ? "xXzZ" : "zZ");
    }
    Grid g=Over(m,{11,4,8},{-64,-128,-128});
    if(how)for(std::int32_t x=0;x<11;++x)for(std::int32_t z=0;z<8;++z)if(IsSolid(g.At(x,2,z)))Put(g,{x,2,z},Empty(how==1 ? Void::outside : Void::inside));
    const std::string name=" (rail "+std::to_string(wide)+" "+std::to_string(deep)+" "+std::to_string(how)+")";
    const auto say=[&](bool ok,const char* what) { Check(ok,(what+name).c_str()); };
    if(!Formed(&g,m)){say(false,"its forms");return;}
    const Solid_ all=All(g);
    const auto shot=[](const Solid_& at,double x,double y) { return Meet(at,{x,y,1000},{0,0,-1})<1000-550; };
    int missed=0,stopped=0;
    for(const std::int32_t x:bars)for(double y=floor+15.0;y<top-rail-4;y+=9) {
        missed+=!shot(all,x+wide/2.0,y);
        stopped+=x+pitch<end-20 && shot(all,x+wide+(pitch-wide)/2.0,y);
    }
    say(missed==0,"a bar stops a shot");
    say(stopped==0,"what goes between two bars goes on");
    int past=0,fell=0;
    for(double x=100;x<end-100;x+=17) {
        past+=Deep(all,{x-77,floor+20.0,from-60.0},{x+77,floor+460.0,from+94.0})<=0;                  // a person, in its way
        fell+=std::abs(400-Meet(all,{x,400,from+9.0},{0,-1,0})-top)>kNear;                              // on the hand rail
    }
    say(past==0,"nobody goes through a rail");
    say(fell==0,"whoever climbs it stands on it");
    // Away with a cell of the floor and what is over it: no bar is left in the air; the piece has them.
    std::vector<std::uint32_t> cells;
    for(std::uint32_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i]) && static_cast<std::int32_t>(i)%g.size.x>=6)cells.push_back(i);
    Grid rest=g;
    const Grid piece=Extract(rest,cells,nullptr);
    const Solid_ left=All(rest),gone=All(piece);
    int stays=0,lost=0;
    for(const std::int32_t x:bars)if(x>6*128-64+24)for(double y=floor+15.0;y<top-rail-4;y+=9){stays+=shot(left,x+wide/2.0,y);lost+=!shot(gone,x+wide/2.0,y);}
    say(stays==0,"nothing is met where the balcony has gone");
    say(lost==0,"the piece took its rail along");
}

// A gallery under a roof, its parapet drawn from outside alone, a column of the inside's beside it that no surface shows: one sees both
// at a slant only. Neither is in the way of who is there.
void Gallery() {
    Model m;
    m.Box({10,-100,10},{1400,51,900});
    m.Quad({0,0,-1},{10,51,10},{10,300,10},{1400,300,10},{1400,51,10});
    m.Box({10,620,10},{1400,700,900});
    m.Quad({0,0,-1},{10,51,700},{10,620,700},{1400,620,700},{1400,51,700});
    // Closed at both ends: no straight way in gets lower than the parapet's top.
    m.Quad({-1,0,0},{10,51,10},{10,51,700},{10,620,700},{10,620,10});
    m.Quad({1,0,0},{1400,51,10},{1400,620,10},{1400,620,700},{1400,51,700});
    Grid g=Over(m,{12,7,9},{0,-128,-128});
    for(const std::int32_t y:{2,3})Put(g,{5,y,4},Solid(Material::concrete));
    Check(Formed(&g,m),"a gallery's forms");
    const Solid_ all=All(g);
    double most=0;
    for(double x=140;x<1260;x+=23)for(double z=40;z<128;z+=11)most=std::max(most,500-Meet(all,{x,500,z},{0,-1,0})-51);
    std::printf("voxel_forms: behind a parapet one stands %.3f m over the floor at most\n",most/kUnit);
    Check(most<=kNear,"a parapet drawn from one side is as thin as it is drawn");
    for(const double y:{160.,220.})Check(Meet(all,{5*128+64.0,y,128.0+64},{0,0,1})>=700-128-64-kNear,"no column stands where none is drawn");
    Check(Meet(all,{700,200,-300},{0,0,1})<=310+kNear,"the parapet itself is there");
}

// A slit in a roof 4 cm wide, between the lines and the places one is looked for at, and below it matter that no surface shows: one
// sees through to the floor.
void Slit() {
    Model m;
    m.Box({10,-100,10},{1400,51,900});
    m.Box({10,620,10},{1400,636,292});
    m.Box({10,620,303},{1400,636,900});
    for(const std::int32_t z:{10,840})m.Box({10,51,z},{1400,620,z+60});
    for(const std::int32_t x:{10,1340})m.Box({x,51,10},{x+60,700,900});
    Grid g=Over(m,{12,7,9},{0,-128,-128},{1,1,1},{11,5,7});
    Put(g,{5,4,3},Solid(Material::concrete));
    Check(Formed(&g,m),"a slit's forms");
    Check(std::abs(Meet(All(g),{5*128+64.0,600,298.5},{0,-1,0})-(600-51))<=kNear,"nothing stands under a slit where none is drawn");
}

// What holds a ruin's piece up, out in the open where the model shows nothing: no way straight in or at a slant gets there past the
// ruin round it, but one can walk up to it. It is not in the way.
void Tie() {
    Model m;
    m.Box({10,-100,10},{1400,51,1400});
    m.Box({10,620,10},{1400,700,1400});
    for(const std::int32_t x:{10,1340}) { m.Box({x,51,10},{x+60,620,1400});m.Box({10,51,x},{1400,620,x+60}); }
    // A lamp in each cell round it: with the way past it as open as before.
    for(std::size_t axis=0;axis<3;++axis)for(const std::int32_t by:{-128,128}) {
        std::array<std::int32_t,3> at{5*128+64,3*128-128+64,5*128-128+64};
        at[axis]+=by;
        m.Box({at[0]+30,at[1]+30,at[2]+30},{at[0]+40,at[1]+40,at[2]+40});
    }
    Grid g=Over(m,{12,7,12},{0,-128,-128});
    for(std::int32_t y=2;y<5;++y)for(std::int32_t z=3;z<9;++z)for(std::int32_t x=3;x<8;++x)Put(g,{x,y,z},Empty(Void::outside));
    Put(g,{5,3,5},Solid(Material::girder));
    Check(Formed(&g,m),"a tie's forms");
    Check(Meet(All(g),{3*128+64.0,2*128+64.0,4*128+64.0},{1,0,0})>1300-448,"nothing stands in the open where none is drawn");
}

// A roof of one sheet over rooms that others see into, a corner of it a hair higher: it goes on past the seam of its triangles.
void Roof() {
    Model m;
    const Int3 low{-1370,26,-1650},far_{1220,26,1100},left{-1370,26,1100},high{1220,29,-1650};
    m.own.push_back({low,left,far_});m.own.push_back({low,far_,high});
    const Int3 origin{-1408,-128,-1664};
    Grid g=Over(m,{21,4,22},origin);
    Check(Formed(&g,m),"a sheet's forms, its corner bent");
    const Solid_ all=All(g);
    std::size_t holes=0;
    for(double x=-1360.5;x<1210;x+=11)for(double z=-1640.5;z<1090;z+=11)holes+=Meet(all,{x,600,z},{0,-1,0})>600;
    Check(holes==0,"no hole in a sheet beside the seam of its triangles");
}

// Half of a square: no more of it than was drawn. Cut where a cell ends a hair before its tip, it has four corners; between two cells of
// matter, both touch it (city, 9th run: 0.2 m of nothing beside a gable stopped what flew there).
void Gable(std::int32_t x,std::int32_t tip) {
    Model m;
    m.own.push_back({Int3{x,28,28},Int3{x,100,28},Int3{x,28,tip}});
    Grid g=Over(m,{2,2,2},{0,0,0});
    if(x==128)for(const Int3 c:{Int3{0,0,0},Int3{0,0,1}})Put(g,c,Solid(Material::masonry));
    Check(Formed(&g,m),"a gable's forms");
    const Solid_ all=All(g);
    double past=0;
    for(double y=28.5;y<128;y+=3)for(double z=28.5;z<128;z+=3) {
        const double over=((y-28)/72+(z-28)/(tip-28)-1)/std::hypot(1/72.,1./(tip-28));      // from the slanting side
        const bool met=Meet(all,{-400,y,z},{1,0,0})<1e8;
        if(met)past=std::max(past,over);
        if(!met && over<-2){Check(false,"a hole in a gable");return;}
    }
    std::printf("voxel_forms: a gable goes %.3f m past its edge\n",past/kUnit);
    Check(past<=kNear,"a gable is a triangle, not the square round it");
}

void Shared(const Grid& g) {
    const std::vector<unsigned char> bytes=EncodeForms(*g.forms);
    const auto back=DecodeForms(bytes.data(),bytes.size());
    Check(back!=nullptr && back->hash==g.formsHash && EncodeForms(*back)==bytes,"forms through their bytes");
    for(std::size_t n=0;n<bytes.size();n+=1+n/40)if(DecodeForms(bytes.data(),n)!=nullptr){Check(false,"forms cut short");break;}
    for(std::size_t i=0;i<bytes.size();i+=1+i/200)for(const int x:{1,64,128,255}) {
        auto bad=bytes;
        bad[i]=static_cast<unsigned char>(bad[i]^x);
        const auto f=DecodeForms(bad.data(),bad.size());
        if(f!=nullptr && (f->hash==g.formsHash || EncodeForms(*f)!=bad)){Check(false,"spoilt forms pass for others");break;}
    }
    // Over the net: the grid alone, and the machine that gets it has its own data of the building, or others.
    const auto sent=Encode(g);
    Grid there;
    Check(Decode(sent.data(),sent.size(),&there) && there.formsHash==g.formsHash && !there.Formed(),"a grid names its forms");
    Pieces none{{{{0,0,0},{1,1,1}}},{Slab{}}};
    Check(!Solids(there,0,none) && none.bricks.empty() && none.slabs.empty() && MassOf(there).kg==0,"nothing is made of a grid without them");
    Model other;
    other.Box({0,0,0},{1000,1000,1000});
    Grid differs=Over(other,{10,10,10},{-128,-128,-128});
    Check(Formed(&differs,other) && !Attach(&there,differs.forms) && !Attach(&there,nullptr) && !there.Formed(),"others are refused");
    Check(Attach(&there,back) && there.Formed() && HashOf(there,{})==HashOf(g,{}),"its own are taken");
    Grid plain=Blank({4,4,4});
    Check(!Attach(&plain,back) && Attach(&plain,nullptr) && plain.Formed(),"a grid that names none takes none");
    Grid unlike=g;
    unlike.formsHash^=1;
    Check(HashOf(unlike,{})!=HashOf(g,{}),"other data, another hash: not the same building");
}

// What is dug out goes with its form, what stays keeps its own; what falls off takes its part of the boxes and of the mass along.
void Damaged(const Grid& g) {
    const Solid_ all=All(g);
    const double density=10.0*StrengthOf(Material::masonry).density;
    const auto near=[](double a,double b) { return std::abs(a-b)<=1e-9*std::max(1.0,std::abs(b)); };
    const Mass whole=MassOf(g);
    Check(whole.kg>0 && near(whole.kg,density*Volume(all)),"a building weighs what its boxes do");
    double moment=0;
    for(const Brick& b:all.boxes)moment+=density*Volume(b)*(b.low.y+b.high.y)/512.0;
    Check(near(whole.centre[1],moment/whole.kg),"and its centre is theirs");

    Grid upper=g,rest=g,piece;                  // the upper half off
    std::vector<std::uint32_t> cells;
    for(std::uint32_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i]) && static_cast<std::int32_t>(i)/(g.size.x*g.size.z)>=7)cells.push_back(i);
    piece=Extract(rest,cells,nullptr);
    Check(piece.Formed() && piece.forms==g.forms,"a piece shares the building's forms");
    const Solid_ left=All(rest),gone=All(piece);
    Check(near(Volume(left)+Volume(gone),Volume(all)),"in two, no more and no less");
    Check(near(MassOf(rest).kg+MassOf(piece).kg,whole.kg),"nor in mass");
    double most=0;
    for(double x=kLow.x+60.0;x<kHigh.x-60;x+=71)for(double z=kLow.z+60.0;z<kHigh.z-60;z+=67)
        most=std::max(most,std::abs(Meet(gone,{x+0.5,4000,z+0.5},{0,-1,0})-Meet(all,{x+0.5,4000,z+0.5},{0,-1,0})));
    Check(most==0,"the piece's roof is where it was");
    const auto bytes=Encode(piece);
    Grid sent;
    Check(Decode(bytes.data(),bytes.size(),&sent) && sent.formsAt==piece.formsAt && Attach(&sent,g.forms) && Volume(All(sent))==Volume(gone),"a piece through its bytes");

    Grid rubble=g;                              // rubble is whole, whatever stood there
    Int3 at{};
    for(std::int32_t x=0;x<g.size.x;++x)if(g.forms->Of({x,5,4})>=0 && IsSolid(g.At(x,5,4)))at={x,5,4};
    Put(rubble,at,Solid(Material::rubble));
    const double cell=0.125;
    double was=0;
    const auto form=static_cast<std::size_t>(g.forms->Of(at));
    for(std::uint32_t k=g.forms->first[form];k<g.forms->first[form+1];++k) {
        const Part& p=g.forms->parts[k];
        was+=static_cast<double>(p.high[0]-p.low[0])*(p.high[1]-p.low[1])*(p.high[2]-p.low[2])/(256.0*256.0*256.0);
    }
    Check(at.y==5 && near(Volume(All(rubble)),Volume(all)-was+cell),"rubble fills its cell");
}

void Same(const Model& m,const Grid& g) {
    Model turned=m;                             // the triangles' order and their first corner do not matter
    std::reverse(turned.own.begin(),turned.own.end());
    for(Triangle& t:turned.own)std::rotate(t.begin(),t.begin()+1,t.end());
    Grid again=g;
    again.formsHash=0;again.forms=nullptr;
    Check(Formed(&again,turned) && again.formsHash==g.formsHash,"the same surfaces, the same forms");
    Grid far_=g;
    far_.formsHash=0;far_.forms=nullptr;
    Model off;
    off.own.push_back({Int3{0,0,0},Int3{1<<19,0,0},Int3{0,1,1}});
    Check(FormsOf(far_,off.own)==nullptr,"a corner too far away");
}
// What was found out about one building is of no other, nor of this one with a surface less; nor is any of it cut short or altered believed.
void Known(const Model& m,const Grid& g) {
    Grid bare=g;
    bare.formsHash=0;bare.forms=nullptr;
    std::vector<unsigned char> known;
    Check(FormsOf(bare,m.own,&known)!=nullptr && known.size()>13,"what is known of the house");
    Model less=m;
    less.own.resize(less.own.size()-6);
    Check(FormsKnown(bare,less.own,known.data(),known.size())==nullptr,"it is of these surfaces alone");
    int believed=0;
    for(std::size_t n=0;n<known.size();++n)believed+=FormsKnown(bare,m.own,known.data(),n)!=nullptr;
    Check(believed==0,"cut short");
    for(std::size_t at=0;at<known.size();at+=1+at/40)for(const int by:{0x01,0x80,0xFF}) {
        std::vector<unsigned char> other=known;
        other[at]=static_cast<unsigned char>(other[at]^by);
        const auto forms=FormsKnown(bare,m.own,other.data(),other.size());
        believed+=forms!=nullptr && forms->hash!=g.formsHash;           // another way to the same forms is as good
    }
    Check(believed==0,"nor altered");
}
}  // namespace

int main() {
    const Model m=House();
    Grid g=HouseGrid(m);
    Check(Formed(&g,m),"the house's forms");
    if(!g.Formed() || g.forms==nullptr)return Done("voxel_forms");
    AsDrawn(g,m);
    NoGaps(g,m);
    Openings(g);
    Takeover(g);
    const Grid slope=Slope();
    Leans(slope);
    Tower();
    Many();
    Ribs();
    Thin();
    for(int how=0;how<3;++how){Rail(10,0,38,how);Rail(10,10,26,how);Rail(15,15,60,how);}
    Gallery();
    Slit();
    Tie();
    Roof();
    Gable(60,129);
    Gable(128,112);
    Gable(128,129);
    Shared(g);
    Shared(slope);
    Damaged(g);
    Same(m,g);
    Known(m,g);
    return Done("voxel_forms");
}
