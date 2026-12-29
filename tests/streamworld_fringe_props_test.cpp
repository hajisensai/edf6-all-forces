// A different loading order on two peers, a damaged building, a missing
// tree, a tier hand-off, a late join and a return after recycling the slot.
#include "streamworld_fringe_props.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <set>
#include <thread>

namespace {
namespace sp=crew::swprops;
namespace sw=crew::streamworld;
namespace fr=sw::fringe;
unsigned checks=0;
void Check(bool b,const char* why) {
    ++checks;
    if(!b){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
std::shared_ptr<const fr::Landscape> World(fr::Kind kind) {
    fr::Profile p{};
    p.seed=3037321;p.kind=kind;
    p.x0=p.z0=-1024.;p.x1=p.z1=1024.;
    p.west=p.east=p.north=p.south={12.f,12.f,12.f};
    return std::make_shared<const fr::Landscape>(std::move(p));
}
std::shared_ptr<sp::LiveTable> Read(const std::vector<unsigned char>& bytes,fr::Kind kind,
                                    std::shared_ptr<const fr::Landscape> view={}) {
    auto tab=std::make_shared<sp::LiveTable>();
    const char* why=nullptr;
    if(!tab->Parse(bytes,&why)) {std::fprintf(stderr,"%s\n",why);std::exit(1);}
    Check(!tab->Props() && !tab->Fars() && !tab->Generated(),"template library has no cook-time positions");
    Check(tab->Bind(view ? view : World(kind)) && tab->Generated(),"all uses have valid paired models");
    Check(!tab->Bind(World(kind)),"published library cannot be rebound");
    return tab;
}
void Impact() {
    sp::ImpactAreas salvo{};
    salvo.Add(-.1,-.2,10.);
    salvo.Add(-63.,-62.,36.);
    Check(salvo.used==1 && salvo.regions[0].col==-1 && salvo.regions[0].row==-1,"same negative target cell");
    const double area[]{-100.,-62.,-98.,-58.};
    Check(salvo.regions[0].Touches(area),"conservative merged footprint");
    const double far[]{500.,500.,503.,507.};
    Check(!salvo.regions[0].Touches(far),"no unrelated target area");
    salvo.Add(0,0,1.e8);salvo.Add(10,100,-1);salvo.Add(1.e99,0,3);
    Check(salvo.used==2 && salvo.regions[1].radius==558.,"radius and coordinate bounds");
    for(int i=1;i<=400;++i)salvo.Add(i*128.,0,32.);
    Check(salvo.used==salvo.regions.size(),"bounded salvo storage");
    salvo.Add(60.,900.,256.,60000);
    sp::ImpactAreas active;
    active.Advance(salvo,1500,false);
    Check(active.used==128,"retained full set");
    active.Advance({},5000,false);
    Check(active.used==1 && active.regions[0].until==61500 && !active.regions[0].changed,
          "long support request survives saturation and transient shots expire");
    active.Advance({},50000,true);
    Check(active.used==1 && active.regions[0].changed,"new block gets a queued destination");
    active.Advance({},61500,true);
    Check(!active.used,"hold ends on the game clock");
    sp::ImpactAreas lock;
    lock.Add(45.,33.,45.);
    active.Advance(lock,100000,false);
    Check(active.regions[0].changed && active.regions[0].published==102000,"first entry promoted");
    for(unsigned dt=16;dt<1500;dt+=16) {
        active.Advance(lock,100000+dt,false);
        Check(!active.regions[0].changed,"stationary tracking skips district traversal");
    }
    active.Advance({},101800,false);
    Check(active.regions[0].changed && active.regions[0].published==103488,
          "closing a salvo retains the final extension even without another request");
    lock.Add(47.,34.,96.);
    active.Advance(lock,101888,false);
    Check(active.regions[0].changed && active.regions[0].radius==142.,"widened salvo reacts immediately");
}
void Tour(const std::vector<unsigned char>& bytes) {
    const auto world=World(fr::Kind::City);
    auto host=Read(bytes,fr::Kind::City,world),guest=Read(bytes,fr::Kind::City);
    Check(host->Authored(0.,0.) && !host->Authored(1024.01,0.),"skip settlement probes inside the authored core");
    Check(!host->Prepare({0,0}) && !host->Prepare({-1,-1}),"no objects in authored city");
    sw::BlockKey region{};sp::Prop building{},tree{};
    std::set<std::uint64_t> ids;
    std::vector<sw::BlockKey> loaded;
    const auto began=std::chrono::steady_clock::now();
    for(int z=-5;z<5;++z)for(int x=-5;x<5;++x) {
        const sw::BlockKey key{x,z};
        if(!host->Prepare(key))continue;
        loaded.push_back(key);
        const auto near=host->Find(key),far=host->FarsOf(key);
        Check(near.count && near.count<=120 && near.count==far.count,"near and distant coverage");
        for(unsigned n=0;n<near.count;++n) {
            const auto& p=host->PropAt(near.first+n);
            const auto& low=host->FarAt(p.group-1);
            Check(ids.insert(p.id).second && sw::BlockOf(p.x,p.z)==key,"unique object in owning block");
            Check(low.members==1 && low.key==key && low.x==p.x && low.z==p.z && low.yaw==p.yaw,"paired model in same pose");
            Check(host->VisualOnly(low.tpl) && !host->VisualOnly(p.tpl),"only near representation collides");
            sw::BlockKey idBlock{};
            Check(sp::DistrictBlock(p.id,idBlock) && idBlock==key,"network ID round trip");
            Check(p.yaw>=-3.142f && p.yaw<=3.142f,"canonical angle");
            if(!building.id && host->Template(p.tpl).recipeBytes){building=p;region=key;}
            if(!tree.id && host->Template(p.tpl).stems)tree=p;
        }
    }
    const double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-began).count();
    Check(tree.id && building.id && loaded.size()>50,"generated actual houses and trees");
    sp::Prop recovered{};
    Check(host->FindProp(building.id,recovered) && recovered.tpl==building.tpl && !host->Template(tree.tpl).recipeBytes,"recipe reconstruction");
    const auto open=sp::OpenGround(guest,[guest](const sw::BlockKey& key,std::vector<sp::Prop>& out){guest->Copies(key,out);});
    double x=0,z=0;
    Check(open.Of(building.x,building.z,x,z) && (x!=building.x || z!=building.z),"spawn avoids an unloaded building");
    Check(!open.Of(120.,150.,x,z) && !guest->Find(region).count,"no native spawn change or script side effect");
    sp::States state;
    const float hp=host->Template(building.tpl).durability;
    sp::StateEvent late[2]{};
    const sp::Seen grazed{false,hp-.75f,0};
    Check(!sp::NewEvents({},grazed,hp,.05f,late),"minor damage pending in ordinary watch");
    Check(sp::NewEvents({},grazed,hp,0.f,late)==1,"last watch captures it on departure");
    late[0].id=building.id;late[0].seq=1;
    Check(state.Apply(late[0]),"small HP update retained");
    Check(state.Apply({2,building.id,sp::EventKind::kHp,grazed.hp,0}),"repeat HP update recorded");
    Check(state.Apply({3,tree.id,sp::EventKind::kDestroyed,0.f,0}),"tree removal recorded");
    const auto sync=state.Serialize();
    sp::States received;
    Check(received.Deserialize(sync.data(),sync.size()) && received.Count()==3,"late join restores events");
    host->Release(region);
    Check(!host->Find(region).count && host->FindProp(building.id,recovered) && recovered.tpl==building.tpl,"collapse remains addressable off screen");
    Check(host->Prepare({-50,27}),"unrelated block reuses the cache location");
    Check(host->Prepare(region),"return loads original block");
    for(auto it=loaded.rbegin();it!=loaded.rend();++it) {
        Check(guest->Prepare(*it),"same key in opposite order");
        const auto a=host->Find(*it),b=guest->Find(*it);
        Check(a.count==b.count,"same block contents");
        for(unsigned i=0;i<a.count;++i) {
            const auto& p=host->PropAt(a.first+i);
            const auto& q=guest->PropAt(b.first+i);
            Check(p.id==q.id && p.tpl==q.tpl && p.x==q.x && p.z==q.z && p.yaw==q.yaw,"identical layout");
            const auto now=sp::BuildFor(guest->Template(q.tpl),received.Of(q.id));
            if(q.id==tree.id)Check(now.none && now.destroyed,"destroyed tree stays gone");
            else if(q.id==building.id) {
                Check(now.hp==grazed.hp && !now.none && !now.omit,"HP returns without hiding a voxel building");
                const auto tier=sp::UnitShow(true,false,sp::Marked(received.Of(q.id),true),true,false);
                Check(tier.singles && !tier.farModel,"no intact far model over a damaged building");
            } else Check(!now.none && !now.omit && now.hp<0,"unaffected building or tree");
        }
    }
    guest->LeaveAll();
    Check(!guest->Find(region).count && guest->FindProp(building.id,recovered) && recovered.tpl==building.tpl,"mission cache release");
    // Terrain cooks, script spawns and slot recycling can coincide. Put
    // conflicting keys into the same direct cache location on purpose.
    std::vector<sp::Prop> expected;
    host->Copies(region,expected);
    bool okay=true;
    std::thread worker([&] {
        std::vector<sp::Prop> local;
        for(int i=0;i<150;++i) {
            host->Prime(world.get(),{region.x+8*(i%4),region.z});
            host->Copies(region,local);
            if(local.size()!=expected.size()){okay=false;return;}
            for(std::size_t k=0;k<local.size();++k) {
                if(expected[k].id!=local[k].id || expected[k].tpl!=local[k].tpl){okay=false;return;}
            }
        }
    });
    const auto other=World(fr::Kind::Coast);
    for(int i=0;i<130;++i) {
        host->Release(region);
        host->Prime(other.get(),region);
        Check(host->Prepare(region) && host->Find(region).count==expected.size(),"coherent concurrent publication");
    }
    worker.join();
    Check(okay,"script queries and background prewarming are independent from residency");
    for(const auto kind:{fr::Kind::Coast,fr::Kind::Plain,fr::Kind::Mountain}) {
        const auto site=World(kind);
        const auto hills=Read(bytes,kind,site);
        unsigned parcels=0;
        for(int i=-3;i<4;++i) {
            const sw::BlockKey key{i,1};
            const auto terrain=site->Lots(key);
            std::vector<sp::Prop> out;
            hills->Copies(key,out);
            Check(terrain.size()==out.size(),"landscape and seated tree counts agree");
            for(const auto& p:out) {
                Check(hills->Template(p.tpl).stems!=0,"non-urban vegetation uses real trees");
                Check(!site->Inside(p.x,p.z) && !site->Paint(p.x,p.z).water,"no tree in a core or water");
                ++parcels;
            }
        }
        if(kind!=fr::Kind::Coast)Check(parcels!=0,"non-empty woodland");
    }
    std::printf("%zu loaded districts, %zu distinct buildings/trees, %.1f us/block including checks\n",loaded.size(),ids.size(),us/100.);
}
} // namespace

int main(int argc,char** argv) {
    Check(argc==2,"expected AF_FRINGE.PROPS");
    std::ifstream file(argv[1],std::ios::binary);
    Check(bool(file),"opened catalog");
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)),std::istreambuf_iterator<char>());
    Impact();Tour(data);
    std::printf("streamworld fringe props: %u checks passed\n",checks);
    return 0;
}
