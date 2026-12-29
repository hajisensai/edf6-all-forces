// A standing building's collision (src/voxel_collision.cpp) against a port that records: what is made, changed and let go,
// in which order, what is taken back when something is refused, and that every reference is given up once.
#include "voxel_core_fixture.h"
#include "voxel_port_fixture.h"
#include <cmath>
#include <set>

using namespace voxeltest;

namespace {
int building=0;                                 // its address is the owner

std::vector<ChunkId> All(const Grid& g) {
    const Int3 c=g.Chunks();
    std::vector<ChunkId> out;
    for(std::int32_t i=0;i<c.x*c.y*c.z;++i)out.push_back(static_cast<ChunkId>(i));
    return out;
}
BodyLook Look() { BodyLook l;l.filter=collisiongroup::Compose(kStandingLayer,7,0,0);l.owner=&building;return l; }
bool Inside(const Block& b,const float p[3]) { return p[0]>b.low[0] && p[0]<b.high[0] && p[1]>b.low[1] && p[1]<b.high[1] && p[2]>b.low[2] && p[2]<b.high[2]; }

// The picture and the collision: the middle of every solid cell is in exactly one box of the bodies, of every empty one in none.
bool SameAsGrid(const Recorder& port,const Grid& g) {
    std::vector<int> in(g.cells.size(),0);
    for(const auto& [id,b]:port.bodies)for(const Block& box:b.shape->boxes)
        for(std::int32_t y=0;y<g.size.y;++y)for(std::int32_t z=0;z<g.size.z;++z)for(std::int32_t x=0;x<g.size.x;++x) {
            const Int3 c=Centre(g,{x,y,z});
            const float p[3]{c.x/256.0f,c.y/256.0f,c.z/256.0f};
            if(Inside(box,p))++in[g.Index(x,y,z)];
        }
    for(std::size_t i=0;i<in.size();++i)if(in[i]!=(IsSolid(g.cells[i]) ? 1 : 0))return false;
    return true;
}
struct World {                                  // everything a refusal must leave as it was
    std::map<std::uint32_t,const void*> bodies;
    bool stock;
    std::uint32_t refs;
    explicit World(const Recorder& p) : stock(p.stock),refs(p.Refs()) { for(const auto& [id,b]:p.bodies)bodies[id]=b.shape; }
    bool operator==(const World& o) const { return bodies==o.bodies && stock==o.stock && refs==o.refs; }
};

void BlocksAreTheCells() {
    Grid g=Office({37,34,26},{128,136,150},{-900,-333,771});
    Recorder port;
    ShapeSet set;
    Check(MakeShapes(port,g,All(g),&set) && set.version==g.version && set.chunks.size()==All(g).size(),"the shapes of every chunk");
    Collider c(port);
    Check(c.Take(g.Chunks(),{},Look(),std::move(set)),"taken");
    Check(SameAsGrid(port,g),"a box where there is matter, none where there is not");
    Recorder one;
    std::uint32_t boxes=0;
    const ShapeHandle whole=MakeBodyShape(one,g,{},&boxes);
    Check(Valid(whole) && boxes==static_cast<Recorder::Shape*>(whole.shape)->boxes.size() && boxes>1,"a body's one shape");
    const BodyHandle body=one.MakeStatic(whole,{},{});
    one.Release(whole);
    Check(SameAsGrid(one,g),"a fallen body's boxes are its cells, past sixteen of them too");
    one.Destroy(body);
    // Of a row that stands a little in the ground, what is over it; the rest whole.
    GroundCut cut{g.origin.y+48,{}};
    std::size_t whole_=0;
    for(std::uint32_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i])){++whole_;if(i<static_cast<std::uint32_t>(g.size.x*g.size.z))cut.cells.push_back(i);}
    const ShapeHandle bare=MakeBodyShape(one,g,{cut},&boxes);
    float low=1e9f;double volume=0;
    for(const Block& b:static_cast<Recorder::Shape*>(bare.shape)->boxes){low=std::min(low,b.low[1]);volume+=static_cast<double>(b.high[0]-b.low[0])*(b.high[1]-b.low[1])*(b.high[2]-b.low[2]);}
    const double cell=static_cast<double>(g.cell.x)*g.cell.y*g.cell.z/(256.0*256*256);
    Check(!cut.cells.empty() && low==(g.origin.y+48)/256.0f,"the lowest row from the ground up");
    Check(std::abs(volume-cell*(static_cast<double>(whole_)-static_cast<double>(cut.cells.size())*48/g.cell.y))<0.01,"and nothing else is gone of it");
    one.Release(bare);
    Check(!Valid(MakeBodyShape(one,Blank({4,4,4},{128,128,128}),{},&boxes)) && boxes==0 && one.live.empty(),"nothing solid: no shape");
}

void TakesOver() {
    const Grid g=Office({37,34,26});
    Recorder port;
    ShapeSet set;
    MakeShapes(port,g,All(g),&set);
    port.Clear();
    Pose pose;pose.position[0]=100;
    {
        Collider c(port,0);
        Check(c.Take(g.Chunks(),pose,Look(),std::move(set)) && c.Taken() && c.Version()==g.version,"taken");
        Check(!port.stock && c.Bodies()==port.bodies.size() && !port.bodies.empty(),"the stock's are out, ours are in");
        Check(port.said.back()=="hide" && port.Count("hide")==1,"the stock's last: never neither");
        for(const auto& [id,b]:port.bodies)
            Check(b.type==0 && b.filter==Look().filter && b.owner==&building && b.pose.position[0]==100 && !port.Fallen({id}),"as the stock's was");
        ShapeSet again;
        MakeShapes(port,g,All(g),&again);
        const World was(port);
        Check(!c.Take(g.Chunks(),pose,Look(),std::move(again)) && World(port).bodies==was.bodies,"once");
        port.Clear();
        c.Drop(true);
        Check(port.said.front()=="show" && port.stock && port.bodies.empty() && !c.Taken(),"dropped: the stock's first");
        Check(port.live.empty(),"every shape let go");
    }
    Check(port.errors==0,"nothing used that was gone");
}

// The stock's stand with ours until ours are sure to be met.
void Overlaps() {
    const Grid g=Office({20,20,20});
    for(const std::uint32_t frames:{1u,3u}) {
        Recorder port;
        Collider c(port,frames);
        const auto take=[&]{ShapeSet s;MakeShapes(port,g,All(g),&s);return c.Take(g.Chunks(),{},Look(),std::move(s));};
        Check(take() && c.Taken() && !c.Alone() && port.stock && port.Count("hide")==0,"both, at first");
        for(std::uint32_t i=1;i<frames;++i)Check(c.Step() && port.stock,"for as long as said");
        // A hole made meanwhile is one in ours; the stock's go in their time.
        Grid hole=g;++hole.version;Fill(hole,{0,16,0},{16,20,16},Empty(Void::carved));
        ShapeSet set;MakeShapes(port,hole,{ChunkOf(g.Chunks(),{0,1,0})},&set);
        Check(c.Commit(std::move(set)) && port.stock,"changed before the stock's went");
        Check(c.Step() && c.Alone() && !port.stock && port.Count("hide")==1 && SameAsGrid(port,hole),"then ours alone");
        Check(c.Step() && port.Count("hide")==1,"once");
        c.Drop(true);
        Check(port.stock && port.Count("show")==1 && port.live.empty(),"and back");
        // In play: the stock's back first, and ours stand with them till a whole step has had them.
        Check(take(),"for once more");
        for(std::uint32_t i=0;i<frames;++i)c.Step();
        port.Clear();
        Check(c.Alone() && !c.Return(7) && c.Returning() && port.stock && c.Bodies()!=0 && SameAsGrid(port,g),"both again");
        for(std::uint32_t i=0;i<=frames;++i)Check(!c.Return(7+(i==0 ? 0 : i)) && c.Step() && port.stock && c.Bodies()!=0,"asked twice in a frame, too");
        Check(c.Return(7+frames+1) && !c.Taken() && !c.Returning() && port.live.empty() && port.stock && port.Count("show")==1 && port.Count("hide")==0,"then the stock's alone");
        Check(take(),"and yet again");
        for(std::uint32_t i=0;i<frames;++i)c.Step();
        port.refuseShow=true;
        Check(!c.Return(20) && !c.Returning() && c.Alone() && SameAsGrid(port,g),"not to be put back: ours stand");
        port.refuseShow=false;
        Check(!c.Return(80) && c.Returning() && c.Drop(true) && port.stock && port.live.empty(),"the mission's end does not wait");
        // Dropped before they went: there is nothing to put back.
        port.Clear();
        Check(take(),"again");
        c.Drop(true);
        Check(port.stock && port.Count("show")==0 && port.live.empty() && !c.Taken(),"dropped with both there");
        // The stock's refuse to go.
        Check(take(),"and again");
        for(std::uint32_t i=1;i<frames;++i)c.Step();
        port.Clear();port.refuseAt=0;
        Check(!c.Step() && !c.Taken() && port.stock && port.live.empty() && port.bodies.empty(),"they would not go: ours do");
        Check(port.errors==0,"nothing used that was gone");
    }
}

// A Take in parts: nothing of the stock's goes before the last of ours is there, wherever it is broken off. And a stock's that
// cannot be put back leaves ours standing.
void InParts() {
    const Grid g=Office({40,40,40});
    Recorder port;
    Collider c(port,1);
    ShapeSet set;MakeShapes(port,g,All(g),&set);
    Check(c.Begin(g.Chunks(),{},Look(),std::move(set)) && port.bodies.empty(),"begun");
    int calls=0;
    while(!c.Filled() && calls<200) {
        Check(c.Step() && !c.Alone() && port.stock,"the stock's till the last");
        const std::size_t had=port.bodies.size();
        Check(c.Fill([] { return false; }) && port.bodies.size()==had+1,"one at a time");
        ++calls;
    }
    Check(calls>10 && SameAsGrid(port,g) && port.stock && c.Step() && c.Alone() && !port.stock,"then ours alone");
    port.Clear();port.refuseAt=0;
    Check(!c.Drop(true) && c.Taken() && c.Alone() && SameAsGrid(port,g),"the stock's cannot come back: ours stand");
    port.Clear();
    Check(c.Drop(true) && port.stock && port.live.empty(),"and when they can");
    MakeShapes(port,g,All(g),&set);
    c.Begin(g.Chunks(),{},Look(),std::move(set));
    int n=0;
    c.Fill([&n] { return ++n<4; });
    Check(!c.Filled() && c.Drop(true) && port.stock && port.live.empty() && port.bodies.empty(),"broken off in the middle: nothing left");
    MakeShapes(port,g,All(g),&set);
    c.Begin(g.Chunks(),{},Look(),std::move(set));
    c.Fill([] { return false; });
    port.Clear();port.refuseAt=0;
    Check(!c.Fill([] { return true; }) && !c.Taken() && port.stock && port.live.empty() && port.bodies.empty() && port.errors==0,"refused in the middle");
}

// Every call of a Take, of a Commit, refused in turn: afterwards the world is what it was, and the next one works.
void RefusedAnywhere() {
    const Grid whole=Office({37,34,26});
    Grid holed=whole;
    Dirty dirty;
    Apply(holed,Event(CarveKind::blast,Centre(whole,{2,10,10}),60,0,5),&dirty);
    Fill(holed,{0,16,0},{16,32,16},Empty(Void::carved));       // a chunk with nothing left in it
    ++holed.version;
    std::set<ChunkId> ids(dirty.cells.begin(),dirty.cells.end());
    ids.insert(ChunkOf(holed.Chunks(),{0,1,0}));
    const ChunkId filled=ChunkOf(holed.Chunks(),{2,2,1});       // and one that had nothing and has now
    ids.insert(filled);
    Grid first=whole;
    Fill(first,{32,32,16},{37,34,26},Empty(Void::outside));
    Put(holed,{33,32,17},Solid(Material::rubble));
    const std::vector<ChunkId> changed(ids.begin(),ids.end());

    int takes=0,commits=0;
    for(int refuse=0;;++refuse) {
        Recorder port;
        ShapeSet set;
        MakeShapes(port,first,All(first),&set);
        port.Clear();port.refuseAt=refuse;
        Collider c(port,0);
        const bool taken=c.Take(first.Chunks(),{},Look(),std::move(set));
        if(taken){Check(refuse>4,"some were refused");break;}
        ++takes;
        Check(port.bodies.empty() && port.stock && port.live.empty() && !c.Taken() && port.errors==0,"a Take refused: as if never asked");
        port.Clear();
        MakeShapes(port,first,All(first),&set);
        Check(c.Take(first.Chunks(),{},Look(),std::move(set)) && SameAsGrid(port,first),"and it can be asked again");
    }
    for(int refuse=0;;++refuse) {
        Recorder port;
        ShapeSet set;
        MakeShapes(port,first,All(first),&set);
        Collider c(port,0);
        c.Take(first.Chunks(),{},Look(),std::move(set));
        Check(MakeShapes(port,holed,changed,&set),"the changed chunks' shapes");
        std::uint32_t given=0;
        for(const ChunkShape& s:set.chunks)given+=Valid(s.shape);
        std::vector<Block> over;
        for(const ChunkShape& s:set.chunks)over.push_back(s.bounds);
        World was(port);
        was.refs-=given;                        // the set's own, let go whatever comes of it
        std::map<std::uint32_t,int> ids0;
        for(const auto& [id,b]:port.bodies)ids0[id]=1;
        port.Clear();port.refuseAt=refuse;
        const bool done=c.Commit(std::move(set));
        Check(port.errors==0,"nothing used that was gone");
        if(!done) {
            ++commits;
            Check(World(port)==was && c.Version()==first.version && SameAsGrid(port,first),"a Commit refused: all of it as before");
            Check(port.woken.empty(),"nobody woken for nothing");
            continue;
        }
        Check(c.Version()==holed.version && SameAsGrid(port,holed),"the holes are open, the walls are there");
        int kept=0;
        for(const auto& [id,b]:port.bodies)kept+=ids0.count(id)!=0;
        Check(port.Count("static")==1 && port.Count("destroy")==1 && kept==static_cast<int>(ids0.size())-1 && port.bodies.size()==ids0.size(),
              "one body made, one gone, every other the same one");
        Check(port.said.back()=="destroy" && port.woken.size()==1,"a body goes last; what stood there is woken, and the world is asked who that is but once");
        for(const Block& s:over)for(int a=0;a<3;++a)
            Check(port.woken[0].low[a]<=s.low[a]-0.2f && port.woken[0].high[a]>=s.high[a]+0.2f,"over all of what changed");
        Check(port.Refs()==2*port.bodies.size(),"one reference the body's, one the collider's");
        c.Drop(false);
        Check(port.live.empty() && !port.stock,"dropped without the stock's");
        break;
    }
    Check(takes>5 && commits>2,"every step was refused once");
    // On the worker: the third shape refused, the two before it let go.
    Recorder port;
    port.refuseAt=2;
    ShapeSet set;
    Check(!MakeShapes(port,whole,All(whole),&set) && port.live.empty() && set.chunks.empty(),"shapes: all or none");
}

void OddSets() {
    const Grid g=Office({20,20,20});
    Recorder port;
    Collider c(port);
    ShapeSet set;
    MakeShapes(port,g,{0},&set);
    Check(!c.Commit(std::move(set)) && port.live.empty(),"a Commit before the Take");
    MakeShapes(port,g,All(g),&set);
    c.Take(g.Chunks(),{},Look(),std::move(set));
    const auto refused=[&](auto change,const char* what) {
        ShapeSet s;
        MakeShapes(port,g,{0,1},&s);
        ++s.version;
        change(s);
        const std::uint32_t had=port.Refs(),bodies=static_cast<std::uint32_t>(c.Bodies());
        std::uint32_t given=0;
        for(const auto& k:s.chunks)given+=Valid(k.shape);
        Check(!c.Commit(std::move(s)) && port.Refs()==had-given && c.Bodies()==bodies && c.Version()==g.version,what);
    };
    refused([](ShapeSet& s){s.version-=2;},"an older set than the one there is");
    refused([](ShapeSet& s){s.chunks[1].chunk=0;},"a chunk twice");
    refused([](ShapeSet& s){s.chunks[0].chunk=60000;},"a chunk there is not");
    refused([](ShapeSet& s){s.chunks[0].boxes=0;},"a shape without boxes");
    // Moved with the room's origin: the bodies by the game, the next one made where the others are.
    for(const auto& [id,b]:port.bodies)Check(b.pose.position[1]==0,"where it was");
    const float offset[3]{-1000,2,300};
    c.Shift(offset);
    Grid hole=g;
    ++hole.version;
    const ChunkId top=ChunkOf(g.Chunks(),{0,1,0});
    Fill(hole,{0,16,0},{16,20,16},Empty(Void::carved));
    MakeShapes(port,hole,{top},&set);
    Check(c.Commit(std::move(set)),"emptied");
    ++hole.version;
    Fill(hole,{3,16,3},{5,17,5},Solid(Material::rubble));
    MakeShapes(port,hole,{top},&set);
    port.Clear();
    ShapeSet old;
    Check(c.Commit(std::move(set),&old) && port.Count("static")==1,"rubble where nothing was");
    Check(old.chunks.size()==1 && !Valid(old.chunks[0].shape),"and nothing of old to let go");
    {   // What it had till then is the caller's to free: its last hold is not let go in the call.
        const std::size_t had=port.live.size();
        MakeShapes(port,hole,{top},&set);
        Check(c.Commit(std::move(set),&old) && port.live.size()==had+1 && old.chunks.size()==1 && Valid(old.chunks[0].shape),"the old one is handed out");
        for(ChunkShape& s:old.chunks)port.Release(s.shape);
        Check(port.live.size()==had && port.errors==0,"and goes with the caller's word");
        Grid none=hole;Fill(none,{0,16,0},{16,20,16},Empty(Void::carved));
        MakeShapes(port,none,{top},&set);
        Check(c.Commit(std::move(set),&old) && port.live.size()==had && Valid(old.chunks[0].shape),"of an emptied one too");
        for(ChunkShape& s:old.chunks)port.Release(s.shape);
        MakeShapes(port,hole,{top},&set);
        Check(port.live.size()==had && c.Commit(std::move(set)),"back");
        port.woken.resize(1);
    }
    const Recorder::Made& b=port.bodies.rbegin()->second;
    Check(b.pose.position[0]==-1000 && b.pose.position[1]==2 && b.pose.position[2]==300,"in the room's new place");
    Check(port.woken.size()==1 && port.woken[0].low[0]<-1000-1 && port.woken[0].high[0]>-1000+6,"woken there too");
    // More boxes than a compound has room for: refused before Havok is asked.
    Grid many=Blank({64,64,64},{128,128,128});
    for(int y=0;y<64;++y)for(int z=0;z<64;++z)for(int x=(y+z)&1;x<64;x+=2)Put(many,{x,y,z},Solid(Material::masonry));
    std::uint32_t boxes=9;
    port.Clear();
    Check(!Valid(MakeBodyShape(port,many,{},&boxes)) && boxes==0 && port.said.empty(),"131072 boxes");
    Check(MakeShapes(port,many,{0},&set) && set.chunks[0].boxes==2048,"a chunk's worst is well inside");
    for(ChunkShape& s:set.chunks)port.Release(s.shape);
    // A roof that ends inside a cell: whoever makes the shape may give any box.
    Block half;half.high[0]=half.high[2]=0.5f;half.high[1]=0.31f;
    const ShapeHandle s=port.MakeShape({half});
    Check(Valid(s),"a box off the cell lines");
    port.Release(s);
    Check(port.errors==0,"nothing used that was gone");
}
// The stock's worst: chunks of a thousand, four thousand and 25681 boxes, two and a half thousand of them. The shapes are there when
// the game's thread takes them over; it makes none, goes through no boxes, and stops wherever it is told to.
void StockScale() {
    Recorder port;
    ShapeSet set;
    std::vector<Block> boxes(25681);
    for(std::size_t i=0;i<boxes.size();++i) {
        const int at[3]={static_cast<int>(i%32),static_cast<int>(i/1024),static_cast<int>(i/32%32)};
        for(int a=0;a<3;++a){boxes[i].low[a]=static_cast<float>(at[a])*0.25f;boxes[i].high[a]=boxes[i].low[a]+0.2f;}
    }
    const Int3 many{11,12,20};                  // 2640
    for(std::uint32_t c=0;c<2640;++c) {
        const std::uint32_t n=c==0 ? 25681u : c<=94 ? 4000u : 1000u;
        ChunkShape s;
        s.chunk=c;s.boxes=n;s.shape=port.MakeShape({boxes.begin(),boxes.begin()+n});
        for(int a=0;a<3;++a)s.bounds.high[a]=8;
        set.chunks.push_back(s);
    }
    port.said.clear();port.closed=1;
    Collider c(port);
    Check(c.Begin(many,{},Look(),std::move(set)),"begun");
    int frames=0;
    while(!c.Filled() && frames<3000) {
        int left=15;
        const int was=port.bodily;
        Check(c.Fill([&] { return --left>0; }) && port.stock,"the stock's stand till all of ours do");
        Check(port.bodily-was<=15,"as many a frame as it is let");
        ++frames;
    }
    while(!c.Alone() && frames<3000){c.Step();++frames;}
    Check(frames<=2640/15+4 && c.Alone() && !port.stock && c.Bodies()==2640,"in under three seconds");
    ShapeSet hit;
    hit.version=1;
    port.closed=0;
    ChunkShape s;s.chunk=0;s.boxes=25680;s.shape=port.MakeShape({boxes.begin(),boxes.end()-1});s.bounds.high[0]=s.bounds.high[1]=s.bounds.high[2]=8;
    hit.chunks.push_back(s);
    port.closed=1;
    const int was=port.bodily;
    Check(c.Commit(std::move(hit)) && port.bodily-was==1,"a hit on the worst of them is one body's shape changed");
    Check(port.late==0 && port.errors==0 && c.Drop(true) && port.live.empty(),"no shape made meanwhile, none left");
    port.closed=0;
}

// What lies askew is met on its faces, not on the box round it; a grid's slabs come with its bricks.
void Askew() {
    const auto forms=std::make_shared<Forms>();
    Plate roof{};
    roof.axis=1;roof.corners=4;roof.depth=-51;
    const std::int16_t at[4][3]{{0,0,0},{0,0,512},{512,256,512},{512,256,0}};
    std::copy(&at[0][0],&at[0][0]+12,&roof.at[0][0]);
    forms->plates={roof};
    const Block b{{0,-51.0f/256,0},{2,1,2},forms,0,{0,0,0}};
    const Prism prism=PrismOf(b);
    Check(prism.count==8 && prism.sides==6,"four corners and four under them");
    bool out=true;
    for(int k=0;k<prism.sides;++k)for(int c=0;c<prism.count;++c) {
        const float* const p=prism.planes[k],* const v=prism.corners[c];
        out=out && p[0]*v[0]+p[1]*v[1]+p[2]*v[2]<=p[3]+1e-5f;
    }
    Check(out && prism.planes[0][1]>0.8f && prism.planes[1][1]<-0.8f,"every plane is outside; the surface's looks up");
    const auto down=[&](float x,float z,float from,float to) {
        const float p[3]{x,from,z},q[3]{x,to,z};
        float t=1;
        return Meets(b,p,q,&t) ? from+(to-from)*t : -9.0f;
    };
    Check(std::abs(down(1,1,3,-3)-0.5f)<1e-4f && std::abs(down(0.2f,1,3,-3)-0.1f)<1e-4f && std::abs(down(1.8f,1,3,-3)-0.9f)<1e-4f,"on the slope");
    Check(std::abs(down(1,1,-3,3)-(0.5f-51.0f/256))<1e-4f,"on its underside");
    Check(down(0.2f,1,3,0.2f)==-9.0f && down(2.1f,1,3,-3)==-9.0f && down(1.8f,1,-3,0.5f)==-9.0f,"not in the air of the box round it");
    float t=1;
    const float in[3]{1,0.45f,1},on[3]{1,-3,1};
    Check(Meets(b,in,on,&t) && t==0,"begun inside");
}
}  // namespace

int main() {
    BlocksAreTheCells();
    Askew();
    TakesOver();
    Overlaps();
    InParts();
    RefusedAnywhere();
    OddSets();
    StockScale();
    return Done("voxel_collision");
}
