// Immutable transition from a mission's authored terrain to the streaming pool.
// All indexing is in persistent world metres. Never seed from a physics window,
// pool slot, frame, or traversal order. One Landscape is shared by all readers.
#pragma once
#include "streamworld_logic.h"
#include <array>

namespace crew::streamworld::fringe {

enum class Kind : std::uint32_t { City=1, Plain=2, Mountain=3, Coast=4 };
struct Profile {
    Kind kind=Kind::Plain;
    std::uint32_t seed=0;
    double x0=0,z0=0,x1=0,z1=0,sea=0;
    // Inclusive endpoints. west/east run along +z, south/north along +x.
    std::vector<float> west,east,south,north;
    unsigned cols=0,rows=0;
    std::vector<float> core; // z-major, covers the closed rectangle
    bool streamedCore=false; // false: the original map still owns its interior
    std::vector<std::uint8_t> mask; // optional, same layout as core: 1 authored, 0 apron
    bool urbanCoast=false; // coastal district, streets and buildings on dry land only
};
enum class Use : std::uint8_t { House,Shop,Farm,Tree };
struct Lot {
    double x=0,z=0,yaw=0,radius=0; // world centre, radians, maximum footprint radius
    std::uint32_t id=0;            // owned by this block, stable across reload/eviction
    Use use=Use::Tree;
};
enum class Material : std::uint8_t { Forest,Scrub,Grass,Crops,Yard,Bare,Water,Asphalt };
struct Cover {
    Material material=Material::Grass;
    std::array<std::uint8_t,3> rgb{94,109,67};
    bool water=false,road=false;
};
struct Avenue {
    bool alongX=false,main=false;
    double axis=0,lo=0,hi=0,width=0; // world metres, inclusive centre line limits
};

class Landscape final : public Terrain {
public:
    explicit Landscape(Profile p) : profile_(std::move(p)) { valid_=Prepare(); }
    bool Valid() const noexcept {return valid_;}
    const Profile& Data() const noexcept {return profile_;}
    bool Inside(double x,double z) const noexcept {
        return valid_ && x>=profile_.x0 && x<=profile_.x1 && z>=profile_.z0 && z<=profile_.z1 &&
               (rim_.empty() || Contour(x,z)<=0.);
    }
    bool Native(double x,double z) const noexcept override {
        return !profile_.streamedCore && Inside(x,z);
    }
    double At(double x,double z) const noexcept override {
        if(!valid_ || !Finite(x,z))return 0;
        if(Inside(x,z))return Core(x,z);
        double y=GroundOutside(x,z);
        if(Urban()) {
            Lot lot{};
            if(Candidate(Index(x,64),Index(z,64),lot) && lot.use!=Use::Tree) {
                const double d=MaxAbs(lot.x-x,lot.z-z);
                // A full extra sample of flat foundation supports the corners
                // of a building on the actual, triangulated collision surface.
                if(d<26.0) {
                    const double level=GroundOutside(lot.x,lot.z);
                    // Do not cut a shelf across cliffs or reclaim the sea to
                    // obtain a lot. Lots() checks the finished footing below.
                    const double dry=profile_.kind!=Kind::Coast ? 1. : Ramp(.3,1.4,(std::min)(y,level)-Sea());
                    const double cut=std::clamp(level-y,-2.5,2.5);
                    y+=cut*(1.-Ramp(lot.radius+kCell,26.,d))*dry;
                }
            }
        }
        return Snap(y);
    }
    // Only the disposable pool deck is lowered. A trajectory, a route and
    // the wind solver must continue to see the authored height in At().
    double Deck(double x,double z) const noexcept override {
        return DeckFor(x,z,kCell);
    }
    double DeckFor(double x,double z,double spacing) const noexcept {
        if(!Native(x,z))return At(x,z);
        const auto& p=profile_;
        const double d=rim_.empty() ? (std::min)({x-p.x0,p.x1-x,z-p.z0,p.z1-z}) : -Contour(x,z)-.5*kCell;
        if(d<=0)return Core(x,z);
        // On a rim not aligned to the 4 m grid, carry the lip to its first
        // inner sample. Start lowering inside the original ground, never
        // drop the last cell outside the mission or cut a slit at a corner.
        const double cx=x-p.x0<kCell ? p.x0 : p.x1-x<kCell ? p.x1 : x;
        const double cz=z-p.z0<kCell ? p.z0 : p.z1-z<kCell ? p.z1 : z;
        const double y=Core(cx,cz);
        // The 32/128 m horizon tiles also need one full inner sample at
        // ground level. Otherwise interpolation to a hidden deck vertex
        // cuts a trench on the *outside* of every oblique map boundary.
        const double span=(std::max)(kCell,spacing);
        const double sink=.12*Ramp(0,span,d)+192.0*Ramp(span,span+(std::max)(24.,span),d);
        return y-sink;
    }
    double Sea() const noexcept {return profile_.sea;}
    Cover Paint(double x,double z) const noexcept {return Paint(x,z,At(x,z));}
    Cover Paint(double x,double z,double bed) const noexcept {
        Cover c{};
        if(!valid_ || !Finite(x,z) || !std::isfinite(bed))return c;
        const bool inside=Inside(x,z);
        if(inside && !profile_.streamedCore)return c;
        const double patch=Noise(x,z,128,17),fine=Noise(x,z,32,19);
        const double tone=patch*8.0+fine*3.0;
        const auto paint=[&](Material m,int r,int g,int b) {
            c.material=m;
            c.rgb={Channel(r+tone),Channel(g+tone),Channel(b+tone)};
        };
        if(profile_.kind==Kind::Coast && bed<Sea()) {
            paint(Material::Water,46,79,95);
            c.water=true;
        } else if(profile_.kind==Kind::Coast && bed<Sea()+2.4) {
            paint(Material::Bare,173,158,122);
        } else if(!inside && Urban() && Paved(x,z)) {
            paint(Material::Asphalt,79,78,75);
            c.road=true;
        } else {
            Lot l{};
            if(!inside && Urban() && Candidate(Index(x,64),Index(z,64),l) &&
               l.use!=Use::Tree && MaxAbs(l.x-x,l.z-z)<l.radius+4.0) {
                paint(Material::Yard,126,122,112);
            } else if(profile_.kind==Kind::Mountain && bed>datum_+100.0+patch*40.0) {
                paint(Material::Bare,116,111,100);
            } else if(patch>.4 && profile_.kind!=Kind::Plain) {
                paint(Material::Forest,72,94,57);
            } else if(patch<-.42) {
                paint(Material::Scrub,102,109,73);
            } else if(Urban() && Distance(x,z)>850.0 && (Hash(Index(x,128),Index(z,128),59)&3u)==0) {
                paint(Material::Crops,136,131,76);
            } else paint(Material::Grass,93,113,68);
        }
        return c;
    }
    std::vector<Lot> Lots(BlockKey k) const {
        std::vector<Lot> out;
        if(!valid_)return out;
        out.reserve(64);
        for(int j=0;j<16;++j)for(int i=0;i<16;++i) {
            Lot l{};
            if(!Candidate(std::int64_t(k.x)*16+i,std::int64_t(k.z)*16+j,l))continue;
            if(l.use==Use::Tree ? !TreeFits(l) : !HouseFits(l))continue;
            out.push_back(l);
        }
        std::sort(out.begin(),out.end(),[](const Lot& a,const Lot& b){return a.id<b.id;});
        return out;
    }
    std::vector<Avenue> Roads(BlockKey k) const {
        std::vector<Avenue> out;
        if(!valid_ || !Urban())return out;
        const double ox=BlockOriginX(k),oz=BlockOriginZ(k);
        // Emit whole lengths between intersections in *both* incident
        // blocks. The draper clips them and their dash pattern afterwards.
        for(bool along:{false,true}) {
            const auto first=std::int64_t(along ? k.z : k.x)*4;
            const auto begin=std::int64_t(along ? k.x : k.z)*4;
            const double side=along ? ox : oz;
            for(auto index=first;index<first+4;++index)for(auto cross=begin-2;cross<begin+4;cross+=2) {
                const Avenue a=Street(along,index,cross);
                if(a.hi<=side || a.lo>=side+kBlock || !Enabled(a))continue;
                const auto emit=[&](double lo,double hi) {
                    if(hi>lo && hi>side && lo<side+kBlock)out.push_back({along,a.main,a.axis,lo,hi,a.width});
                };
                const double gap=a.width*.5+.25;
                if(!rim_.empty() || profile_.kind==Kind::Coast) {
                    // Clip the full strip against irregular authoring, not
                    // just the centreline. Extra clearance covers the span
                    // between two probes, even beside a diagonal of a cell.
                    const double end=std::ceil(a.hi/kCell)*kCell;
                    double start=0.,last=0.;
                    bool open=false;
                    const auto close=[&] {
                        const double lo=(std::max)(a.lo,start),hi=(std::min)(a.hi,last);
                        if(open && hi-lo>=a.width)emit(lo,hi);
                        open=false;
                    };
                    for(double t=std::floor(a.lo/kCell)*kCell;t<=end;t+=kCell) {
                        const double d=along ? Distance(t,a.axis) : Distance(a.axis,t);
                        if(d>gap+2.*kCell && Dry(a,t)) {
                            if(!open)start=t;
                            last=t;open=true;
                        } else close();
                    }
                    close();
                    continue;
                }
                const double left=along ? profile_.z0 : profile_.x0,right=along ? profile_.z1 : profile_.x1;
                if(a.axis<left-gap || a.axis>right+gap)emit(a.lo,a.hi);
                else {
                    emit(a.lo,(std::min)(a.hi,(along ? profile_.x0 : profile_.z0)-.125));
                    emit((std::max)(a.lo,(along ? profile_.x1 : profile_.z1)+.125),a.hi);
                }
            }
        }
        return out;
    }
private:
    Profile profile_;
    std::vector<std::uint16_t> rim_; // distance to perimeter, 1/16 m, saturated
    bool valid_=false;
    double datum_=0,seaX_=0,seaZ_=0,shore_=0;
    bool island_=false;
    bool Urban() const noexcept {
        return profile_.kind==Kind::City || (profile_.kind==Kind::Coast && profile_.urbanCoast);
    }
    static bool Finite(double x,double z) noexcept {return MaxAbs(x,z)<=3.e12 && std::isfinite(x+z);}
    static double MaxAbs(double a,double b) noexcept {return (std::max)(std::fabs(a),std::fabs(b));}
    static double Mix(double a,double b,double t) noexcept {return a+(b-a)*t;}
    static double Snap(double x) noexcept {return std::floor(x*65536.0+.5)/65536.0;}
    static std::uint8_t Channel(double x) noexcept {return static_cast<std::uint8_t>(std::clamp(x+.5,0.,255.));}
    static double Ramp(double a,double b,double x) noexcept {
        const double v=std::clamp((x-a)/(b-a),0.,1.);
        return v*v*(3.-2.*v);
    }
    static std::int64_t Index(double x,int size) noexcept {return static_cast<std::int64_t>(std::floor(x/size));}
    std::uint32_t Hash(std::int64_t x,std::int64_t z,std::uint32_t salt) const noexcept {
        const auto a=static_cast<std::uint64_t>(x),b=static_cast<std::uint64_t>(z);
        const auto h=detail::Mix(profile_.seed+salt*0x9e3779b1u);
        return detail::Mix(detail::Mix(h^static_cast<std::uint32_t>(a)*0x27d4eb2fu^static_cast<std::uint32_t>(a>>32)*0x85ebca77u)^
                           static_cast<std::uint32_t>(b)*0x165667b1u^static_cast<std::uint32_t>(b>>32)*0xc2b2ae3du);
    }
    double Noise(double x,double z,int period,std::uint32_t salt) const noexcept {
        return static_cast<double>(detail::Noise(x,z,1./period,profile_.seed+salt))*(1./8388608.);
    }
    bool Prepare() {
        auto& p=profile_;
        if(!(p.x0<p.x1 && p.z0<p.z1) || !Finite(p.x0,p.z0) || !Finite(p.x1,p.z1) ||
           !(std::fabs(p.sea)<100000.) || p.kind<Kind::City || p.kind>Kind::Coast)return false;
        const auto good=[](const auto& samples) {
            return std::all_of(samples.begin(),samples.end(),[](float v){return std::fabs(v)<100000.f;});
        };
        if(!p.core.empty()) {
            if(p.cols<2 || p.rows<2 || std::size_t(p.cols)*p.rows!=p.core.size() || !good(p.core))return false;
            if(p.west.empty())for(unsigned j=0;j<p.rows;++j)p.west.push_back(p.core[std::size_t(j)*p.cols]);
            if(p.east.empty())for(unsigned j=0;j<p.rows;++j)p.east.push_back(p.core[std::size_t(j+1)*p.cols-1]);
            if(p.south.empty())p.south.assign(p.core.begin(),p.core.begin()+p.cols);
            if(p.north.empty())p.north.assign(p.core.end()-p.cols,p.core.end());
        } else if(p.cols || p.rows || p.streamedCore)return false;
        if(!p.mask.empty() && !PrepareMask())return false;
        for(const auto* edge:{&p.west,&p.east,&p.south,&p.north})
            if(edge->size()<2 || !good(*edge))return false;
        // An edge shared by two independently cast rays may pick two
        // different triangles. Give their corner one reproducible height.
        const auto corner=[](float& a,float& b){a=b=.5f*(a+b);};
        corner(p.west.front(),p.south.front());corner(p.west.back(),p.north.front());
        corner(p.east.front(),p.south.back());corner(p.east.back(),p.north.back());
        double wetX=0,wetZ=0,dryX=0,dryZ=0;
        int wet=0,dry=0;
        double sum=0;
        const auto observe=[&](double x,double z,double y) {
            if(y<=p.sea+.06){++wet;wetX+=x;wetZ+=z;}
            else {++dry;dryX+=x;dryZ+=z;}
            sum+=y;
        };
        // Give each compass side equal weight regardless of the source's
        // sampling density. The shoreline normal points from land to water.
        for(int i=0;i<64;++i) {
            const double t=(double(i)+.5)/64;
            observe(p.x0,Mix(p.z0,p.z1,t),Edge(p.west,t));
            observe(p.x1,Mix(p.z0,p.z1,t),Edge(p.east,t));
            observe(Mix(p.x0,p.x1,t),p.z0,Edge(p.south,t));
            observe(Mix(p.x0,p.x1,t),p.z1,Edge(p.north,t));
        }
        datum_=sum/256.;
        if(p.kind==Kind::Coast) {
            island_=wet==256;
            if(wet && dry) {
                wetX/=wet;wetZ/=wet;dryX/=dry;dryZ/=dry;
                const double dx=wetX-dryX,dz=wetZ-dryZ;
                const double len=(std::max)(1.,MaxAbs(dx,dz));
                seaX_=dx/len;seaZ_=dz/len;
                shore_=((wetX+dryX)*seaX_+(wetZ+dryZ)*seaZ_)*.5;
            } else if(!island_) {
                // A dry cut just before the beach. Extend its lowest side
                // into a shelf, leaving the other three sides inland.
                double best=1.e30;
                const auto side=[&](const std::vector<float>& h,double x,double z,double s) {
                    const auto low=(std::min_element)(h.begin(),h.end());
                    if(*low<best){best=*low;seaX_=x;seaZ_=z;shore_=s+256.;}
                };
                side(p.west,-1,0,-p.x0);side(p.east,1,0,p.x1);
                side(p.south,0,-1,-p.z0);side(p.north,0,1,p.z1);
            }
        }
        return true;
    }
    bool PrepareMask() {
        const auto& p=profile_;
        if(p.streamedCore || p.mask.size()!=p.core.size())return false;
        if(std::any_of(p.mask.begin(),p.mask.end(),[](std::uint8_t v){return v>1;}))return false;
        const auto n=std::count(p.mask.begin(),p.mask.end(),std::uint8_t{1});
        if(!n)return false;
        if(static_cast<std::size_t>(n)==p.mask.size())return true;
        // The stencil also handles an undercut or a retained courtyard.
        // A single unsigned field suffices on both sides of a perimeter.
        const auto step=[](double m){return static_cast<unsigned>(std::clamp(m*16.+.5,1.,65535.));};
        const double dx=(p.x1-p.x0)/(p.cols-1),dz=(p.z1-p.z0)/(p.rows-1);
        const unsigned sx=step(dx),sz=step(dz),sl=step(std::sqrt(dx*dx+dz*dz));
        rim_.assign(p.mask.size(),65535);
        const auto relax=[&](std::size_t i,std::size_t j,unsigned w) {
            const unsigned candidate=rim_[j]+w;
            if(candidate<rim_[i])rim_[i]=static_cast<std::uint16_t>(candidate);
        };
        for(unsigned j=0;j<p.rows;++j)for(unsigned i=0;i<p.cols;++i) {
            const std::size_t at=std::size_t(j)*p.cols+i;
            if(p.mask[at] && (!i || !j || i+1==p.cols || j+1==p.rows ||
               !p.mask[at-1] || !p.mask[at+1] || !p.mask[at-p.cols] || !p.mask[at+p.cols])) {
                rim_[at]=0;continue;
            }
            if(i)relax(at,at-1,sx);
            if(j) {
                relax(at,at-p.cols,sz);
                if(i)relax(at,at-p.cols-1,sl);
                if(i+1<p.cols)relax(at,at-p.cols+1,sl);
            }
        }
        for(unsigned j=p.rows;j-->0;)for(unsigned i=p.cols;i-->0;) {
            const std::size_t at=std::size_t(j)*p.cols+i;
            if(i+1<p.cols)relax(at,at+1,sx);
            if(j+1<p.rows) {
                relax(at,at+p.cols,sz);
                if(i)relax(at,at+p.cols-1,sl);
                if(i+1<p.cols)relax(at,at+p.cols+1,sl);
            }
        }
        return true;
    }
    double Contour(double x,double z) const noexcept {
        const auto& p=profile_;
        const double gx=std::clamp((x-p.x0)/(p.x1-p.x0),0.,1.)*(p.cols-1);
        const double gz=std::clamp((z-p.z0)/(p.z1-p.z0),0.,1.)*(p.rows-1);
        const auto i=(std::min)(p.cols-2,static_cast<unsigned>(gx));
        const auto j=(std::min)(p.rows-2,static_cast<unsigned>(gz));
        const std::size_t at=std::size_t(j)*p.cols+i;
        const auto depth=[&](std::size_t k) {
            const double d=rim_[k]/16.;
            return p.mask[k] ? -d-.5*kCell : (std::max)(d-.5*kCell,.0625);
        };
        return FoldHeight(depth(at),depth(at+1),depth(at+p.cols),depth(at+p.cols+1),gx-i,gz-j);
    }
    static double Edge(const std::vector<float>& h,double t) noexcept {
        const double f=std::clamp(t,0.,1.)*static_cast<double>(h.size()-1);
        const auto i=(std::min)(h.size()-2,static_cast<std::size_t>(f));
        return Mix(h[i],h[i+1],f-static_cast<double>(i));
    }
    double Core(double x,double z) const noexcept {
        const auto& p=profile_;
        const double u=std::clamp((x-p.x0)/(p.x1-p.x0),0.,1.);
        const double v=std::clamp((z-p.z0)/(p.z1-p.z0),0.,1.);
        if(u==0.)return Edge(p.west,v);
        if(u==1.)return Edge(p.east,v);
        if(v==0.)return Edge(p.south,u);
        if(v==1.)return Edge(p.north,u);
        if(!p.core.empty()) {
            const double gx=u*(p.cols-1),gz=v*(p.rows-1);
            const auto i=(std::min)(p.cols-2,static_cast<unsigned>(gx));
            const auto j=(std::min)(p.rows-2,static_cast<unsigned>(gz));
            const auto* a=p.core.data()+std::size_t(j)*p.cols+i;
            return FoldHeight(a[0],a[1],a[p.cols],a[p.cols+1],gx-i,gz-j);
        }
        // Coons patch for coarse planning queries where no interior grid
        // was shipped. It interpolates all four complete edge profiles.
        const double corners=Mix(Mix(p.south.front(),p.south.back(),u),Mix(p.north.front(),p.north.back(),u),v);
        return Mix(Edge(p.west,v),Edge(p.east,v),u)+Mix(Edge(p.south,u),Edge(p.north,u),v)-corners;
    }
    double Distance(double x,double z) const noexcept {
        const auto& p=profile_;
        const double dx=std::fabs(x-std::clamp(x,p.x0,p.x1)),dz=std::fabs(z-std::clamp(z,p.z0,p.z1));
        const double outside=(std::max)(dx,dz);
        return rim_.empty() ? outside : outside+(std::max)(0.,Contour(x,z));
    }
    bool BeyondSurvey(double x,double z) const noexcept {
        const auto& p=profile_;
        if(!rim_.empty() && (p.x1-p.x0!=(p.cols-1)*kCell || p.z1-p.z0!=(p.rows-1)*kCell))return false;
        return x<p.x0-540. || x>p.x1+540. || z<p.z0-540. || z>p.z1+540.;
    }
    double GroundOutside(double x,double z) const noexcept {
        const auto& p=profile_;
        const double ax=std::clamp(x,p.x0,p.x1),az=std::clamp(z,p.z0,p.z1);
        const double dx=x-ax,dz=z-az;
        const double d=rim_.empty() ? MaxAbs(dx,dz) : Distance(x,z);
        const double coarse=Noise(x,z,2048,1),hill=Noise(x,z,512,3);
        const double relief=Noise(x,z,128,5);
        double y=datum_,span=480.;
        if(p.kind==Kind::Mountain) {
            // A broad massif, broken up by narrower ridges and valleys.
            y+=245.*coarse+98.*hill+30.*(.42-std::fabs(relief))+3.*Noise(x,z,32,9);
            span=1024.;
        } else if(p.kind==Kind::Coast) {
            const double run=island_ ? d : x*seaX_+z*seaZ_-shore_+180.*coarse+74.*hill;
            const double slope=run>0 ? 260. : 520.;
            y=p.sea-39.*run/(slope+std::fabs(run))+2.*relief;
            if(!island_)y+=Ramp(16.,640.,-run)*(40.*hill+5.*relief);
            span=600.;
        } else if(p.kind==Kind::City) {
            // Gentle grades through the suburbs; farms in broader, rolling
            // country farther out. No forced levelling of the inner city.
            y+=Mix(13.,55.,Ramp(720.,2950.,d))*coarse+6.*hill+.8*relief;
        } else {
            y+=14.*coarse+4.5*hill+.85*relief+.2*Noise(x,z,32,9);
        }
        if(d>=span)return y;
        const double edge=Core(ax,az);
        // Continue the measured normal slope for the first few samples.
        // Smooth away fine detail as the footprint grows, so a wall or
        // ridge on the rim does not get stretched for hundreds of metres.
        double slope=0.;
        if(!p.core.empty() && d>0. && d<80.) {
            const double back=Core(ax-kCell*dx/d,az-kCell*dz/d);
            slope=std::clamp((edge-back)/kCell,-.65,.65)*d*(1.-Ramp(0.,80.,d));
        }
        double carried=edge;
        if(d>8.) {
            const double r=d*.36;
            const auto offset=[&](double sign) {
                return Core(std::clamp(ax+sign*r*dz/d,p.x0,p.x1),std::clamp(az-sign*r*dx/d,p.z0,p.z1));
            };
            carried=Mix(edge,(offset(-1.)+offset(1.))*.5,.64*Ramp(8.,192.,d));
        }
        return Mix(carried+slope,y,Ramp(0.,span,d));
    }
    // Each axial road has the same centre everywhere in the world. Main
    // roads cross the countryside. The shorter ones run from intersection
    // to intersection in built-up areas and in scattered outlying towns.
    double Axis(bool along,std::int64_t index) const noexcept {
        const int offset=static_cast<int>(Hash(index,0,along ? 31 : 32)%9)-4;
        return double(index)*256.+128.+offset;
    }
    Avenue Street(bool along,std::int64_t lane,std::int64_t cross) const noexcept {
        const bool major=lane%2==0;
        return {along,major,Axis(along,lane),Axis(!along,cross),Axis(!along,cross+2),major ? 14. : 8.};
    }
    double Suburb(double x,double z) const noexcept {
        const double city=1.-Ramp(500.,2400.,Distance(x,z));
        if(city==1.)return city;
        const auto i=Index(x,4096),j=Index(z,4096);
        const auto h=Hash(i,j,44);
        if(h%3u==0)return city;
        const double dx=x-(double(i)*4096.+1536.+(h&1023u));
        const double dz=z-(double(j)*4096.+1536.+((h>>12)&1023u));
        return (std::max)(city,.88*(1.-Ramp(250.,950.,MaxAbs(dx,dz))));
    }
    bool Enabled(const Avenue& a) const noexcept {
        const double mid=(a.lo+a.hi)*.5;
        return a.main || Suburb(a.alongX ? mid : a.axis,a.alongX ? a.axis : mid)>.25;
    }
    bool Lane(bool along,double x,double z,double margin,double* separation=nullptr) const noexcept {
        const double axis=along ? z : x,t=along ? x : z;
        const auto lane=Index(axis,256);
        const double delta=Axis(along,lane)-axis;
        if(std::fabs(delta)>7.+margin)return false;
        auto cross=Index(t,512)*2;
        if(t<Axis(!along,cross))cross-=2;
        const auto a=Street(along,lane,cross);
        if(std::fabs(delta)>a.width*.5+margin || !Enabled(a))return false;
        const auto& p=profile_;
        const double low=along ? p.z0 : p.x0,high=along ? p.z1 : p.x1;
        if(!rim_.empty() || profile_.kind==Kind::Coast) {
            if((along ? Distance(t,a.axis) : Distance(a.axis,t))<=a.width*.5+.25+2.*kCell)return false;
        } else if(a.axis>=low-a.width*.5-.25 && a.axis<=high+a.width*.5+.25 &&
                  t>=(along ? p.x0 : p.z0)-.125 && t<=(along ? p.x1 : p.z1)+.125)return false;
        if(separation)*separation=delta;
        return true;
    }
    bool Paved(double x,double z) const noexcept {
        return Lane(false,x,z,0) || Lane(true,x,z,0);
    }
    bool Candidate(std::int64_t i,std::int64_t j,Lot& lot) const noexcept {
        // Map 256 parcels to distinct ranks by a permutation mod 256.
        // Keep a bounded set before suitability checks. Removing one site
        // can never renumber any of its neighbours' destruction records.
        const auto cell=static_cast<unsigned>(i)&15u,band=static_cast<unsigned>(j)&15u;
        const auto bias=Hash((i-cell)/16,(j-band)/16,45);
        const auto rank=((cell+band*16u)*((bias>>8)|1u)+bias)&255u;
        if(rank>=120u)return false;
        const auto h=Hash(i,j,46);
        const double x=double(i)*64.+32.,z=double(j)*64.+32.;
        if(Distance(x,z)<64.)return false;
        lot.id=1+rank;
        constexpr double halfPi=1.57079632679489662;
        if(Urban()) {
            double dx=0,dz=0;
            const bool vertical=Lane(false,x,z,42.,&dx),horizontal=Lane(true,x,z,42.,&dz);
            const double built=Suburb(x,z);
            if((horizontal || vertical) && static_cast<double>(h&255u)<25.+159.*built) {
                lot.x=x;lot.z=z;
                lot.radius=(h&0x400u) ? 16. : 14.;
                lot.use=built<.3 ? Use::Farm : ((h>>12)%5==0 ? Use::Shop : Use::House);
                lot.yaw=vertical && (!horizontal || (h&0x800u)) ?
                    (dx>0 ? halfPi : -halfPi) : (dz>0 ? 0. : 2.*halfPi);
                return true;
            }
            if((h>>8)%100u>=22u)return false;
        } else if((h>>8)%100u>=(profile_.kind==Kind::Plain ? 26u : 53u))return false;
        lot.x=x+static_cast<int>((h>>16)%19u)-9.;
        lot.z=z+static_cast<int>((h>>23)%19u)-9.;
        lot.radius=7.;
        lot.use=Use::Tree;
        lot.yaw=double(h&65535u)*(4.*halfPi/65536.);
        return true;
    }
    bool Dry(const Avenue& a,double t) const noexcept {
        if(profile_.kind!=Kind::Coast)return true;
        // Check the whole road on the same 4 m lattice as its triangles.
        // Testing both bounding rows prevents a diagonal crossing a bay.
        const double hi=std::ceil((a.axis+a.width*.5)/kCell)*kCell;
        for(double w=std::floor((a.axis-a.width*.5)/kCell)*kCell;w<=hi;w+=kCell)
            if(GroundOutside(a.alongX ? t : w,a.alongX ? w : t)<=Sea()+.35)return false;
        return true;
    }
    bool HouseFits(const Lot& l) const noexcept {
        const double height=GroundOutside(l.x,l.z);
        if(profile_.kind==Kind::Coast && height<Sea()+1.4)return false;
        const double b=l.radius+kCell;
        if(profile_.kind==Kind::City && BeyondSurvey(l.x,l.z)) {
            // Away from scanned cliffs there are only the three continuous
            // city noise bands. On this <=40 m square their bilinear error is
            // under .41 m (|fade''|<5.78); variation of the amplitude adds
            // <=40*1.5*42/2230 m. Allow another .1 m for the fixed point
            // noise. A close set of corners certifies every footing sample.
            bool level=true;
            for(double dx:{-b,b})for(double dz:{-b,b})
                if(std::fabs(GroundOutside(l.x+dx,l.z+dz)-height)>.75)level=false;
            if(level)return true;
        }
        for(double dx=-b;dx<=b;dx+=kCell)for(double dz=-b;dz<=b;dz+=kCell) {
            const double y=GroundOutside(l.x+dx,l.z+dz);
            if(std::fabs(y-height)>2.5 || (profile_.kind==Kind::Coast && y<Sea()+1.4))return false;
        }
        return true;
    }
    bool TreeFits(const Lot& l) const noexcept {
        // The whole 16 m square fits one parcel. A tree never has a house
        // foundation. At full procedural distance, even the largest city
        // slope (|fade'|<=1.875) rises <3.2 m across either half of it.
        if((profile_.kind==Kind::City || profile_.kind==Kind::Plain) && BeyondSurvey(l.x,l.z))return true;
        const double mid=Snap(GroundOutside(l.x,l.z));
        // Never plant on a cliff, in a surf cell, or across a shoreline.
        for(int j=-2;j<=2;++j)for(int i=-2;i<=2;++i) {
            const double x=l.x+i*4.,z=l.z+j*4.;
            const double y=Snap(GroundOutside(x,z));
            if(std::fabs(y-mid)>3.5 || (profile_.kind==Kind::Coast && y<=Sea()+1.))return false;
        }
        return true;
    }
};

// A common case during a large battle is a small blast fully inside the
// original map. Reject a whole square only when every node contributing
// to its contour belongs to that map. A concave coast or missing corner
// falls through to the actual live height samples.
inline bool WhollyNative(const Landscape* land,double x,double z,double radius) noexcept {
    if(!land || !land->Valid() || !(radius>=0. && radius<=kMaxEditRadius))return false;
    const auto& p=land->Data();
    if(p.streamedCore || !(x-radius>=p.x0 && x+radius<=p.x1 &&
                           z-radius>=p.z0 && z+radius<=p.z1))return false;
    if(p.mask.empty())return true;
    const auto col=[&](double v){return std::clamp((v-p.x0)/(p.x1-p.x0),0.,1.)*(p.cols-1);};
    const auto row=[&](double v){return std::clamp((v-p.z0)/(p.z1-p.z0),0.,1.)*(p.rows-1);};
    const auto i0=static_cast<unsigned>(col(x-radius)),i1=static_cast<unsigned>(std::ceil(col(x+radius)));
    const auto j0=static_cast<unsigned>(row(z-radius)),j1=static_cast<unsigned>(std::ceil(row(z+radius)));
    for(unsigned j=j0;j<=j1;++j)
        if(std::memchr(p.mask.data()+std::size_t(j)*p.cols+i0,0,i1-i0+1))return false;
    return true;
}

// Called under the stream lock. A sphere can reach a live block without
// its centre being in that block. Use the actual quantised collision
// samples, including edits, and ignore the lowered deck below the map.
// The datum is the scene's Y=0 only. Each heightfield was published at
// its own bodyY. The centre's tile may be cold, or hundreds of metres
// above the datum of the adjoining tile on a steep mountain.
template<class Blocks>
inline bool ReachesPool(const Blocks& blocks,const Landscape* land,double datum,
                        double x,double y,double z,double radius) noexcept {
    if(!(radius>0. && radius<=kMaxEditRadius && std::fabs(x)<1.e9 && std::fabs(z)<1.e9) ||
       !std::isfinite(y+datum) || WhollyNative(land,x,z,radius))return false;
    const double r2=radius*radius;
    for(const auto& b:blocks) {
        if(!b.live || !b.storage)continue;
        const double ox=BlockOriginX(b.at),oz=BlockOriginZ(b.at);
        const double lx=x-ox,lz=z-oz;
        if(lx+radius<0. || lz+radius<0. || lx-radius>kBlock || lz-radius>kBlock)continue;
        const double relative=y-datum-double(b.bodyY);
        if(!std::isfinite(relative))continue;
        const int i0=(std::max)(0,static_cast<int>(std::ceil((lx-radius)/kCell)));
        const int i1=(std::min)(kCells,static_cast<int>(std::floor((lx+radius)/kCell)));
        const int j0=(std::max)(0,static_cast<int>(std::ceil((lz-radius)/kCell)));
        const int j1=(std::min)(kCells,static_cast<int>(std::floor((lz+radius)/kCell)));
        for(int j=j0;j<=j1;++j) {
            const double dz=lz-j*kCell;
            const double row=r2-dz*dz;
            for(int i=i0;i<=i1;++i) {
                const double dx=lx-i*kCell;
                if(dx*dx>=row)continue;
                const double dy=relative-double(Dequantize(b.storage[static_cast<std::size_t>(j)*kSamples+i]));
                if(dy*dy+dx*dx>row)continue;
                if(!land || !land->Native(ox+i*kCell,oz+j*kCell))return true;
            }
        }
    }
    return false;
}
} // namespace crew::streamworld::fringe
