#include "pump_reload_logic.h"
#include <cmath>
#include <cstdio>
#include <cwchar>

namespace {
int checks=0,failed=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failed;std::printf("FAIL: %s\n",what);}
}
bool Match(const wchar_t* s) noexcept { return crew::pump_reload::IsPumpShotgunFile(s,std::wcslen(s)); }
}  // namespace

int main() {
    using namespace crew::pump_reload;

    // Catalog membership: pump shotguns included, magazine/break-action/other weapons excluded.
    Check(Match(L"AWEAPON046.SGO"),"Slaughter E20 included");
    Check(Match(L"aweapon076.sgo"),"case-insensitive match Slaughter EZ");
    Check(Match(L"AWEAPON048.SGO"),"Slugger Shot included");
    Check(Match(L"MPACK_A_WEAPON003.SGO"),"Buster Shot included");
    Check(Match(L"MPACK_B_WEAPON005.SGO"),"Fracture included");
    Check(Match(L"EDF6VC_E5_AWEAPON057.SGO"),"EDF5 Slugger Shot 1 included");
    Check(Match(L"EDF6VC_E41_WEAPON029.SGO"),"EDF4.1 Buffalo G1 included");
    Check(Match(L"EDF6VC_E41_WEAPON051.SGO"),"EDF4.1 Buffalo Wide included");
    Check(!Match(L"AWEAPON057.SGO"),"Monsoon box-mag excluded");
    Check(!Match(L"AWEAPON047.SGO"),"SGN-7 magazine excluded");
    Check(!Match(L"AWEAPON050.SGO"),"G1 Herring magazine excluded");
    Check(!Match(L"ADD003.SGO"),"Blazer excluded");
    Check(!Match(L"EDF6VC_E41_WEAPON035.SGO"),"EDF4.1 Sparrow magazine excluded");
    Check(!Match(L"EDF6VC_E41_WEAPON032.SGO"),"EDF4.1 Wideshot break-action excluded");
    Check(!Match(L"EDF6VC_E41_WEAPON050.SGO"),"EDF4.1 Slug Shot EA magazine excluded");
    Check(!Match(L"AISOLDIERSHOTGUN01.SGO"),"NPC shotgun excluded");

    {
        int owners=0,files=0;
        bool local=false,pump=true,target=false;
        const auto player=[&](){++owners;return local;};
        const auto identify=[&](){++files;return pump;};
        for(int w=0;w<512;++w)NeedPumpFields(false,player,identify,target);
        Check(owners==512 && files==0,"NPC and remote guns skip all file lookups");
        local=true;
        Check(NeedPumpFields(false,player,identify,target) && target && files==1,"local pump still participates");
        pump=false;
        Check(!NeedPumpFields(false,player,identify,target) && !target && files==2,"local rifle stays stock");
        local=false;
        Check(NeedPumpFields(true,player,identify,target) && !target && files==3 && owners==514,
              "post-update with a replaced weapon reads the new file and keeps cleanup");
        pump=true;
        Check(NeedPumpFields(true,player,identify,target) && target && files==4 && owners==514,
              "post-update with a changed owner reaches the full ownership recheck");
    }

    // Per-shell frame calculation.
    Check(PerShellFrames(210,15)==14,"Slaughter EZ 210/15 = 14 frames");
    Check(PerShellFrames(240,8)==30,"Slaughter E21 LS 240/8 = 30 frames");
    Check(PerShellFrames(300,8)==36,"Breacher clamped to kMaxShellFrames=36");
    Check(PerShellFrames(60,15)==kMinShellFrames,"very fast reload clamped to kMinShellFrames=12");
    Check(PerShellFrames(-1,8)==0,"negative reloadTime disabled");

    // Manual reload from 3/8 -> 8/8: count increments by +1 each shell, HUD rises 0 -> ~1 per shell.
    {
        State s{};
        PreInput pre{};
        pre.enabled=pre.isTarget=pre.localPlayer=pre.equipped=pre.allowReload=true;
        pre.ammo=3;pre.cap=8;pre.reloadTime=240;   // 30 frames/shell
        Check(StartManual(s,pre),"manual reload starts from 3/8");
        Check(s.active && !s.startedEmpty && s.rem==30,"initial shell timer 30");
        // Pressing R again while active keeps current progress.
        s.rem=15;
        Check(StartManual(s,pre) && s.rem==15,"repeated manual reload preserves progress");
        s.rem=30;
        int ammo=3;
        int bulletSounds=0,finishes=0;
        for(int f=0;f<5*30;++f) {
            pre.ammo=ammo;
            const PreAction pa=StepPre(s,pre);
            Check(pa.suppressStock && !pa.cancelNow,"suppresses stock reload while loading");
            const HudPatch hp=BuildHud(s,ammo,pre.cap);
            Check(hp.apply && hp.reloading==1 && hp.ammo==ammo,"HUD shows reloading with live ammo count");
            PostInput post{pre,0.0f,0,s.rem};
            const PostAction po=StepPost(s,post);
            if(po.writeAmmo)ammo=po.newAmmo;
            if(po.playBulletIn)++bulletSounds;
            if(po.playFinish){++finishes;Check(!po.playPump,"non-empty reload skips empty pump");}
        }
        Check(ammo==8 && !s.active && bulletSounds==5 && finishes==1,"loaded 5 shells to 8/8 and stopped");
    }

    // Load 1 shell from empty (0/8 -> 1/8) then interrupt by pressing trigger.
    {
        State s{};
        PreInput pre{};
        pre.enabled=pre.isTarget=pre.localPlayer=pre.equipped=pre.allowReload=true;
        pre.ammo=0;pre.cap=8;pre.reloadTime=240;
        // Wait while empty cooldown > 0: does not start yet, but suppresses stock reload.
        PreAction pa=StepPre(s,pre);
        Check(pa.suppressStock,"empty suppresses stock reload");
        PostAction po=StepPost(s,PostInput{pre,10.0f,1,-1});
        Check(!s.active,"waits for post-empty cooldown");
        // Cooldown done -> auto-starts reload.
        po=StepPost(s,PostInput{pre,0.0f,1,-1});
        Check(s.active && s.startedEmpty && po.keepReloading,"auto-started from empty");
        // Advance 29 more frames -> shell #1 inserted (ammo 0 -> 1).
        int ammo=0;
        for(int f=0;f<29;++f) {
            pre.ammo=ammo;
            StepPre(s,pre);
            po=StepPost(s,PostInput{pre,0.0f,1,s.rem});
            if(po.writeAmmo)ammo=po.newAmmo;
        }
        Check(ammo==1 && s.active,"1 shell inserted, still reloading for #2");
        // Player pulls trigger -> immediately interrupts reload so stock can fire this frame!
        pre.ammo=1;pre.trigger=true;
        pa=StepPre(s,pre);
        Check(pa.cancelNow && !s.active,"trigger with ammo>0 interrupts reload");
    }

    // Aura truck external reload acceleration (liveRem < s.rem).
    {
        State s{};
        PreInput pre{};
        pre.enabled=pre.isTarget=pre.localPlayer=pre.equipped=pre.allowReload=true;
        pre.ammo=5;pre.cap=8;pre.reloadTime=240;
        StartManual(s,pre);
        PostAction po=StepPost(s,PostInput{pre,0.0f,0,1});
        Check(po.writeAmmo && po.newAmmo==6,"aura acceleration completes shell immediately");
    }

    // Roll / unequip / vehicle interrupt.
    {
        State s{};
        PreInput pre{};
        pre.enabled=pre.isTarget=pre.localPlayer=pre.equipped=pre.allowReload=true;
        pre.ammo=4;pre.cap=8;pre.reloadTime=240;
        StartManual(s,pre);
        pre.rolling=true;
        const PreAction pa=StepPre(s,pre);
        Check(pa.cancelNow && !s.active,"rolling interrupts reload");
    }

    // Manual reload already starts the animation in ReloadHook, so first StepPost does not re-pulse restartAnim.
    {
        State s{};
        PreInput pre{};
        pre.enabled=pre.isTarget=pre.localPlayer=pre.equipped=pre.allowReload=true;
        pre.ammo=3;pre.cap=8;pre.reloadTime=240;
        Check(StartManual(s,pre),"manual reload starts");
        const PostAction po=StepPost(s,PostInput{pre,0.0f,0,s.rem});
        Check(po.keepReloading && !po.restartAnim,"first StepPost after manual start does not re-pulse anim");
    }

    // Dead player with empty mag must not suppress stock reload.
    {
        State s{};
        PreInput pre{};
        pre.enabled=pre.isTarget=pre.localPlayer=pre.equipped=pre.allowReload=true;
        pre.dead=true;pre.ammo=0;pre.cap=8;pre.reloadTime=240;
        const PreAction pa=StepPre(s,pre);
        Check(!pa.suppressStock,"dead player does not suppress stock reload");
    }

    std::printf("pump_reload_test: %d/%d checks passed\n",checks-failed,checks);
    return failed ? 1 : 0;
}
