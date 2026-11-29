// The Arsenal Bird's family kept out of each other by one Havok collision group (src/collision_group_logic.h; the decision
// board, 2026-11-30: the mother and its M101s in one filter group, not by spacing alone).
#include "../src/collision_group_logic.h"
#include <cstdio>

namespace {
int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
}  // namespace

int main() {
    using namespace crew::collisiongroup;
    // 0xD929F0's packing, field by field.
    const std::uint32_t info=Compose(6,0x1234,3,7);
    Check(info==((((0x1234u<<5|7u)<<5|3u)<<5)|6u),"compose packs as 0xD929F0");
    Check(Layer(info)==6 && Sub(info)==3 && Dont(info)==7 && Group(info)==0x1234,"the fields read back");

    // 0xD93700: group 0 and different groups go to the layer table.
    Check(ByGroup(Compose(3,0,1,1),Compose(3,0,1,1))==Verdict::layers,"group 0: the layers decide");
    Check(ByGroup(Compose(3,5,1,1),Compose(3,6,1,1))==Verdict::layers,"different groups: the layers decide");
    Check(ByGroup(Compose(3,5,1,1),Compose(3,0,1,1))==Verdict::layers,"one in a group, one not: the layers decide");
    // The same group: apart when one's "don't" is the other's sub, either way round.
    Check(ByGroup(Compose(3,5,1,2),Compose(3,5,2,4))==Verdict::apart,"a's don't is b's sub: apart");
    Check(ByGroup(Compose(3,5,4,2),Compose(3,5,3,4))==Verdict::apart,"a's sub is b's don't: apart");
    Check(ByGroup(Compose(3,5,1,2),Compose(3,5,3,4))==Verdict::contact,"neither: in contact, layers not asked");

    // The family: a fresh flight body (group 0) joins the group, its layer kept.
    const std::uint32_t mother=Compose(9,0,0,0),child=Compose(11,0,0,0),other=Compose(9,0,0,0);
    const std::uint32_t m=FamilyInfo(mother,42),c=FamilyInfo(child,42);
    Check(m!=0 && c!=0,"fresh bodies join");
    Check(Layer(m)==9 && Layer(c)==11 && Group(m)==42 && Group(c)==42,"layers kept, the family's group");
    Check(ByGroup(m,c)==Verdict::apart && ByGroup(c,m)==Verdict::apart,"the mother and a child never touch");
    Check(ByGroup(c,c)==Verdict::apart,"two children never touch");
    Check(ByGroup(m,other)==Verdict::layers && ByGroup(other,c)==Verdict::layers,"anything else still by its layers");
    // Already the family's: nothing to write. In another system's group: left alone. No group: nothing.
    Check(FamilyInfo(m,42)==0,"already in: left");
    Check(FamilyInfo(Compose(9,7,2,3),42)==0,"another group's body left alone");
    Check(FamilyInfo(mother,0)==0 && FamilyInfo(mother,0x10000)==0,"no group, no write");

    if(failures){std::printf("%d failure(s)\n",failures);return 1;}
    std::printf("collision_group: ok\n");
    return 0;
}
