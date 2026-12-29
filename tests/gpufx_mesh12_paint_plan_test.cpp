// The production colour controller with a recording queue. No D3D
// device, shader, game asset or GPU submission is used by this test.
#include "gpufx/gpufx_mesh12.h"
#include "gpufx/gpufx_mesh12_paint_plan.h"
#include "gpufx/gpufx_mesh12_session.h"
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include <unordered_map>

namespace {
namespace opaque=crew::mesh12::opaque;
using Stats=crew::mesh12::Stats;
using opaque::Change;
using opaque::Role;
#define CHECK(condition) do {if(!(condition)){std::printf("colour plan %d: %s\n",__LINE__,#condition);return false;}}while(0)

struct Device {};
using ID3D11DeviceContext=Device;
Device device,second;
int a,b,c,q,commander,other;
struct Scene {
    unsigned views=0;
    bool Fresh() const noexcept {return crew::geometry12::Current();}
} scene;
bool diagnose=false,joinedColour=true;
bool trace=false;
std::string events;
void Log(const char* format,...) noexcept {
    if(!trace)return;
    char line[1400]{};
    std::va_list args;
    va_start(args,format);
    std::vsnprintf(line,sizeof(line),format,args);
    va_end(args);
    events+=line;events+='\n';
}
bool ColourHardware(Device*) noexcept {return true;}
struct Census {void Record(Device*,UINT) noexcept {}} census;
namespace hdstream {
bool pending=false;
bool Pending() noexcept {return pending;}
}
namespace paint {
unsigned program=42;
unsigned observations=0;
bool Supported(Device*,UINT* id,std::uint64_t* signature=nullptr) noexcept {
    ++observations;
    if(signature)*signature=(*signature^program)*1099511628211ull;
    *id=program;
    return program!=0;
}
}
std::vector<unsigned> output;
struct Renderer {
    struct Certificate {
        std::shared_ptr<std::vector<UINT>> sealed;
    };
    std::vector<UINT> rows;
    std::vector<UINT> approved,activePart;
    unsigned startPart=0;
    bool SaveColour(Certificate& result) {
        if(!verified || approved.empty())return false;
        result.sealed=std::make_shared<std::vector<UINT>>(approved);
        return true;
    }
    bool BeginVerified(Device*,const Certificate& cert,Stats& result) {
        rows.clear();proof=false;startPart=0;
        if(busy){result.error=DXGI_ERROR_WAS_STILL_DRAWING;return false;}
        if(!cert.sealed)return false;
        activePart=*cert.sealed;
        return true;
    }
    bool AppendVerified(const Certificate& cert) {
        if(!cert.sealed || proof || rows.size()!=startPart+activePart.size())return false;
        activePart=*cert.sealed;startPart=unsigned(rows.size());return true;
    }
    unsigned submissions=0,proofs=0,replays=0,retired=0,changeAt=UINT_MAX;
    bool verified=false,proof=false,busy=false,invalid=false,corrupt=false,empty=false;
    bool prefixOnly=false,suffixOnly=false;
    bool revokeOnSubmit=false;
    bool ColourQualified() const noexcept {return verified;}
    bool Retire() noexcept {
        if(busy)return false;
        ++retired;verified=false;return true;
    }
    void RetireColour(bool) const noexcept {}
    bool BeginColour(Device*,bool compare,Stats& stats,UINT split) noexcept {
        rows.clear();proof=compare;activePart.clear();
        if(split && !proof)return false;
        stats.split=split;
        if(busy){stats.error=DXGI_ERROR_WAS_STILL_DRAWING;return false;}
        return compare || verified;
    }
    bool Capture(unsigned indices,Stats& problem,unsigned=0) {
        if(rows.size()==changeAt) {
            problem.rebind="texture";changeAt=UINT_MAX;verified=false;return false;
        }
        if(!proof && !activePart.empty() &&
           (rows.size()-startPart>=activePart.size() || activePart[rows.size()-startPart]!=indices)) {
            problem.rebind="geometry";return false;
        }
        rows.push_back(indices);
        if(proof)output.push_back(indices);
        return true;
    }
    void End(Stats& stats,bool cancel=false) {
        if(!cancel && revokeOnSubmit) {
            crew::geometry12::session.Set(false);
            stats.interrupted=true;cancel=true;revokeOnSubmit=false;
        }
        stats.draws=unsigned(rows.size());
        for(auto n:rows)stats.indices+=n;
        if(!proof)output.insert(output.end(),rows.begin(),rows.end());
        if(cancel) {
            stats.replayed=!proof && !rows.empty();
            if(corrupt)stats.replayed=!stats.replayed;
            replays+=stats.replayed ? stats.draws : 0u;
        } else {
            stats.copiedDepth=stats.executed=true;
            stats.textures=15;stats.kinds=0x1E;
            stats.width=3840;stats.height=2160;
            if(proof) {
                ++proofs;stats.checkpoint=stats.split!=0;
                stats.painting=stats.compared=true;
                stats.colourBytes=UINT64(stats.width)*stats.height*36;
                if(!empty && !suffixOnly)stats.PrimaryPixel(0,1,1);
                if(!empty && !prefixOnly)stats.PrimaryPixel(0,0,1);
                if(invalid)stats.colourDifferent=1;
                stats.qualified=verified=stats.Exact();
                if(verified)approved=rows;
            }
            else ++submissions;
        }
        rows.clear();
    }
};
#include "gpufx/gpufx_mesh12_paint_game.inc"

template<class Control> void Next(Control& ctl) {
    ctl.Boundary("pass end");ctl.BeginView();
    ++scene.views;output.clear();
}
template<class Control> void Draw(Control& ctl,const void* lod,std::initializer_list<unsigned> indices,
          bool ordered=true,Device* dc=&device,const void* model=nullptr) {
    ctl.Open(lod,dc,ordered ? (model ? model : lod) : nullptr);
    for(auto n:indices)if(!ctl.Take(dc,n))output.push_back(n);
    ctl.Close(ordered);
}
template<class Control> void Pair(Control& ctl) {
    Draw(ctl,&a,{3,6});Draw(ctl,&b,{9,12});
}
bool Order() {
    opaque::Order order;
    const void* list[]{&a,&q,&b,&c};
    const void* alternate[]{&a,&q,&b,&c};
    CHECK(order.Before(&commander,&device,list,4,&a,Role::actor));
    CHECK(order.Consume(&device,1)==&a);CHECK(!order.Consume(&device,1));
    CHECK(order.Before(&commander,&device,list,4,&q,Role::append));
    CHECK(!order.Consume(&device,1));
    CHECK(order.Before(&commander,&device,list,4,&b,Role::actor));
    CHECK(!order.Consume(&second,1));CHECK(!order.Consume(&device,1));
    CHECK(!order.Before(&commander,&device,list,4,&c,Role::barrier));
    CHECK(!order.Consume(&device,1));
    CHECK(!order.Before(&commander,&device,list,4,&a,Role::actor));
    for(unsigned change=0;change<5;++change) {
        order={};
        CHECK(order.Before(&commander,&device,list,4,&a,Role::actor));
        CHECK(order.Consume(&device,1));
        CHECK(!order.Before(change==0 ? &other : &commander,change==1 ? &second : &device,
                            change==2 ? alternate : list,change==3 ? 3u : 4u,
                            change==4 ? &a : &q,Role::actor));
        CHECK(!order.Consume(&device,1));
        CHECK(!order.Before(&commander,&device,list,4,&q,Role::actor));
    }
    order={};
    CHECK(order.Before(&commander,&device,list,4,&a,Role::actor));
    CHECK(!order.Before(&commander,&device,list,4,&q,Role::append)); // LOD omitted
    CHECK(order.Before(&commander,&device,list,4,&b,Role::actor));
    CHECK(!order.Consume(&device,3));CHECK(!order.Consume(&device,1));
    order={};
    CHECK(!order.Before(&commander,&device,list,opaque::Order::maxLength+1,&a,Role::actor));
    order={};CHECK(!order.Before(&commander,&device,nullptr,4,&a,Role::actor));
    return true;
}
bool Planning() {
    opaque::Plan plan;
    for(unsigned i=0;i<2;++i) {
        plan.Add(&a,0,800,3,1);
        plan.Boundary();
        plan.Add(&b,4,3,2,10);plan.Add(&b,5,6,2,12);plan.Add(&c,0,9,4,21);
        CHECK(plan.Observe(true,false)==(i ? Change::selected : Change::none));
    }
    const auto& selected=plan.selected;
    CHECK(selected.models==2 && selected.count==3 && selected.indices==18);
    CHECK(selected.Starts(&b,4) && !selected.Starts(&b,0));
    CHECK(!selected.NextModel(1) && selected.NextModel(2));
    CHECK(selected.Matches(2,&c,0,9) && !selected.Matches(2,&c,0,12));
    CHECK(plan.Observe(true,false)==Change::none && plan.missing==1);
    CHECK(plan.Observe(false,false)==Change::none && plan.missing==1);
    CHECK(plan.Observe(true,true)==Change::none && plan.missing==0);
    CHECK(plan.Observe(true,false)==Change::none);
    CHECK(plan.Observe(true,false)==Change::departed && !plan.selected.count);
    for(unsigned i=0;i<2;++i) {
        plan.Add(&a,0,3,2,1);plan.Add(&b,0,6,2,2+i);
        CHECK(plan.Observe(true,false)==Change::none); // material changed
    }
    plan.Add(&a,0,6,2,1);plan.Add(&b,0,3,2,3);
    CHECK(plan.Observe(true,false)==Change::none); // same total, rows reversed
    plan.Clear();
    for(unsigned i=0;i<=opaque::Choice::capacity;++i)plan.Add(&a,i,3,1,1);
    CHECK(plan.best.count==opaque::Choice::capacity && plan.run.count==1);
    return true;
}
bool Qualify(ColourControl& ctl) {
    const std::vector<unsigned> expected{3,6,9,12};
    for(unsigned i=0;i<3;++i) {
        Next(ctl);Pair(ctl);
        CHECK(output==expected && !ctl.stop && !ctl.active && !ctl.batches);
    }
    CHECK(ctl.renderer.verified && ctl.renderer.proofs==1 && ctl.plan.selected.models==2);
    Next(ctl);Pair(ctl);
    CHECK(ctl.batches==1 && ctl.native==4 && ctl.merged==1 && ctl.submittedModels==2);
    CHECK(output==expected && !ctl.renderer.replays && !ctl.active && !ctl.stop);
    Pair(ctl);CHECK(ctl.batches==1 && ctl.renderer.submissions==1 && output.size()==8);
    return true;
}
bool Recovery() {
    for(unsigned why=0;why<9;++why) {
        ColourControl ctl;
        CHECK(Qualify(ctl));Next(ctl);
        if(why==0)ctl.renderer.changeAt=2;
        if(why==1)ctl.renderer.changeAt=3;
        Draw(ctl,&a,{3,6});CHECK(ctl.active && output.empty());
        if(why==2)ctl.Boundary("thermal");
        if(why==3)ctl.Boundary("pass end");
        if(why==4)Draw(ctl,&b,{9,12},true,&second);
        else if(why==5)Draw(ctl,&b,{9,12},false);
        else if(why==6)Draw(ctl,&c,{9,12});
        else if(why==7){Draw(ctl,&b,{9});output.push_back(12);}
        else if(why==8)Draw(ctl,&b,{12,9});
        else Draw(ctl,&b,{9,12});
        const std::vector<unsigned> expected=why==8 ? std::vector<unsigned>{3,6,12,9} :
                                                    std::vector<unsigned>{3,6,9,12};
        CHECK(output==expected && !ctl.active && !ctl.stop && ctl.retiring);
        CHECK(ctl.rebinds==1 && ctl.replays==((why==1 || why==7) ? 3u : 2u));
        CHECK(ctl.renderer.submissions==1 && !ctl.plan.selected.count);
        if(why<2) {
            hdstream::pending=true;Next(ctl);Pair(ctl);
            CHECK(output==expected && !ctl.plan.selected.count && ctl.pendingViews==1);
            hdstream::pending=false;
        }
        for(unsigned i=0;i<4;++i){Next(ctl);Pair(ctl);}
        CHECK(ctl.renewed==1 && ctl.approved==2 && ctl.batches==2 && !ctl.stop);
    }
    return true;
}
bool Leaving() {
    ColourControl ctl;CHECK(Qualify(ctl));
    const auto before=ctl.draws,linked=ctl.linkedDraws;
    for(unsigned i=0;i<3;++i) {
        // A transparent effect can invoke the same LOD and pass number
        // on a temporary D32. It must not use or retire the main proof.
        Next(ctl);Draw(ctl,&a,{3,6},false);Draw(ctl,&b,{9,12},false);
        CHECK(ctl.batches==1 && !ctl.departed && !ctl.stop && output.size()==4);
    }
    CHECK(ctl.draws==before+12 && ctl.linkedDraws==linked && ctl.plan.selected.count==4);
    Next(ctl);Draw(ctl,&c,{15});
    Next(ctl);Draw(ctl,&c,{15});ctl.renderer.busy=true;
    Next(ctl);CHECK(ctl.departed==1 && ctl.retiring && !ctl.plan.selected.count);
    Draw(ctl,&c,{15});CHECK(output==std::vector<unsigned>{15});
    ctl.renderer.busy=false;
    for(unsigned i=0;i<4;++i){Next(ctl);Draw(ctl,&c,{15});Draw(ctl,&q,{6});}
    CHECK(ctl.renderer.retired==1 && ctl.approved==2 && ctl.batches==2 && ctl.submittedModels==4);
    CHECK(ctl.plan.selected.Starts(&c,0) && !ctl.stop);
    return true;
}
bool Negative() {
    ColourControl ctl;
    for(unsigned i=0;i<2;++i){Next(ctl);Pair(ctl);}
    Next(ctl);Draw(ctl,&a,{3,6});ctl.Boundary("end before second model");
    CHECK(output.size()==2 && !ctl.replays && !ctl.approved && !ctl.stop);
    CHECK(!ctl.rebinds && ctl.discarded==1 && ctl.retiring && !ctl.firstAfterProof);
    ColourControl failed;
    for(unsigned i=0;i<2;++i){Next(failed);Pair(failed);}
    failed.renderer.invalid=true;Next(failed);Pair(failed);
    CHECK(failed.stop && !failed.approved && !failed.batches && output.size()==4);
    failed.Invalidate();CHECK(failed.stop);
    ColourControl broken;CHECK(Qualify(broken));
    Next(broken);Draw(broken,&a,{3,6});broken.renderer.corrupt=true;broken.Boundary("replay lost");
    CHECK(broken.stop && broken.failed==1 && broken.batches==1);
    CHECK(!opaque::Restored(false,2,2,true,true,false,false));
    CHECK(!opaque::Restored(false,2,2,true,false,true,false));
    CHECK(!opaque::Restored(false,2,1,true,false,false,false));
    CHECK(!opaque::Restored(true,2,2,true,false,false,false));
    CHECK(opaque::Restored(false,0,0,false,false,false,false));
    return true;
}
// Reproduce the shape of the first invisible Shinjuku group: a partial
// first LOD, then 19 models in total and 256 rows / 191457 indices.
void Hidden(ColourControl& ctl) {
    static int owners[19]{};
    unsigned row=0;
    for(unsigned model=0;model<19;++model) {
        ctl.Open(owners+model,&device,owners+model);
        if(!model) {
            paint::program=0;
            for(unsigned i=0;i<26;++i)if(!ctl.Take(&device,3))output.push_back(3);
        }
        paint::program=0xF4045DF4;
        for(unsigned i=0;i<(model<9 ? 14u : 13u);++i) {
            const auto n=row++<75 ? 750u : 747u;
            if(!ctl.Take(&device,n))output.push_back(n);
        }
        ctl.Close(true);
    }
    paint::program=42;
    ctl.Boundary("terrain");
}
bool EmptyEvidence() {
    ColourControl ctl;
    ctl.renderer.empty=true;
    for(unsigned i=0;i<2;++i){Next(ctl);Hidden(ctl);}
    Next(ctl);
    const auto selected=ctl.plan.selected;
    CHECK(selected.rows[0].ordinal==26 && selected.count==256 && selected.indices==191457 && selected.models==19);
    Hidden(ctl);
    CHECK(output.size()==282 && !ctl.stop && ctl.proofs==1 && ctl.emptyProofs==1 && !ctl.approved);
    CHECK(!ctl.batches && !ctl.native && !ctl.replays && !ctl.rebinds && !ctl.renderer.verified);
    CHECK(!ctl.plan.selected.count && ctl.plan.Excluded(selected));
    const auto& s=ctl.stats;
    CHECK(s.colourBytes+UINT64(s.width)*s.height*4==331776000);
    CHECK(s.checkpoint && s.split==126 && !s.BothVisible());
    CHECK(ColourControl::NoVisibleChange(s,selected,256));
    CHECK(!ColourControl::NoVisibleChange(s,selected,255));
    auto rejects=[&](auto corrupt) {
        auto bad=s;corrupt(bad);
        return !ColourControl::NoVisibleChange(bad,selected,256);
    };
    CHECK(rejects([](Stats& z){z.painting=false;}));
    CHECK(rejects([](Stats& z){z.qualified=true;}));
    CHECK(rejects([](Stats& z){z.failure="mapping";}));
    CHECK(rejects([](Stats& z){z.rebind="texture";}));
    CHECK(rejects([](Stats& z){z.error=E_INVALIDARG;}));
    CHECK(rejects([](Stats& z){z.executed=false;}));
    CHECK(rejects([](Stats& z){z.copiedDepth=false;}));
    CHECK(rejects([](Stats& z){z.replayed=true;}));
    CHECK(rejects([](Stats& z){z.compared=false;}));
    CHECK(rejects([](Stats& z){z.slice=1;}));
    CHECK(rejects([](Stats& z){--z.draws;}));
    CHECK(rejects([](Stats& z){--z.indices;}));
    CHECK(rejects([](Stats& z){z.kinds=0;}));
    CHECK(rejects([](Stats& z){z.textures=0;}));
    CHECK(rejects([](Stats& z){z.width=0;z.colourBytes=0;}));
    CHECK(rejects([](Stats& z){--z.colourBytes;}));
    CHECK(rejects([](Stats& z){z.colourMask=0x40;}));
    CHECK(rejects([](Stats& z){z.colourDifferent=1;}));
    CHECK(rejects([](Stats& z){z.colourChanges=1;}));
    CHECK(rejects([](Stats& z){z.changed11=z.changed12=1;}));
    CHECK(rejects([](Stats& z){z.changed12=1;}));
    CHECK(rejects([](Stats& z){z.different=1;}));
    CHECK(rejects([](Stats& z){z.checkpoint=false;}));
    CHECK(rejects([](Stats& z){++z.split;}));
    CHECK(rejects([](Stats& z){z.prefixPixels=1;}));
    for(unsigned i=0;i<opaque::Plan::exclusionViews;++i){Next(ctl);Hidden(ctl);}
    CHECK(!ctl.renderer.submissions && ctl.renderer.proofs==1 && ctl.plan.Excluded(selected));
    ctl.renderer.empty=false;
    for(unsigned i=0;i<4;++i){Next(ctl);Hidden(ctl);}
    CHECK(ctl.proofs==2 && ctl.approved==1 && ctl.batches==1 && ctl.native==256);
    return true;
}
bool Alternate() {
    for(const auto mode:{Mode::proof,Mode::native}) {
        colourMode=mode;
        ColourControl ctl;ctl.renderer.empty=true;
        for(unsigned i=0;i<3;++i){Next(ctl);Hidden(ctl);Pair(ctl);}
        CHECK(!ctl.stop && ctl.proofs==1 && !ctl.approved && !ctl.batches && ctl.emptyProofs==1);
        ctl.renderer.empty=false;
        for(unsigned i=0;i<8 && !ctl.approved;++i){Next(ctl);Hidden(ctl);Pair(ctl);}
        CHECK(ctl.proofs==2 && ctl.approved==1 && !ctl.batches && !ctl.failed);
        CHECK(ctl.plan.selected.Starts(&a,0) && ctl.plan.selected.models==2);
        Next(ctl);Hidden(ctl);Pair(ctl);
        CHECK(output.size()==286 && !ctl.replays && !ctl.rebinds);
        if(mode==Mode::proof)CHECK(ctl.stop && !ctl.native && !ctl.renderer.submissions);
        else CHECK(!ctl.stop && ctl.native==4 && ctl.renderer.submissions==1 && ctl.merged==1);
    }
    ColourControl bad;bad.renderer.empty=bad.renderer.invalid=true;
    for(unsigned i=0;i<3;++i){Next(bad);Pair(bad);}
    CHECK(bad.stop && bad.failed==1 && !bad.emptyProofs && !bad.approved && !bad.batches);
    bad.Invalidate();CHECK(bad.stop);
    return true;
}
bool Legacy() {
    joinedColour=false;
    ColourControl ctl;
    for(unsigned i=0;i<4;++i) {
        Next(ctl);
        Draw(ctl,&a,{3,6},false);Draw(ctl,&b,{9,12},false);
        CHECK(!ctl.stop && !ctl.active && output.size()==4);
    }
    CHECK(ctl.batches==1 && ctl.native==2 && ctl.merged==0 && ctl.plan.selected.Starts(&b,0));
    joinedColour=true;
    ColourControl unowned;
    for(unsigned i=0;i<4;++i) {
        Next(unowned);
        Draw(unowned,&a,{3,6,12,24},false);Draw(unowned,&b,{9},true);
    }
    CHECK(unowned.draws==20 && unowned.linkedDraws==4 && unowned.linkedIndices==36);
    CHECK(!unowned.plan.selected.count && !unowned.proofs && !unowned.batches && !unowned.native);
    ColourControl mixed;
    for(unsigned i=0;i<4;++i) {
        Next(mixed);Draw(mixed,&a,{3,6});
        paint::program=0;Draw(mixed,&q,{60});paint::program=42;
        Draw(mixed,&b,{9,12});
        CHECK(!mixed.stop && output.size()==5);
    }
    CHECK(!mixed.batches && !mixed.proofs && !mixed.merged && !mixed.native);
    return true;
}
bool Contributions() {
    static_assert(crew::mesh12::ColourProofBytes(3840,2160,true)-
                  crew::mesh12::ColourProofBytes(3840,2160,false)==33177600);
    Stats s{};
    s.checkpoint=true;s.draws=30;s.split=9;
    s.PrimaryPixel(0,1,1);       // prefix retained
    CHECK(!s.BothVisible() && s.prefixPixels==1 && !s.suffixPixels);
    s.PrimaryPixel(0,1,0);       // erased
    s.PrimaryPixel(0,1,2);       // both changed it, owner ambiguous
    s.PrimaryPixel(0,0,0);       // no change
    CHECK(s.colourChanges==2 && !s.BothVisible());
    s.PrimaryPixel(0,0,2);       // changed by suffix alone
    CHECK(s.BothVisible() && s.colourChanges==3 && s.prefixPixels==1 && s.suffixPixels==1);
    s.split=s.draws;CHECK(!s.BothVisible());
    s.split=9;s.checkpoint=false;CHECK(!s.BothVisible());
    for(unsigned side=0;side<2;++side) {
        ColourControl ctl;
        ctl.renderer.prefixOnly=side==0;ctl.renderer.suffixOnly=side==1;
        for(unsigned i=0;i<3;++i){Next(ctl);Pair(ctl);}
        CHECK(!ctl.stop && !ctl.approved && !ctl.batches && !ctl.emptyProofs && ctl.partialProofs==1);
        CHECK(!ctl.renderer.verified && output.size()==4);
        ctl.renderer.prefixOnly=ctl.renderer.suffixOnly=false;
        for(unsigned i=0;i<8 && !ctl.batches;++i) {
            Next(ctl);Pair(ctl);ctl.Boundary("other callback");Draw(ctl,&c,{6});Draw(ctl,&q,{12});
        }
        CHECK(ctl.proofs==2 && ctl.approved==1 && ctl.batches==1 && ctl.native==2 && ctl.merged==1);
    }
    return true;
}
bool DistinctActors() {
    // Two LODs of one actor are not two models. Never turn an identity
    // collision into a multi-model approval.
    ColourControl alias;
    for(unsigned i=0;i<4;++i) {
        Next(alias);Draw(alias,&a,{3,6},true,&device,&q);Draw(alias,&b,{9,12},true,&device,&q);
        CHECK(output.size()==4 && alias.plan.census.duplicates==1);
    }
    CHECK(!alias.proofs && !alias.batches && !alias.approved);
    // The visible but isolated 31-draw / 86526-index owner observed at
    // Shinjuku cannot outrank an eligible pair in explicit joint mode.
    ColourControl joint;
    for(unsigned i=0;i<4;++i) {
        Next(joint);joint.Open(&c,&device,&c);
        for(unsigned j=0;j<31;++j) {
            unsigned n=j==30 ? 2826u : 2790u;
            if(!joint.Take(&device,n))output.push_back(n);
        }
        joint.Close(true);joint.Boundary("terrain");Pair(joint);
        CHECK(!joint.stop && output.size()==35);
    }
    CHECK(joint.draws==140 && joint.proofs==1 && joint.plan.selected.Starts(&a,0));
    CHECK(joint.plan.selected.models==2 && joint.plan.selected.Split()==2 && joint.native==4);
    Next(joint);Draw(joint,&a,{3,6});Draw(joint,&b,{9,12},true,&device,&q);
    CHECK(!joint.stop && joint.rebinds==1 && joint.replays==2 && output.size()==4);
    return true;
}
bool ReplacedBeforeFirstSubmit() {
    ColourControl ctl;
    trace=true;events.clear();
    CHECK(Qualify(ctl));
    Next(ctl);ctl.renderer.changeAt=1;Pair(ctl);
    CHECK(ctl.rebinds==1 && !ctl.renewed && !ctl.superseded);
    // Both intermediate generations pass a complete private proof.
    // The first then loses an owner and the second its very first SRV.
    for(unsigned held:{2u,0u}) {
        for(unsigned i=0;i<3;++i){Next(ctl);Pair(ctl);}
        CHECK(ctl.firstAfterProof && !ctl.renewed && ctl.batches==1);
        Next(ctl);
        if(held) {
            Draw(ctl,&a,{3,6});ctl.Boundary("opaque boundary");Draw(ctl,&b,{9,12});
        } else {ctl.renderer.changeAt=0;Pair(ctl);}
        CHECK(!ctl.failed && !ctl.stop && output==std::vector<unsigned>({3,6,9,12}));
    }
    CHECK(ctl.superseded==2 && ctl.resolved==2 && ctl.rebinds==3 && ctl.replays==3);
    CHECK(!ctl.renewed && ctl.batches==1 && ctl.native==4);
    for(unsigned i=0;i<4;++i){Next(ctl);Pair(ctl);}
    CHECK(ctl.renewed==1 && ctl.resolved==3 && ctl.batches==2 && ctl.native==8);
    Next(ctl);Pair(ctl);
    CHECK(ctl.renewed==1 && ctl.batches==3 && ctl.replays==3);
    CHECK(events.find("generation=1 next=2 proofView=")!=std::string::npos);
    CHECK(events.find("generation=2 next=3 proofView=")!=std::string::npos);
    CHECK(events.find("rebinds=3 renewed=1 waiting=0")!=std::string::npos);
    trace=false;
    ColourControl wrong;CHECK(Qualify(wrong));
    Next(wrong);wrong.renderer.changeAt=1;Pair(wrong);
    for(unsigned i=0;i<3;++i){Next(wrong);Pair(wrong);}
    ++wrong.native;
    Next(wrong);wrong.renderer.changeAt=1;Pair(wrong);
    CHECK(wrong.stop && wrong.failed==1 && !wrong.superseded && !wrong.renewed);
    return true;
}
bool MoreThanOneRun() {
    ColourPass pass;
    const std::vector<unsigned> expected{3,6,9,12,15,18};
    auto frame=[&] {
        Next(pass);Pair(pass);pass.Boundary("terrain");
        Draw(pass,&c,{15});Draw(pass,&q,{18});
        return output==expected && !pass.stop && (!pass.second || !pass.second->stop);
    };
    trace=true;events.clear();
    for(unsigned i=0;i<8;++i)CHECK(frame());
    CHECK(pass.second && pass.approved==1 && pass.second->approved==1);
    CHECK(pass.batches==5 && pass.second->batches==1 && pass.second->lane==1);
    CHECK(pass.native==20 && pass.second->native==2 && pass.draws==48);
    CHECK(pass.plan.selected.Contains(&a) && pass.plan.selected.Contains(&b));
    CHECK(!pass.second->plan.selected.Contains(&a) && pass.second->plan.selected.Contains(&c));
    pass.second->renderer.changeAt=1;
    CHECK(frame());
    CHECK(pass.batches==6 && !pass.rebinds && pass.second->rebinds==1 && pass.second->replays==1);
    for(unsigned i=0;i<4;++i)CHECK(frame());
    CHECK(pass.batches==10 && pass.second->batches==2 && pass.second->renewed==1);
    CHECK(pass.native==40 && pass.second->native==4);
    pass.Report();pass.second->Report();
    trace=false;
    pass.second->renderer.busy=true;
    CHECK(!pass.Retire());pass.second->renderer.busy=false;CHECK(pass.Retire());
    return true;
}
bool StableAndEmpty() {
    ColourControl ctl;
    int zeroMesh=0;
    auto frame=[&] {
        Next(ctl);Draw(ctl,&a,{3});Draw(ctl,&zeroMesh,{});Draw(ctl,&b,{6});
        return output==std::vector<unsigned>({3,6});
    };
    hdstream::pending=true;
    for(unsigned i=0;i<6;++i)CHECK(frame());
    CHECK(!ctl.proofs && !ctl.batches && ctl.pendingViews);
    hdstream::pending=false;
    for(unsigned i=0;i<4;++i)CHECK(frame());
    CHECK(ctl.proofs==1 && ctl.batches==1 && ctl.native==2 && ctl.plan.selected.models==2);
    Next(ctl);Draw(ctl,&a,{3});Draw(ctl,&zeroMesh,{9});Draw(ctl,&b,{6});
    CHECK(ctl.rebinds==1 && ctl.replays==1 && output==std::vector<unsigned>({3,9,6}));
    return true;
}
bool MissingGroup() {
    ColourPass pass;
    int wall1=0,wall2=0;
    const void* together[]{&a,&b,&wall2,&c,&q};
    const void* apart[]{&a,&wall1,&b,&wall2,&c,&q};
    const std::vector<unsigned> expected{3,6,9,12,15,18};
    auto frame=[&](bool split,bool obscured=false) {
        Next(pass);
        const auto* list=split ? apart : together;
        const unsigned count=split ? 6u : 5u;
        for(unsigned i=0;i<count;++i) {
            const auto* item=list[i];
            const bool wall=item==&wall1 || item==&wall2;
            if(!pass.order.Before(&commander,&device,list,count,item,wall ? Role::barrier : Role::actor))
                pass.Boundary("opaque boundary");
            if(wall)continue;
            CHECK(pass.order.Consume(&device,1)==item);
            if(item==&a)Draw(pass,item,{3,6});
            else if(item==&b)Draw(pass,item,{9,12});
            else Draw(pass,item,{item==&c ? 15u : 18u});
        }
        pass.order.obscured=obscured;
        pass.EndList();
        return output==expected && !pass.stop && (!pass.second || !pass.second->stop);
    };
    trace=true;events.clear();
    for(unsigned i=0;i<8;++i)CHECK(frame(false));
    CHECK(pass.second && pass.second->batches==1 && pass.batches==5);
    CHECK(frame(true) && pass.rebinds==1 && pass.replays==2);
    // Two samples and an incomplete third cannot establish a loss.
    CHECK(frame(true) && frame(true) && frame(true,true));
    CHECK(frame(true) && !pass.retiredMissing && !pass.resolved && !pass.loss.streak);
    CHECK(frame(true) && frame(true) && frame(true));
    CHECK(pass.retiredMissing==1 && pass.resolved==1 && !pass.renewed && !pass.superseded);
    CHECK(!pass.renderer.verified && !pass.plan.selected.count && pass.batches==5);
    CHECK(pass.second->batches==9 && !pass.second->rebinds && pass.second->approved==1);
    // New eligibility must reacquire an independent proof. The peer
    // continues using its original proof for all these views.
    for(unsigned i=0;i<3;++i){CHECK(frame(false));CHECK(pass.batches==5);}
    CHECK(pass.approved==2 && pass.firstAfterProof && frame(false));
    CHECK(pass.batches==6 && !pass.renewed && pass.second->batches==13 && pass.second->approved==1);
    CHECK(events.find("MESHCOLOR12 retiredMissing ")!=std::string::npos);
    pass.Report();pass.second->Report();trace=false;
    return true;
}
bool IncompleteVisits() {
    opaque::Visit valid{1,12,12,4,4,true};
    CHECK(valid.Complete());
    for(unsigned mutation=0;mutation<5;++mutation) {
        auto bad=valid;
        if(!mutation)bad.known=false;
        if(mutation==1)bad.lists=2;
        if(mutation==2)--bad.entries;
        if(mutation==3)--bad.consumed;
        if(mutation==4)bad.actors=bad.consumed=0;
        CHECK(!bad.Complete());
    }
    opaque::Plan::Census good{};
    good.groups=good.single=2;good.unlinked=good.delegated=7;
    CHECK(good.OnlySingles());
    for(unsigned mutation=0;mutation<7;++mutation) {
        auto bad=good;
        if(!mutation)bad.groups=bad.single=0;
        if(mutation==1)--bad.single;
        if(mutation==2)++bad.multiple;
        if(mutation==3)++bad.excluded;
        if(mutation==4)++bad.unsupported;
        if(mutation==5)++bad.duplicates;
        if(mutation==6)--bad.delegated;
        CHECK(!bad.OnlySingles());
    }
    return true;
}
bool IsolatedMajority(unsigned fault=0) {
    static_assert(crew::mesh12::ColourProofFits(3840,2160,false,true,529121280));
    static_assert(!crew::mesh12::ColourProofFits(3840,2160,false,true,529121279));
    static_assert(!crew::mesh12::ColourProofFits(3840,2160,false,false,UINT64_MAX));
    // Shape and original indices from the broken 38-row group. There
    // are four actual owners and the helper never draws another frame.
    ColourPass pass;
    int wall1=0,wall2=0;
    const void* together[]{&a,&b,&wall2,&c,&q};
    const void* apart[]{&a,&wall1,&b,&wall2,&c,&q};
    auto frame=[&](bool split) {
        Next(pass);
        std::vector<unsigned> wanted;
        const auto* list=split ? apart : together;
        const unsigned length=split ? 6u : 5u;
        for(unsigned i=0;i<length;++i) {
            const void* item=list[i];
            const bool wall=item==&wall1 || item==&wall2;
            if(!pass.order.Before(&commander,&device,list,length,item,wall ? Role::barrier : Role::actor))
                pass.Boundary("opaque boundary");
            if(wall)continue;
            CHECK(pass.order.Consume(&device,1)==item);
            const unsigned rows=item==&a ? 31u : item==&b ? 7u : item==&c ? 6u : 1u;
            pass.Open(item,&device,item);
            for(unsigned j=0;j<rows;++j) {
                const unsigned n=item==&a ? (j==30 ? 2826u : 2790u) :
                                 item==&b ? (j==6 ? 2772u : 2775u) : item==&c ? 7344u : 18666u;
                wanted.push_back(n);
                if(!pass.Take(&device,n))output.push_back(n);
            }
            pass.Close(true);
        }
        pass.EndList();
        return wanted.size()==45 && output==wanted && !pass.stop &&
               (!pass.second || !pass.second->stop) && (!pass.single || !pass.single->stopped);
    };
    trace=true;events.clear();
    for(unsigned i=0;i<8;++i)CHECK(frame(false));
    CHECK(!pass.single && pass.plan.selected.count==38 && pass.second && pass.second->batches==1);
    for(unsigned i=0;i<6;++i)CHECK(frame(true));
    CHECK(pass.single && !pass.single->batches);
    if(fault==2 || fault==3) {
        pass.single->renderer.empty=fault==2;
        pass.single->renderer.invalid=fault==3;
        CHECK(frame(true)==(fault==2));
        CHECK(!pass.single->batches && !pass.single->proofView && pass.single->stopped==(fault==3));
        CHECK(pass.batches==5 && pass.second->batches==8 && output.size()==45);
        trace=false;return true;
    }
    CHECK(frame(true));
    CHECK(pass.single && pass.isolatedSlot && pass.retiredMissing==1 && !pass.renewed);
    const auto& picked=pass.single->selected;
    CHECK(picked.count==31 && picked.indices==86526 && picked.Majority(45,168678));
    CHECK(!picked.Majority(62,168678) && !picked.Majority(45,173052));
    CHECK(pass.single->proofView && !pass.single->batches && pass.single->renderer.verified);
    CHECK(frame(true) && pass.single->batches==1 && pass.single->native==31);
    CHECK(pass.batches==5 && pass.native==190 && pass.replays==31 && pass.second->batches==9);
    if(fault==1) {
        pass.single->renderer.changeAt=8;
        CHECK(frame(true) && pass.single->replayed==8 && !pass.single->proofView);
        CHECK(pass.single->batches==1 && !pass.single->active && !pass.single->stopped);
        CHECK(pass.replays==31 && pass.second->batches==10 && !pass.second->rebinds);
        for(unsigned i=0;i<4;++i)CHECK(frame(true));
        CHECK(pass.single->trial==2 && pass.single->renderer.proofs==2 && pass.single->batches==2);
        trace=false;return true;
    }
    CHECK(frame(false));
    CHECK(frame(false) && !pass.single->selected.count && pass.single->batches==2);
    CHECK(frame(false) && frame(false));
    CHECK(pass.batches==6 && pass.native==228 && !pass.renewed && pass.second->batches==13);
    CHECK(pass.single->native==62 && pass.single->renderer.proofs==1 && pass.single->renderer.submissions==2);
    pass.Report();pass.second->Report();trace=false;
    return true;
}
bool CrowdedView() {
    // The longest sequence, its endpoints, and the order of unrelated
    // callbacks change every view. Two shorter ordered intervals stay
    // stable. Every reference row must still occur exactly once.
    int moving[96]{};
    ColourPass pass;
    unsigned step=0;
    const auto frame=[&] {
        Next(pass);
        auto* const varying=moving+12*(step++%8);
        std::vector<unsigned> expected;
        const auto actor=[&](const void* model,unsigned n) {
            expected.push_back(n);Draw(pass,model,{n});
        };
        actor(varying,21);
        Pair(pass);
        expected.insert(expected.end(),{3,6,9,12});
        actor(varying+1,24);pass.Boundary("terrain");
        for(unsigned i=2;i<10;++i)actor(varying+i,i*3);
        pass.Boundary("terrain");
        actor(&c,15);actor(&q,18);pass.Boundary("terrain");
        actor(varying+10,45);actor(varying+11,48);
        return output==expected && !pass.stop && (!pass.second || !pass.second->stop);
    };
    for(unsigned i=0;i<16;++i)CHECK(frame());
    CHECK(pass.second && pass.batches && pass.second->batches && !pass.failed && !pass.second->failed);
    CHECK(pass.plan.selected.Starts(&a,0) && pass.plan.selected.count==4 && pass.plan.selectedStreak>=4);
    CHECK(pass.second->plan.selected.Starts(&c,0) && pass.second->plan.selected.count==2);
    CHECK(!pass.plan.selected.Overlaps(&pass.second->plan.selected));
    pass.renderer.changeAt=1;pass.second->renderer.changeAt=1;
    CHECK(frame() && pass.replays==1 && pass.second->replays==1);
    CHECK(!pass.plan.selected.count && !pass.second->plan.selected.count);
    paint::observations=0;
    CHECK(frame() && paint::observations==18); // discovery read once, even with both owners lost
    for(unsigned i=0;i<12;++i)CHECK(frame());
    CHECK(pass.renewed==1 && pass.second->renewed==1);
    CHECK(pass.approved==2 && pass.second->approved==2 && pass.proofView!=pass.second->proofView);
    CHECK(pass.plan.selected.Starts(&a,0) && pass.second->plan.selected.Starts(&c,0));
    ColourControl unstable;
    for(unsigned i=0;i<10;++i) {
        Next(unstable);
        for(unsigned j=0;j<4;++j) {
            paint::program=0x42u+i;
            Draw(unstable,moving+2*j,{3});
            paint::program=42;
            Draw(unstable,moving+2*j+1,{6});
            unstable.Boundary("terrain");
        }
        CHECK(!unstable.proofs && !unstable.batches && output.size()==8);
    }
    return true;
}
bool Streamed(bool emit) {
    streamColour=true;PaintDispatch pass;
    auto& pending=pass.stream;
    int objects[14]{};
    scene.views=0;trace=true;events.clear();
    Log("MESHCOLOR12 inspect=0 proof=1 publish=1 joint=1 ledger=3 lanes=1 grassNoop=1");
    std::vector<unsigned> expected;
    auto start=[&] {
        // The game publishes three non-colour world views between
        // opaque lists. Empty views must not clear the selected model.
        pass.EndList();
        for(unsigned empty=0;empty<3;++empty){pass.BeginView();++scene.views;}
        pass.BeginView();++scene.views;
        output.clear();expected.clear();
    };
    auto draw=[&](unsigned id,bool linked=true,bool truncate=false) {
        const unsigned n=3*(id+1);
        expected.push_back(n);
        if(!truncate)expected.push_back(n+3);
        if(truncate)Draw(pass,objects+id,{n},linked);
        else Draw(pass,objects+id,{n,n+3},linked);
    };
    auto end=[&] {
        pass.EndList();
        const auto& m=pending.count;
        CHECK(!pending.halted && !pending.live && !pending.trial);
        CHECK(output==expected);
        CHECK(m.native+m.replayed+m.original+m.tested==m.draws);
        CHECK(m.nativeIndices<=m.indices && m.models==m.saved+m.batches);
        return true;
    };
    auto roster=[&](unsigned bias) {
        for(unsigned i=0;i<12;++i)draw((i+bias)%12);
    };
    for(unsigned j=0;j<16;++j) {
        start();
        const auto trials=pending.count.tried;
        roster(j);CHECK(end());
        CHECK(pending.count.tried-trials<=1);
    }
    CHECK(pending.count.accepted==12 && pending.count.tried==12);
    start();
    auto old=pending.count;
    roster(7);
    CHECK(output.empty() && pending.held==24 && pending.number==12);
    CHECK(end());
    CHECK(pending.count.batches==old.batches+1 && pending.count.native==old.native+24 &&
          pending.count.saved==old.saved+11);
    // Five separated groups in one camera, preserving the caller's
    // position of every unowned draw and each pure queue boundary.
    start();old=pending.count;
    for(unsigned i=0;i<12;++i) {
        if(i && !(i%3))draw(12,false);
        if(i==10)pass.Boundary("foreign command");
        draw(i);
    }
    CHECK(end() && pending.count.batches==old.batches+5 && pending.count.native==old.native+24);
    // The first four original captures include a different texture on
    // the third model. All previous accepted work replays once, and an
    // adjacent group after the rejected draw can still be native.
    start();old=pending.count;
    pending.renderer.changeAt=4;roster(0);CHECK(end());
    CHECK(pending.count.replayed==old.replayed+4 && pending.count.revoked==old.revoked+1);
    CHECK(pending.count.native==old.native+18);
    for(unsigned j=0;j<4;++j){start();roster(j);CHECK(end());}
    CHECK(pending.count.accepted==13);
    start();old=pending.count;
    draw(0);draw(1);draw(2,true,true);
    for(unsigned i=3;i<12;++i)draw(i);
    CHECK(end() && pending.count.replayed==old.replayed+5 && pending.count.native==old.native+18);
    // No slot is reclaimed early, no caller falls through twice.
    start();old=pending.count;pending.renderer.busy=true;
    roster(9);CHECK(end() && pending.count.native==old.native && pending.count.busy>old.busy);
    pending.renderer.busy=false;
    for(unsigned j=0;j<4;++j){start();roster(j);CHECK(end());}
    start();old=pending.count;pending.renderer.revokeOnSubmit=true;
    roster(1);CHECK(end() && pending.count.replayed==old.replayed+24);
    start();roster(10);CHECK(end());
    // Unknown draw arguments are a barrier to held work. Repeated
    // encounters of one object never reuse the previous ticket twice.
    start();old=pending.count;draw(0);draw(1);pass.InvalidArguments();
    output.push_back(777);expected.push_back(777);draw(0);draw(3);
    CHECK(end() && pending.count.native==old.native+6);
    start();draw(0);draw(3);CHECK(end());
    start();draw(3);CHECK(end());
    start();draw(1);CHECK(end());
    CHECK(pending.count.expired>=10);
    pending.Report();
    CHECK(events.find("MESHCOLOR12 adjacent ")!=std::string::npos);
    CHECK(events.find("MESHCOLOR12 release ")!=std::string::npos);
    CHECK(events.find("MESHCOLOR12 streamFailure ")==std::string::npos);
    if(emit)std::fputs(events.c_str(),stdout);
    trace=false;
    pass.Invalidate();CHECK(pass.Retire() && pending.book.empty());
    streamColour=false;return true;
}
bool StreamNegative() {
    streamColour=true;
    for(int fault=0;fault<3;++fault) {
        PaintDispatch pass;scene.views=0;
        auto& render=pass.stream.renderer;
        render.invalid=fault==1;render.empty=fault==0;
        for(unsigned i=0;i<8;++i) {
            pass.BeginView();++scene.views;output.clear();
            if(fault==2)paint::program=0;
            Draw(pass,&a,{3,6});pass.EndList();
            CHECK(output==std::vector<unsigned>({3,6}));
        }
        paint::program=42;
        CHECK(!pass.stream.count.native && !pass.stream.count.accepted);
        if(!fault)CHECK(pass.stream.count.hidden==1 && !pass.stream.halted);
        if(fault==1)CHECK(pass.stream.halted && pass.stream.count.failed);
        if(fault==2)CHECK(pass.stream.count.unsupported==8 && !render.proofs);
    }
    streamColour=false;
    return true;
}
bool SessionTransitions() {
    namespace gate=crew::geometry12;
    for(unsigned mask=0;mask<32;++mask)
        CHECK(gate::MeshSettings(mask&1,mask&2,mask&4,mask&8,mask&16)==(mask==31));
    gate::session.RequireOffline();
    CHECK(!gate::Current() && gate::Refresh() && !gate::Current());
    ColourControl ctl;
    for(unsigned i=0;i<4;++i){Next(ctl);Pair(ctl);CHECK(output.size()==4);}
    CHECK(!ctl.proofs && !ctl.batches && !ctl.active);
    gate::session.Set(true);
    CHECK(!gate::Current() && gate::Refresh() && gate::Current());
    gate::session.Set(true);
    CHECK(!gate::Refresh() && gate::Current());
    std::uint64_t another=0;
    CHECK(!gate::session.Current(another) && gate::session.Refresh(another) && gate::session.Current(another));
    CHECK(Qualify(ctl));Next(ctl);Draw(ctl,&a,{3,6});
    CHECK(ctl.active && output.empty());
    // A rapid offline -> unknown -> offline switch cannot restore the
    // permission of either render worker or reuse the existing proof.
    gate::session.Set(false);gate::session.Set(true);
    CHECK(!gate::Current() && !gate::session.Current(another));
    Draw(ctl,&b,{9,12});
    CHECK(output==std::vector<unsigned>({3,6,9,12}) && !ctl.active && ctl.replays==2 && !ctl.stop);
    CHECK(ctl.batches==1 && ctl.rebinds==1 && ctl.retiring);
    ctl.Invalidate();CHECK(ctl.renderer.Retire() && gate::Refresh());
    CHECK(gate::Current() && !gate::session.Current(another) && !ctl.renderer.verified);
    for(unsigned i=0;i<3;++i){Next(ctl);Pair(ctl);CHECK(ctl.batches==1);}
    CHECK(ctl.approved==2 && ctl.firstAfterProof);
    Next(ctl);Pair(ctl);CHECK(ctl.batches==2 && ctl.renewed==1);
    // Permission changes after the final capture but before queue
    // submission. Every row including the terminal one must replay once.
    Next(ctl);ctl.renderer.revokeOnSubmit=true;Pair(ctl);
    CHECK(output==std::vector<unsigned>({3,6,9,12}) && !ctl.active && !ctl.stop);
    CHECK(ctl.batches==2 && ctl.replays==6 && ctl.renderer.replays==6 && !gate::Current());
    gate::session.Set(true);CHECK(gate::Refresh());
    ColourControl testing;
    for(unsigned i=0;i<2;++i){Next(testing);Pair(testing);}
    Next(testing);Draw(testing,&a,{3,6});gate::session.Set(false);Draw(testing,&b,{9,12});
    CHECK(output==std::vector<unsigned>({3,6,9,12}) && testing.discarded==1);
    CHECK(!testing.approved && !testing.replays && !testing.batches && !testing.stop);
    return true;
}
} // namespace

int main(int argc,char** argv) {
    colourMode=Mode::native;
    if(argc==2 && !std::strcmp(argv[1],"--stream"))return Streamed(true)?0:1;
    if(argc!=1)return 2;
    if(!Order() || !Planning() || !Recovery() || !Leaving() || !Negative() ||
       !EmptyEvidence() || !Alternate() || !Legacy() || !Contributions() || !DistinctActors() ||
       !ReplacedBeforeFirstSubmit() || !MoreThanOneRun() || !StableAndEmpty() ||
       !MissingGroup() || !IncompleteVisits() || !IsolatedMajority() || !IsolatedMajority(1) ||
       !IsolatedMajority(2) || !IsolatedMajority(3) || !CrowdedView() || !Streamed(false) || !StreamNegative() || !SessionTransitions())return 1;
    std::puts("Opaque coverage, replay, independent groups, generation and offline transitions passed.");
    return 0;
}
