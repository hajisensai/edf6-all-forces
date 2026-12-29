// Voxel buildings: a standing building's bodies, and when each is made, changed and let go (voxel_collision.h). Nothing of the
// game is called here but through the Port (tests/voxel_collision_test.cpp has one that writes down what it is asked).
#include "voxel_collision.h"
#include "voxel_core_detail.h"
#include "voxel_motion.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace crew::voxel {
namespace {

void Let(Port& port,ShapeHandle& shape) noexcept {
    if(Valid(shape))port.Release(shape);
    shape={};
}
// The shapes of a set that nobody took: let go when it goes out of scope.
struct Shapes {
    Port& port;
    ShapeSet set;
    ~Shapes() { for(ChunkShape& c:set.chunks)Let(port,c.shape); }
};
Block BoundsOf(const Grid& grid,ChunkId chunk) noexcept {
    const Int3 at=ChunkAt(grid.Chunks(),chunk);
    const std::int32_t low[3]{at.x*kChunk,at.y*kChunk,at.z*kChunk},size[3]{grid.size.x,grid.size.y,grid.size.z};
    const std::int32_t cell[3]{grid.cell.x,grid.cell.y,grid.cell.z},origin[3]{grid.origin.x,grid.origin.y,grid.origin.z};
    Block out;
    for(int a=0;a<3;++a) {
        // A form may reach past its cell, by less than one (voxel_types.h Part).
        out.low[a]=static_cast<float>(origin[a]+(low[a]-1)*cell[a])/kUnit;
        out.high[a]=static_cast<float>(origin[a]+(std::min(low[a]+kChunk,size[a])+1)*cell[a])/kUnit;
    }
    return out;
}
}  // namespace

bool Blocks(const Grid& grid,ChunkId chunk,std::vector<Block>* out) {
    Pieces pieces;
    if(!Solids(grid,chunk,pieces))return false;
    out->reserve(out->size()+pieces.bricks.size()+pieces.slabs.size());
    const auto m=[](std::int32_t v) noexcept { return static_cast<float>(v)/kUnit; };
    for(const Brick& b:pieces.bricks)out->push_back({{m(b.low.x),m(b.low.y),m(b.low.z)},{m(b.high.x),m(b.high.y),m(b.high.z)},{},0,{}});
    for(const Slab& s:pieces.slabs) {
        const Plate& plate=grid.forms->plates[s.plate];
        const std::int32_t at[3]{s.at.x,s.at.y,s.at.z};
        Block b{{},{},grid.forms,s.plate,{}};
        for(int a=0;a<3;++a) {
            std::int32_t low=0,high=0;          // the first corner is 0 0 0
            for(std::size_t c=1;c<plate.corners;++c){low=std::min<std::int32_t>(low,plate.at[c][a]);high=std::max<std::int32_t>(high,plate.at[c][a]);}
            if(a==plate.axis)(plate.depth<0 ? low : high)+=plate.depth;
            b.at[a]=m(at[a]);b.low[a]=m(at[a]+low);b.high[a]=m(at[a]+high);
        }
        out->push_back(std::move(b));
    }
    return true;
}

Prism PrismOf(const Block& b) noexcept {
    Prism out;
    if(!b.forms) {
        out.count=8;out.sides=6;
        for(int c=0;c<8;++c)for(int a=0;a<3;++a)out.corners[c][a]=(c>>a&1)!=0 ? b.high[a] : b.low[a];
        for(int k=0;k<6;++k) {
            const int a=k/2;
            for(int i=0;i<3;++i)out.planes[k][i]=i!=a ? 0.0f : k%2!=0 ? 1.0f : -1.0f;
            out.planes[k][3]=k%2!=0 ? b.high[a] : -b.low[a];
        }
        return out;
    }
    const Plate& plate=b.forms->plates[b.plate];
    const int n=plate.corners;
    out.count=2*n;out.sides=n+2;
    float middle[3]{};
    for(int c=0;c<n;++c)for(int a=0;a<3;++a) {
        out.corners[c][a]=out.corners[n+c][a]=b.at[a]+static_cast<float>(plate.at[c][a])/kUnit;
        if(a==plate.axis)out.corners[n+c][a]+=static_cast<float>(plate.depth)/kUnit;
        middle[a]+=(out.corners[c][a]+out.corners[n+c][a])/static_cast<float>(2*n);
    }
    // Out of the middle and as far as the furthest corner: the corners of the surface are whole 1/256 m and need not lie in one plane.
    const auto plane=[&](float (&to)[4],const float normal[3]) noexcept {
        const float length=std::sqrt(normal[0]*normal[0]+normal[1]*normal[1]+normal[2]*normal[2]);
        const float side=length>0 ? 1/length : 0;
        for(int a=0;a<3;++a)to[a]=normal[a]*side;
        to[3]=-std::numeric_limits<float>::max();
        for(int c=0;c<out.count;++c)to[3]=std::max(to[3],to[0]*out.corners[c][0]+to[1]*out.corners[c][1]+to[2]*out.corners[c][2]);
    };
    float face[3]{};                            // of the polygon round its corners
    for(int c=0;c<n;++c) {
        const float* const p=out.corners[c],* const q=out.corners[(c+1)%n];
        for(int a=0;a<3;++a){const int i=(a+1)%3,k=(a+2)%3;face[a]+=(p[i]-b.at[i])*(q[k]-b.at[k])-(p[k]-b.at[k])*(q[i]-b.at[i]);}
    }
    if((face[plate.axis]>0)==(plate.depth>0))for(float& v:face)v=-v;
    plane(out.planes[0],face);
    for(float& v:face)v=-v;
    plane(out.planes[1],face);
    for(int c=0;c<n;++c) {
        const float* const p=out.corners[c],* const q=out.corners[(c+1)%n];
        const int i=(plate.axis+1)%3,k=(plate.axis+2)%3;
        float normal[3]{};
        normal[i]=q[k]-p[k];normal[k]=p[i]-q[i];
        if(normal[i]*(p[i]-middle[i])+normal[k]*(p[k]-middle[k])<0){normal[i]=-normal[i];normal[k]=-normal[k];}
        plane(out.planes[2+c],normal);
    }
    return out;
}

bool Meets(const Block& box,const float from[3],const float to[3],float* at) noexcept {
    float in=0,out=1;
    for(int a=0;a<3;++a) {
        const float d=to[a]-from[a];
        if(d==0){if(from[a]<box.low[a] || from[a]>box.high[a])return false;continue;}
        const float u=(box.low[a]-from[a])/d,v=(box.high[a]-from[a])/d;
        in=std::max(in,std::min(u,v));out=std::min(out,std::max(u,v));
        if(in>out)return false;
    }
    if(!(in<*at))return false;
    if(box.forms) {
        const Prism prism=PrismOf(box);
        in=0;out=1;
        for(int k=0;k<prism.sides;++k) {
            const float* const p=prism.planes[k];
            const float begins=p[0]*from[0]+p[1]*from[1]+p[2]*from[2]-p[3],ends=p[0]*to[0]+p[1]*to[1]+p[2]*to[2]-p[3];
            if(begins>0 && ends>0)return false;
            if(begins>0)in=std::max(in,begins/(begins-ends));
            else if(ends>0)out=std::min(out,begins/(begins-ends));
            if(in>out)return false;
        }
        if(!(in<*at))return false;
    }
    *at=in;
    return true;
}

Met::Met(std::shared_ptr<const Grid> grid) : grid_(std::move(grid)) {
    const Int3 n=grid_->Chunks();
    chunks_.resize(static_cast<std::size_t>(n.x)*static_cast<std::size_t>(n.y)*static_cast<std::size_t>(n.z));
}

bool Met::Ray(const float from[3],const float to[3],float* at) {
    const Int3 n=grid_->Chunks();
    const std::int32_t count[3]{n.x,n.y,n.z},cell[3]{grid_->cell.x,grid_->cell.y,grid_->cell.z},origin[3]{grid_->origin.x,grid_->origin.y,grid_->origin.z};
    std::int32_t low[3],high[3];
    for(int a=0;a<3;++a) {                      // the chunks the segment's bounds come near: a part may lie a cell past its chunk
        const float side=static_cast<float>(cell[a])/kUnit;
        const auto chunk=[&](float v) noexcept { return static_cast<std::int32_t>(std::floor(std::clamp((v-static_cast<float>(origin[a])/kUnit)/side,-1e6f,1e6f)/kChunk)); };
        low[a]=std::max(chunk(std::min(from[a],to[a])-side),0);
        high[a]=std::min(chunk(std::max(from[a],to[a])+side),count[a]-1);
    }
    bool met=false;
    for(std::int32_t y=low[1];y<=high[1];++y)for(std::int32_t z=low[2];z<=high[2];++z)for(std::int32_t x=low[0];x<=high[0];++x) {
        const auto id=static_cast<ChunkId>((y*n.z+z)*n.x+x);
        float near_=*at;
        if(!Meets(BoundsOf(*grid_,id),from,to,&near_))continue;
        auto& blocks=chunks_[id];
        if(!blocks){auto made=std::make_unique<std::vector<Block>>();Blocks(*grid_,id,made.get());blocks=std::move(made);}
        for(const Block& b:*blocks)met=Meets(b,from,to,at) || met;
    }
    return met;
}

std::vector<Block> Blocks(const Grid& grid) {
    std::vector<Block> out;
    if(!detail::Usable(grid) || !grid.Formed())return out;
    const Int3 chunks=grid.Chunks();
    for(std::int32_t y=0;y<chunks.y;++y)for(std::int32_t z=0;z<chunks.z;++z)for(std::int32_t x=0;x<chunks.x;++x)
        Blocks(grid,ChunkOf(chunks,{x,y,z}),&out);
    return out;
}

bool MakeShapes(Port& port,const Grid& grid,const std::vector<ChunkId>& cells,ShapeSet* out) noexcept {
    Shapes made{port,{}};
    try {
        made.set.version=grid.version;
        made.set.chunks.reserve(cells.size());
        std::vector<Block> blocks;
        for(const ChunkId chunk:cells) {
            blocks.clear();
            if(!Blocks(grid,chunk,&blocks))return false;     // a grid without the forms it names: nobody knows its shape
            if(blocks.size()>kMostBoxes)return false;
            ChunkShape c;
            c.chunk=chunk;
            c.boxes=static_cast<std::uint32_t>(blocks.size());
            c.bounds=BoundsOf(grid,chunk);
            if(!blocks.empty() && !Valid(c.shape=port.MakeShape(blocks)))return false;
            made.set.chunks.push_back(c);
        }
    } catch(...) { return false; }
    *out=std::move(made.set);
    made.set.chunks.clear();
    return true;
}

ShapeHandle MakeBodyShape(Port& port,const Grid& grid,const std::vector<GroundCut>& cuts,std::uint32_t* boxes) noexcept {
    if(boxes!=nullptr)*boxes=0;
    if(!detail::Usable(grid))return {};
    try {
        std::vector<Block> blocks;
        if(cuts.empty())blocks=Blocks(grid);
        else {
            Grid rest=grid,some=grid;
            for(Cell& c:some.cells)c=Emptied(c);
            for(const GroundCut& cut:cuts) {
                for(const std::uint32_t i:cut.cells)if(i<rest.cells.size()){some.cells[i]=rest.cells[i];rest.cells[i]=Emptied(rest.cells[i]);}
                for(Block& b:Blocks(some)) {
                    b.low[1]=std::max(b.low[1],static_cast<float>(cut.level)/kUnit);
                    if(b.low[1]<b.high[1])blocks.push_back(std::move(b));
                }
                for(const std::uint32_t i:cut.cells)if(i<some.cells.size())some.cells[i]=Emptied(some.cells[i]);
            }
            for(Block& b:Blocks(rest))blocks.push_back(std::move(b));
        }
        if(blocks.empty() || blocks.size()>kMostBoxes)return {};
        const ShapeHandle shape=port.MakeShape(blocks);
        if(Valid(shape) && boxes!=nullptr)*boxes=static_cast<std::uint32_t>(blocks.size());
        return shape;
    } catch(...) { return {}; }
}

Collider::~Collider() { Drop(false); }

// Every chunk one there is, each once.
bool Collider::Usable(const ShapeSet& set) const {
    std::vector<std::uint8_t> seen(chunks_.size(),0);
    for(const ChunkShape& c:set.chunks) {
        if(c.chunk>=chunks_.size() || seen[c.chunk]!=0 || (c.boxes!=0)!=Valid(c.shape))return false;
        seen[c.chunk]=1;
    }
    return true;
}

bool Collider::Take(Int3 chunks,const Pose& pose,const BodyLook& look,ShapeSet&& shapes) noexcept {
    return Begin(chunks,pose,look,std::move(shapes)) && Fill([] { return true; }) && taken_;
}

bool Collider::Begin(Int3 chunks,const Pose& pose,const BodyLook& look,ShapeSet&& shapes,bool bare) noexcept {
    Shapes given{port_,std::move(shapes)};
    if(taken_ || chunks.x<=0 || chunks.y<=0 || chunks.z<=0)return false;
    try {
        chunks_.assign(static_cast<std::size_t>(chunks.x)*static_cast<std::size_t>(chunks.y)*static_cast<std::size_t>(chunks.z),{});
        if(!Usable(given.set)){chunks_.clear();return false;}
    } catch(...) { chunks_.clear();return false; }
    pose_=pose;
    look_=look;
    version_=given.set.version;
    todo_=std::move(given.set.chunks);
    given.set.chunks.clear();
    next_=0;
    bare_=bare;
    left_=bare ? 0 : overlap_;
    taken_=true;
    return true;
}

bool Collider::Fill(const std::function<bool()>& more) noexcept {
    if(!taken_ || Filled())return taken_;
    for(bool one=false;next_<todo_.size() && (!one || more());++next_) {
        ChunkShape& c=todo_[next_];
        if(!Valid(c.shape))continue;
        Chunk& to=chunks_[c.chunk];
        to.body=port_.MakeStatic(c.shape,pose_,look_);
        if(!Valid(to.body)){Drop(false);return false;}      // the stock's are as they were, off too
        to.shape=c.shape;c.shape={};
        one=true;
    }
    if(!Filled())return true;
    todo_.clear();next_=0;
    return left_!=0 || Step();
}

// The stock's go last: until ours are sure to be met, it is they that stand there.
bool Collider::Step() noexcept {
    if(!taken_ || alone_ || back_ || !Filled())return true;
    if(left_!=0 && --left_!=0)return true;
    if(!bare_ && !port_.ShowStock(look_,false)){Drop(false);return false;}
    alone_=true;
    return true;
}

bool Collider::Commit(ShapeSet&& shapes,ShapeSet* old) noexcept {
    Shapes given{port_,std::move(shapes)};
    if(!taken_ || !Filled() || static_cast<std::int32_t>(given.set.version-version_)<0)return false;
    try { if(!Usable(given.set))return false; } catch(...) { return false; }
    // What can be refused first, what cannot (a body taken away) last, so there is always a way back.
    std::size_t done=0;
    std::vector<ChunkShape>& set=given.set.chunks;
    for(;done<set.size();++done) {
        ChunkShape& c=set[done];
        if(!Valid(c.shape))continue;
        Chunk& at=chunks_[c.chunk];
        if(Valid(at.body)) {
            if(!port_.SetShape(at.body,c.shape))break;
        } else {
            at.body=port_.MakeStatic(c.shape,pose_,look_);
            if(!Valid(at.body))break;
        }
        std::swap(at.shape,c.shape);            // the set holds the one it had: to put back, or to let go
    }
    if(done!=set.size()) {
        while(done-->0) {
            ChunkShape& c=set[done];
            if(c.boxes==0)continue;
            Chunk& at=chunks_[c.chunk];
            if(Valid(c.shape))port_.SetShape(at.body,c.shape);
            else {port_.Destroy(at.body);at.body={};}
            std::swap(at.shape,c.shape);
        }
        return false;
    }
    for(ChunkShape& c:set)if(c.boxes==0) {
        Chunk& at=chunks_[c.chunk];
        if(!Valid(at.body))continue;
        port_.Destroy(at.body);
        at.body={};
        std::swap(at.shape,c.shape);
    }
    Wake(set);
    version_=given.set.version;
    if(old!=nullptr){*old=std::move(given.set);given.set.chunks.clear();}
    return true;
}

// Over the chunk as it was: what stood on the part that went is not in the bounds of what is left.
// Once round all of them: each asks Havok's whole world who is in there. Who rests in between is woken for nothing and sleeps again.
void Collider::Wake(const std::vector<ChunkShape>& changed) noexcept {
    if(changed.empty())return;
    constexpr float kAround=0.25f;              // m: what rests on it, not in it
    Block bounds=changed.front().bounds;
    for(const ChunkShape& c:changed)for(int a=0;a<3;++a){bounds.low[a]=std::min(bounds.low[a],c.bounds.low[a]);bounds.high[a]=std::max(bounds.high[a],c.bounds.high[a]);}
    float low[3]{},high[3]{};
    for(int corner=0;corner<8;++corner) {
        float p[3],w[3];
        for(int a=0;a<3;++a)p[a]=(corner>>a&1)!=0 ? bounds.high[a] : bounds.low[a];
        Place(pose_,p,w);
        for(int a=0;a<3;++a) {
            low[a]=corner==0 ? w[a] : std::min(low[a],w[a]);
            high[a]=corner==0 ? w[a] : std::max(high[a],w[a]);
        }
    }
    for(int a=0;a<3;++a){low[a]-=kAround;high[a]+=kAround;}
    port_.WakeNear(low,high);
}

bool Collider::Drop(bool stock) noexcept {
    if(!taken_)return true;
    if(stock && (alone_ || bare_) && !back_ && !port_.ShowStock(look_,true))return false;
    for(Chunk& c:chunks_)if(Valid(c.body)){port_.Destroy(c.body);Let(port_,c.shape);}
    for(ChunkShape& c:todo_)Let(port_,c.shape);
    chunks_.clear();todo_.clear();next_=0;
    version_=0;
    taken_=alone_=bare_=back_=false;
    return true;
}

bool Collider::Return(std::uint64_t frame) noexcept {
    if(!taken_ || overlap_==0 || !(alone_ || bare_))return Drop(true);
    if(!back_) {
        if(!port_.ShowStock(look_,true))return false;
        back_=true;backAt_=frame;
        return false;
    }
    // One more: whoever asks may do so before or after the step of its frame.
    return frame-backAt_>overlap_ && Drop(true);
}

void Collider::Shift(const float offset[3]) noexcept {
    for(int a=0;a<3;++a)pose_.position[a]+=offset[a];
}

void Collider::Rehome(const BodyLook& look) noexcept {
    look_=look;
    for(const Chunk& c:chunks_)if(Valid(c.body))port_.SetOwner(c.body,look.owner);
}

std::size_t Collider::Bodies() const noexcept {
    return static_cast<std::size_t>(std::count_if(chunks_.begin(),chunks_.end(),[](const Chunk& c){return Valid(c.body);}));
}

}  // namespace crew::voxel
