// 出击准备's save rule (src/armory_edit.h), offline: a preset holds what is in force when switching to it would write
// nothing (support keys, the player's class and every weapon it names; names it leaves empty, and a preset without the
// player, ignore the player's), the undo stack takes the state before each observed change (no change, no step; at most
// kUndoMost, the oldest dropped), an undo pops its state and is not a change of its own, and a deleted preset's index is
// taken out of every snapshot (the ones after it moved up).
#include "../src/armory_edit.h"
#include <cstdio>
#include <cstdlib>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew;
using armory::edit::Snapshot;
using armory::edit::Session;

Snapshot Make(int current,const char* squad,int cls,const char* slot0) {
    Snapshot s;
    s.current=current;
    if(squad)s.support.push_back(preset::Entry{"SupportPreset_SQUAD",squad});
    s.player.cls=cls;
    if(slot0)s.player.weapon[cls<0 ? 0 : cls][0]=slot0;
    return s;
}

void HoldsTests() {
    preset::Preset p;
    p.name="A";
    p.support={preset::Entry{"SupportPreset_SQUAD","R,R"}};
    p.player.cls=1;
    p.player.weapon[1][0]="WingDiver_Gun";
    Snapshot now=Make(0,"R,R",1,"WingDiver_Gun");
    now.player.weapon[0][0]="Ranger_AF";   // a slot the preset leaves empty: ignored
    Check(armory::edit::Holds(p,now),"what switching would leave: held");
    Snapshot other=now;
    other.support[0].value="R,S";
    Check(!armory::edit::Holds(p,other),"a support value changed: not held");
    other=now;
    other.support.push_back(preset::Entry{"SupportVehicle_TANK","x"});
    Check(!armory::edit::Holds(p,other),"a support key the preset does not have: not held (the switch removes it)");
    other=now;
    other.player.cls=2;
    Check(!armory::edit::Holds(p,other),"another class: not held");
    other=now;
    other.player.weapon[1][0]="WingDiver_Lance";
    Check(!armory::edit::Holds(p,other),"a named weapon changed: not held");
    preset::Preset noPlayer=p;
    noPlayer.player=preset::Player{};
    Check(armory::edit::Holds(noPlayer,other),"a preset without the player ignores the player");
    preset::Preset empty;
    Check(!armory::edit::Holds(empty,now),"an empty preset holds the stock load: the squad key would be removed");
    Snapshot stock=Make(0,nullptr,-1,nullptr);
    Check(armory::edit::Holds(empty,stock),"stock load, preset without anything: held");
}

void SessionTests() {
    Session s;
    Check(!s.CanUndo() && !s.UndoTarget() && !s.Last(),"a new session has nothing");
    s.Observe(Make(0,"A",0,"g1"));
    Check(!s.CanUndo() && s.Last() && s.Last()->support[0].value=="A","the first observe only sets the state");
    s.Observe(Make(0,"A",0,"g1"));
    Check(!s.CanUndo(),"no change: no step");
    s.Observe(Make(0,"B",0,"g1"));
    s.Observe(Make(0,"B",0,"g2"));
    Check(s.Depth()==2 && s.UndoTarget()->player.weapon[0][0]=="g1","each change puts the state before it on the stack");
    s.Undone(Make(0,"B",0,"g1"));
    Check(s.Depth()==1 && s.UndoTarget()->support[0].value=="A","an undo pops its state");
    Check(s.Last()->player.weapon[0][0]=="g1","the undo's result is the state last seen");
    s.Observe(Make(0,"B",0,"g1"));
    Check(s.Depth()==1,"the undo is not a change of its own");
    s.Undone(Make(0,"A",0,"g1"));
    Check(!s.CanUndo(),"undone back to the start");
    s.Undone(Make(0,"A",0,"g1"));
    Check(!s.CanUndo() && s.Last(),"an undo with nothing on the stack keeps the state");

    Session cap;
    for(int i=0;i<static_cast<int>(armory::edit::kUndoMost)+10;++i)cap.Observe(Make(0,nullptr,0,i%2 ? "a" : "b"));
    Check(cap.Depth()==armory::edit::kUndoMost,"at most kUndoMost steps");

    Session del;
    del.Observe(Make(0,"A",0,nullptr));
    del.Observe(Make(2,"B",0,nullptr));
    del.Observe(Make(1,"C",0,nullptr));
    del.Removed(1);
    Check(del.Last()->current==-1,"the deleted preset is none");
    Check(del.UndoTarget()->current==1,"a preset after it moved up");
    del.Undone(Make(1,"B",0,nullptr));
    Check(del.UndoTarget()->current==0,"a preset before it stays");
}
}  // namespace

int main() {
    HoldsTests();
    SessionTests();
    std::printf("armory_edit: %d checks passed\n",checks);
    return 0;
}
