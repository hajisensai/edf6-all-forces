// damagestats.cpp: the damage statistics (docs/manual 伤害统计, src/damage_stats.h). Every hit the game takes off an object's HP
// passes the one damage call (0x54A586 -> 0x547C30, docs/re/subcarrier-re.md §8.1); the hook there reads the HP before and
// after, sorts the hit out (who dealt it with what, what it hit) and books it for the mission. The page is drawn over the
// map (hud_stats.inc) and worked with the map's pointer: its STATS tab, or the stats key (ini DamageStatsKey) opens the
// map on it.
#pragma once
#include "damage_stats.h"

namespace crew {
bool InstallDamageStats() noexcept;   // at load, after InstallSub (it checks the damage call's stock bytes first)
void ResetDamageStats() noexcept;     // mission.cpp MissionStart: a new book
// The side an attacker stands for, as the book sorts it (an enemy by its team; world for none). Game thread.
dmgstat::Side AttackerSide(unsigned char* attacker) noexcept;
// Whether `o` is one of the mission's key targets: a spawner (the stock's 0x5E1960 classes; tactical_team.h KeyFactor
// keeps a share of the side's fire on them). Game thread.
bool KeyTarget(const void* o) noexcept;
// The HP live enemy `o` (an object the game's own team walk just handed over) has left, its +0x2F8; 0 for none or not a
// number. Unguarded: a fault is the caller's (npcai.cpp Gather's caller's handler), and never under the tactical lock
// (tactical.h: a fault there would leave the lock held). Game thread.
float TargetHp(const void* o) noexcept;
// The weapon that fired the round whose GDI (round + 0x870) is `roundGdi`, by its fire's tag (null: none tagged, or the
// tag not this round's: a derived round, an enemy's). The round must be alive (its burst). Game thread.
const void* RoundWeapon(const unsigned char* roundGdi) noexcept;
// Whether `victim` is a weak spot as a whole (its class is one of dmgnum::kWeakPartClasses). Game thread.
bool WeakPartObject(const unsigned char* victim) noexcept;
// dmgnum.cpp (docs/manual 伤害数字, docs/re/damage-numbers-re.md): the damage notice's colours (a weak spot, friendly fire) and the
// NPCs' and support units' hits handed to the player's HUD. At load; off (logged) when the stock bytes differ.
bool InstallDamageNumbers() noexcept;
void LogDamageNumbers() noexcept;     // ResetDamageStats (mission start, game thread): the last mission's counts, then zero
// The draw thread's: the book (copied into `book` only when it changed since the last copy, `fresh` then true) and the
// page's state, the mission's time so far; false when the statistics are off.
bool DamageStatsRead(dmgstat::Book* book,bool* fresh,dmgstat::View* view,std::uint32_t* missionMs) noexcept;
// hud_stats.inc: the page's click targets as drawn this frame (four floats a rectangle, a dmgstat::UiCode each), the bar
// tab's rows and how many show (for the scroll's bounds). n=0: the page not drawn.
void DamageStatsUi(const float* rects,const int* codes,int n,int rows,int visible) noexcept;
// mapcmd.cpp, the game thread: the page's target under (x, y) (0: none), a click on one, the page shown.
int DamageStatsUiAt(float x,float y) noexcept;
bool DamageStatsTab(float* rect) noexcept;   // the map's STATS tab (x0,y0,x1,y1): false with the page shown or no tab drawn
void DamageStatsClick(int code) noexcept;
bool DamageStatsShown() noexcept;
// map.cpp: the wheel's notches while the page is shown (they scroll its bars, not the map's zoom); the page shown or not
// (the stats key, the map closing).
void DamageStatsWheel(int notches) noexcept;
// map.cpp, a pad on the page (it has no pointer): LB / RB a tab before / after (`tabStep`), Y the other scope.
void DamageStatsPad(int tabStep,bool flipScope) noexcept;
void DamageStatsShow(bool shown) noexcept;

// wastedfire.cpp (wasted_fire.h): fire that cannot hurt its target. The damage hook excludes friendly hits that
// did not take HP off. The AI asks WastedFire before it picks a target or fires. True when
// the game is not letting the target be hurt at all (a teleportation ship with its hatch's damage window shut), or when
// this shooter's last hits on it all hurt nothing (wasted_fire.h). Game thread.
void WastedFireHit(const void* shooter,const void* target,bool hurt,
                   std::int32_t shooterTeam=-1,std::int32_t targetTeam=-1,std::uint32_t flags=0) noexcept;
bool WastedFire(const void* shooter,const void* target) noexcept;
// The trigger's question (hit_predict.h): true unless a round fired now from `from` (null: the shooter's eye) at `speed`
// m/s dropping `gravity` m/s^2 (0: a straight line) would be taken by the target when it gets there: shut now (also while
// its window is due to open: the target kept, the trigger held), its predicted hit refused, or wasted as above. `aim`
// (optional) gets the point to aim at for the hit it would take (its weak spot's lock point, led).
bool HoldFire(const void* shooter,const void* target,const float* from=nullptr,float speed=0.0f,float gravity=0.0f,
              float* aim=nullptr) noexcept;
// The soldiers' parallel Decide (npcai.cpp, NpcParallelThink) asks the same questions off the game thread, read-only:
//  - WastedFirePrime (game thread, before the fork): this frame's per-target answers made for `targets` (the memo
//    WastedFire / HoldFire fill on their first ask in a frame, filled now with the same values) and the frame's clock.
//  - WastedFirePeek (any thread, between the prime and the next write here): WastedFire's answer for an ordinary
//    target (1 wasted / held, 0 not), which for such a target is HoldFire's too, whatever `from`, speed and gravity
//    (its verdict is the invincible flag alone; `aim` is left as it is). -1: not known without the game thread (a
//    target with a damage window or a lock-point override, whose plan the trigger's question makes and logs; one not
//    primed this frame). The shooter is taken as readable (the soldier whose Think asks).
//  - WastedFireVersion: changes with every write a peek could have read (a settled hit, a prime, a reset): a peek taken
//    under another version is not the answer now.
void WastedFirePrime(const void* const* targets,int count) noexcept;
bool WastedFirePrimed() noexcept;
int WastedFirePeek(const void* shooter,const void* target) noexcept;
//  - WastedFirePeekFor: both answers at once, WastedFire's (`wasted`) and HoldFire's for a round of `speed` / `gravity`
//    (`hold`, with the point to aim at when the plan has one). An ordinary target as WastedFirePeek. A target with a
//    plan (a damage window, a lock-point override): the pair's last plan the game thread made (PlanFor), while it holds
//    (150 ms at the prime's clock) from wherever it was made, so a step late at most; -1 when there is none (the game
//    thread's ask makes one, and the next frames' peeks read it).
struct FirePeek { int wasted,hold; bool aimSet; float aim[3]; };
FirePeek WastedFirePeekFor(const void* shooter,const void* target,float speed,float gravity) noexcept;
std::uint64_t WastedFireVersion() noexcept;
void ResetWastedFire() noexcept;      // mission.cpp MissionStart: the last mission's objects forgotten
// The window and motion of `target` observed for this frame, once a frame whoever asks (a teleportation ship's hatch, an
// anchor, a generator, a fortress part; an ordinary enemy has none): called on every enemy each frame by the walks that
// list them (npcai.cpp Gather, heli.cpp's side copy for the gunner seats), so a target the AI asks of only once it would
// be the best (npc_logic.h PickTarget, enemy_points.h Nearest) was watched all along. Game thread.
void WatchTarget(const void* target) noexcept;
// True when WastedFire(shooter, target) is true for every readable shooter this frame, whoever asks: an ordinary target
// (its override always takes a hit, or one not asked) with the invincible flag (+0x380 bit 0). The verdict WastedFire
// would give each shooter, made once (the frame's memo): npcai.cpp Gather leaves such targets out of the soldiers' picks
// (bench:4000, 2026-11-28: a crowd of invincible enemies had every soldier's pick ask of every one of them). Game thread.
bool WastedOnEveryShooter(const void* target) noexcept;
}  // namespace crew
