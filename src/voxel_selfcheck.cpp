// Voxel buildings tried piece by piece (voxel_selfcheck.h).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "voxel_selfcheck.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace crew::voxel {
namespace {
constexpr float kLift=0.6f;                     // m over its building's roof the block is let go
constexpr std::uint32_t kFrames=20;             // drawn, before their count says anything

std::string Text(const char* format,...) {
    char line[320];
    va_list a;
    va_start(a,format);
    vsnprintf(line,sizeof line,format,a);
    va_end(a);
    return line;
}
struct Fault { unsigned long code=0;std::uintptr_t rva=0;wchar_t module[64]{}; };
int Look(const EXCEPTION_POINTERS* e,Fault* out) noexcept {
    out->code=e->ExceptionRecord->ExceptionCode;
    const auto at=reinterpret_cast<std::uintptr_t>(e->ExceptionRecord->ExceptionAddress);
    out->rva=at;
    HMODULE mod=nullptr;
    if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<const wchar_t*>(at),&mod)) {
        wchar_t file[MAX_PATH]{};
        GetModuleFileNameW(mod,file,MAX_PATH);
        const wchar_t* const name=std::wcsrchr(file,L'\\');
        wcsncpy_s(out->module,name ? name+1 : file,_TRUNCATE);
        out->rva=at-reinterpret_cast<std::uintptr_t>(mod);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}
// A fault or a throw in one question is its answer, not the launch's end. What it held is left as it was: a check's, not play's.
bool Shield(void(*f)(void*),void* with,Fault* out) noexcept {
    __try { f(with);return true; } __except(Look(GetExceptionInformation(),out)) { return false; }
}
template<class F> bool Shielded(F&& f,Fault* out) noexcept {
    return Shield([](void* p) { (*static_cast<std::remove_reference_t<F>*>(p))(); },&f,out);
}
std::string Says(const Fault& f) { return Text("fault %#lx at %ls+%#zx",f.code,f.module,static_cast<std::size_t>(f.rva)); }

void Times(const float a[4],const float b[4],float out[4]) noexcept {
    out[0]=a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1];
    out[1]=a[3]*b[1]-a[0]*b[2]+a[1]*b[3]+a[2]*b[0];
    out[2]=a[3]*b[2]+a[0]*b[1]-a[1]*b[0]+a[2]*b[3];
    out[3]=a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2];
}
unsigned long long Name(const Placement& p) noexcept { return static_cast<unsigned long long>(p.building); }
}  // namespace

struct SelfCheck::Slot {
    bool done=false,faulted=false;
    Fault fault;
    std::unique_ptr<Result> result;
    std::string why;bool ok=false;
    Port* port=nullptr;ShapeHandle shape{};std::uint32_t boxes=0;
    ~Slot() { if(port && Valid(shape))port->Release(shape); }          // nobody took it
};
constexpr int kClock=30;                         // times a surface's time on the graphics card is asked for
struct SelfCheck::Kind {
    std::size_t subject=0;                      // the first of its origin
    std::shared_ptr<Works> works;
    std::unique_ptr<Result> whole,holed,razed;
    std::shared_ptr<const SurfaceDraws> draws;  // what is drawn of it
    int clock=0;                                // times its graphics card's time was asked for
    Readback model=Readback::waiting;std::shared_ptr<const std::vector<StockMesh>> meshes;
    BodyLook look{};bool looked=false;
    std::shared_ptr<const Heights> ground;
};
struct SelfCheck::Block_ {                      // the one let down
    std::unique_ptr<Falling> body;
    std::shared_ptr<const Form> form;
    std::shared_ptr<const Grid> grid;
    std::shared_ptr<Surface> surface;std::uint32_t planned=0;
    std::shared_ptr<const SurfaceDraws> draws;
    BodyId id=0;
    float from=0,roof=0;                        // world y: its lowest point at first; the building's top
    int landings=0;
    bool reshaped=false;
};

constexpr std::size_t kMostKinds=8;             // a city has hundreds
SelfCheck::SelfCheck(Port& port,Screen& screen,World& world,Post post,std::function<DrawSum()> drawn,std::vector<Subject> subjects) :
    port_(port),screen_(screen),world_(world),post_(std::move(post)),drawn_(std::move(drawn)),subjects_(std::move(subjects)) { Plan(); }
SelfCheck::~SelfCheck() { PutBack(); }

void SelfCheck::Shift(const float offset[3]) noexcept {
    for(int a=0;a<3;++a) {
        for(Subject& s:subjects_)s.at.pose.position[a]+=offset[a];
        for(Line& l:lines_){l.from[a]+=offset[a];l.to[a]+=offset[a];l.was.point[a]+=offset[a];}
    }
    if(collider_)collider_->Shift(offset);
    if(!block_)return;
    if(block_->body)block_->body->Shift(offset);
    block_->from+=offset[1];block_->roof+=offset[1];
}
void SelfCheck::PutBack() noexcept {
    Fault none;
    Shielded([&] { std::string why;Back(&why); },&none);
}
bool SelfCheck::Back(std::string* why) {
    block_.reset();
    bool ok=true;
    if(collider_) {
        ok=!collider_->Taken() || collider_->Drop(true);
        if(!ok)*why="the stock's bodies cannot be put back";
        collider_.reset();
    }
    if(showing_){screen_.Publish(std::make_shared<const DrawTable>());showing_=false;}
    return ok;
}

void SelfCheck::Say(const std::string& name,Answer answer,const std::string& why) {
    ++rows_;failed_+=answer==Answer::no;
    world_.Say("VXSELF name="+name+" ok="+(answer==Answer::yes ? "1" : answer==Answer::no ? "0" : "-")+" why="+(why.empty() ? "-" : why));
}
void SelfCheck::Row(const char* name,bool ok,const std::string& why) { Say(name,ok ? Answer::yes : Answer::no,why); }
void SelfCheck::Add(std::string name,double most,std::function<Answer(std::string*)> ask) { steps_.push_back({std::move(name),std::move(ask),most}); }

bool SelfCheck::Tick(float seconds) {
    if(at_>=steps_.size())return true;
    seconds_=seconds;
    ++ticks_;
    waited_+=seconds;
    Step& s=steps_[at_];
    std::string why;
    Answer a=Answer::no;
    Fault fault;
    if(!Shielded([&] { a=s.ask(&why); },&fault)){a=Answer::no;why=Says(fault);}
    if(a==Answer::wait) {
        if(waited_<s.most)return false;
        a=Answer::no;why=Text("no answer in %.0f s",s.most)+(why.empty() ? "" : ": "+why);
    }
    Say(s.name,a,why);
    slot_.reset();waited_=0;++at_;
    if(at_<steps_.size())return false;
    PutBack();
    world_.Say(Text("VXSELF done rows=%zu failed=%zu",rows_,failed_));
    return true;
}

// Work on the worker; the slot is the step's own, and what comes back too late finds nobody there: it holds nothing of this object.
std::shared_ptr<SelfCheck::Slot> SelfCheck::Ask(std::function<void(Slot&)> work) {
    auto slot=std::make_shared<Slot>();
    post_([slot,work=std::move(work)]() -> After {
        slot->faulted=!Shielded([&] { work(*slot); },&slot->fault);
        return [slot] { slot->done=true; };
    },nullptr);
    return slot;
}
SelfCheck::Answer SelfCheck::Got(const std::shared_ptr<Slot>& slot,std::string* why) const {
    if(!slot->done){*why="the worker has it";return Answer::wait;}
    if(slot->faulted){*why=Says(slot->fault);return Answer::no;}
    if(slot->result && !slot->result->refused.empty()){*why=slot->result->refused;return Answer::no;}
    return Answer::yes;
}

// Every kind's building as it stands now, and the block.
void SelfCheck::Show(bool block) {
    auto t=std::make_shared<DrawTable>();
    for(const auto& k:kinds_) {
        if(!k->draws)continue;
        const Placement& p=subjects_[k->subject].at;
        DrawBuilding b;b.building=p.building;b.renderObject=p.renderObject;b.at=p.pose;
        DrawBody standing;standing.building=p.building;standing.draws=k->draws;
        b.bodies.push_back(standing);
        if(block && k==kinds_[0] && block_ && block_->draws) {
            const Pose at=block_->body->Now();
            const float conj[4]={-p.pose.rotation[0],-p.pose.rotation[1],-p.pose.rotation[2],p.pose.rotation[3]};
            DrawBody d;d.building=p.building;d.body=block_->id;d.draws=block_->draws;
            Times(conj,at.rotation,d.rotation);
            const float off[3]={at.position[0]-p.pose.position[0],at.position[1]-p.pose.position[1],at.position[2]-p.pose.position[2]};
            Turn(conj,off,d.offset);
            b.bodies.push_back(d);
        }
        t->push_back(std::move(b));
    }
    showing_=!t->empty();
    screen_.Publish(std::move(t));
}
// The frames drawn with that table, counted by the hooks themselves. Every stock instance that was hidden was drawn again, with ranges.
SelfCheck::Answer SelfCheck::Drawn(bool block,std::string* why) {
    bool any=false;
    for(const auto& k:kinds_)any=any || k->draws;
    if(!any){*why="no surface";return Answer::unasked;}
    if(!material_){*why="no fracture material: nothing is drawn without it";return Answer::unasked;}
    const bool first=!slot_;
    if(first){slot_=std::make_shared<Slot>();sum_={};}
    Show(block);
    const DrawSum d=drawn_();
    if(!first) {                                // the first count is of the frames before
        sum_.frames+=d.frames;sum_.hidden+=d.hidden;sum_.redrawn+=d.redrawn;sum_.ranges+=d.ranges;
        sum_.unserved|=d.unserved;sum_.faults+=d.faults;sum_.crowded+=d.crowded;sum_.waiting=d.waiting;
    }
    *why=Text("frames=%u hidden=%u redrawn=%u ranges=%u unserved=%#x crowded=%u faults=%u waiting=%u",sum_.frames,sum_.hidden,sum_.redrawn,sum_.ranges,
        sum_.unserved,sum_.crowded,sum_.faults,sum_.waiting);
    if(sum_.frames<kFrames)return Answer::wait;
    return sum_.hidden!=0 && sum_.hidden==sum_.redrawn && sum_.ranges!=0 && sum_.unserved==0 && sum_.crowded==0 && sum_.faults==0 && sum_.waiting==0 ?
        Answer::yes : Answer::no;
}

SelfCheck::Answer SelfCheck::Aim(std::string* why) {
    const Kind& k=*kinds_[0];
    if(!k.whole || !k.whole->state.standing){*why="no building";return Answer::unasked;}
    const Subject& s=subjects_[k.subject];
    if(!port_.Stock(kinds_[0]->look,&stock_) || stock_.empty()){*why="VOXEL havok says what is wrong with its bodies";return Answer::no;}
    const Grid& g=*k.whole->state.standing;
    const float low[3]={static_cast<float>(g.origin.x)/kUnit,static_cast<float>(g.origin.y)/kUnit,static_cast<float>(g.origin.z)/kUnit};
    const float high[3]={low[0]+static_cast<float>(g.size.x*g.cell.x)/kUnit,low[1]+static_cast<float>(g.size.y*g.cell.y)/kUnit,low[2]+static_cast<float>(g.size.z*g.cell.z)/kUnit};
    const float mid[3]={(low[0]+high[0])/2,0,(low[2]+high[2])/2},wide=(high[0]-low[0])/4,deep=(high[2]-low[2])/4;
    const auto add=[&](bool above,float x0,float y0,float z0,float x1,float y1,float z1) {
        Line l;
        const float a[3]={x0,y0,z0},b[3]={x1,y1,z1};
        Place(s.at.pose,a,l.from);Place(s.at.pose,b,l.to);
        l.above=above;
        l.met=port_.Ray(l.from,l.to,&l.was) && std::any_of(stock_.begin(),stock_.end(),[&](const StockBody& o) { return o.id==l.was.body; }) && l.was.owner==s.at.object;
        lines_.push_back(l);
    };
    for(int i=0;i<5;++i) {
        const float x=mid[0]+(i==1 ? wide : i==2 ? -wide : 0),z=mid[2]+(i==3 ? deep : i==4 ? -deep : 0);
        add(true,x,high[1]+8,z,x,0.2f,z);
    }
    for(const float y:{1.5f,high[1]*0.5f}) {
        add(false,low[0]-3,y,mid[2],mid[0],y,mid[2]);add(false,high[0]+3,y,mid[2],mid[0],y,mid[2]);
        add(false,mid[0],y,low[2]-3,mid[0],y,mid[2]);add(false,mid[0],y,high[2]+3,mid[0],y,mid[2]);
    }
    int above=0,side=0,there=0;
    for(const Line& l:lines_)if(l.met)++(l.above ? above : side);
    *why=Text("above=%d of 5 sides=%d of 8 bodies=%zu:",above,side,stock_.size());
    for(const StockBody& b:stock_){there+=b.met;*why+=Text(" %#x/%#x%s",b.id,b.filter,b.met ? "" : "(not met)");}
    return above!=0 && side!=0 && there!=0 ? Answer::yes : Answer::no;
}
// The same bodies, met where they were met, and nothing of ours in the picture for as long as a count of frames says something.
SelfCheck::Answer SelfCheck::AsBefore(std::string* why) {
    constexpr std::uint64_t kLook=60,kGone=10;  // ticks watched; those before the last of our pictures is out of the frames on their way
    if(ticks_==over_) {
        std::vector<StockBody> now;
        const bool read=port_.Stock(kinds_[0]->look,&now);
        std::string bodies,lost;
        for(const StockBody& b:now)bodies+=Text(" %#x/%#x%s",b.id,b.filter,b.met ? "" : b.in ? "(not met yet)" : "(not in)");
        bool same=read && now.size()==stock_.size();
        for(const StockBody& b:stock_)same=same && std::any_of(now.begin(),now.end(),[&](const StockBody& n) { return n.id==b.id && n.filter==b.filter && n.in==b.in && n.met==b.met; });
        int asked=0,met=0;
        float worst=0;
        for(const Line& l:lines_) {
            if(!l.met)continue;
            ++asked;
            RayMet is;
            const bool any=port_.Ray(l.from,l.to,&is);
            float apart=0;
            for(int a=0;a<3;++a)apart=(std::max)(apart,std::fabs(is.point[a]-l.was.point[a]));
            if(any)worst=(std::max)(worst,apart);
            if(any && is.body==l.was.body && is.owner==l.was.owner && apart<0.01f)++met;
            else if(lost.size()<160)lost+=any ? Text(" %s:%#x for %#x, %.3f m off",l.above ? "above" : "side",is.body,l.was.body,static_cast<double>(apart)) : Text(" %s:nothing",l.above ? "above" : "side");
        }
        slot_=std::make_shared<Slot>();
        slot_->why=Text("lines=%d of %d worst=%.4f bodies=%zu:",met,asked,static_cast<double>(worst),now.size())+bodies+(lost.empty() ? "" : "; lost:"+lost);
        slot_->ok=same && asked!=0 && met==asked;
    }
    *why=slot_->why;
    if(!slot_->ok)return Answer::no;
    const DrawSum d=drawn_();
    if(ticks_<over_+kGone){sum_={};return Answer::wait;}
    sum_.hidden+=d.hidden;sum_.redrawn+=d.redrawn;
    if(ticks_<over_+kGone+kLook)return Answer::wait;
    *why+=Text("; drawn: hidden=%u redrawn=%u",sum_.hidden,sum_.redrawn);
    return sum_.hidden==0 && sum_.redrawn==0 ? Answer::yes : Answer::no;
}

void SelfCheck::Plan() {
    for(std::size_t i=0;i<subjects_.size();++i) {
        bool known=!subjects_[i].at.origin || kinds_.size()>=kMostKinds;
        for(const auto& k:kinds_)known=known || subjects_[k->subject].at.origin->Same(*subjects_[i].at.origin);
        if(known)continue;
        kinds_.push_back(std::make_unique<Kind>());
        kinds_.back()->subject=i;
    }
    // What the seams say of the game.
    Add("subjects",1,[this](std::string* why) {
        *why=Text("buildings=%zu kinds=%zu",subjects_.size(),kinds_.size());
        return kinds_.empty() ? Answer::no : Answer::yes;
    });
    if(kinds_.empty())return;
    Add("draws",1,[this](std::string* why) { if(!screen_.Ready())*why="the draws are off: VOXEL DRAW says why";return screen_.Ready() ? Answer::yes : Answer::no; });
    Add("fracture",30,[this](std::string* why) {
        const Readback r=screen_.Fracture(&inside_);
        material_=r==Readback::ready;
        *why=r==Readback::waiting ? "its pack is still being read" : r==Readback::refused ? "VOXEL FRACTURE says why" : Text("stride=%d",static_cast<int>(inside_.stride));
        return r==Readback::waiting ? Answer::wait : material_ && inside_.stride>0 ? Answer::yes : Answer::no;
    });
    Add("site",1,[this](std::string* why) {
        for(const Subject& s:subjects_) {
            Placement at;
            if(!world_.Site(s.at.building,&at)){*why=Text("key=%llx is not in the map's table",Name(s.at));return Answer::no;}
            float apart=0,turned=0;
            for(int a=0;a<3;++a)apart=(std::max)(apart,std::fabs(at.pose.position[a]-s.at.pose.position[a]));
            float dot=0;
            for(int a=0;a<4;++a)dot+=at.pose.rotation[a]*s.at.pose.rotation[a];
            turned=1-std::fabs(dot);
            if(!(apart<0.02f) || !(turned<1e-3f) || !at.origin || !s.at.origin || !at.origin->Same(*s.at.origin)) {
                *why=Text("key=%llx apart=%.3f turned=%.5f: or of another make",Name(s.at),static_cast<double>(apart),static_cast<double>(turned));
                return Answer::no;
            }
        }
        *why=Text("all %zu where they stand",subjects_.size());
        return Answer::yes;
    });
    Add("ground",1,[this](std::string* why) {
        float worst=0;
        for(const Subject& s:subjects_) {
            const float* const p=s.at.pose.position;
            GroundPoint under{p[0],p[2]};
            world_.Ground(p[1],&under,1);
            if(under.is!=GroundKnown::yes || !std::isfinite(under.height)){*why=Text("none under key=%llx",Name(s.at));return Answer::no;}
            worst=(std::max)(worst,std::fabs(under.height-p[1]));
        }
        *why=Text("worst=%.2f m off a building's foot",static_cast<double>(worst));
        return worst<5 ? Answer::yes : Answer::no;
    });
    Add("people",1,[this](std::string* why) {
        const float* const p=subjects_[0].at.pose.position;
        const float low[3]={p[0]-100,p[1]-20,p[2]-100},high[3]={p[0]+100,p[1]+60,p[2]+100};
        std::vector<Somebody> there;
        world_.Frame();
        world_.Near(low,high,&there);
        const float player=world_.Player(p);
        *why=Text("within 100 m: %zu, the nearest player %.1f m",there.size(),static_cast<double>(player));
        return !there.empty() && player<200 ? Answer::yes : Answer::no;
    });
    Add("look",1,[this](std::string* why) {
        std::size_t none=0;
        std::string first;
        for(const Subject& s:subjects_) {
            BodyLook look;
            std::string met;
            const bool looked=world_.Look(s.at,&look,&met);
            if(!looked && none++==0)first=Text("key=%llx: ",Name(s.at))+met;
            // Without it a wall's own look serves here: whether the bodies can be made and changed is another question.
            for(const auto& k:kinds_)if(&subjects_[k->subject]==&s){k->looked=looked;k->look=looked ? look : BodyLook{kStandingLayer,0,s.at.object,nullptr};}
        }
        *why=Text("filter=%#x material=%u none=%zu of %zu ",kinds_[0]->look.filter,static_cast<unsigned>(kinds_[0]->look.material),none,subjects_.size())+first;
        return none==0 ? Answer::yes : Answer::no;
    });
    // Every placement's own render object, not one a kind: each is looked at for itself.
    Add("model",30,[this](std::string* why) {
        std::size_t waiting=0,refused=0,meshes=0;
        for(const auto& k:kinds_) {             // of a building of parts: which of them are to be read
            const Readback made=subjects_[k->subject].at.origin->Ask(why);
            if(made!=Readback::ready)return made==Readback::waiting ? Answer::wait : Answer::no;
        }
        for(const Subject& s:subjects_) {
            std::shared_ptr<const std::vector<StockMesh>> got;
            const Readback r=screen_.Model(s.at,&got);
            waiting+=r==Readback::waiting;refused+=r==Readback::refused;
            if(got)meshes+=got->size();
            for(const auto& k:kinds_)if(&subjects_[k->subject]==&s){k->model=r;k->meshes=got;}
        }
        *why=Text("buildings=%zu waiting=%zu refused=%zu meshes=%zu",subjects_.size(),waiting,refused,meshes);
        return refused!=0 ? Answer::no : waiting!=0 ? Answer::wait : Answer::yes;
    });
    // Each kind whole: its origin, its cells, its shapes in Havok's memory on the worker's thread, its surface on the device.
    for(std::size_t i=0;i<kinds_.size();++i) {
        Kind* const k=kinds_[i].get();
        Add(Text("whole%zu",i),60,[this,k](std::string* why) {
            if(!slot_) {
                const Subject& s=subjects_[k->subject];
                const Readback made=s.at.origin->Ask(why);
                if(made!=Readback::ready)return made==Readback::waiting ? Answer::wait : Answer::no;
                k->look.parts=s.at.origin->Parts();     // which bodies are ours to stand in for is known now
                auto g=std::make_shared<Heights>();
                GroundPoint under{s.at.pose.position[0],s.at.pose.position[2]};
                world_.Ground(s.at.pose.position[1],&under,1);
                const float y=under.is==GroundKnown::yes ? under.height : s.at.pose.position[1];
                g->x=g->z=-1000000;g->step=2000000;g->wide=g->deep=3;
                g->rows.assign(9,static_cast<std::int32_t>(std::lround((y-s.at.pose.position[1])*kUnit)));
                k->ground=std::move(g);
                k->works=std::make_shared<Works>();
                k->works->meshes=k->meshes;
                // Without the material its layout is still wanted: the model's own does to see whether a surface can be built at all.
                if(material_)k->works->inside=inside_;
                else if(k->meshes && !k->meshes->empty())k->works->inside=(*k->meshes)[0].layout;
                Job job;
                job.works=k->works;job.whole=true;job.host=true;job.ground=k->ground;job.bare=!k->meshes || k->meshes->empty();
                job.source=s.at.origin->Take();
                slot_=Ask([port=&port_,screen=&screen_,held=std::make_shared<Job>(std::move(job))](Slot& to) {
                    to.result=Work(*port,std::move(*held),[screen](std::shared_ptr<Surface> f,SurfaceJob&& j) { screen->Queue(std::move(f),std::move(j)); });
                });
            }
            const Answer a=Got(slot_,why);
            if(a!=Answer::yes)return a;
            k->whole=std::move(slot_->result);
            const Result& r=*k->whole;
            *why=Text("cells=%u chunks=%zu shaped=%d surface=%d bytes=%llu ms=%.0f",r.standing,r.shapes.chunks.size(),r.shaped,r.surface!=nullptr,
                static_cast<unsigned long long>(r.bytes),r.ms);
            return r.shaped && r.standing!=0 && !r.shapes.chunks.empty() ? Answer::yes : Answer::no;
        });
        Add(Text("surface%zu",i),60,[this,k](std::string* why) {
            if(!k->whole || !k->whole->surface){*why=k->whole ? "no model to make it of" : "no building";return Answer::unasked;}
            Surface& s=*k->whole->surface;
            if(screen_.Failed(s)>=k->whole->planned && screen_.Built(s)<k->whole->planned){*why="refused by the device: VOXEL BUILD";return Answer::no;}
            if(screen_.Built(s)<k->whole->planned)return Answer::wait;
            if(!k->draws)k->draws=screen_.Flip(s);
            const SurfaceStats t=s.Stats();
            *why=Text("chunks=%u triangles=%u steps=%u step_ms=%.2f gpu_ms=%.2f",t.chunks,t.triangles,t.steps,static_cast<double>(t.stepMs),static_cast<double>(t.gpuMs));
            if(!k->draws)return Answer::no;
            // Its time comes some frames after its last step. A card that gives none is no fault of the surface: said as -1.
            return t.gpuMs<0 && ++k->clock<kClock ? Answer::wait : Answer::yes;
        });
    }
    // The one thing neither can say of itself: that its picture and its cells are the same building in the same place.
    for(std::size_t i=0;i<kinds_.size();++i) {
        Kind* const k=kinds_[i].get();
        Add(Text("fit%zu",i),1,[k](std::string* why) {
            if(!k->whole || !k->whole->state.standing || !k->meshes || k->meshes->empty()){*why=k->whole ? "no model" : "no building";return Answer::unasked;}
            constexpr float kSticksOut=3.0f;                 // m
            float low[3],high[3];
            if(!MeshBounds(*k->meshes,low,high)){*why="its model's places cannot be read";return Answer::no;}
            const Grid& g=*k->whole->state.standing;
            std::int32_t first[3]={g.size.x,g.size.y,g.size.z},last[3]={-1,-1,-1};
            for(std::int32_t y=0;y<g.size.y;++y)for(std::int32_t z=0;z<g.size.z;++z)for(std::int32_t x=0;x<g.size.x;++x) {
                if(!IsSolid(g.At(x,y,z)))continue;
                const std::int32_t at[3]={x,y,z};
                for(int a=0;a<3;++a){first[a]=(std::min)(first[a],at[a]);last[a]=(std::max)(last[a],at[a]);}
            }
            if(last[0]<0){*why="nothing solid";return Answer::no;}
            const std::int32_t from[3]={g.origin.x,g.origin.y,g.origin.z},cell[3]={g.cell.x,g.cell.y,g.cell.z};
            float l[3],h[3];
            bool ok=true;
            for(int a=0;a<3;++a) {
                l[a]=static_cast<float>(from[a]+first[a]*cell[a])/kUnit;h[a]=static_cast<float>(from[a]+(last[a]+1)*cell[a])/kUnit;
                // What is solid is within what is drawn, give or take a cell (below, the cells go on into the ground). What is drawn may
                // be thin and stick out: a sign, a balcony, a mast.
                const float edge=static_cast<float>(cell[a])/kUnit+0.5f;
                ok=ok && h[a]<=high[a]+edge && (a==1 || (l[a]>=low[a]-edge && l[a]<=low[a]+edge+kSticksOut && h[a]>=high[a]-edge-kSticksOut));
            }
            const auto d=[](float v) noexcept { return static_cast<double>(v); };
            *why=Text("model=%.2f,%.2f,%.2f..%.2f,%.2f,%.2f solid=%.2f,%.2f,%.2f..%.2f,%.2f,%.2f",d(low[0]),d(low[1]),d(low[2]),d(high[0]),d(high[1]),d(high[2]),
                d(l[0]),d(l[1]),d(l[2]),d(h[0]),d(h[1]),d(h[2]));
            return ok ? Answer::yes : Answer::no;
        });
    }
    Add("draw",30,[this](std::string* why) { return Drawn(false,why); });
    // The first one's bodies for the stock's.
    Kind* const k=kinds_[0].get();
    Add("rays",1,[this](std::string* why) { return Aim(why); });
    Add("take",20,[this,k](std::string* why) {
        if(!k->whole || !k->whole->shaped){*why="no shapes";return Answer::unasked;}
        if(!collider_) {
            collider_=std::make_unique<Collider>(port_);
            ShapeSet set=std::move(k->whole->shapes);
            k->whole->shapes={};
            set.version=1;
            if(!collider_->Begin(k->whole->state.standing->Chunks(),subjects_[k->subject].at.pose,k->look,std::move(set))){*why="Havok refused its first body";return Answer::no;}
            return Answer::wait;
        }
        if(!collider_->Filled()) {
            int left=16;
            if(!collider_->Fill([&] { return left-->0; })){*why="Havok refused a body";return Answer::no;}
            return Answer::wait;
        }
        if(!collider_->Step()){*why="the stock's bodies cannot be taken off";return Answer::no;}
        *why=Text("bodies=%zu%s",collider_->Bodies(),k->looked ? "" : ", with no look of its own");
        return collider_->Alone() ? Answer::yes : Answer::wait;
    });
    const auto event=[this,k](const Carve& c) {
        Job job;
        job.works=k->works;job.host=true;job.ground=k->ground;job.bare=!k->meshes || k->meshes->empty();
        net::Event e;e.carve=c;
        job.events.push_back(e);
        return Ask([port=&port_,screen=&screen_,held=std::make_shared<Job>(std::move(job))](Slot& to) {
            to.result=Work(*port,std::move(*held),[screen](std::shared_ptr<Surface> f,SurfaceJob&& j) { screen->Queue(std::move(f),std::move(j)); });
        });
    };
    // A hole in its front, 2 m up: shapes changed in place, a surface's next version, the inside drawn.
    Add("hole",60,[this,k,event](std::string* why) {
        if(!k->whole){*why="no building";return Answer::unasked;}
        if(!slot_) {
            const Grid& g=*k->whole->state.standing;
            Carve c;c.kind=CarveKind::blast;c.building=subjects_[k->subject].at.building;c.seed=7;
            const std::int32_t row=std::clamp((2*kUnit-g.origin.y)/g.cell.y,0,g.size.y-1);
            bool any=false;
            for(std::int32_t z=0;z<g.size.z && !any;++z)for(std::int32_t n=0;n<g.size.x && !any;++n) {
                const std::int32_t x=g.size.x/2+(n&1 ? -(n+1)/2 : n/2);
                if(!IsSolid(g.At(x,row,z)))continue;
                any=true;
                c.centre={g.origin.x+x*g.cell.x+g.cell.x/2,g.origin.y+row*g.cell.y+g.cell.y/2,g.origin.z+z*g.cell.z+g.cell.z/2};
            }
            if(!any){*why="nothing solid 2 m up";return Answer::no;}
            for(std::size_t m=1;m<kMaterials;++m)c.reach[m]=std::uint16_t{64};
            slot_=event(c);
        }
        const Answer a=Got(slot_,why);
        if(a!=Answer::yes)return a;
        k->holed=std::move(slot_->result);
        *why=Text("cells=%u was=%u chunks=%zu blocks=%zu ms=%.0f",k->holed->standing,k->whole->standing,k->holed->shapes.chunks.size(),k->holed->bodies.size(),k->holed->ms);
        return k->holed->standing<k->whole->standing && k->holed->shaped && k->holed->hash!=k->holed->before ? Answer::yes : Answer::no;
    });
    Add("commit",1,[this,k](std::string* why) {
        if(!k->holed || !collider_ || !collider_->Alone()){*why=k->holed ? "not taken over" : "no hole";return Answer::unasked;}
        ShapeSet set=std::move(k->holed->shapes);
        k->holed->shapes={};
        set.version=2;
        const std::size_t n=set.chunks.size();
        const bool ok=collider_->Commit(std::move(set));
        *why=Text("shapes=%zu bodies=%zu",n,collider_->Bodies());
        return ok ? Answer::yes : Answer::no;
    });
    Add("resurface",60,[this,k](std::string* why) {
        if(!k->holed || !k->holed->surface || !k->draws){*why="no surface with a hole";return Answer::unasked;}
        Surface& s=*k->holed->surface;
        if(screen_.Built(s)<k->holed->planned) {
            if(screen_.Failed(s)<k->holed->planned)return Answer::wait;
            *why="refused by the device: VOXEL BUILD";
            return Answer::no;
        }
        k->draws=screen_.Flip(s);
        bool inside=false;
        if(k->draws)for(const DrawRange& r:k->draws->Ranges())inside=inside || (r.mesh==kInsideMesh && r.indexCount!=0);
        *why=Text("inside=%d ranges=%zu",inside,k->draws ? k->draws->Ranges().size() : 0u);
        return k->draws && inside ? Answer::yes : Answer::no;
    });
    Add("drawhole",30,[this,k](std::string* why) {
        if(!k->holed){*why="no hole";return Answer::unasked;}
        return Drawn(false,why);
    });
    // As the net and a parked block have it.
    Add("state",5,[k](std::string* why) {
        if(!k->holed){*why="no hole";return Answer::unasked;}
        const net::BuildingState& s=k->holed->state;
        std::vector<net::Bytes> bytes;
        net::BuildingState back;
        if(!net::Pack(s,&bytes) || !net::Unpack(bytes,&back)){*why="it cannot be kept";return Answer::no;}
        std::size_t n=0;
        for(const net::Bytes& b:bytes)n+=b.size();
        const std::uint64_t was=net::HashOfState(s),is=net::HashOfState(back);
        *why=Text("bytes=%zu hash=%llx back=%llx forms=%d",n,static_cast<unsigned long long>(was),static_cast<unsigned long long>(is),net::Attach(&back,s.standing->forms));
        return was==is && back.standing->Formed() ? Answer::yes : Answer::no;
    });
    // Its foot gone, all of it falls; none of that is met or drawn here but its biggest block, put over the roof.
    Add("raze",60,[this,k,event](std::string* why) {
        if(!k->holed){*why="no hole";return Answer::unasked;}
        if(!slot_) {
            const Grid& g=*k->holed->state.standing;
            Carve c;c.kind=CarveKind::undermine;c.building=subjects_[k->subject].at.building;
            c.centre={g.origin.x+g.size.x*g.cell.x/2,0,g.origin.z+g.size.z*g.cell.z/2};
            c.reach[0]=static_cast<std::uint16_t>((std::min)((g.size.x*g.cell.x+g.size.z*g.cell.z)/kUnit*16+64,65535));
            slot_=event(c);
        }
        const Answer a=Got(slot_,why);
        if(a!=Answer::yes)return a;
        k->razed=std::move(slot_->result);
        std::size_t shaped=0;
        for(const auto& b:k->razed->bodies)shaped+=Valid(b.shape);
        *why=Text("cells=%u was=%u blocks=%zu shaped=%zu ms=%.0f",k->razed->standing,k->holed->standing,k->razed->bodies.size(),shaped,k->razed->ms);
        return shaped!=0 && k->razed->standing<k->holed->standing ? Answer::yes : Answer::no;
    });
    Add("block",60,[this,k](std::string* why) {
        if(!k->razed){*why="no block";return Answer::unasked;}
        const Pose home=subjects_[k->subject].at.pose;
        if(!block_) {
            Result::Body* best=nullptr;
            for(auto& b:k->razed->bodies)if(Valid(b.shape) && (!best || b.cells>best->cells))best=&b;
            if(!best){*why="none with a shape";return Answer::unasked;}
            auto b=std::make_unique<Block_>();
            b->id=best->id;b->surface=best->surface;b->planned=best->planned;
            b->form=k->razed->forms[best->id];
            for(const net::FallenBody& f:k->razed->state.fallen)if(f.at.body==best->id)b->grid=f.grid;
            if(!b->form || !b->grid){*why="its cells did not come with it";return Answer::no;}
            const Grid& g=*k->whole->state.standing;
            b->roof=home.position[1]+static_cast<float>(g.origin.y+g.size.y*g.cell.y)/kUnit;
            Pose at=home;
            float low=0,high=0;
            Extent(*b->form,at,&low,&high);
            at.position[1]+=b->roof+kLift-low;
            b->from=b->roof+kLift;
            b->body=std::make_unique<Falling>(port_,subjects_[k->subject].at.building,b->id);
            const ShapeHandle shape=best->shape;
            best->shape={};
            if(!b->body->Begin(b->form,shape,at,k->look,at.position[1]+high-home.position[1]+1,false)){*why="Havok refused it";return Answer::no;}
            const float reach=40,cullLow[3]={home.position[0]-reach,home.position[1]-5,home.position[2]-reach},
                cullHigh[3]={home.position[0]+reach,b->roof+high-low+2,home.position[2]+reach};
            screen_.GrowCull(subjects_[k->subject].at.renderObject,cullLow,cullHigh);
            // The same shape made again: a landing changes a block's while it moves.
            slot_=Ask([port=&port_,grid=b->grid](Slot& to) { to.port=port;to.shape=MakeBodyShape(*port,*grid,{},&to.boxes); });
            block_=std::move(b);
            drawn_();sum_={};
            return Answer::wait;
        }
        Block_& b=*block_;
        if(b.surface && !b.draws && screen_.Built(*b.surface)>=b.planned)b.draws=screen_.Flip(*b.surface);
        if(k->draws && material_)Show(true);
        std::vector<Landing> landings;
        if(!b.body->Step(seconds_,&landings)){*why="Havok's world has it no more";return Answer::no;}
        b.landings+=static_cast<int>(landings.size());
        if(!b.reshaped && slot_->done) {
            if(slot_->faulted){*why=Says(slot_->fault);return Answer::no;}
            const ShapeHandle shape=slot_->shape;
            slot_->shape={};
            if(!Valid(shape) || !b.body->Reshape(b.form,shape)){*why="its shape could not be changed";return Answer::no;}
            b.reshaped=true;
        }
        float low=0,high=0;
        Extent(*b.form,b.body->Now(),&low,&high);
        *why=Text("id=%u kg=%.0f boxes=%u fell=%.2f above_roof=%.2f landings=%d drawn=%d",static_cast<unsigned>(b.id),static_cast<double>(b.form->kg),slot_->boxes,
            static_cast<double>(b.from-low),static_cast<double>(low-b.roof),b.landings,b.draws!=nullptr);
        if(!std::isfinite(low+high))return Answer::no;
        if(low<b.roof-6)return Answer::no;       // through the roof, or off it: neither is lying on it
        if(!AtRest(b.body->State(),Limits{}) || !b.reshaped)return Answer::wait;
        b.body->Lie(b.body->Now());
        std::vector<Somebody> there;
        const float all[3]={home.position[0]-60,home.position[1]-20,home.position[2]-60},to[3]={home.position[0]+60,b.roof+40,home.position[2]+60};
        world_.Near(all,to,&there);
        const bool hard=b.body->Harden(there);
        *why+=Text(" hard=%d",hard);
        return hard && b.from-low>0.1f ? Answer::yes : Answer::no;
    });
    Add("drawblock",30,[this,k](std::string* why) {
        if(!block_ || !block_->surface || !k->draws){*why="no block, or it has no surface";return Answer::unasked;}
        if(!block_->draws) {
            if(screen_.Built(*block_->surface)<block_->planned) {
                *why="its surface is not built";
                return screen_.Failed(*block_->surface)>=block_->planned ? Answer::no : Answer::wait;
            }
            block_->draws=screen_.Flip(*block_->surface);
        }
        return Drawn(true,why);
    });
    // A chunk without some of its cells: what somebody standing in new matter gets.
    Add("thin",20,[this,k](std::string* why) {
        if(!k->holed){*why="no hole";return Answer::unasked;}
        if(!slot_) {
            const std::shared_ptr<const Grid> g=k->holed->state.standing;
            std::map<ChunkId,std::vector<std::uint32_t>> cells;
            for(std::uint32_t i=0;i<g->cells.size() && cells.empty();++i)if(IsSolid(g->cells[i])) {
                const auto wide=static_cast<std::uint32_t>(g->size.x),layer=wide*static_cast<std::uint32_t>(g->size.z);
                cells[ChunkOf(g->Chunks(),{static_cast<std::int32_t>(i%wide)/kChunk,static_cast<std::int32_t>(i/layer)/kChunk,static_cast<std::int32_t>(i%layer/wide)/kChunk})]={i};
            }
            slot_=Ask([port=&port_,g,cells](Slot& to) { const auto t=Thin(*port,*g,cells);to.ok=t && t->chunks.size()==cells.size();to.why=t ? "" : "Havok refused a shape"; });
        }
        const Answer a=Got(slot_,why);
        if(a!=Answer::yes)return a;
        *why=slot_->why;
        return slot_->ok ? Answer::yes : Answer::no;
    });
    // All of it back as it was, or whatever is measured next is measured on this one's leavings.
    // As play gives one back: both stand till the stock's are met again.
    Add("putback",5,[this,k](std::string* why) {
        if(over_!=0)return AsBefore(why);
        block_.reset();
        if(collider_ && !collider_->Return(ticks_)){*why=collider_->Returning() ? "both stand" : "the stock's bodies are not to be put back: VOXEL havok";return Answer::wait;}
        if(!Back(why))return Answer::no;
        BodyLook now;
        std::string met;
        const bool there=world_.Look(subjects_[k->subject].at,&now,&met);
        if(k->looked && (!there || now.filter!=k->look.filter)){*why="the stock's bodies are not as they were: "+met;return Answer::no;}
        if(stock_.empty()){*why="nothing is known of them before";return Answer::no;}
        over_=ticks_;
        return AsBefore(why);
    });
}

}  // namespace crew::voxel
