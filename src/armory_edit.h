#pragma once
// 出击准备's one save rule (docs/plans/plan-2026-11-28-armory-redesign.md, the design board Flow.dc.html: "所有修改立刻生效"),
// pure: no game, no Windows. tests/armory_edit_test.cpp runs it offline.
//
// Every change takes effect at once: a weapon or the class is written into GameStatus as it is chosen (weapon_equip), a
// support drawer's edits are written in one atomic SaveSupportLoadouts when the drawer closes (and when anything takes
// the screen away while it is open), a preset switch writes the ini and the player at once. There is no "save or
// discard": nothing is ever thrown away, and what the screen shows is what is in force.
//
// A preset is a snapshot: after a change the current preset is "已修改" when what is in force is not what switching to it
// would leave (Holds). Y offers 更新方案 (the preset made what is in force), 另存为新方案 and 撤销; left alone the change
// stays, the preset still marked, the next time the screen opens.
//
// Undo (Ctrl+Z, Y's 撤销): the runtime captures a Snapshot after every frame something was written (Observe) and keeps the
// one before each change on a stack; undo writes the top one back (all or none, as a preset switch) and pops it. What a
// snapshot holds is what a preset holds: the support keys of [VehicleCrew] (loadout_preset.h CaptureSupport) and the
// player's class and each class's 6 slots by WeaponTable row name, plus which preset was current. A slot empty in the
// snapshot (nothing equipped there, or a name too long to keep) is left as it is by the undo, as by a preset switch.
// Editing the book (rename, copy, store) is not a loadout change and is not undone; a deleted preset's index is taken
// out of the stack's snapshots (Removed) so an undo never makes another preset current.
#include "loadout_preset.h"
#include <cstddef>
#include <utility>
#include <vector>

namespace crew::armory::edit {

inline constexpr std::size_t kUndoMost=32;

struct Snapshot {
    int current=-1;                        // the book's current preset, -1 none
    std::vector<preset::Entry> support;    // CaptureSupport of the ini
    preset::Player player;                 // cls -1: the player's loadout could not be read (no weapon table yet)
    bool operator==(const Snapshot& o) const { return current==o.current && support==o.support && player==o.player; }
    bool operator!=(const Snapshot& o) const { return !(*this==o); }
};

// True when switching to `p` would leave `now` as it is: no support key to write (SwitchEdits empty) and, when the
// preset holds the player, the player on its class with every weapon it names on its slot. `p.player` is the preset as
// the game can apply it (the runtime drops the names it would skip: not in the weapon table, not owned, a category the
// slot does not take), so a preset naming a weapon this save does not have is not "已修改" for ever.
inline bool Holds(const preset::Preset& p,const Snapshot& now) {
    if(!preset::SwitchEdits(now.support,p.support).empty())return false;
    if(p.player.cls<0)return true;
    if(now.player.cls!=p.player.cls)return false;
    for(int c=0;c<preset::kClasses;++c)
        for(int s=0;s<preset::kSlots;++s) {
            const std::string& want=p.player.weapon[c][s];
            if(!want.empty() && now.player.weapon[c][s]!=want)return false;
        }
    return true;
}

// The screen's edit history across opens (the plugin's life): the state last seen and the states before each change.
class Session {
public:
    // What is in force now (captured after a frame that wrote something, and at each open): a change from the last
    // state seen puts that one on the undo stack (the oldest dropped past kUndoMost). The first call only sets it.
    void Observe(Snapshot now) {
        if(!known_){last_=std::move(now);known_=true;return;}
        if(now==last_)return;
        undo_.push_back(std::move(last_));
        if(undo_.size()>kUndoMost)undo_.erase(undo_.begin());
        last_=std::move(now);
    }
    bool CanUndo() const noexcept { return !undo_.empty(); }
    // The state the next undo writes back; nullptr: nothing to undo.
    const Snapshot* UndoTarget() const noexcept { return undo_.empty() ? nullptr : &undo_.back(); }
    // The undo written: its state taken off the stack, `now` (captured after the write) the state last seen. Not a
    // change of its own: undoing again goes on back.
    void Undone(Snapshot now) {
        if(!undo_.empty())undo_.pop_back();
        last_=std::move(now);
        known_=true;
    }
    // Preset `index` deleted (loadout_preset.h DeletePreset): the presets after it moved up, it is none.
    void Removed(int index) noexcept {
        auto fix=[index](Snapshot& s){ s.current=s.current==index ? -1 : s.current>index ? s.current-1 : s.current; };
        for(Snapshot& s:undo_)fix(s);
        fix(last_);
    }
    const Snapshot* Last() const noexcept { return known_ ? &last_ : nullptr; }
    std::size_t Depth() const noexcept { return undo_.size(); }
private:
    bool known_=false;
    Snapshot last_;
    std::vector<Snapshot> undo_;
};

}  // namespace crew::armory::edit
