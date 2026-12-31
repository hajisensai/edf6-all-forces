// voxel_work.h: the worker's half of the voxel buildings.
#include "voxel_work.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace crew::voxel {
namespace {

constexpr std::size_t kMostPieces=16;           // of one island too big for a body: with those that moved before, one message holds their poses

std::vector<ChunkId> AllChunks(const Grid& g) {
    const Int3 n=g.Chunks();
    std::vector<ChunkId> out(static_cast<std::size_t>(n.x)*static_cast<std::size_t>(n.y)*static_cast<std::size_t>(n.z));
    for(std::size_t i=0;i<out.size();++i)out[i]=static_cast<ChunkId>(i);
    return out;
}
Int3 CellOf(const Grid& g,std::uint32_t i) noexcept {
    const auto n=static_cast<std::int32_t>(i);
    return {n%g.size.x,n/(g.size.x*g.size.z),n/g.size.x%g.size.z};
}
Block BoundsOf(const Grid& g,const std::vector<std::uint32_t>& cells) noexcept {
    Int3 low{INT32_MAX,INT32_MAX,INT32_MAX},high{-1,-1,-1};
    for(const std::uint32_t i:cells) {
        const Int3 c=CellOf(g,i);
        low={(std::min)(low.x,c.x),(std::min)(low.y,c.y),(std::min)(low.z,c.z)};
        high={(std::max)(high.x,c.x),(std::max)(high.y,c.y),(std::max)(high.z,c.z)};
    }
    const auto m=[](std::int32_t o,std::int32_t s,std::int32_t n) noexcept { return static_cast<float>(o+s*n)/kUnit; };
    return {{m(g.origin.x,g.cell.x,low.x),m(g.origin.y,g.cell.y,low.y),m(g.origin.z,g.cell.z,low.z)},
            {m(g.origin.x,g.cell.x,high.x+1),m(g.origin.y,g.cell.y,high.y+1),m(g.origin.z,g.cell.z,high.z+1)},{},0,{}};
}
void Grow(bool* any,Block* to,const Block& by) noexcept {
    for(int a=0;a<3;++a) {
        to->low[a]=*any ? (std::min)(to->low[a],by.low[a]) : by.low[a];
        to->high[a]=*any ? (std::max)(to->high[a],by.high[a]) : by.high[a];
    }
    *any=true;
}
std::uint32_t BoxCount(const Grid& g) {
    Pieces pieces;
    std::uint32_t n=0;
    for(const ChunkId c:AllChunks(g)){Solids(g,c,pieces);n+=static_cast<std::uint32_t>(pieces.bricks.size()+pieces.slabs.size());}
    return n;
}
// An island as one body, or as several when it has more boxes than a body may: the piece with the most is cut across its longest
// side, each half's lots apart, until none has too many or there are enough. In cells and boxes alone (voxel_core.h Solids), so
// every machine cuts alike.
void CutUp(Grid whole,std::uint32_t mostBoxes,std::vector<Grid>* out) {
    struct Piece { Grid grid;std::uint32_t boxes=0; };
    std::vector<Piece> all;
    const auto add=[&](Grid&& g) { const std::uint32_t n=BoxCount(g);all.push_back({std::move(g),n}); };
    add(std::move(whole));
    while(all.size()<kMostPieces) {
        const auto most=std::max_element(all.begin(),all.end(),[](const Piece& a,const Piece& b) { return a.boxes<b.boxes; });
        if(most->boxes<=mostBoxes)break;
        Grid g=std::move(most->grid);
        all.erase(most);
        std::vector<std::uint32_t> solid;
        Int3 low{INT32_MAX,INT32_MAX,INT32_MAX},high{-1,-1,-1};
        for(std::uint32_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i])) {
            const Int3 c=CellOf(g,i);
            solid.push_back(i);
            low={(std::min)(low.x,c.x),(std::min)(low.y,c.y),(std::min)(low.z,c.z)};
            high={(std::max)(high.x,c.x),(std::max)(high.y,c.y),(std::max)(high.z,c.z)};
        }
        const std::int64_t x=std::int64_t{high.x-low.x+1}*g.cell.x,y=std::int64_t{high.y-low.y+1}*g.cell.y,z=std::int64_t{high.z-low.z+1}*g.cell.z;
        const int axis=x>=y && x>=z ? 0 : z>=y ? 2 : 1;
        const std::int32_t at=axis==0 ? (low.x+high.x+1)/2 : axis==1 ? (low.y+high.y+1)/2 : (low.z+high.z+1)/2;
        std::vector<std::uint32_t> half;
        for(const std::uint32_t i:solid) {
            const Int3 c=CellOf(g,i);
            if((axis==0 ? c.x : axis==1 ? c.y : c.z)<at)half.push_back(i);
        }
        Grid other=Extract(g,half,nullptr);     // more than one cell along its longest side: neither half is empty
        for(Grid* part:{&other,&g}) {
            const auto lots=Split(*part);
            for(std::size_t i=1;i<lots.size();++i)add(Extract(*part,lots[i],nullptr));
            add(std::move(*part));
        }
    }
    for(Piece& p:all)out->push_back(std::move(p.grid));
}
bool Over(const Block& a,const Block& b) noexcept {       // level, half a metre round
    constexpr float kRoom=0.5f;
    return a.low[0]<b.high[0]+kRoom && b.low[0]<a.high[0]+kRoom && a.low[2]<b.high[2]+kRoom && b.low[2]<a.high[2]+kRoom;
}

}  // namespace

std::int32_t Heights::At(std::int32_t px,std::int32_t pz) const noexcept {
    if(step<=0 || wide<2 || deep<2 || px<x || pz<z || rows.size()<static_cast<std::size_t>(wide)*static_cast<std::size_t>(deep))return kNoHeight;
    const std::int32_t i=(px-x)/step,k=(pz-z)/step;
    if(i>=wide-1 || k>=deep-1)return kNoHeight;
    const std::int64_t u=px-x-std::int64_t{i}*step,v=pz-z-std::int64_t{k}*step,s=step;
    const std::size_t at=static_cast<std::size_t>(k)*static_cast<std::size_t>(wide)+static_cast<std::size_t>(i),down=at+static_cast<std::size_t>(wide);
    const std::int64_t a=rows[at],b=rows[at+1],c=rows[down],d=rows[down+1];
    if(a==kNoHeight || b==kNoHeight || c==kNoHeight || d==kNoHeight)return kNoHeight;
    return static_cast<std::int32_t>(((a*(s-u)+b*u)*(s-v)+(c*(s-u)+d*u)*v)/(s*s));
}

bool Heights::Dug(std::int32_t px,std::int32_t pz) const noexcept {
    if(At(px,pz)==kNoHeight || dug.size()!=rows.size())return false;
    const std::size_t at=static_cast<std::size_t>((pz-z)/step)*static_cast<std::size_t>(wide)+static_cast<std::size_t>((px-x)/step),down=at+static_cast<std::size_t>(wide);
    return (dug[at]|dug[at+1]|dug[down]|dug[down+1])!=0;
}
std::size_t Heights::Known() const noexcept {
    std::size_t n=0;
    for(const std::int32_t y:rows)n+=y!=kNoHeight;
    return n;
}

bool Wakes(const Carve& c) noexcept { return c.kind==CarveKind::impact && c.body!=kStanding && c.damage==0; }

void Play(net::BuildingState& s,net::Event& e,const Decide* decide,Told* told) {
    Carve& c=e.carve;
    std::size_t island=0;
    const Limits limits=decide!=nullptr ? decide->limits : Limits{};
    // How the lots of one round leave; the host's word goes into the event.
    const auto leaves=[&](const std::vector<std::vector<std::uint32_t>>& lots,std::size_t from,const Grid* standing) {
        std::vector<Leave> out(lots.size(),Leave::chips);
        if(decide!=nullptr) {
            std::vector<std::uint32_t> cells;
            for(std::size_t i=from;i<lots.size();++i)cells.push_back(static_cast<std::uint32_t>(lots[i].size()));
            std::uint32_t mine=0;
            for(const net::FallenBody& b:s.fallen)mine+=b.lying ? 0u : 1u;
            const std::vector<Leave> said=Admit(cells,decide->moving+mine,mine,limits);
            for(std::size_t i=from;i<lots.size();++i) {
                Leave l=said[i-from];
                if(l==Leave::drop) {
                    std::int16_t row=kNoGround;
                    const auto height=[&](std::int32_t x,std::int32_t z) { return decide->ground!=nullptr ? decide->ground->At(x,z) : kNoHeight; };
                    // One row for all that this event drops: the first to need one says which.
                    if(standing==nullptr || !DropRow(*standing,lots[i],height,&row) || (c.ground!=kNoGround && c.ground!=row))l=Leave::chips;
                    else {
                        const Block box=BoundsOf(*standing,lots[i]);
                        if(decide->people!=nullptr)for(const Block& p:*decide->people)if(Over(box,p) && p.low[1]<box.high[1])l=Leave::chips;
                    }
                    if(l==Leave::drop)c.ground=row;
                }
                const std::size_t n=island+i-from;
                if(n>=kMostIslands)l=Leave::chips;
                else e.leaves=(e.leaves&~(std::uint64_t{3}<<(2*n)))|static_cast<std::uint64_t>(l)<<(2*n);
                out[i]=l;
            }
            island+=lots.size()-from;
        } else for(std::size_t i=from;i<lots.size();++i)out[i]=net::LeaveOf(e.leaves,island++);
        return out;
    };
    const auto join=[&](Grid&& island_,const net::BodyPose& at,BodyId from,const std::shared_ptr<const Grid>& before) {
        std::vector<Grid> pieces;
        CutUp(std::move(island_),limits.boxesOfBody,&pieces);
        for(Grid& piece:pieces) {
            if(BoxCount(piece)==0)continue;     // cells the model shows nothing in: nothing to see or to meet with
            net::FallenBody b;
            b.at=at;b.at.body=static_cast<BodyId>(s.nextBody++);b.at.motion={};
            b.grid=std::make_shared<const Grid>(std::move(piece));
            told->dirty[b.at.body];told->from[b.at.body]=from;told->before.emplace_back(b.at.body,before);
            s.fallen.push_back(std::move(b));
        }
    };

    // What goes for good. `at`: of a block's grid, where that is.
    const auto dust=[&](const Grid& g,std::uint32_t i,const Pose* at) {
        const Int3 c=CellOf(g,i);
        Int3 m{g.origin.x+c.x*g.cell.x+g.cell.x/2,g.origin.y+c.y*g.cell.y+g.cell.y/2,g.origin.z+c.z*g.cell.z+g.cell.z/2};
        if(at!=nullptr) {
            const float p[3]{static_cast<float>(m.x)/kUnit,static_cast<float>(m.y)/kUnit,static_cast<float>(m.z)/kUnit};
            float o[3];
            Place(*at,p,o);
            m={static_cast<std::int32_t>(std::floor(o[0]*kUnit)),static_cast<std::int32_t>(std::floor(o[1]*kUnit)),static_cast<std::int32_t>(std::floor(o[2]*kUnit))};
        }
        told->dust.push_back(m);
    };
    const std::shared_ptr<const Grid> was=s.standing;
    auto standing=std::make_shared<Grid>(*was);
    std::vector<std::uint8_t> kept(was->cells.size(),0);   // of `was`: cells that left it as a block's
    Dirty& dirty=told->dirty[kStanding];
    if(c.body!=kStanding) {
        const auto it=std::find_if(s.fallen.begin(),s.fallen.end(),[&](const net::FallenBody& b) { return b.at.body==c.body; });
        if(it==s.fallen.end())return;           // gone already: the event counts nowhere, on every machine alike
        if(c.kind==CarveKind::settle) {
            Apply(*standing,c,&dirty);
            it->at=e.at;it->at.motion={};
            if(c.rest==static_cast<std::uint8_t>(Rest::lie))it->lying=true;
            else {
                const Pose lies=Unpack({},e.at.pose);
                std::uint32_t heaped=0;
                if(c.rest==static_cast<std::uint8_t>(Rest::heap)) {
                    Dirty heap;
                    heaped=Settle(*standing,*it->grid,e.at.pose,s.lostGround,c.ground,&heap);
                    std::vector<std::uint32_t> now;
                    for(std::uint32_t i=0;i<standing->cells.size();++i)if(IsSolid(standing->cells[i]) && !IsSolid(was->cells[i]))now.push_back(i);
                    if(!now.empty())Grow(&told->grew,&told->grown,BoundsOf(*standing,now));
                    dirty.cells.insert(dirty.cells.end(),heap.cells.begin(),heap.cells.end());
                    dirty.faces.insert(dirty.faces.end(),heap.faces.begin(),heap.faces.end());
                }
                // Of a heap some of what found no place in it, and a little of the rest: it wears off its edges.
                std::uint32_t n=0,cells=0;
                for(const Cell v:it->grid->cells)cells+=IsSolid(v) ? 1u : 0u;
                for(std::uint32_t i=0;i<it->grid->cells.size();++i)if(IsSolid(it->grid->cells[i]) && (heaped==0 || ++n%4==0))dust(*it->grid,i,&lies);
                told->crumbled+=cells-(std::min)(cells,heaped);
                told->dirty.erase(it->at.body);
                s.fallen.erase(it);
            }
        } else {
            const std::shared_ptr<const Grid> whole=it->grid;
            const net::BodyPose at=it->at;
            Grid g=*whole;
            Dirty& of=told->dirty[c.body];
            Apply(g,c,&of);
            if(Wakes(c) && it->lying){it->lying=false;told->woken.push_back(c.body);}
            const Pose lay=Unpack({},at.pose);
            for(std::uint32_t i=0;i<g.cells.size();++i)if(IsSolid(whole->cells[i]) && !IsSolid(g.cells[i])){dust(g,i,&lay);++told->shot;}
            const auto lots=Split(g);
            const std::vector<Leave> how=leaves(lots,1,nullptr);
            std::vector<Grid> pieces;
            for(std::size_t i=1;i<lots.size();++i) {
                Grid piece=Extract(g,lots[i],&of);
                if(how[i]==Leave::fall)pieces.push_back(std::move(piece));
                else {for(const std::uint32_t k:lots[i])dust(*whole,k,&lay);told->crumbled+=static_cast<std::uint32_t>(lots[i].size());}
            }
            if(lots.empty() || BoxCount(g)==0){told->dirty.erase(c.body);s.fallen.erase(it);}
            else it->grid=std::make_shared<const Grid>(std::move(g));
            for(Grid& piece:pieces)join(std::move(piece),at,c.body,whole);
        }
    } else {
        Apply(*standing,c,&dirty);
        LoseGround(*standing,c,&s.lostGround);
        Buckle(*standing,c,&dirty);
        for(std::uint32_t i=0;i<was->cells.size();++i)told->shot+=IsSolid(was->cells[i]) && !IsSolid(standing->cells[i]) ? 1u : 0u;
    }
    for(;;) {
        const Solved solved=Solve(*standing,s.lostGround);
        told->overloaded=solved.overloaded;
        if(solved.falling.empty())break;
        const std::vector<Leave> how=leaves(solved.falling,0,standing.get());
        const auto before=std::make_shared<const Grid>(*standing);
        for(std::size_t i=0;i<solved.falling.size();++i) {
            if(how[i]==Leave::drop)continue;
            Grid body=Extract(*standing,solved.falling[i],&dirty);
            if(how[i]==Leave::fall){for(const std::uint32_t k:solved.falling[i])kept[k]=1;join(std::move(body),{},kStanding,before);}
            else told->crumbled+=static_cast<std::uint32_t>(solved.falling[i].size());
        }
        for(std::size_t i=0;i<solved.falling.size();++i)if(how[i]==Leave::drop) {
            Grow(&told->grew,&told->grown,BoundsOf(*standing,solved.falling[i]));
            const std::uint32_t heaped=Drop(*standing,solved.falling[i],s.lostGround,c.ground,&dirty);
            told->crumbled+=static_cast<std::uint32_t>(solved.falling[i].size())-heaped;
        }
    }
    std::vector<std::uint32_t> went;
    for(std::uint32_t i=0;i<was->cells.size();++i)if(IsSolid(was->cells[i]) && !IsSolid(standing->cells[i]))went.push_back(i);
    for(const std::uint32_t i:went)if(kept[i]==0)dust(*was,i,nullptr);
    if(!went.empty())Grow(&told->lost,&told->gone,BoundsOf(*standing,went));
    s.standing=std::move(standing);
}

Result::~Result() {
    for(const ChunkShape& c:shapes.chunks)if(Valid(c.shape))port.Release(c.shape);
    for(const Body& b:bodies)if(Valid(b.shape))port.Release(b.shape);
    for(const auto& [chunk,a]:added)if(Valid(a.bare))port.Release(a.bare);
}

Thinned::~Thinned() { for(const auto& [chunk,c]:chunks)if(Valid(c.shape))port.Release(c.shape); }

std::shared_ptr<Thinned> Thin(Port& port,const Grid& grid,const std::map<ChunkId,std::vector<std::uint32_t>>& cells) noexcept {
    try {
        auto t=std::make_shared<Thinned>(port);
        Grid without=grid,only=grid;
        for(Cell& c:only.cells)c=Emptied(c);
        std::vector<ChunkId> chunks;
        for(const auto& [chunk,of]:cells) {
            chunks.push_back(chunk);
            for(const std::uint32_t i:of){without.cells[i]=Emptied(grid.cells[i]);only.cells[i]=grid.cells[i];}
        }
        for(const auto& [chunk,of]:cells) {
            Thinned::Chunk& c=t->chunks[chunk];
            c.cells=of;
            if(!Blocks(only,chunk,&c.held))return nullptr;
        }
        ShapeSet set;
        if(!MakeShapes(port,without,chunks,&set))return nullptr;
        for(const ChunkShape& c:set.chunks){Thinned::Chunk& to=t->chunks[c.chunk];to.shape=c.shape;to.boxes=c.boxes;}
        return t;
    } catch(const std::exception&) { return nullptr; }
}

namespace {
void Unique(std::vector<ChunkId>* v) { std::sort(v->begin(),v->end());v->erase(std::unique(v->begin(),v->end()),v->end()); }

std::uint64_t Hash(const Works& w) {
    std::vector<net::BodyHash> rows{{kStanding,false,w.bodies.at(kStanding).hash}};
    for(const net::FallenBody& b:w.state.fallen)rows.push_back({b.at.body,b.lying,w.bodies.at(b.at.body).hash});
    return net::HashOfBodies(w.state.nextBody,rows);
}
const std::shared_ptr<const Grid>& GridOf(const net::BuildingState& s,BodyId id) {
    if(id!=kStanding)for(const net::FallenBody& b:s.fallen)if(b.at.body==id)return b.grid;
    return s.standing;
}
double Ms() noexcept { return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
float TopOf(const Grid& g) noexcept {
    for(std::size_t i=g.cells.size();i-->0;)
        if(IsSolid(g.cells[i]))return static_cast<float>(g.origin.y+(CellOf(g,static_cast<std::uint32_t>(i)).y+1)*g.cell.y)/kUnit;
    return static_cast<float>(g.origin.y)/kUnit;
}

template<class F> void EachOf(const Grid& g,ChunkId chunk,const F& f) {      // f(index) of every cell of a chunk
    const Int3 at=ChunkAt(g.Chunks(),chunk);
    for(std::int32_t y=at.y*kChunk;y<(std::min)((at.y+1)*kChunk,g.size.y);++y)for(std::int32_t z=at.z*kChunk;z<(std::min)((at.z+1)*kChunk,g.size.z);++z)
        for(std::int32_t x=at.x*kChunk;x<(std::min)((at.x+1)*kChunk,g.size.x);++x)f(static_cast<std::uint32_t>(g.Index(x,y,z)));
}
bool Alike(const Grid& a,const Grid& b) noexcept { return a.size==b.size && a.cell==b.cell && a.origin==b.origin && a.formsHash==b.formsHash; }

// Which cells of the chunks that change are new to whoever is there, and the chunks' shapes without them.
bool Additions(Port& port,const Grid& standing,const Job& job,const std::vector<ChunkId>& chunks,Result& r) {
    const Grid* const now=job.now.get();
    Grid fresh=standing,soft=standing,bare=standing;
    std::vector<ChunkId> some;
    for(const ChunkId c:chunks) {
        std::vector<std::uint32_t> cells;
        const auto before=job.soft.find(c);
        EachOf(standing,c,[&](std::uint32_t i) {
            const bool there=IsSolid(standing.cells[i]);
            const bool drawn=now!=nullptr && IsSolid(now->cells[i]);
            const bool waits=there && drawn && before!=job.soft.end() && std::binary_search(before->second.begin(),before->second.end(),i);
            const bool isNew=there && !drawn;
            if(waits || isNew){cells.push_back(i);bare.cells[i]=Emptied(bare.cells[i]);}
            if(!isNew)fresh.cells[i]=Emptied(fresh.cells[i]);
            if(!waits)soft.cells[i]=Emptied(soft.cells[i]);
        });
        if(cells.empty())continue;
        Added& a=r.added[c];
        a.cells=std::move(cells);
        if(!Blocks(fresh,c,&a.fresh) || !Blocks(soft,c,&a.soft))return false;
        some.push_back(c);
    }
    if(now==nullptr || some.empty())return true;
    ShapeSet without;
    if(!MakeShapes(port,bare,some,&without))return false;
    for(const ChunkShape& s:without.chunks){Added& a=r.added[s.chunk];a.bare=s.shape;a.boxes=s.boxes;}
    return true;
}

// `why`: not empty, nothing came of it.
void Make(const Job& job,Job::Made& m) {
    const double from=Ms();
    m.source=std::make_shared<Grid>();
    const bool there=job.source && job.source(m.source.get(),&m.why);
    m.sourceMs=Ms()-from;
    if(!there){if(m.why.empty())m.why="no source";return;}
    m.why.clear();
    if(m.source->version==0)m.source->version=1;     // a surface's versions begin at 1: one nobody hit yet is drawn too (its ground was dug away)
    if(!job.shown || job.bare)return;
    auto shell=std::make_shared<Shell>();
    if(job.works->meshes==nullptr || !CutShell(*m.source,*job.works->meshes,shell.get()))m.why="its model does not fit its cells";
    else m.model=std::move(shell);
    m.cutMs=Ms()-from-m.sourceMs;
}

void Do(Port& port,Job& job,const std::function<void(std::shared_ptr<Surface>,SurfaceJob&&)>& queue,Result& r,std::string* why) {
    Works& w=*job.works;
    r.whole=job.whole;r.shown=job.shown;
    std::shared_ptr<const Grid> source;
    std::shared_ptr<const Shell> model;         // of the whole building
    std::vector<Int3> lost;                     // what the litter is made of
    const auto footing=[&](const Grid& grid) {
        const Heights* const ground=job.ground ? job.ground.get() : job.floor.get();
        if(!ground)return std::make_shared<const Buried>();
        return std::make_shared<const Buried>(BuriedOf(grid,[&](std::int32_t x,std::int32_t z) { return ground->At(x,z); }));
    };
    double lap=Ms();
    const auto spent=[&](double& on) { const double t=Ms();on+=t-lap;lap=t; };
    if(job.whole) {
        w.state={};
        w.bodies.clear();
        if(!job.made)Prepare(job);
        lap=Ms();
        const std::shared_ptr<const Job::Made> made=std::move(job.made);
        r.spent.source=made->sourceMs;r.spent.cut=made->cutMs;
        if(!made->why.empty()){*why=made->why;return;}
        const std::shared_ptr<const Grid> whole=made->source;
        model=made->model;
        source=whole;
        w.state.standing=source;
        if(!job.kept.empty()) {
            if(!net::Unpack(job.kept,&w.state)){*why="its kept state cannot be read";return;}
            const Grid& kept=*w.state.standing;
            if(!(kept.size==whole->size) || !(kept.cell==whole->cell) || !(kept.origin==whole->origin)){*why="its kept state is of another building";return;}
            if(!net::Attach(&w.state,whole->forms)){*why="its kept state was made with other data of the building (its forms differ)";return;}
        }
        w.litter=job.litter!=nullptr ? *job.litter : Litter{};
        w.litterDrawn.clear();
        w.was=w.shot=w.dust=0;
        for(const Cell c:whole->cells)w.was+=IsSolid(c) ? 1u : 0u;
        if(!job.kept.empty() && job.litter==nullptr) {      // never seen here: what is missing, from where it stood. As much as lies or is heaped is there
            std::uint32_t there=0,n=0;
            const Grid& stands=*w.state.standing;
            for(std::uint32_t i=0;i<stands.cells.size();++i) {
                there+=IsSolid(stands.cells[i]) && !IsSolid(whole->cells[i]) ? 1u : 0u;
                if(!IsSolid(whole->cells[i]) || IsSolid(stands.cells[i]))continue;
                const Int3 c=CellOf(stands,i);
                lost.push_back({stands.origin.x+c.x*stands.cell.x+stands.cell.x/2,stands.origin.y+c.y*stands.cell.y+stands.cell.y/2,stands.origin.z+c.z*stands.cell.z+stands.cell.z/2});
            }
            for(const net::FallenBody& f:w.state.fallen)for(const Cell c:f.grid->cells)there+=IsSolid(c) ? 1u : 0u;
            const std::uint32_t all=static_cast<std::uint32_t>(lost.size());
            there=(std::min)(there,all);
            lost.erase(std::remove_if(lost.begin(),lost.end(),[&](const Int3&) { ++n;return static_cast<std::uint64_t>(n)*there/(std::max)(all,1u)!=static_cast<std::uint64_t>(n-1)*there/(std::max)(all,1u); }),lost.end());
        }
        const auto add=[&](BodyId id,const std::shared_ptr<const Grid>& g) {
            Works::Body& b=w.bodies[id];
            b.hash=HashOf(*g,id==kStanding ? w.state.lostGround : std::vector<std::uint32_t>{});
            // Rebuild before the first event: a settle can need the exposed bottom
            // row right away, even when the host has no picture of the building.
            if(id!=kStanding) {
                const auto saved=job.footings.find(id);
                b.buried=saved!=job.footings.end() && saved->second ? saved->second : footing(*g);
            }
            if(!job.shown || job.bare)return;
            b.surface=std::make_shared<Surface>();
            if(id==kStanding){b.shell=model;return;}
            auto part=std::make_shared<Shell>();
            if(TakeShell(*model,*source,*g,part.get()))b.shell=std::move(part);
        };
        add(kStanding,w.state.standing);
        for(const net::FallenBody& f:w.state.fallen)add(f.at.body,f.grid);
    }
    r.topBefore=TopOf(*w.state.standing);
    r.before=Hash(w);

    // ---- The events ----
    std::map<BodyId,Dirty> dirty;
    std::map<BodyId,BodyId> from;
    std::vector<BodyId> woken;
    std::vector<std::uint32_t> overloaded;
    std::uint32_t lying=job.lying;
    for(net::Event& e:job.events) {
        if(job.host && e.carve.kind==CarveKind::settle && (e.carve.rest==kRestAsked || e.carve.rest==kRestAskedNear)) {
            const bool somebody=e.carve.rest==kRestAskedNear;
            e.carve.rest=static_cast<std::uint8_t>(Rest::gone);        // one that is there no more: Play says the same whatever is asked
            const auto b=std::find_if(w.state.fallen.begin(),w.state.fallen.end(),[&](const net::FallenBody& f) { return f.at.body==e.carve.body; });
            if(b!=w.state.fallen.end()) {
                // The ground's row is that of what is met; what comes to lie in it, on every machine, is all the state has of the block.
                const auto its=w.bodies.find(e.carve.body);
                const bool some=its!=w.bodies.end() && !its->second.buried->stay.empty();
                GroundRest rest=RestRow(*w.state.standing,some ? Without(*b->grid,its->second.buried->stay) : *b->grid,e.at.pose,w.state.lostGround,
                                        [&](std::int32_t x,std::int32_t z) { return job.ground!=nullptr ? job.ground->At(x,z) : kNoHeight; });
                if(some)rest.fits=Fits(*w.state.standing,*b->grid,e.at.pose,w.state.lostGround,rest.row);
                std::uint32_t cells=0;
                for(const Cell c:b->grid->cells)cells+=IsSolid(c) ? 1u : 0u;
                const std::uint32_t stays=rest.fits==0 ? 0 : Stays(*w.state.standing,*b->grid,e.at.pose,w.state.lostGround,rest.row);
                const Rest as=RestOf(cells,rest.fits,stays,somebody,lying,job.limits);
                e.carve.ground=rest.row;e.carve.rest=static_cast<std::uint8_t>(as);
                lying+=as==Rest::lie ? 1u : 0u;
                r.rested.push_back({e.carve.body,as,cells,rest.fits,stays,somebody});
            }
        }
        Told told;
        Decide decide;
        decide.ground=job.ground.get();decide.people=&job.people;decide.moving=job.moving;decide.limits=job.limits;
        if(job.host){e.leaves=0;if(e.carve.kind!=CarveKind::settle)e.carve.ground=kNoGround;}
        Play(w.state,e,job.host ? &decide : nullptr,&told);
        for(const auto& [id,before]:told.before) {                     // in their order: a piece's shell is out of its parent's
            Works::Body& b=w.bodies[id];
            const auto parent=w.bodies.find(told.from[id]);
            // Only what leaves the standing part can be in the ground already.
            // A split inherits its parent's cuts, including away from the camera.
            const auto& grid=*GridOf(w.state,id);
            if(told.from[id]!=kStanding && parent!=w.bodies.end())
                b.buried=std::make_shared<const Buried>(BuriedOf(grid,*before,*parent->second.buried));
            else b.buried=footing(grid);
            if(!job.shown)continue;
            b.surface=std::make_shared<Surface>();
            auto part=std::make_shared<Shell>();
            if(parent!=w.bodies.end() && parent->second.shell!=nullptr && TakeShell(*parent->second.shell,*before,*GridOf(w.state,id),part.get()))b.shell=std::move(part);
        }
        for(auto it=w.bodies.begin();it!=w.bodies.end();) {
            const bool there=it->first==kStanding || std::any_of(w.state.fallen.begin(),w.state.fallen.end(),[&](const net::FallenBody& f) { return f.at.body==it->first; });
            it=there ? std::next(it) : w.bodies.erase(it);
        }
        for(auto& [id,d]:told.dirty) {
            const auto b=w.bodies.find(id);
            if(b==w.bodies.end())continue;
            b->second.hash=HashOf(*GridOf(w.state,id),id==kStanding ? w.state.lostGround : std::vector<std::uint32_t>{});
            Dirty& all=dirty[id];
            all.cells.insert(all.cells.end(),d.cells.begin(),d.cells.end());
            all.faces.insert(all.faces.end(),d.faces.begin(),d.faces.end());
        }
        for(const auto& [id,f]:told.from){const auto up=from.find(f);from[id]=up!=from.end() ? up->second : f;}   // what was there before this job
        woken.insert(woken.end(),told.woken.begin(),told.woken.end());
        overloaded=told.overloaded;
        if(told.grew)Grow(&r.grew,&r.grown,told.grown);
        if(told.lost)Grow(&r.lost,&r.gone,told.gone);
        w.shot+=told.shot;w.dust+=told.crumbled;
        lost.insert(lost.end(),told.dust.begin(),told.dust.end());
        r.hashes.push_back(Hash(w));
    }
    r.events=std::move(job.events);
    r.hash=Hash(w);
    r.state=w.state;
    const Grid& standing=*w.state.standing;
    for(const std::uint32_t i:overloaded) {
        const Int3 c=CellOf(standing,i);
        r.overloaded.push_back({standing.origin.x+c.x*standing.cell.x+standing.cell.x/2,standing.origin.y+c.y*standing.cell.y+standing.cell.y/2,
                                standing.origin.z+c.z*standing.cell.z+standing.cell.z/2});
    }
    for(const Cell c:standing.cells)r.standing+=IsSolid(c) ? 1u : 0u;
    const std::size_t layer=static_cast<std::size_t>(standing.size.x)*static_cast<std::size_t>(standing.size.z);
    std::vector<std::uint8_t> foot(layer,0);
    for(std::size_t i=0;i<standing.cells.size();++i)if((standing.cells[i]&kAnchored)!=0 && MaterialOf(standing.cells[i])!=Material::rubble)foot[i%layer]=1;
    for(const std::uint32_t c:w.state.lostGround)if(c<layer)foot[c]=0;
    for(std::size_t c=0;c<layer;++c)if(foot[c]!=0)r.foot.push_back(static_cast<std::uint32_t>(c));
    for(const auto& [id,b]:w.bodies)r.bytes+=GridOf(w.state,id)->cells.size()*2+b.memory.seen.size()+b.memory.broken.size()+b.memory.quads.size()*4;
    for(const net::FallenBody& f:w.state.fallen) {
        Works::Body& b=w.bodies.at(f.at.body);
        if(!b.form || dirty.count(f.at.body)!=0) {
            b.seen=b.buried->stay.empty() ? f.grid : std::make_shared<const Grid>(Without(*f.grid,b.buried->stay));
            auto form=std::make_shared<Form>(FormOf(*b.seen));
            if(!(form->kg>0) && b.seen!=f.grid)*form=FormOf(*f.grid);      // all of it is in the ground: no body, but it is still asked where it is
            b.form=std::move(form);
        }
        r.forms[f.at.body]=b.form;
        r.footings[f.at.body]=b.buried;
    }
    Account& a=r.account;
    a.was=w.was;a.shot=w.shot;a.dust=w.dust;
    for(const Cell c:standing.cells)if(IsSolid(c))++(MaterialOf(c)==Material::rubble ? a.rubble : a.stands);
    for(const net::FallenBody& f:w.state.fallen)for(const Cell c:f.grid->cells)a.blocks+=IsSolid(c) ? 1u : 0u;
    a.lost=a.was-(std::min)(a.was,a.stands+a.blocks+a.rubble);
    spent(r.spent.events);
    if(!job.shown)return;
    if(job.parts && (job.whole || r.lost))r.loose=Loosened(standing,job.parts->rest);

    // ---- What is shown and what is met, both of the same grids ----
    const auto plan=[&](BodyId id,std::vector<ChunkId> faces) {
        Works::Body& b=w.bodies.at(id);
        const std::shared_ptr<const Grid>& g=id==kStanding ? w.state.standing : b.seen;
        Unique(&faces);
        if(faces.empty() || job.bare)return;
        auto p=std::make_shared<SurfacePlan>();
        spent(r.spent.shapes);
        PlanSurface(*g,b.shell.get(),faces,&b.memory,p.get());
        spent(r.spent.plans);
        b.planned=p->version;
        SurfaceJob s;
        s.shape=g;s.shell=b.shell;s.meshes=w.meshes;s.inside=w.inside;s.plan=std::move(p);
        queue(b.surface,std::move(s));
    };
    const Dirty& stands=dirty[kStanding];
    std::vector<ChunkId> cells=job.whole ? AllChunks(standing) : stands.cells;
    Unique(&cells);
    if(job.now!=nullptr && !Alike(*job.now,standing))job.now=nullptr;
    // Made anew, most of it is what stands there: only what differs is touched, and what is drawn and not met yet.
    if(job.whole && job.now!=nullptr)cells.erase(std::remove_if(cells.begin(),cells.end(),[&](ChunkId c) {
        bool same=job.soft.count(c)==0;
        EachOf(standing,c,[&](std::uint32_t i) { same=same && standing.cells[i]==job.now->cells[i]; });
        return same;
    }),cells.end());
    if(!cells.empty()) {
        if(!MakeShapes(port,standing,cells,&r.shapes) || !Additions(port,standing,job,cells,r)){*why="Havok refused a shape";return;}
        r.shaped=true;
    }
    plan(kStanding,job.whole ? AllChunks(standing) : stands.faces);
    for(const net::FallenBody& f:w.state.fallen) {
        const BodyId id=f.at.body;
        const auto d=dirty.find(id);
        const auto came=from.find(id);
        const bool joined=job.whole || came!=from.end(),woke=std::find(woken.begin(),woken.end(),id)!=woken.end();
        if(!joined && !woke && (d==dirty.end() || d->second.Empty()))continue;
        Works::Body& b=w.bodies.at(id);
        Result::Body out;
        out.id=id;out.joined=joined;out.woken=woke;
        out.from=came!=from.end() ? came->second : kStanding;
        std::uint32_t boxes=0;
        out.grid=b.seen;
        for(const Cell c:b.seen->cells)out.cells+=IsSolid(c) ? 1u : 0u;
        out.shape=MakeBodyShape(port,*b.seen,b.buried->cuts,&boxes);    // none: no body, and no picture of one
        r.bodies.push_back(out);
        plan(id,joined ? AllChunks(*f.grid) : d!=dirty.end() ? d->second.faces : std::vector<ChunkId>{});
        r.bodies.back().surface=b.surface;r.bodies.back().planned=b.planned;
    }
    // ---- And what lies about ----
    spent(r.spent.shapes);
    if(job.unlittered)w.litterDrawn.clear();
    if(!job.bare && job.floor!=nullptr) {
        Strew(&w.litter,lost,static_cast<std::uint32_t>(r.hash),standing,*job.floor);
        for(const auto& [n,band]:w.litter.bands) {
            Works::Body& b=w.litterDrawn[n];
            if(band.other || b.surface==nullptr) {
                const bool begins=b.surface==nullptr || band.anew;
                if(begins){b=Works::Body{};b.surface=std::make_shared<Surface>();}
                auto p=std::make_shared<SurfacePlan>();
                PlanSurface(*band.grid,nullptr,begins ? AllChunks(*band.grid) : band.dirty,&b.memory,p.get());
                b.planned=p->version;
                SurfaceJob s;
                s.shape=band.grid;s.meshes=w.meshes;s.inside=w.inside;s.plan=std::move(p);
                queue(b.surface,std::move(s));
                r.strewn.push_back({n,b.surface,b.planned});
            }
            r.bytes+=band.grid->cells.size()*3+b.memory.quads.size()*4;
        }
        if(!r.strewn.empty())r.litter=std::make_shared<const Litter>(w.litter);
    }
    a.litter=static_cast<std::uint32_t>(w.litter.pieces.size());
    r.surface=w.bodies.at(kStanding).surface;r.planned=w.bodies.at(kStanding).planned;
    spent(r.spent.plans);
}
}  // namespace

void Prepare(Job& job) noexcept {
    const auto made=std::make_shared<Job::Made>();
    try { Make(job,*made); }
    catch(const std::exception&) { made->why="out of memory"; }
    job.made=made;
}

std::unique_ptr<Result> Work(Port& port,Job&& job,const std::function<void(std::shared_ptr<Surface>,SurfaceJob&&)>& queue) noexcept {
    auto r=std::make_unique<Result>(port);
    const double t=Ms(),before=job.made ? job.made->sourceMs+job.made->cutMs : 0;
    try {
        std::string why;
        Do(port,job,queue,*r,&why);
        r->refused=std::move(why);
    } catch(const std::exception&) { r->refused="out of memory"; }
    r->ms=before+Ms()-t;
    return r;
}

}  // namespace crew::voxel
