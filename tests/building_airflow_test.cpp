// The real CPU path with synthetic indexed wall sections. No game or GPU.
#include "building_airflow_compile.h"
#include <cstdio>
#include <limits>

namespace {
using namespace crew::buildingair;
using namespace crew::buildingair::geometry;
int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){std::printf("FAIL line %d: %s\n",__LINE__,#x);++failures;}}while(false)
bool Close(float a,float b) {return std::fabs(a-b)<.001f;}
void Quad(geo::PhysicalModel& m,float l,float r,float low,float high,float z=0) {
    geo::IndexedPiece p;
    p.vertices={{l,low,z},{r,low,z},{r,high,z},{l,high,z}};
    p.indices={0,1,2,0,2,3};
    m.push_back(std::move(p));
}
geo::PhysicalModel Wall(bool door=false,bool tallJambs=false) {
    geo::PhysicalModel m;
    const auto low=door ? 0.f : 1.f;
    const auto l=tallJambs ? 0.f : low,h=tallJambs ? 4.f : 2.5f;
    Quad(m,-3,-1,l,h);Quad(m,1,3,l,h);
    const float x=tallJambs ? 1.f : 3.f;
    Quad(m,-x,x,2.5f,4);
    if(!door)Quad(m,-x,x,0,1);
    return m;
}
Part PartOf(const std::wstring& name,const geo::PhysicalModel& model) {
    const auto shape=Inspect(name,model);
    Part p{};p.name=name;
    Store(p.bounds.lo,shape.bounds.low);Store(p.bounds.hi,shape.bounds.high);
    return p;
}
void Geometry() {
    const auto wall=Wall();
    const auto actual=Inspect(L"stone",wall);
    CHECK(actual.holes.size()==1);
    CHECK(Inspect(L"door",Wall(true)).holes.size()==1);
    CHECK(Inspect(L"wall",Wall(false,true)).holes.size()==1);
    CHECK(Inspect(L"wall",Wall(true,true)).holes.size()==1);
    if(!actual.holes.empty()) {
        const auto& g=actual.holes[0];
        CHECK(Close(g.width,2) && Close(g.height,1.5f));
        CHECK(Close(g.center.x,0) && Close(g.center.y,1.75f));
        CHECK(Close(g.normal.z,1) && Close(g.normal.x,0));
    }
    auto glass=wall;
    Quad(glass,-1,1,1,2.5f,.02f);
    CHECK(Inspect(L"stone",glass).holes.empty());
    auto thin=wall;
    Quad(thin,.77f,.93f,1,2.5f,-.007f);
    CHECK(Inspect(L"stone",thin).holes.empty());
    const Gap opening{{0,1.75f,0},{0,0,1},2,1.5f};
    const auto surround=PartOf(L"frame",wall);
    CHECK(Covers(opening,surround.bounds));
    CHECK(!SealedBy(opening,surround,wall));
    CHECK(SealedBy(opening,surround,thin));
    CHECK(SealedBy(opening,surround,glass));
    CHECK(SealedBy(opening,surround,{}));
    auto damaged=wall;damaged.front().indices[0]=65000;
    CHECK(SealedBy(opening,surround,damaged));
    auto solid=geo::PhysicalModel{};
    Quad(solid,-3,3,0,4);
    CHECK(Inspect(L"texture",solid).holes.empty());
    CHECK(Inspect(L"window",solid).holes.empty());
    auto backing=wall;Quad(backing,-3,3,0,4,-.5f);
    CHECK(Inspect(L"stone",backing).holes.empty());
    auto broken=wall;broken[0].indices[0]=65533;
    CHECK(!Inspect(L"stone",broken).bounds.set);
    broken=wall;broken[0].vertices[0].x=std::numeric_limits<float>::quiet_NaN();
    CHECK(!Inspect(L"stone",broken).bounds.set);
    broken=wall;broken.erase(broken.begin()+1);
    CHECK(Inspect(L"stone",broken).holes.empty());
    broken=wall;broken.pop_back();
    CHECK(Inspect(L"stone",broken).holes.empty());
    auto tilted=wall;
    for(auto& p:tilted)for(auto& v:p.vertices)v=buildingmotion::Rotate(v,{0,.61f,0});
    const auto angle=Inspect(L"angle",tilted);
    CHECK(angle.holes.size()==1);
    if(!angle.holes.empty())CHECK(Close(angle.holes[0].normal.x,std::sin(.61f)));
}
void InclinedDecks() {
    geo::PhysicalModel model;
    const auto patch=[&](float z0,float z1,float y0,float y1,bool roof) {
        geo::IndexedPiece p;
        p.vertices={{-2,y0,z0},{-2,y1,z1},{2,y1,z1},{2,y0,z0}};
        p.indices=roof ? std::vector<std::uint16_t>{2,1,0,3,2,0} : std::vector<std::uint16_t>{0,1,2,0,2,3};
        model.push_back(std::move(p));
    };
    // A continuous double-panel slope, including both independent
    // horizontal landings, and one window opening on each storey.
    patch(-4,0,0,2,false);patch(0,4,2,4,false);patch(-4,4,3,7,true);
    for(float y:{0.f,4.f}) {
        const float z=y>0 ? 4.f : -4.f,other=y>0 ? 8.f : -8.f;
        patch((std::min)(z,other),(std::max)(z,other),y,y,false);
        patch((std::min)(z,other),(std::max)(z,other),y+3,y+3,true);
        for(auto p:Wall()) {
            for(auto& v:p.vertices){v.y+=y;v.z=other;}
            model.push_back(std::move(p));
        }
    }
    const auto profile=Inspect(L"decks",model);
    CHECK(profile.holes.size()==2 && profile.ramps.size()==1);
    if(profile.ramps.empty())return;
    const auto& r=profile.ramps.front();
    CHECK(r.floor0==0 && r.floor1==4 && r.roof0==3 && r.roof1==7 && r.depth==24);
    auto changed=model;
    changed[0].indices={0,1,2,0,1,2};
    CHECK(Inspect(L"one half drawn twice",changed).ramps.empty());
    changed=model;changed.erase(changed.begin()+3);
    CHECK(Inspect(L"no lower landing",changed).ramps.empty());
    changed=model;changed.erase(changed.begin()+2);
    CHECK(Inspect(L"no roof",changed).ramps.empty());
    changed=model;
    for(auto& v:changed[1].vertices)if(v.z==0)v.z=.0001f;
    CHECK(Inspect(L"broken seam",changed).ramps.empty());
    changed=model;Quad(changed,-2,-1.5f,2,5);
    const auto intrusion=Inspect(L"column",changed);
    CHECK(intrusion.ramps.size()==1 && intrusion.ramps[0].u0==-1.5f && intrusion.ramps[0].u1==2);
    changed=model;Quad(changed,-2,2,2,5);
    CHECK(Inspect(L"wall",changed).ramps.empty());
    changed=model;Quad(changed,-2,2,0,3,-4);
    CHECK(Inspect(L"closed lower entrance",changed).ramps.empty());
    changed=model;Quad(changed,-2,2,4,7,4);
    CHECK(Inspect(L"closed upper entrance",changed).ramps.empty());
    changed=model;
    for(auto& p:changed)for(auto& v:p.vertices){const auto x=v.x;v.x=v.z;v.z=-x;}
    const auto rotated=Inspect(L"rotated",changed);
    CHECK(rotated.ramps.size()==1 && !rotated.ramps[0].acrossX);
    auto models=std::make_shared<geo::Shapes>();
    models->physical[L"decks"]=model;
    Quad(models->physical[L"obstruction"],-2,2,2,5);
    auto parts=std::make_shared<std::vector<Part>>();
    for(const auto* key:{L"decks",L"obstruction"})parts->push_back(PartOf(key,models->physical.at(key)));
    Job job{};job.models=models;job.epoch=33;job.stamp=14;
    Compiler compiler;
    const auto submit=[&](unsigned char collision) {
        auto b=std::make_shared<Observation>();b->id=1;b->parts=parts;b->present={3,collision};
        b->world.axes=buildingmotion::Orientation({0,.47f,0});b->world.offset={42,-8,13};
        ++job.revision;job.records=std::make_shared<const Job::Records>(Job::Records{b});
        return compiler.Build(job,[]{return false;});
    };
    const auto valid=submit(0);
    CHECK(valid->scene->ramps.size()==1 && valid->scene->ramps[0].lower==-8 &&
          valid->scene->ramps[0].upper==-4 && valid->scene->enclosures.empty());
    CHECK(submit(1)->scene->ramps.empty());
    CHECK(submit(2)->scene->ramps.empty());
    CHECK(submit(3)->scene->ramps.empty());
    job.shift={32768,-64,-65536};
    const auto restored=submit(0);
    CHECK(restored->scene->ramps.size()==1 && restored->scene->ramps[0].lower==-8 &&
          restored->scene->ramps[0].upper==-4 && valid->scene->ramps.size()==1);
}
void NotificationBursts() {
    PendingRecords queue;
    std::vector<unsigned> batch;
    // A single slot can change many times before the consumer takes
    // the next batch. Distinct registrations still reach the end.
    for(unsigned i=0;i<70000;++i)queue.Push(i%7);
    for(unsigned i=7;i<40000;++i)queue.Push(i);
    for(auto id:{0xffffffffu,0x80000001u,0x80000002u,0xfffffffeu})queue.Push(id);
    for(unsigned i=0;i<40000;++i)queue.Push(i);
    queue.Take(batch);
    CHECK(batch.size()==40004 && queue.counts.peak==40004 && queue.counts.combined==109993);
    CHECK(!queue.counts.lost && !queue.counts.fallback);
    if(batch.size()!=40004)return;
    for(unsigned i=0;i<40000;++i)if(batch[i]!=i)CHECK(false);
    CHECK(batch[40000]==0xffffffffu && batch.back()==0xfffffffeu);
    queue.Push(7);queue.Push(7);queue.Take(batch);
    CHECK(batch.size()==40004);
    batch.clear();queue.Take(batch);
    CHECK(batch.size()==1 && batch[0]==7);
    batch.clear();
    for(unsigned i=0;i<2065;++i)queue.Push(i*511u);
    queue.Take(batch);
    CHECK(batch.size()==2065 && batch.back()==2064u*511u);
    batch.clear();queue.Push(42);queue.Reset();queue.Take(batch);
    CHECK(batch.empty() && !queue.counts.peak && !queue.counts.combined);
}
void FullFacade() {
    geo::PhysicalModel model;
    for(int y=0;y<20;++y)for(int x=0;x<20;++x) {
        auto section=Wall();
        for(auto& piece:section) {
            for(auto& v:piece.vertices){v.x+=6.f*x;v.y+=4.f*y;}
            model.push_back(std::move(piece));
        }
    }
    const auto complete=Inspect(L"apartment",model);
    CHECK(complete.holes.size()==400);
    // Close only the final opening with a thin partial pane.
    Quad(model,114.3f,114.4f,77,78.5f,.02f);
    const auto glazed=Inspect(L"apartment",model);
    CHECK(glazed.holes.size()==399);
    for(const auto& g:glazed.holes)CHECK(g.center.x<113.f || g.center.y<77.f);
    std::vector<Face> faces;geo::Bounds bounds{};
    CHECK(Walk(model,bounds,faces));
    FaceIndex spatial(faces);
    for(unsigned i=0;i<400;++i) {
        const float x=6.f*(i%20),y=4.f*(i/20)+1.75f;
        const auto tilt=buildingmotion::Rotate({0,0,1},{0,float(i%8)*.13f,0});
        const Gap g{{x,y,0},tilt,2,1.5f};
        bool expected=false;
        for(const auto& face:faces)if(Intersects(g,face)){expected=true;break;}
        CHECK(spatial.Blocked(g)==expected);
    }
}
void Opposed() {
    geo::PhysicalModel hall;
    for(float z:{-6.f,6.f})for(auto panel:Wall()) {
        for(auto& v:panel.vertices)v.z=z;
        hall.push_back(std::move(panel));
    }
    auto shape=Inspect(L"hall",hall);
    CHECK(shape.holes.size()==2 && shape.opposed.size()==1);
    auto slab=hall;
    Quad(slab,.65f,.70f,1.3f,1.55f,0.f);
    auto blocked=Inspect(L"hall",slab);
    CHECK(blocked.holes.size()==2 && blocked.opposed.empty());
    auto missing=hall;missing.erase(missing.begin());
    const auto incomplete=Inspect(L"missing_jamb",missing);
    CHECK(incomplete.holes.size()==1 && incomplete.opposed.empty());
    auto staggered=hall;
    for(auto& piece:staggered)for(auto& v:piece.vertices)if(v.z>0)v.y+=.5f;
    CHECK(Inspect(L"different storey",staggered).opposed.empty());
    auto models=std::make_shared<geo::Shapes>();
    models->physical[L"hall"]=hall;
    Quad(models->physical[L"partition"],-3,3,0,4);
    auto parts=std::make_shared<std::vector<Part>>();
    parts->push_back(PartOf(L"hall",hall));
    parts->push_back(PartOf(L"partition",models->physical.at(L"partition")));
    const auto make=[&](unsigned id,unsigned char inside) {
        auto b=std::make_shared<Observation>();b->id=id;b->parts=parts;b->present={3,inside};
        b->world.axes=buildingmotion::Orientation({0,1.570796327f,0});
        b->world.offset={float(id*24),3,7};return b;
    };
    Compiler compiler;
    Job job{};job.models=models;job.revision=1;job.epoch=1;job.stamp=45;
    job.records=std::make_shared<const Job::Records>(Job::Records{make(1,3),make(2,0)});
    auto a=compiler.Build(job,[]{return false;});
    CHECK(a->probes.size()==4 && a->scene->openings.size()==4);
    if(a->scene->openings.size()!=4)return;
    const auto& v=a->scene->openings;
    CHECK(!v[0].opposite && !v[1].opposite && v[2].opposite==4 && v[3].opposite==3);
    CHECK(!v[2].open && !v[3].open);
    a->probes[2].check->clear=true;++job.revision;
    auto b=compiler.Build(job,[]{return false;});
    CHECK(b->scene->openings[2].open && !b->scene->openings[3].open);
    a->probes[3].check->clear=true;++job.revision;
    auto c=compiler.Build(job,[]{return false;});
    CHECK(c->scene->openings[2].open && c->scene->openings[3].open && c->scene->openings[2].opposite==4);
    job.records=std::make_shared<const Job::Records>(Job::Records{make(2,3)});++job.revision;
    auto d=compiler.Build(job,[]{return false;});
    CHECK(d->scene->openings.size()==2 && !d->scene->openings[0].opposite && !d->scene->openings[1].opposite);
    // A foreign placement between two validated apertures must also
    // participate in the clear-path proof. The individual native checks
    // and the cached copy of the source building stay intact.
    auto streamed=std::make_shared<geo::Shapes>();
    streamed->physical[L"panel"]=Wall(); // deliberately differs from the primary archive
    Quad(models->physical[L"panel"],-3.f,3.f,0.f,4.f);
    Quad(streamed->physical[L"edge"],.80f,.82f,1.1f,1.4f);
    geo::IndexedPiece diagonal;
    // Its bounding box crosses a corner of the passage, but every point
    // of the triangle remains outside the opening.
    diagonal.vertices={{.70f,2.90f,0},{1.5f,2.2f,0},{1.5f,2.9f,0}};
    diagonal.indices={0,1,2};
    streamed->physical[L"corner"].push_back(diagonal);
    auto host=make(2,0);
    const auto neighbour=[&](const wchar_t* name,bool secondary,unsigned char flags,float side=0.f) {
        auto other=std::make_shared<Observation>();
        other->id=9001;other->streamed=secondary;other->world=host->world;
        if(secondary)other->shapes=streamed;
        const auto& source=secondary ? streamed : models;
        auto section=PartOf(name,source->physical.at(name));
        other->world.offset=host->world.World({side,0,0});
        other->parts=std::make_shared<const std::vector<Part>>(std::vector<Part>{section});
        other->present={flags};return other;
    };
    const auto insert=[&](std::shared_ptr<Observation> other,bool reversed=false) {
        Job::Records batch{host,std::move(other)};
        if(reversed)std::reverse(batch.begin(),batch.end());
        job.records=std::make_shared<const Job::Records>(std::move(batch));++job.revision;
        return compiler.Build(job,[]{return false;});
    };
    const auto paired=[&](const Published& view,bool expected) {
        std::size_t seen=0;
        for(const auto& w:view.scene->openings)if(w.building==host->id) {
            ++seen;CHECK(w.open);CHECK(bool(w.opposite)==expected);
            CHECK(!w.opposite || view.scene->openings.at(w.opposite-1).building==w.building);
        }
        CHECK(seen==2);
    };
    auto clear=insert(neighbour(L"panel",false,0));
    for(const auto& p:clear->probes)p.check->clear=true;
    ++job.revision;clear=compiler.Build(job,[]{return false;});
    paired(*clear,true);
    for(auto flags:{body,drawn,static_cast<unsigned char>(drawn|body)}) {
        auto obstructed=insert(neighbour(L"panel",false,flags));
        paired(*obstructed,false);
        ++job.revision;paired(*compiler.Build(job,[]{return false;}),false);
    }
    paired(*clear,true); // previous publication cannot be mutated
    paired(*insert(neighbour(L"panel",true,3)),true); // the foreign frame has a real gap
    paired(*insert(neighbour(L"panel",true,3,.5f)),false); // offset jamb
    paired(*insert(neighbour(L"corner",true,3)),true);
    paired(*insert(neighbour(L"corner",true,3,-.4f)),false);
    paired(*insert(neighbour(L"edge",true,3),true),false);
    paired(*insert(neighbour(L"edge",true,3,1.f)),true);
    auto unknown=neighbour(L"panel",true,3);unknown->shapes.reset();
    paired(*insert(unknown),false); // no proof, do not retain a clear connection
    for(const auto offset:{Vec3{32768,-128,-16384},Vec3{-516000,0,8192},Vec3{}}) {
        job.shift=offset;
        paired(*insert(neighbour(L"edge",true,3)),false);
        paired(*insert(neighbour(L"panel",false,0)),true);
    }
}
void Collision() {
    Opening w{};w.width=2;w.height=1.5f;w.normal[2]=1;w.center[1]=1.75f;
    int calls=0;
    const auto ray=[&](Vec3 a,Vec3 b,Vec3& hit) {
        ++calls;hit=(a+b)*.5f;
        return std::fabs(hit.x)>1;
    };
    CHECK(Verify(w,{},ray) && calls==8);
    CHECK(InspectPassage(w,{},ray)==Passage::clear);
    CHECK(InspectPassage(w,{},[](Vec3,Vec3,Vec3&){return false;})==Passage::jambMissing);
    CHECK(InspectPassage(w,{},[](Vec3 a,Vec3,Vec3& hit){hit=a;return true;})==Passage::jambFar);
    CHECK(InspectPassage(w,{},[](Vec3 a,Vec3 b,Vec3& hit){hit=(a+b)*.5f;return true;})==Passage::center);
    CHECK(InspectPassage(w,{},[](Vec3 a,Vec3 b,Vec3& hit) {
        hit=(a+b)*.5f;return std::fabs(hit.x)>1 || hit.y>2;
    })==Passage::corner);
    CHECK(!Verify(w,{},[](Vec3,Vec3,Vec3&){return false;}));
    CHECK(!Verify(w,{},[](Vec3 a,Vec3 b,Vec3& hit){hit=(a+b)*.5f;return true;}));
    CHECK(!Verify(w,{},[](Vec3 a,Vec3 b,Vec3& hit) {
        hit=(a+b)*.5f;return std::fabs(hit.x)>1 || a.z<0;
    }));
    CHECK(!Verify(w,{},[](Vec3 a,Vec3 b,Vec3& hit) {
        hit=(a+b)*.5f;return std::fabs(hit.x)>1 || hit.y>2;
    }));
    CHECK(Verify(w,{100,0,0},[](Vec3 a,Vec3 b,Vec3& hit) {
        hit=(a+b)*.5f;return std::fabs(hit.x-100)>1;
    }));
    w.normal[1]=1;
    CHECK(InspectPassage(w,{},ray)==Passage::invalid);
    CHECK(!Verify(w,{},ray));
}
void ProbeSelection() {
    Published v;
    auto scene=std::make_shared<Scene>();v.scene=scene;
    for(unsigned i=0;i<320;++i) {
        Opening w{};
        w.center[0]=(float(i%20)-10.f)*31.75f;
        w.center[2]=(float(i/20)-8.f)*32.f;
        const auto slot=scene->openings.size();
        scene->openings.push_back(w);v.probes.push_back({slot,std::make_shared<Probe>()});
        if(i%7==0)v.probes.back().check->checked=800;
    }
    auto scalar=v;
    v.bins.Build(v.probes.size(),[&](std::size_t i){return scene->openings[v.probes[i].index].center;});
    for(unsigned i=0;i<300;++i) {
        const float a[]={float((i*91)%1100)-500.f,2.f,float((i*83)%800)-350.f};
        const float b[]={float((i*3)%620)-310.f,0.f,float((i*7)%470)-240.f};
        const Vec3 delta{float(int(i%3)-1)*44.f,0,float(i%4)*21.f};
        const auto* indexed=v.Closest(a,i%2 ? b : nullptr,delta,1000,i*3);
        const auto* linear=scalar.Closest(a,i%2 ? b : nullptr,delta,1000,i*3);
        CHECK((!indexed && !linear) || (indexed && linear && indexed->index==linear->index));
    }
    const float here[]={0,0,0};
    const auto* centre=v.Closest(here,nullptr,{},1000,123);
    CHECK(centre && centre->index==170);
    if(centre)centre->check->checked=1200;
    CHECK(v.Closest(here,nullptr,{},1100,123)==centre);
    CHECK(v.Closest(here,nullptr,{},1300,123)!=centre);
    CHECK(!v.Closest(nullptr,nullptr,{},1000,123));
}
void Sweep() {
    Published view;
    auto scene=std::make_shared<Scene>();view.scene=scene;
    // Same number of candidates as the measured apartment district.
    for(unsigned i=0;i<823;++i) {
        Opening o{};o.center[0]=500+float(i);
        scene->openings.push_back(o);view.probes.push_back({i,std::make_shared<Probe>()});
    }
    view.bins.Build(view.probes.size(),[&](std::size_t i){return scene->openings[i].center;});
    const float here[]={0,0,0};
    ProbeSweep sweep;
    auto mark=[](const Ref* r,std::uint64_t now) {
        if(r){r->check->checked=now;r->check->last=Passage::clear;}
    };
    std::uint64_t now=1000;
    for(unsigned i=0;i<823;++i,now+=16) {
        if(i%6==0)++scene->revision; // refreshed open states
        const auto* r=sweep.Next(view,here,nullptr,{},now);
        CHECK(r && r->check->last==Passage::pending);
        mark(r,now);
    }
    CHECK(!sweep.Next(view,here,nullptr,{},now));
    const auto* repeat=sweep.Next(view,here,nullptr,{},now+16);
    CHECK(repeat && repeat->index==0);mark(repeat,now+16);
    // A newly streamed replacement becomes eligible immediately even
    // when the probe count is unchanged.
    view.probes[500].check=std::make_shared<Probe>();++scene->revision;
    const auto* replacement=sweep.Next(view,here,nullptr,{},now+32);
    CHECK(replacement && replacement->index==500);mark(replacement,now+32);
    const float other[]={1234,0,0};
    const auto* far=sweep.Next(view,here,other,{},now+48);
    CHECK(far && far->index==1);mark(far,now+48);
    const auto* close=sweep.Next(view,here,other,{},now+64);
    CHECK(close && close->index==734);mark(close,now+64);
    // Finished scans sleep until a real deadline or a clock rewind.
    for(auto& r:view.probes)mark(&r,now+80);
    CHECK(!sweep.Next(view,here,nullptr,{},now+96));
    CHECK(!sweep.Next(view,here,nullptr,{},now+112));
    CHECK(sweep.Next(view,here,nullptr,{},1)!=nullptr);
}
void BudgetedSweep() {
    auto scene=std::make_shared<Scene>();scene->geometryRevision=7;
    Published layout;layout.scene=scene;
    const auto fill=[&](unsigned count) {
        ++scene->geometryRevision;scene->openings.clear();layout.probes.clear();
        for(unsigned i=0;i<count;++i) {
            Opening o{};o.center[0]=500.f+i;o.normal[0]=1;o.width=o.height=2;
            scene->openings.push_back(o);layout.probes.push_back({i,std::make_shared<Probe>()});
        }
        layout.bins.Build(layout.probes.size(),[&](std::size_t i){return scene->openings[i].center;});
    };
    fill(1457);
    ProbeSweep sweep;
    std::uint64_t now=1000;
    std::size_t ticks=0,reads=0,rays=0;
    const auto step=[&](unsigned cost,const float* a=nullptr,const float* b=nullptr) {
        ++scene->revision; // collision publication, no change to physical candidates
        std::uint64_t us=0;
        const auto clock=[&]{++reads;return std::chrono::microseconds(us);};
        sweep.Step(layout,a,b,{},now,[&](const Ref& r) {
            const auto before=rays;
            const auto status=InspectPassage(scene->openings[r.index],{},[&](Vec3 from,Vec3 to,Vec3& hit) {
                ++rays;hit=(from+to)*.5f;
                return std::abs(hit.z)>1.f;
            });
            if(rays-before!=8 || status!=Passage::clear)CHECK(false);
            r.check->last=status;r.check->checked=now;r.check->clear=true;us+=cost;
        },clock);
        ++ticks;now+=16;
    };
    while(sweep.counts.initial<1457 && ticks<1457)step(8);
    CHECK(ticks==292 && sweep.counts.initial==1457 && sweep.counts.extra==1165);
    CHECK(sweep.counts.peakUs==40 && rays==1457*8);
    const auto primed=reads;
    for(unsigned i=0;i<10;++i)step(8);
    CHECK(reads==primed && rays==1457*8); // no repeated warm scan or clock calls
    std::printf("first window sweep: %zu steps, %zu full eight-ray checks, %zu extra within budget\n",
                ticks-10,rays/8,sweep.counts.extra);
    layout.probes[1421].check=std::make_shared<Probe>();++scene->geometryRevision;
    step(8);CHECK(layout.probes[1421].check->last==Passage::clear);
    // Idle-clock and slow-clock extremes: no fixed candidate cutoff, no
    // loss of normal near-eye priority or distant sweep progress.
    fill(4097);sweep={};step(0);
    CHECK(sweep.counts.initial==4097 && sweep.counts.extra==4096);
    fill(256);sweep={};
    const float eye[]={666,0,0},split[]={743,0,0};
    step(90,eye,split);step(90,eye,split);
    CHECK(layout.probes[0].check->last==Passage::clear && layout.probes[166].check->last==Passage::clear);
    for(unsigned i=0;i<512;++i){now+=500;step(90,eye,split);}
    CHECK(sweep.counts.extra==0 && sweep.counts.peakUs==90 && sweep.counts.initial==256);
    for(const auto& r:layout.probes)if(!r.check->checked)CHECK(false);
    const auto slowReads=reads;
    for(unsigned i=0;i<16;++i){now+=500;step(90,eye,split);}
    CHECK(reads==slowReads);
    fill(256);sweep={};step(18,eye,split);
    CHECK(layout.probes[0].check->checked && layout.probes[166].check->checked &&
          sweep.counts.regular==1 && sweep.counts.extra==2 && sweep.counts.peakUs==54);
    // The deadline may expire in the lookup itself, immediately before
    // the extra ray. The exact same pending entry must be attempted next.
    fill(2);sweep={};unsigned calls=0;
    sweep.Step(layout,nullptr,nullptr,{},now,[&](const Ref& r) {
        r.check->last=Passage::clear;r.check->checked=now;
    },[&]{return std::chrono::microseconds(++calls<4 ? 0:40);});
    CHECK(layout.probes[0].check->checked && !layout.probes[1].check->checked);
    step(90);CHECK(layout.probes[1].check->last==Passage::clear);
}
void State() {
    auto src=std::make_shared<geo::Shapes>();
    auto& wall=src->physical[L"shell"];wall=Wall();
    auto& window=src->physical[L"mado"];Quad(window,-1,1,1,2.5f,.08f);
    auto data=std::make_shared<std::vector<Part>>();
    data->push_back(PartOf(L"shell",wall));data->push_back(PartOf(L"mado",window));
    const auto object=[&](unsigned char shell,unsigned char fitting) {
        auto b=std::make_shared<Observation>();b->id=8;b->parts=data;b->present={shell,fitting};
        b->world.axes=buildingmotion::Orientation({0,1.570796327f,0});
        b->world.offset={12,5,-8};return b;
    };
    const auto freeze=[](std::shared_ptr<const Observation> b) {
        return std::make_shared<const Job::Records>(Job::Records{std::move(b)});
    };
    Job job{};job.epoch=3;job.stamp=49;job.models=src;job.revision=4;
    Compiler compiler;
    const auto go=[&]{return compiler.Build(job,[]{return false;});};
    job.records=freeze(object(3,3));
    auto intact=go();
    CHECK(intact && intact->scene->blocks.size()==2 && intact->probes.empty());
    CHECK(intact->scene->openings.size()==1 && !intact->scene->openings[0].open);
    job.records=freeze(object(3,1));CHECK(go()->probes.empty());
    job.records=freeze(object(3,2));CHECK(go()->probes.empty());
    job.records=freeze(object(3,0));
    auto released=go();
    CHECK(released->probes.size()==1 && released->scene->blocks.size()==1);
    if(!released->probes.empty()) {
        const auto& w=released->scene->openings[0];
        CHECK(!w.open && w.broken && w.building==8 && !w.part);
        CHECK(Close(w.center[0],12) && Close(w.center[1],6.75f) && Close(w.center[2],-8));
        CHECK(Close(w.normal[0],1) && Close(w.normal[2],0));
        released->probes[0].check->clear=true;
        job.shift={-50,3,-10};job.revision=5;
        const auto moved=go();
        const auto& inlet=moved->scene->openings[0];
        CHECK(inlet.open && inlet.broken && moved->scene->revision==5);
        CHECK(Close(inlet.center[0],-38) && Close(moved->scene->origin[0],-50));
        CHECK(Close(moved->scene->blocks[0].center[0],-38));
        CHECK(!released->scene->openings[0].open && Close(w.center[0],12));
        job.epoch=4;CHECK(!go()->scene->openings[0].open);
    }
    // A fractional opening and block lose their low bits when rounded
    // into a distant local frame. Exact Y and Z axes stay fully local.
    {
        auto actor=object(3,0);
        actor->world.axes=buildingmotion::Orientation({});
        actor->world.offset={12.123456f,5,-8};
        job.records=freeze(actor);job.shift={65536,128,-32768};job.revision=84;
        auto frame=go();
        CHECK(frame->probes.size()==1 && frame->scene->openings.size()==1);
        const auto& opening=frame->scene->openings[0];
        const auto delta=job.shift-Point(frame->scene->origin);
        CHECK(delta.x==65536 && delta.y==0 && delta.z==0);
        const auto mission=Point(opening.center)-Point(frame->scene->origin);
        const auto local=Point(opening.center)+delta;
        CHECK(mission.x==actor->world.offset.x && mission.y==6.75f && mission.z==-8);
        CHECK(frame->scene->blocks[0].center[0]==mission.x);
        const float eye[]={local.x,local.y,local.z};
        CHECK(frame->Closest(eye,nullptr,delta,1000,0)==&frame->probes.front());
        CHECK(Verify(opening,delta,[&](Vec3 a,Vec3 b,Vec3& hit) {
            hit=(a+b)*.5f;
            return std::abs(hit.x-local.x)>1.f && std::abs(hit.z-local.z)<.01f;
        }));
        job.revision=85;frame->probes.front().check->clear=true;
        const auto updated=go();
        CHECK(updated->scene->geometryRevision==84 && updated->scene->openings.front().open &&
              updated->scene->openings.front().center[0]==mission.x);
        ObservationSlot<std::array<unsigned,5>> slot;
        const auto held=actor;
        slot.binding={1,2,3,4,5};slot.data=held;
        const auto identity=slot.binding;
        CHECK(slot.Matches(identity,8,2,{}));
        for(auto i=0u;i<identity.size();++i) {
            auto other=identity;++other[i];
            CHECK(!slot.Matches(other,8,2,{}));
        }
        CHECK(!slot.Matches(identity,9,2,{}) && !slot.Matches(identity,8,1,{}) &&
              !slot.Matches(identity,8,2,src));
        CHECK(slot.Forget() && !slot.Forget() && !slot.Matches(identity,8,2,{}));
        // All pointers can be reused by the next registration. Its
        // first observation must replace the old snapshot unchanged.
        auto next=object(3,0);next->world.offset.x=3.75f;
        slot.binding=identity;slot.data=next;
        CHECK(slot.Matches(identity,8,2,{}) && slot.data==next && held->world.offset.x==12.123456f);
        auto now=actor->world;
        const auto moved=actor->world.offset+job.shift;
        now.offset=moved-job.shift;
        CHECK(now.offset.x!=actor->world.offset.x && SamePose(actor->world,now,moved,job.shift));
        auto shifted=moved;shifted.x=std::nextafter(shifted.x,0.f);now.offset=shifted-job.shift;
        CHECK(!SamePose(actor->world,now,shifted,job.shift));
        now.offset=moved-job.shift;now.axes=buildingmotion::Orientation({0,.01f,0});
        CHECK(!SamePose(actor->world,now,moved,job.shift));
        job.shift={};
    }
    // Probe-only refreshes retain the measured geometry, even when a
    // queued intermediate revision never reaches the room solver.
    Job frozen{};frozen.epoch=8;frozen.stamp=49;frozen.models=src;frozen.revision=100;
    frozen.records=freeze(object(3,0));
    Compiler fast;
    const auto refresh=[&](){return fast.Build(frozen,[]{return false;});};
    auto still=refresh();
    CHECK(still->scene->geometryRevision==100 && still->probes.size()==1);
    if(!still->probes.empty()) {
        still->probes.front().check->clear=true;
        frozen.revision=104;auto open=refresh();
        CHECK(open->scene->revision==104 && open->scene->geometryRevision==100);
        CHECK(open->probes.front().check==still->probes.front().check &&
              open->scene->openings.front().open && !still->scene->openings.front().open);
        CHECK(!fast.Build(frozen,[]{return true;}));
        frozen.revision=105;frozen.shift.x=2000;auto moved=refresh();
        CHECK(moved->scene->geometryRevision==105 && moved->scene->openings.front().center[0]==2012);
        frozen.revision=106;
        frozen.records=freeze(object(3,3));
        auto sealed=refresh();
        CHECK(sealed->scene->geometryRevision==106 && sealed->probes.empty() && !sealed->scene->openings.front().open);
        frozen.revision=107;frozen.models.reset();auto lost=refresh();
        CHECK(lost->scene->geometryRevision==107 && lost->scene->openings.empty());
    }
    job.records=freeze(object(0,0));
    auto gone=go();
    CHECK(gone->scene->blocks.empty() && gone->scene->openings.empty());
    job.records=freeze(object(3,3));
    CHECK(go()->probes.empty());
    job.models.reset();
    CHECK(go()->scene->openings.empty());
    CHECK(!compiler.Build(job,[]{return true;}));

    // Streamed buildings use their own immutable archive, even when a
    // same-named static wall exists or the mission has no static DSTR.
    auto opened=object(3,0);
    opened->streamed=true;
    auto remote=std::make_shared<geo::Shapes>(*src);
    opened->shapes=remote;
    job.records=freeze(opened);
    auto on=go();
    CHECK(on->streams==1 && on->parts==2 && on->measured==2);
    CHECK(on->probes.size()==1 && !on->scene->openings[0].open);
    if(!on->probes.empty())on->probes[0].check->clear=true;
    CHECK(go()->scene->openings[0].open);
    job.records.reset();
    std::weak_ptr<const geo::Shapes> held=remote;
    opened.reset();remote.reset();
    CHECK(go()->scene->blocks.empty() && held.expired());
    // A different pack with the same part names reuses the native slot.
    // A sealed wall must not inherit identification or probe results.
    auto solid=std::make_shared<geo::Shapes>(*src);
    Quad(solid->physical[L"shell"],-1,1,1,2.5f,0);
    auto next=object(3,0);next->streamed=true;next->shapes=solid;
    job.records=freeze(next);job.models=src;
    const auto blocked=go();
    CHECK(blocked->measured==2 && blocked->probes.empty());
    auto missing=object(3,0);missing->streamed=true;
    job.records=freeze(missing);
    CHECK(go()->probes.empty() && go()->measured==0);
    // Only a genuinely separate below-slab skirt on the ground floor can
    // extend the measured envelope. No change to the actual support datum.
    auto skirt=wall;
    Quad(skirt,-1,1,-3,0,0);
    CHECK(Close(geo::SkirtDepth(L"home_s0",skirt),-3));
    CHECK(geo::SkirtDepth(L"home_s1",skirt)==0);
    const auto base=(*data)[0].bounds;
    solid->skirts[L"home_s0"]=-3;
    const auto envelope=geo::MeshEnvelope(*solid,L"home_s0",{},base);
    CHECK(Close(envelope.lo[1],-3) && Close(base.lo[1],0));
    Quad(skirt,-1,1,-2,1,0);
    CHECK(geo::SkirtDepth(L"home_s0",skirt)==0);
}
}
int main() {
    Geometry();InclinedDecks();NotificationBursts();FullFacade();Opposed();Collision();ProbeSelection();Sweep();BudgetedSweep();State();
    std::printf("Building air: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
