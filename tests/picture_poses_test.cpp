// Through the public snapshot writer and the same binding, worker and
// rollback paths the renderer uses. All destinations are private fixtures.
#include "picture_poses_logic.h"
#include <cstdio>

namespace {
using namespace crew::snapshot;
using namespace crew::picture::poses;
int failures=0,checks=0;
void Expect(bool pass,const char* message) {
    ++checks;
    if(!pass){std::printf("FAIL %s\n",message);++failures;}
}
constexpr unsigned joints=6;
struct Inputs {
    unsigned objects=2;
    std::uint32_t flags=0;
    bool reborn=false,meshChanged=false,shorter=false,badLeader=false;
    double origin=0;
};
void Write(SnapshotBuffer& b,unsigned tick,const Inputs& options) {
    Expect(b.Begin(),"writer owns a free slot");
    SnapshotWriter w(b);
    const auto n=options.objects;
    auto* rows=w.Reserve<RootRow>(Section::Roots,n);
    auto* bones=w.Reserve<BoneRow>(Section::Poses,n*joints);
    unsigned cursor=0;
    for(unsigned i=0;i<n;++i) {
        auto& r=rows[i];
        r={};r.id={i,options.reborn&&i==0?2u:1u};
        r.poseCount=options.shorter && !i ? joints-1:joints;
        r.poseOffset=cursor;r.parts=1;r.meshRow=i+unsigned(!i && options.meshChanged);
        if(!i)r.flags=options.flags;
        for(unsigned k=0;k<r.poseCount;++k) {
            const float angle=(i==0 && options.badLeader ? 2.f : .03f)*static_cast<float>(tick);
            const auto c=std::cos(angle),s=std::sin(angle);
            const float m[]={c,s,0.f,-s,c,0.f,0.f,0.f,1.f,
                            static_cast<float>(i*2+tick),float(k)+float(i)*.25f,
                            float(tick)*2.f+float(i)-static_cast<float>(options.origin)};
            std::memcpy(bones[cursor++].m,m,sizeof m);
        }
    }
    SnapshotHeader h;h.qpc=tick*1000;h.tick=tick;h.origin[2]=options.origin;
    Expect(b.Publish(h),"pose data publication");
}
struct Scene {
    SnapshotBuffer snapshots;
    FrameView view;
    std::vector<float> output,original;
    std::vector<Observation> recorded;
    Table table;
    static constexpr std::uint32_t epoch=12;
    void Make(Inputs previous={},Inputs current={}) {
        Write(snapshots,1,previous);Write(snapshots,2,current);
        view=snapshots.AcquireLast(2,.25f);
        const auto* rows=view.cur->Data<RootRow>(Section::Roots);
        const auto* poses=view.cur->Data<BoneRow>(Section::Poses);
        output.resize(current.objects*joints*16);
        recorded.resize(current.objects);
        for(unsigned i=0;i<current.objects;++i) {
            auto& dst=recorded[i];
            const auto& row=rows[i];
            dst.owner=row.id;dst.part=row.part;dst.bones=row.poseCount;
            dst.captured=dst.recorded=&row;
            dst.output=output.data()+row.poseOffset*16;
            for(unsigned k=0;k<row.poseCount;++k)ExpandBone(poses[row.poseOffset+k].m,dst.output+k*16);
        }
        original=output;
    }
    void Bind() {
        Expect(table.Bind(view,epoch,recorded.data(),recorded.size()),"bind validated observations");
    }
    void Current() {
        Expect(!std::memcmp(output.data(),original.data(),output.size()*sizeof(float)),"exact recording bytes");
    }
};
int Reject(crew::workers::Lane lane,std::uint32_t n,std::uint32_t grain,crew::workers::RangeFn fn,void* ctx,
           crew::workers::Fault*) noexcept {
    Expect(lane==crew::workers::Lane::Frame && n>0 && grain==24,"frame jobs only");
    fn(ctx,0,1);return 1;
}
void Pairs() {
    Inputs moved;moved.origin=256;
    Scene s;s.Make({},moved);s.Bind();
    const auto* old=s.view.prev->Data<BoneRow>(Section::Poses);
    const auto* cur=s.view.cur->Data<BoneRow>(Section::Poses);
    BoneRow holdOld=old[0],holdCur=cur[0];
    for(const auto alpha:{0.f,.25f,.3f,1.f}) {
        Expect(s.table.Draw(s.epoch,alpha),"draw");
        bool matches=true;
        for(unsigned i=0;i<s.recorded.size();++i)for(unsigned k=0;k<joints;++k) {
            const auto* m=s.recorded[i].output+k*16;
            matches&=std::fabs(m[12]-(i*2.f+1.f+alpha))<1e-5f;
            matches&=std::fabs(m[14]-(-254.f+float(i)+alpha*2.f))<1e-5f;
            matches&=std::fabs(m[0]*m[0]+m[1]*m[1]-1.f)<1e-3f;
            matches&=m[3]==0.f && m[7]==0.f && m[11]==0.f && m[15]==1.f;
        }
        Expect(matches,"fractional position, rotation and origin");
    }
    Expect(!std::memcmp(&holdCur,cur,sizeof holdCur) && !std::memcmp(&holdOld,old,sizeof holdOld),"immutable inputs");
    s.Current();
    Expect(s.table.Draw(s.epoch,.45f) && s.table.Stats().blended==2,"all bones selected");
    s.table.Restore(s.epoch,true);
    Expect(!s.table.Stats().wrong,"successful sampled restore");
    s.Current();
    Expect(!s.table.Draw(s.epoch,.3f,&Reject) && s.table.Stats().faults==1,"partial worker result discarded");
    s.Current();
    Expect(!s.table.TargetOf(s.epoch+1,0) && !s.table.Draw(s.epoch+1,.2f) &&
           !s.table.TargetOf(s.epoch,0),"expired handles are discarded");
    s.Current();
}
void NoPair() {
    for(int i=0;i<6;++i) {
        Inputs old,now;now.objects=1;old.objects=1;
        if(i==0)now.flags=kNew;
        if(i==1)now.flags=kCut;
        if(i==2)now.reborn=true;
        if(i==3)old.shorter=true;
        if(i==4)now.meshChanged=true;
        if(i==5)old.objects=0;
        Scene s;s.Make(old,now);s.Bind();
        Expect(s.table.Draw(s.epoch,.25f) && !s.table.Stats().blended,"birth, cut or missing compatible predecessor");
        s.Current();
    }
}
void Eligibility() {
    for(int i=0;i<8;++i) {
        Scene s;s.Make();auto& o=s.recorded[0];
        if(i==0)o.output[0]=.5f;
        if(i==1)o.output[(joints-1)*16+12]=123.f;
        if(i==2)o.recorded=nullptr;
        if(i==3)o.recorded=s.recorded[1].captured;
        if(i==4)++o.bones;
        if(i==5)++o.owner.generation;
        if(i==6)++o.part;
        if(i==7)o.output=nullptr;
        s.original=s.output;s.Bind();
        Expect(!s.table.TargetOf(s.epoch,0) && s.table.TargetOf(s.epoch,1)!=nullptr,"only untouched live rows bound");
        Expect((i<2)==(s.table.Stats().rewritten==1),"rewrites counted separately");
        Expect(s.table.Draw(s.epoch,.25f),"unrelated rows remain drawable");
        Expect(!std::memcmp(s.output.data(),s.original.data(),joints*64),"rejected pose preserved");
        s.table.Restore(s.epoch,true);s.Current();
    }
    {
        Scene alias;alias.Make();
        auto& first=alias.recorded[0];auto& other=alias.recorded[1];
        other.output=first.output;
        alias.Bind();
        Expect(!alias.table.Stats().bound && alias.table.Stats().rewritten==1 &&
               alias.table.Stats().aliased==1,"a rewritten row also vetoes writes through an alias");
        // Publish another pair of rows with identical poses. Both pass
        // the content test, but they still share a single address.
        SnapshotBuffer duplicate;Expect(duplicate.Begin(),"alias window");
        SnapshotWriter w(duplicate);
        auto* rows=w.Reserve<RootRow>(Section::Roots,2);
        auto* poses=w.Reserve<BoneRow>(Section::Poses,2*joints);
        std::memcpy(rows,alias.view.cur->Data<RootRow>(Section::Roots),2*sizeof(RootRow));
        for(int i=0;i<2;++i)std::memcpy(poses+i*joints,alias.view.cur->Data<BoneRow>(Section::Poses),joints*sizeof(BoneRow));
        SnapshotHeader h;h.tick=2;Expect(duplicate.Publish(h),"alias publication");
        alias.view=duplicate.AcquireLast(2,.5f);alias.Bind();
        Expect(!alias.table.Stats().bound && alias.table.Stats().aliased==2,"overlapping targets rejected as a pair");
        alias.table.Discard();
    }
    Scene s;s.Make();s.Bind();
    Expect(s.table.Draw(s.epoch,.25f),"draw before a later overlay");
    s.recorded[0].output[0]=71.f;
    s.table.Restore(s.epoch,true);
    Expect(s.table.Stats().wrong==1 && s.recorded[0].output[0]==71.f,"a later writer owns its bone");
    Expect(!std::memcmp(s.output.data()+16,s.original.data()+16,(s.original.size()-16)*4),"other bones still restore");
}
void Group() {
    for(bool bad:{false,true}) {
        Inputs now,old;now.objects=old.objects=4;now.badLeader=bad;
        Scene s;s.Make(old,now);
        s.recorded[0].rig=Rig::Leader;
        s.recorded[1].rig=s.recorded[2].rig=Rig::Follower;
        s.Bind();
        for(auto fraction:{0.f,.25f,.51f,.75f,1.f}) {
            Expect(s.table.Draw(s.epoch,fraction),"player, vehicle and carried weapon");
            if(bad) {
                Expect(!std::memcmp(s.output.data(),s.original.data(),3*joints*64),"a bad leader freezes its whole rig");
                continue;
            }
            crew::fpview::M4 shown{},initial{},invShown{},invInitial{};
            std::memcpy(shown.m,s.output.data(),64);std::memcpy(initial.m,s.original.data(),64);
            Expect(crew::fpview::InverseAffine(shown,&invShown) && crew::fpview::InverseAffine(initial,&invInitial),"invertible reference");
            if(fraction<1.f)Expect(std::fabs(shown.m[12]-1.f-fraction)<1.e-5f,"player follows the blended root");
            bool same=true;
            for(unsigned k=0;k<3*joints;++k) {
                std::memcpy(shown.m,s.output.data()+k*16,64);std::memcpy(initial.m,s.original.data()+k*16,64);
                const auto a=crew::fpview::Mul(shown,invShown),b=crew::fpview::Mul(initial,invInitial);
                for(unsigned j=0;j<16;++j)same&=std::fabs(a.m[j]-b.m[j])<1.e-4f;
            }
            Expect(same,"the whole rig keeps its relative pose");
        }
        s.Current();
        s.recorded[1].output[0]=55.f;
        Expect(s.table.Draw(s.epoch,.35f) && s.table.Stats().blended==1,"late rewrite keeps the entire rig current");
        Expect(s.recorded[1].output[0]==55.f && s.recorded[0].output[12]==s.original[12],"late overlay stays untouched");
        s.table.Restore(s.epoch,true);
    }
}
void Parallel() {
    Inputs many;many.objects=640;
    Scene s;s.Make(many,many);s.Bind();
    crew::workers::SetLimit(1);Expect(s.table.Draw(s.epoch,.41f),"single caller");
    const auto reference=s.output;s.table.Restore(s.epoch,true);s.Current();
    crew::workers::SetLimit(0);Expect(s.table.Draw(s.epoch,.41f),"frame lane");
    Expect(!std::memcmp(s.output.data(),reference.data(),reference.size()*4),"equal results under the normal pool");
    s.table.Restore(s.epoch,true);s.Current();
}
}
int main() {
    Pairs();NoPair();Eligibility();Group();Parallel();
    crew::workers::Shutdown();
    std::printf("picture poses: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
