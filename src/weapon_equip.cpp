// 整备界面武器页的游戏侧：weapon_equip.h（逆向：docs/re/weapon-select-re.md）。
#include "weapon_equip.h"
#include "weapon_drop_band.h"
#include "mission_armor_floor.h"
#include "code_signatures.h"
#include "memory.h"
#include "weapon_records.h"
#include "config.h"
#include "debug_spawn.h"
#include "level_cap_logic.h"
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <memory>
#include <tuple>
#include <vector>

namespace crew::wequip {
namespace {
// EDF.dll 0x678CCB46 RVAs（weapon_equip_signatures.inc 逐一核对）。
constexpr std::size_t kGameStatus=0x20B2890;      // GS*
constexpr std::size_t kRowCount=0xE23F0,kGetRow=0xE1CF0,kFindRow=0xE1BA0,kLevelCap=0xD8850;
constexpr std::size_t kGsTable=0x130,kTableRows=0x188;   // cfg = GS+0x130；[cfg+0x188] 为空：表未载入
constexpr std::size_t kGsMode=0x148,kModeOnline=0x68;   // GS+0x148：当前模式的 ModeList 节点；成员 8（是否在线）= 节点 + [节点+8] + 0x68
constexpr std::size_t kGsCapOn=0x14FC8;           // 字节：联机房间的等级上限生效（原版自己写，插件只读，见 OfflineModeRaw 上的说明）
constexpr std::size_t kGsClass=0x6E90,kGsEquipped=0x6E98,kGsPlayerStride=0x3E60,kGsClassStride=0x18;
constexpr std::size_t kRowName=0x00,kRowCategory=0x10,kRowLevel=0x20;
// The class table (SoldierInit, [cfg+0x20]): count, slots of a class, a class's display name (EDF.dll's own text).
constexpr std::size_t kClassCount=0xE34D0,kClassSlots=0xE3680,kClassName=0x959170;
constexpr std::size_t kCfgClasses=0x20;

// 原版说明栏（0xD8A90）用的：WEAPONTEXT 文字表句柄 GS+0xD0 {doc*, u32 节点}，空时 0xD9350(GS) 载入；SGO 节点访问。
constexpr std::size_t kGsText=0xD0;
constexpr std::size_t kNodeChild=0x52DE0,kNodeDouble=0x52F50,kNodeCount=0x53060,kNodeString=0x551E0,kNodeIsArray=0xD91C0;
constexpr std::size_t kSpecEval=0xD7CE0,kTextLoad=0xD9350;
constexpr std::size_t kRecordStars=4;             // WeaponRecord：u32 flags，8 个星级字节

struct Node { void* doc; std::uint32_t index; std::uint32_t pad; };
using NodeChildFn=std::uint32_t(__fastcall*)(const Node*,std::uint32_t);
using NodeDoubleFn=double(__fastcall*)(const Node*);
using NodeCountFn=std::uint32_t(__fastcall*)(const Node*);
using NodeStringFn=const wchar_t*(__fastcall*)(const Node*);
using NodeIsArrayFn=std::uint32_t(__fastcall*)(const Node*);   // 低字节
using SpecEvalFn=void*(__fastcall*)(void* out,const Node*,const unsigned char* stars);
using TextLoadFn=void(__fastcall*)(void*);

using RowCountFn=std::uint32_t(__fastcall*)(void*);
using GetRowFn=void*(__fastcall*)(void*,void*,std::uint32_t);
using FindRowFn=int(__fastcall*)(void*,const wchar_t*);
using LevelCapFn=int(__fastcall*)(void*);
using ClassCountFn=std::uint32_t(__fastcall*)(void*);
using ClassSlotsFn=std::uint32_t(__fastcall*)(void*,int);
using ClassNameFn=const wchar_t*(__fastcall*)(int);

using Signature=CodeSignature;
#include "weapon_equip_signatures.inc"

bool ready=false;

unsigned char* Gs() noexcept { return At<unsigned char*>(image,kGameStatus); }
// cfg（表已载入）或空。
void* Table(unsigned char* gs) noexcept {
    if(!gs || !Readable(gs+kGsTable+kTableRows,8) || !At<void*>(gs+kGsTable,kTableRows))return nullptr;
    return gs+kGsTable;
}
int RowCountRaw() noexcept {
    __try {
        void* cfg=Table(Gs());
        return cfg ? static_cast<int>(reinterpret_cast<RowCountFn>(image+kRowCount)(cfg)) : -1;
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}
bool GetRowRaw(int row,unsigned char* buffer) noexcept {
    __try {
        void* cfg=Table(Gs());
        if(!cfg || row<0 || static_cast<std::uint32_t>(row)>=reinterpret_cast<RowCountFn>(image+kRowCount)(cfg))return false;
        reinterpret_cast<GetRowFn>(image+kGetRow)(cfg,buffer,static_cast<std::uint32_t>(row));
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// 线下模式（ModeList 成员 8「是否在线」为 0，docs/re/weapon-level-cap-re.md §4b）的玩家武器等级上限。线下原版缺两层：
// 数据（成员 7 的元素 6 是整数 0，0xE2710 返回 -1）和生效判定。数据这层在 PreviousDropCap 里换成与房间规则同一套的
// 「上一关掉落上限」。生效判定不借原版标志 GS+0x14FC8：它只由原版的房间 / 会话代码写（0x8F2747 / 0x9016FF / 0x786A62
// / 0x786A80），插件去写就要和这些写入抢时序（进房时冲掉原版置的值、谓词先读标志后算上限）。改为把读这个标志的两处
// 界面判定换成插件的同一比较（OverCapPredicate / OverCapLevel）：联机照读原版标志，线下用 OfflineCapActive，无状态、
// 每次调用现算，所以没有要配对的置位 / 撤回。测试场（线下 / 联机同一内容号）不限制（用户 2026-10-17：「测试场不限制武器等级」）。
std::atomic<bool> offlineHooks{false};   // 线下的三处挂接（谓词槽、两处 0x95B1E0 调用、0x8B43F6）全部装上
bool OfflineModeRaw(unsigned char* gs) noexcept {
    __try {
        if(!gs || !Readable(gs+kGsMode,8))return false;
        const unsigned char* node=At<unsigned char*>(gs,kGsMode);
        if(!node || !Readable(node,0x10))return false;
        const auto at=At<std::int32_t>(node,8);
        return Readable(node+at+kModeOnline,4) && At<std::int32_t>(node+at,kModeOnline)==0;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool OfflineCapActive(unsigned char* gs) noexcept {
    return offlineHooks.load(std::memory_order_acquire) && Cfg().offlineWeaponCap && OfflineModeRaw(gs) && !TestRangeMode();
}
// 上限此刻是否生效（levelcap::InForce）：联机读原版标志，线下看插件开关。
bool CapInForceRaw(unsigned char* gs) noexcept {
    __try {
        if(!gs || !Readable(gs+kGsCapOn,1))return false;
        const bool offline=OfflineModeRaw(gs);
        return levelcap::InForce(offline,offline && OfflineCapActive(gs),At<unsigned char>(gs,kGsCapOn)!=0);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
int LevelCapRaw() noexcept {
    __try {
        unsigned char* gs=Gs();
        if(!CapInForceRaw(gs))return -1;
        const int cap=reinterpret_cast<LevelCapFn>(image+kLevelCap)(gs);
        return cap<0 ? -1 : cap;
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}
// 原版两处超限判定的替身，比较与原版相同（levelcap::OverCap，无符号），只是「是否生效」换成 CapInForceRaw，且先定生效、
// 后取上限（原版先读标志后调 0xD8850；现在 0xD8850 的钩子不写任何东西，先后已无差别）。
bool OverCapRaw(unsigned level) noexcept {
    __try {
        unsigned char* gs=Gs();
        if(!CapInForceRaw(gs))return false;
        return levelcap::OverCap(true,static_cast<int>(level),reinterpret_cast<LevelCapFn>(image+kLevelCap)(gs));
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// HUiHQWeaponSelect 的谓词 std::function<bool(int)>（lambda_1 的 _Func_impl vtable 0x1806918 槽 2 = _Do_call(this, int&&)，
// 原版 0x8BC850）：武器行等级超限时界面标灰、不让换上。
bool __fastcall OverCapPredicate(void*,const int* level) noexcept {
    return level && OverCapRaw(static_cast<unsigned>(*level));
}
// 0x95B1E0(level)：本部状态（HUiHQCurrentStatus 0x8ACD20）与 0x884840 的武器名染色，超限时换成 0x1F77730 那个颜色。
bool __fastcall OverCapLevel(unsigned level) noexcept { return OverCapRaw(level); }
// ---- 说明栏属性（0xD8A90 的读法）。SEH 里只碰 POD，字符串复制出来再转成 wlist 类型。 ----
constexpr std::uint32_t kSpecLinesMost=48,kSpecParamsMost=10;   // $0..$9：0xD9B80 只认一位数字
constexpr std::size_t kSpecTextMost=256;
struct RawParam { float value; std::uint32_t type; std::uint8_t star,maxStar; std::uint32_t isFloat; int curve; };
struct RawLine {
    wchar_t label[kSpecTextMost],format[kSpecTextMost];
    std::uint32_t nodes,params;
    RawParam param[kSpecParamsMost];
};
struct RawSpec { std::uint32_t lines; RawLine line[kSpecLinesMost]; };

void CopyWide(wchar_t* to,const wchar_t* from) noexcept {
    std::size_t i=0;
    for(;from && i+1<kSpecTextMost && from[i];++i)to[i]=from[i];
    to[i]=0;
}
Node Child(const Node& n,std::uint32_t i) noexcept {
    return Node{n.doc,reinterpret_cast<NodeChildFn>(image+kNodeChild)(&n,i),0};
}
// 0xD7CE0 的取整：|x| 加 0.5 截断，符号跟 x。
int RoundNode(double v) noexcept {
    const int r=static_cast<int>(static_cast<long long>((v<0 ? -v : v)+0.5));
    return v<0 ? -r : r;
}
bool ReadSpecRaw(int row,RawSpec* out) noexcept {
    __try {
        unsigned char* gs=Gs();
        if(!gs || row<0)return false;
        unsigned char* rec=WeaponRecord(gs,static_cast<std::uint32_t>(row));
        if(!rec || !Readable(rec,4+8))return false;
        const unsigned char* stars=rec+kRecordStars;
        if(!At<void*>(gs,kGsText))reinterpret_cast<TextLoadFn>(image+kTextLoad)(gs);   // 同 0xD8ACF..0xD8AE0
        const Node table{At<void*>(gs,kGsText),At<std::uint32_t>(gs,kGsText+8),0};
        if(!table.doc)return false;
        const auto count=reinterpret_cast<NodeCountFn>(image+kNodeCount);
        const auto str=reinterpret_cast<NodeStringFn>(image+kNodeString);
        const auto dbl=reinterpret_cast<NodeDoubleFn>(image+kNodeDouble);
        const auto isArray=reinterpret_cast<NodeIsArrayFn>(image+kNodeIsArray);
        const auto eval=reinterpret_cast<SpecEvalFn>(image+kSpecEval);
        if(static_cast<std::uint32_t>(row)>=count(&table))return false;   // 原版 0xD8A90 开头同样：row >= 项数不显示
        const Node entry=Child(table,static_cast<std::uint32_t>(row));
        if(count(&entry)<3)return false;
        const Node props=Child(entry,2);
        const std::uint32_t lines=count(&props);
        if(lines>kSpecLinesMost){Log("WEQUIP row %d: %u spec lines, more than %u",row,lines,kSpecLinesMost);return false;}
        out->lines=lines;
        for(std::uint32_t i=0;i<lines;++i){
            RawLine& ln=out->line[i];
            const Node prop=Child(props,i);
            ln.nodes=count(&prop);
            ln.label[0]=ln.format[0]=0;
            ln.params=0;
            if(ln.nodes>=1){const Node n=Child(prop,0);CopyWide(ln.label,str(&n));}
            if(ln.nodes>=2){const Node n=Child(prop,1);CopyWide(ln.format,str(&n));}
            for(std::uint32_t k=2;k<ln.nodes && ln.params<kSpecParamsMost;++k){
                const Node param=Child(prop,k);
                alignas(16) unsigned char result[32]{};
                eval(result,&param,stars);
                RawParam& p=ln.param[ln.params++];
                p.value=At<float>(result,0);
                p.type=At<std::uint32_t>(result,4);
                p.star=At<std::uint8_t>(result,8);
                p.maxStar=At<std::uint8_t>(result,9);
                p.isFloat=At<std::uint32_t>(result,0xC);
                p.curve=-1;
                if(isArray(&param)&0xFFu){
                    const Node mode=Child(param,1);
                    const int c=RoundNode(dbl(&mode))&3;
                    if(c==0 || c==1)p.curve=c;
                }
            }
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// SoldierInit's element count (0xE34D0), -1: the mode's class table is not there or the count is not one GS has cells
// for. Read every call: soldier_classes puts the plugin's classes in when the mode loads.
int ClassCountRaw() noexcept {
    __try {
        unsigned char* gs=Gs();
        if(!gs || !Readable(gs+kGsTable+kCfgClasses,8))return -1;
        auto* node=At<unsigned char*>(gs+kGsTable,kCfgClasses);
        if(!node || !Readable(node+4,4))return -1;
        const auto n=static_cast<int>(reinterpret_cast<ClassCountFn>(image+kClassCount)(gs+kGsTable));
        return n>0 && n<=kClassesMost ? n : -1;
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}

constexpr unsigned kCapTail=0xD887B,kStockCap=0xE2710,kMissionRows=0xE0650,kDropCurve=0xE26C0;
constexpr unsigned kDropCandidates=0xD81E0,kFreeCandidates=0x417B0,kCapPositiveBranch=0x786A59,kPredicateSkip=0x8B43F6;
using StockCapFn=int(__fastcall*)(void*,int,float);
struct CandidateRows { void* reserved; const unsigned* rows; std::size_t capacity,count; };
static_assert(sizeof(CandidateRows)==0x20);

// Use the game's drop filter for every class. It applies the live slot categories,
// weapon flags, star allowance and DLC id. Reading candidates consumes no loot RNG.
int BestDrop(unsigned char* gs,void* cfg,int classes,const DropBand& band) noexcept {
    using Filter=void(__fastcall*)(void*,CandidateRows*,float,float,float,int);
    using Release=void(__fastcall*)(CandidateRows*);
    int best=-1;
    for(int cls=0;cls<classes;++cls) {
        CandidateRows candidates{};
        __try {
            reinterpret_cast<Filter>(image+kDropCandidates)(gs,&candidates,band.low,band.high,band.starBonus,cls);
            for(std::size_t i=0;i<candidates.count;++i) {
                alignas(16) unsigned char row[0x100]{};
                reinterpret_cast<GetRowFn>(image+kGetRow)(cfg,row,candidates.rows[i]);
                if(At<float>(row,0x14)>0.0f)  // 0xD95C0 selects by this row's drop weight
                    best=(std::max)(best,At<int>(row,kRowLevel));
            }
        } __finally { reinterpret_cast<Release>(image+kFreeCandidates)(&candidates); }
    }
    return best;
}

int MissionDropCap(unsigned char* cfg,int difficulty,int stock) {
    auto* gs=Gs();
    if(!gs || cfg!=gs+kGsTable || !Table(gs) || difficulty<0 || difficulty>=5)return stock;
    const int classes=ClassCountRaw();
    if(classes<=0)return stock;
    const int count=static_cast<int>(reinterpret_cast<RowCountFn>(image+kMissionRows)(cfg));
    const int row=At<int>(gs,0x48);
    auto key=std::make_tuple(cfg,At<void*>(cfg,0x18),At<void*>(cfg,0xF0),At<void*>(cfg,kTableRows),
                             At<void*>(cfg,kCfgClasses),classes,count,row,difficulty);
    // The room, status view and equip screen can ask once per weapon per frame.
    // Only a mission/difficulty or a different loaded table requires a new scan.
    static thread_local decltype(key) previousKey{};
    static thread_local int previousCap=-1;
    if(key==previousKey)return previousCap;
    float curve[3]{};
    using ReadCurve=float*(__fastcall*)(void*,float*,int);
    reinterpret_cast<ReadCurve>(image+kDropCurve)(cfg,curve,difficulty);
    DropBand band{};
    if(!PreviousDropBand(row,count,curve,band))return stock;
    const int cap=BestDrop(gs,cfg,classes,band);
    if(cap<0)return stock;
    previousKey=key;
    previousCap=cap;
    return cap;
}

int __fastcall PreviousDropCap(unsigned char* cfg,int difficulty,float progress) noexcept {
    const int stock=reinterpret_cast<StockCapFn>(image+kStockCap)(cfg,difficulty,progress);
    unsigned char* const gs=Gs();
    bool offline=false;
    __try { offline=cfg==gs+kGsTable && OfflineCapActive(gs); } __except(EXCEPTION_EXECUTE_HANDLER){}
    // The test range and uncapped DLC difficulties stay uncapped; an offline mode's -1 is the data layer above.
    if(stock<0 && !offline)return stock;
    __try { return MissionDropCap(cfg,difficulty,stock); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return stock; }
}

// 线下上限的界面挂接，全有或全无（不留「上限算了、界面没拦」或反过来的半装）：
//  1. 谓词 vtable 槽 0x1806928：0x8BC850 → OverCapPredicate；
//  2. 0x95B1E0 的两处调用 0x885603 / 0x8AD203 → OverCapLevel；
//  3. 选武器界面构造 0x8B43F6 `je 0x8B4447`（成员 8 为 0 就不挂谓词）→ nop nop，线下也挂。
// 1、2 是原版判定的替身（联机结果与原版相同），3 才让线下生效，所以放最后；任何一步不成就把已做的逐字节还原、
// offlineHooks 保持 false（OfflineCapActive 为假：0xD8850 线下照原版返回 -1），记一行日志。
constexpr unsigned kPredicateSlot=0x1806928,kPredicateStock=0x8BC850,kHqOverCap=0x95B1E0;
constexpr unsigned kHqOverCapCalls[]={0x885603,0x8AD203};
bool InstallOfflineHooks() noexcept {
    void** const slot=reinterpret_cast<void**>(image+kPredicateSlot);
    if(!edf::PatchVtableSlot(slot,image+kPredicateStock,reinterpret_cast<void*>(&OverCapPredicate))) {
        Log("WEQUIP offline cap off: the weapon page's predicate slot %#x does not hold %#x",kPredicateSlot,kPredicateStock);
        return false;
    }
    unsigned char stock[std::size(kHqOverCapCalls)][5]{};
    std::size_t done=0;
    for(;done<std::size(kHqOverCapCalls);++done) {
        unsigned char* site=image+kHqOverCapCalls[done];
        bool changed=false;
        if(!Readable(site,5))break;
        std::memcpy(stock[done],site,5);
        if(!RedirectCall(site,image+kHqOverCap,reinterpret_cast<void*>(&OverCapLevel),changed) && !changed)break;
    }
    const unsigned char skip[]={0x74,0x4F},attach[]={0x90,0x90};
    if(done==std::size(kHqOverCapCalls) && edf::PatchCode(image+kPredicateSkip,skip,attach,sizeof(skip))) {
        offlineHooks.store(true,std::memory_order_release);
        return true;
    }
    Log("WEQUIP offline cap off: %s is not the code read",done<std::size(kHqOverCapCalls) ? "a call of 0x95B1E0" : "0x8B43F6");
    for(std::size_t i=0;i<done;++i) {
        unsigned char* site=image+kHqOverCapCalls[i];
        unsigned char now[5];
        std::memcpy(now,site,5);
        edf::PatchCode(site,now,stock[i],5);
    }
    edf::PatchVtableSlot(slot,reinterpret_cast<void*>(&OverCapPredicate),image+kPredicateStock);
    return false;
}

bool InstallDropCap() noexcept {
    // Native room switch: off always wins. With it on, zero is a valid cap;
    // only a negative cap means unlimited (the stock unsigned equip comparison).
    const unsigned char positive[]={0x7E,0x1E},nonnegative[]={0x7C,0x1E};
    if(!edf::PatchCode(image+kCapPositiveBranch,positive,nonnegative,sizeof(positive)))return false;
    bool changed=false;
    if(RedirectCall(image+kCapTail,image+kStockCap,reinterpret_cast<void*>(&PreviousDropCap),changed) || changed)return true;
    edf::PatchCode(image+kCapPositiveBranch,nonnegative,positive,sizeof(positive));
    return false;
}
int* EquippedCell(int who,int cls,int slot) noexcept {
    unsigned char* gs=Gs();
    if(!gs || who<0 || who>=kPlayers || cls<0 || cls>=ClassCountRaw() || slot<0 || slot>=wlist::kSlotsMost)return nullptr;
    unsigned char* at=gs+kGsEquipped+static_cast<std::size_t>(who)*kGsPlayerStride+static_cast<std::size_t>(cls)*kGsClassStride+
                      static_cast<std::size_t>(slot)*4;
    return reinterpret_cast<int*>(at);
}
}  // namespace

bool InstallWeaponEquip() noexcept {
    ready=CheckSignatures(kSignatures,"WEQUIP");
    const bool cap=ready && InstallDropCap();
    const bool floor=ready && missionarmor::Install();
    // 线下上限要数据层（cap）与护甲那层（floor）都在；缺一层就整项不启用。
    const bool offline=cap && floor && InstallOfflineHooks();
    Log("WEQUIP ready=%d previous mission drop cap=%d mission armor floor=%d offline level cap=%d",ready,cap,floor,offline);
    return ready;
}
bool Ready() noexcept { return ready; }
bool OfflineMode() noexcept { return ready && OfflineModeRaw(Gs()); }
bool OfflineCapInForce() noexcept {
    if(!ready)return false;
    __try { return OfflineCapActive(Gs()); } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}

int RowCount() noexcept { return ready ? RowCountRaw() : -1; }

int ClassCount() noexcept { return ready ? ClassCountRaw() : -1; }

int ClassSlots(int cls) noexcept {
    if(!ready || cls<0 || cls>=ClassCountRaw())return -1;   // 0xE3680 has no bounds check
    __try {
        return static_cast<int>(reinterpret_cast<ClassSlotsFn>(image+kClassSlots)(Gs()+kGsTable,cls));
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}

const wchar_t* ClassName(int cls) noexcept {
    if(!ready || cls<0 || cls>=ClassCountRaw())return nullptr;   // 0x959170 neither
    __try {
        const wchar_t* name=reinterpret_cast<ClassNameFn>(image+kClassName)(cls);
        return name && Readable(name,sizeof(wchar_t)) && *name ? name : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}

int FindRow(const wchar_t* id) noexcept {
    if(!ready || !id)return -1;
    __try {
        void* cfg=Table(Gs());
        return cfg ? reinterpret_cast<FindRowFn>(image+kFindRow)(cfg,id) : -1;
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}

bool ReadRow(int row,RowFacts* out) noexcept {
    if(!ready || !out)return false;
    alignas(8) unsigned char buffer[0x100]{};
    if(!GetRowRaw(row,buffer))return false;
    *out=RowFacts{};
    out->category=At<std::int32_t>(buffer,kRowCategory);
    out->level=At<std::int32_t>(buffer,kRowLevel);
    const auto name=At<const wchar_t*>(buffer,kRowName);
    for(std::size_t i=0;name && i+1<std::size(out->id) && Readable(name+i,sizeof(wchar_t)) && name[i];++i)
        out->id[i]=name[i];
    return true;
}

bool Owned(int row) noexcept {
    if(!ready || row<0)return false;
    unsigned char* gs=Gs();
    if(!gs)return false;
    unsigned char* rec=WeaponRecord(gs,static_cast<std::uint32_t>(row));
    return rec && Readable(rec,4) && (At<std::uint32_t>(rec,0)&1u);
}

wlist::Badge Badge(int row) noexcept {
    if(!ready || row<0)return wlist::Badge::none;
    unsigned char* gs=Gs();
    unsigned char* rec=gs ? WeaponRecord(gs,static_cast<std::uint32_t>(row)) : nullptr;
    return rec && Readable(rec,4) ? wlist::BadgeOf(At<std::uint32_t>(rec,0)) : wlist::Badge::none;
}

bool ReadSpec(int row,wlist::WeaponSpec* out) {
    if(!ready || !out || row<0 || row>=RowCount())return false;
    auto raw=std::make_unique<RawSpec>();
    if(!ReadSpecRaw(row,raw.get()))return false;
    out->clear();
    for(std::uint32_t i=0;i<raw->lines;++i){
        const RawLine& r=raw->line[i];
        wlist::SpecLine ln;
        ln.label=r.label;ln.format=r.format;ln.nodes=static_cast<int>(r.nodes);
        for(std::uint32_t k=0;k<r.params;++k){
            const RawParam& q=r.param[k];
            wlist::SpecParam p;
            p.value=q.value;p.type=static_cast<int>(q.type);p.star=q.star;p.maxStar=q.maxStar;p.isFloat=q.isFloat!=0;
            p.curve=q.curve;
            ln.params.push_back(p);
        }
        out->push_back(std::move(ln));
    }
    return true;
}

int LevelCap() noexcept { return ready ? LevelCapRaw() : -1; }

bool SplitScreen() noexcept {
    // HUiHQ3DModel creates one view per local player (docs/reviews/room-3d-preview-re.md).
    constexpr std::size_t kGsLocalPlayers=0x14FF4;
    unsigned char* gs=ready ? Gs() : nullptr;
    return gs && Readable(gs+kGsLocalPlayers,4) && At<std::int32_t>(gs,kGsLocalPlayers)==kPlayers;
}

int CurrentClass(int who) noexcept {
    unsigned char* gs=ready?Gs():nullptr;
    if(!gs || who<0 || who>=kPlayers)return -1;
    unsigned char* at=gs+kGsClass+static_cast<std::size_t>(who)*kGsPlayerStride;
    if(!Readable(at,4))return -1;
    const int cls=At<std::int32_t>(at,0);
    return cls>=0 && cls<ClassCountRaw() ? cls : -1;
}

bool ReadEquipped(int who,int cls,std::array<int,wlist::kSlotsMost>* out) noexcept {
    if(!ready || !out)return false;
    int* cells=EquippedCell(who,cls,0);
    if(!cells || !Readable(cells,sizeof(int)*wlist::kSlotsMost))return false;
    for(std::size_t i=0;i<out->size();++i)(*out)[i]=cells[i];
    return true;
}

bool BuildCatalog(wlist::Catalog* out) {
    const int rows=RowCount();
    if(rows<0 || !out)return false;
    *out=wlist::Catalog::BuildGenerated([](const wchar_t* id){return FindRow(id);});
    for(int row=0;row<rows;++row){
        if(out->ByRow(row))continue;
        RowFacts f;
        if(!ReadRow(row,&f))continue;
        out->AddExtra(row,f.category,f.level,f.id);
    }
    return true;
}

bool ReadLoadout(int who,int cls,wlist::Loadout* out) {
    if(!out)return false;
    const int rows=RowCount();
    if(rows<0 || !ReadEquipped(who,cls,&out->equipped))return false;
    // 低位：持有；高两位：wlist::Badge
    auto bits=std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(rows));
    for(int row=0;row<rows;++row)
        (*bits)[static_cast<std::size_t>(row)]=static_cast<std::uint8_t>((Owned(row)?1:0)|(static_cast<unsigned>(Badge(row))<<1));
    auto at=[bits](int row)->std::uint8_t{
        return row>=0 && static_cast<std::size_t>(row)<bits->size() ? (*bits)[static_cast<std::size_t>(row)] : 0;
    };
    out->owned=[at](int row){return (at(row)&1u)!=0;};
    out->badge=[at](int row){return static_cast<wlist::Badge>(at(row)>>1);};
    out->levelCap=LevelCap();
    return true;
}

// 一个槽也走 SetClassSlots：GS+0x6E98 只有这一条写路径（判定 wlist::PlanClassSlots → CheckEquipRow）。
EquipResult Equip(int who,int cls,int slot,int row) noexcept {
    EquipResult r;
    if(slot<0 || slot>=wlist::kSlotsMost || row<0)return r;
    std::array<int,wlist::kSlotsMost> want;
    want.fill(-1);
    want[static_cast<std::size_t>(slot)]=row;
    const wlist::ClassPlan p=SetClassSlots(who,cls,want);
    r.verdict=p.verdict[static_cast<std::size_t>(slot)];
    r.written=r.verdict==wlist::Verdict::ok && p.slots[static_cast<std::size_t>(slot)]==row;
    return r;
}

wlist::ClassPlan SetClassSlots(int who,int cls,const std::array<int,wlist::kSlotsMost>& want) noexcept {
    wlist::ClassPlan p;
    p.verdict.fill(wlist::Verdict::absent);
    std::array<int,wlist::kSlotsMost> current{};
    if(!ready || !ReadEquipped(who,cls,&current))return p;
    int* cells=EquippedCell(who,cls,0);
    if(!cells || !Readable(cells,sizeof(int)*wlist::kSlotsMost,true))return p;
    p=wlist::PlanClassSlots(wlist::kWeaponSlotRules,std::size(wlist::kWeaponSlotRules),cls,current,want,LevelCap(),
                            [](int row,int* category,int* level,bool* owned){
                                RowFacts f;
                                if(!ReadRow(row,&f))return false;
                                *category=f.category;*level=f.level;*owned=Owned(row);
                                return true;
                            });
    for(std::size_t s=0;s<current.size();++s)
        if(p.slots[s]!=current[s]){
            cells[s]=p.slots[s];
            RowFacts f;
            Log("WEQUIP player %d class %d slot %zu = row %d (%ls)",who,cls,s,p.slots[s],ReadRow(p.slots[s],&f) ? f.id : L"?");
        }
    return p;
}

bool SetClass(int who,int cls) noexcept {
    unsigned char* gs=ready?Gs():nullptr;
    if(!gs || who<0 || who>=kPlayers || cls<0 || cls>=ClassCountRaw())return false;
    unsigned char* at=gs+kGsClass+static_cast<std::size_t>(who)*kGsPlayerStride;
    if(!Readable(at,4,true))return false;
    Put<std::int32_t>(at,0,cls);
    return true;
}

}  // namespace crew::wequip
