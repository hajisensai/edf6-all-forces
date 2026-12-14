// 等级上限纯逻辑（src/level_cap_logic.h）：生效判定（联机看原版标志、线下看插件开关，线下不受上一个联机房间留下的标志
// 影响）、超限比较（同原版无符号比较，-1 永不超限）、护甲上限按模式取值、线下找同内容号的联机模式。
#include "../src/level_cap_logic.h"
#include <cstdio>
#include <cstdlib>
#include <iterator>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew::levelcap;

void InForceByMode() {
    // 联机：只看原版标志，插件开关不影响。
    Check(InForce(false,false,true) && InForce(false,true,true),"online: the room's own flag set means in force");
    Check(!InForce(false,true,false),"online: the offline switch never turns a room's cap on");
    // 线下：上一个房间留下的标志（1 或 0）都不算数，只看插件开关。
    Check(InForce(true,true,false),"offline on: in force even when the stale room flag is 0 (first row, first frame)");
    Check(!InForce(true,false,true),"offline off: a stale room flag of 1 does not cap offline");
}

void OverCapCompare() {
    Check(OverCap(true,30,20) && !OverCap(true,20,20) && !OverCap(true,10,20),"strictly above the cap is over it");
    Check(!OverCap(true,999,-1),"cap -1: unsigned compare, never over");
    Check(OverCap(true,1,0) && !OverCap(true,0,0),"cap 0 is a real cap (the patched room branch takes it)");
    Check(!OverCap(false,999,0),"not in force: never over");
}

void ArmorCapByMode() {
    Check(ArmorCap(false,false,1,5000,700)==5000,"online room with the armor switch: the mode's own cap");
    Check(ArmorCap(false,true,0,5000,700)==-1,"online room without the switch: none, whatever the offline switch");
    Check(ArmorCap(true,true,1,-1,700)==700,"offline on: the online twin's cap");
    Check(ArmorCap(true,false,1,5000,700)==-1,"offline off: none, a stale room switch ignored");
    Check(ArmorCap(true,true,0,-1,-1)==-1,"offline without an online twin: none");
}

void Twins() {
    const ModeFacts modes[]={
        {0,0,0},{1,0,1},     // EDF6 剧情离线 / 联机
        {0,1,0},{1,1,1},     // 任务包１
        {0,68,0},{1,68,1},   // 测试场
        {0,65,0},            // 只有离线的模式
        {1,2,0},             // 类型与是否在线不一致的项不算
    };
    Check(OnlineTwin(modes,std::size(modes),0)==1,"story: the online story");
    Check(OnlineTwin(modes,std::size(modes),1)==3,"mission pack 1: its online mode");
    Check(OnlineTwin(modes,std::size(modes),68)==5,"test range: its online mode");
    Check(OnlineTwin(modes,std::size(modes),65)==-1,"offline-only content: none");
    Check(OnlineTwin(modes,std::size(modes),2)==-1,"member 8 and 10 must both say online");
    Check(OnlineTwin(nullptr,3,0)==-1 && OnlineTwin(modes,0,0)==-1,"no modes: none");
}
}  // namespace

int main() {
    InForceByMode();
    OverCapCompare();
    ArmorCapByMode();
    Twins();
    std::printf("level_cap_logic: %d checks passed\n",checks);
    return 0;
}
