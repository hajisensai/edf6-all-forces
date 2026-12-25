// 整备's support data and edits: the squads (支援小队) and the vehicles (载具: the mech among them, and the crews'
// colours), what the drawn drawers (squad_view_logic.h, hardpoint_view_logic.h) show and change. Pure: no game, no
// files, no drawing; the runtime (src/armory.cpp) gives the menu loaded from the ini (room_menu.h), the host's rules
// and a saver, so the offline test (tests/support_edit_logic_test.cpp) checks every edit and the save batch.
//  - Editing goes through room_menu.h's editors only (detail::Change / AddSoldier / AddPylon / ...: every value one
//    the plugin's parser takes back), on a copy of the menu both edits share; each saves its own units through
//    room_ui_logic.h SaveItems (the same lines the old menu wrote) and the saver (loadout_store.h SaveSupportLoadouts).
//  - What the 3D shows (PreviewOf / SquadOf): a soldier, a crew soldier, a vehicle's unified file (room_preview_logic.h
//    VehicleFileOf, its loadout's variant when it has one). The drawer's Viewport turns / zooms it and says where it is.
//  - Online (the room screen) a drawer says the host's rules for the call (RuleText: SupportDisabled, the call's pt /
//    price at the host's SupportPtScale, read-only). The host sees its own ini's; a guest the host's, sent in the host's
//    room word (host_settings_logic.h word v4, armory.cpp FillRules each frame), and until that word arrived
//    (Env::rulesKnown false) that it waits for them, never its own ini's in their place.
#pragma once
#include "armory_logic.h"
#include "armory_viewport.h"
#include "armory_skin.h"
#include "hudtext.h"
#include "menu_callouts.h"
#include "ui_fit.h"
#include "preview_camera.h"
#include "room_dialog_logic.h"
#include "room_menu.h"
#include "room_preview.h"
#include "room_preview_logic.h"
#include "room_ui_logic.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <vector>

namespace crew::supportpages {
namespace ar=crew::armory;
namespace rm=crew::roommenu;
namespace rp=crew::roompreview;
namespace skin=crew::armory::skin;
using hudtext::Tx;

inline constexpr int kSquadPanels=3;                           // 12 seats at most: 第1/2/3小队
inline constexpr std::uint32_t kRing=skin::kCursor;            // the selected soldier's floor ring (orange)
inline constexpr std::uint32_t kRingOther=0x80C8C8C8u;         // the squad's other soldiers' rings (dim)
inline constexpr std::uint32_t kNoteColour=0xFFF0B060u;
inline constexpr std::uint32_t kRuleOffColour=0xFFE05A3Cu;     // the host refuses the call

// ---- the callouts over the 3D (design units, inside the page's view `v`) ------------------------------------------------
// The callouts in the viewport (docs/reviews/room-3d-preview-re.md section 6.3): a mech's six (its four slots, frame, core), a
// jet's pylons. On the model (the preview drawn and its callouts file read: CalloutSpots) each box sits in the column on
// its point's side, as near the point's height as the others allow, a leader line to the point; else a mech's stand
// in their schematic places (its left on the left) and a jet's pylons are listed.
inline constexpr int kMechCallouts=6;
inline constexpr int kCalloutRow[kMechCallouts]={rm::kMechRowWeapon+3,rm::kMechRowWeapon+2,rm::kMechRowWeapon+1,
                                                 rm::kMechRowWeapon,rm::kMechRowFrame,rm::kMechRowCore};
inline constexpr float kCalloutW=220,kCalloutH=40,kPylonCalloutW=200,kPylonCalloutH=40,kCalloutGap=6,kCalloutInset=12;
inline constexpr float kCalloutTop=12;
inline skin::Rect SchematicCallout(int k,const skin::Rect& v) noexcept {   // 左肩 右肩 / 左臂 右臂 / 机体 核心
    const float x=k%2==0 ? v.x0+kCalloutInset : v.x1-kCalloutInset-kCalloutW;
    const float y=v.y0+kCalloutTop+static_cast<float>(k/2)*(kCalloutH+60);
    return skin::Rect{x,y,x+kCalloutW,y+kCalloutH};
}
// The callout tag (menu_callouts.h) of mech row `row`.
inline int CalloutTagOf(int row) noexcept {
    namespace mc=crew::menucallouts;
    return row==rm::kMechRowFrame ? mc::kFrame : row==rm::kMechRowCore ? mc::kCore : mc::kWeapon0+(row-rm::kMechRowWeapon);
}

// ---- what the runtime gives ------------------------------------------------------------------------------------------
// The host's rules for a unit (support_call.h / support_config.h; listed false: not in the call catalog, OWN_*).
struct HostRule { bool listed=false,enabled=true; std::uint32_t pt=0; std::int32_t price=0; };
inline constexpr int kKeyNameMost=32,kFirstOwnKey=3,kOwnKeysLast=6;   // stores.h kFireLastKey
struct Env {
    bool online=false;     // the room screen (online): the host's rules show
    bool host=true;        // this machine hosts the room (online_authority.h OnlineHostOnly)
    bool previewOn=false;  // the 3D preview's hooks are in (room_preview.h InstallPreviewHooks)
    // Whether Mods\<file> is there (room_preview.h PreviewFileThere): a vehicle's loadout just edited has no file until
    // it is saved and the generator made it. Null: every file is.
    bool (*fileThere)(const wchar_t* modsFile) noexcept=nullptr;
    // The matrix the view drew the previewed vehicle with (room_preview.h PreviewPlacement) and a unified file's callout
    // points (PreviewCallouts). Null, or false: the callouts stay schematic.
    bool (*placed)(rp::Matrix4* matrix,float* aspect) noexcept=nullptr;
    bool (*callouts)(const wchar_t* modsFile,crew::menucallouts::Callouts* out) noexcept=nullptr;
    roomui::CrewKinds kinds{};
    std::vector<HostRule> rule;   // by the menu's unit index
    bool rulesKnown=true;              // a guest: the host's rules have arrived (host_settings.h SupportRulesInEffect)
    // The fire keys a pylon's store is on (docs/notes/multi-weapon-keys.md): the runtime fills them from the stores' own
    // StoreSpec::fireKey (stores.inc) and this machine's bindings. On the support tank (payload.cpp ControlOfSpec, a
    // tank class): 3..kOwnKeysLast its own VehicleFire<n>Key, anything else (0; the second trigger, read on the V603
    // alone) the main gun's cycle. A jet's stores (jet_combat.cpp: no StoreSpec::fireKey there) always the main weapon's
    // cycle. By LoadStore code.
    unsigned char storeKey[kLoadStoreCount+1]{};
    // Whether the player has request `request` (a kMechRequests / kGroundRequests index of `body`'s table): a build on one he
    // lacks cannot be called. Null: every one.
    bool (*hasRequest)(VehicleBody body,int request) noexcept=nullptr;
    wchar_t switchKey[kKeyNameMost]{};                 // the main weapon's cycle: PlayerJetSwitchKey / LB, named
    wchar_t ownKey[kOwnKeysLast+1][kKeyNameMost]{};    // VehicleFire<n>Key / -Button, named, by n
};
// Writes `n` lines (all or none); false: nothing written, `why` says why.
using Saver=bool(*)(void* context,const roomui::SaveItem* items,int n,wchar_t* why,std::size_t capacity) noexcept;

// The edits' shared state (big: static, never on the stack).
struct Model {
    rm::Menu menu;
    Env env;
    Saver saver=nullptr;
    void* saverContext=nullptr;
    rm::SaveSet set;
};
// Takes `units` (room_ui's menu as loaded) as the working copy.
inline void Bind(Model& m,const rm::Menu* units) noexcept {
    m.menu=units ? *units : rm::Menu{};
    m.menu.level=rm::Level::units;m.menu.rowAt=m.menu.fieldAt=0;
}
// Reads every unit again from the ini (after a preset switched the support keys): edits are dropped.
inline void Reload(Model& m,rm::IniRead read,void* context) noexcept {
    for(int i=0;i<m.menu.unitCount;++i)rm::detail::LoadUnit(m.menu.unit[i],read,context);
}

namespace detail {
inline void Put(wchar_t* out,const wchar_t* fmt,...) noexcept {
    va_list a;
    va_start(a,fmt);
    _vsnwprintf_s(out,ar::kTextMost,_TRUNCATE,fmt,a);
    va_end(a);
}
inline void Say(ar::Line* out,Tx label) noexcept { ar::CopyText(out->label,ar::kTextMost,hudtext::Tr(label)); }
// A thin frame (the viewport's edge over the 3D: nothing inside).
inline void Frame(skin::Quads* q,const skin::Rect& r,std::uint32_t c,float w=2) noexcept {
    q->Box(skin::Rect{r.x0,r.y0,r.x1,r.y0+w},c);
    q->Box(skin::Rect{r.x0,r.y1-w,r.x1,r.y1},c);
    q->Box(skin::Rect{r.x0,r.y0,r.x0+w,r.y1},c);
    q->Box(skin::Rect{r.x1-w,r.y0,r.x1,r.y1},c);
}
// A flat ring (an ellipse of `segments` quads) centred on (cx, cy).
inline void Ring(skin::Quads* q,float cx,float cy,float rx,float ry,float width,std::uint32_t c,int segments=24) noexcept {
    constexpr float kTau=6.2831853f;
    for(int i=0;i<segments;++i){
        const float a=kTau*static_cast<float>(i)/static_cast<float>(segments),b=kTau*static_cast<float>(i+1)/static_cast<float>(segments);
        const float ca=std::cos(a),sa=std::sin(a),cb=std::cos(b),sb=std::sin(b);
        q->Add(cx+ca*rx,cy+sa*ry,cx+cb*rx,cy+sb*ry,cx+ca*(rx-width),cy+sa*(ry-width*0.3f),
               cx+cb*(rx-width),cy+sb*(ry-width*0.3f),c,c,c,c);
    }
}
// A line `width` wide from (x0, y0) to (x1, y1): a callout's leader.
inline void Leader(skin::Quads* q,float x0,float y0,float x1,float y1,float width,std::uint32_t c) noexcept {
    const float dx=x1-x0,dy=y1-y0,len=std::sqrt(dx*dx+dy*dy);
    if(len<0.5f)return;
    const float nx=-dy/len*width*0.5f,ny=dx/len*width*0.5f;
    q->Add(x0+nx,y0+ny,x1+nx,y1+ny,x0-nx,y0-ny,x1-nx,y1-ny,c,c,c,c);
}
}  // namespace detail

// The host's rule for a call as one line (online): waiting for the host's word, not in the catalog, or 可用 / 已禁用
// with its pt and price. `refused`: the host refuses the call (drawn in kRuleOffColour).
inline void RuleText(const Env& e,const HostRule& r,wchar_t* out,std::size_t cap,bool* refused) noexcept {
    if(refused)*refused=e.rulesKnown && r.listed && !r.enabled;
    if(!e.rulesKnown){ar::CopyText(out,cap,hudtext::Tr(Tx::spRuleWaiting));return;}
    if(!r.listed){ar::CopyText(out,cap,hudtext::Tr(Tx::spRuleUnlisted));return;}
    wchar_t pt[ar::kTextMost];
    detail::Put(pt,hudtext::Tr(Tx::spRulePt),r.pt,r.price);
    _snwprintf_s(out,cap,_TRUNCATE,L"%ls  %ls",hudtext::Tr(r.enabled ? Tx::spRuleOn : Tx::spRuleOff),pt);
}

using Viewport=ar::ui::Viewport;

// A look's colour (0xRRGGBB) as the picture takes it; 0 the stock one (room_menu.h Rgba is the HUD's own byte order).
constexpr std::uint32_t Argb(std::int32_t colour) noexcept {
    return colour==kStockColour ? 0u : 0xFF000000u|static_cast<std::uint32_t>(colour&0xFFFFFF);
}

// A colour's palette on the right of 载具 / 小队: its name, what is in force, the stock colour and the HQ's.
struct Palettes {
    static constexpr int kColumns=10,kStockPlaces=3,kMost=rm::kPaletteMost+1;
    static constexpr float kGap=6.f,kSwatchH=ar::ui::kHit;
    // The stock colour is a word: kStockPlaces wide.
    static skin::Rect Swatch(float y,int i) noexcept {
        const int at=i ? i+kStockPlaces-1 : 0;
        const skin::Rect& p=ar::ui::kDetail;
        const float w=(p.W()-kGap*static_cast<float>(kColumns-1))/static_cast<float>(kColumns);
        const float x=p.x0+static_cast<float>(at%kColumns)*(w+kGap),y0=y+ar::ui::kHeadH+4.f+static_cast<float>(at/kColumns)*(kSwatchH+kGap);
        return skin::Rect{x,y0,x+(i ? w : (w+kGap)*static_cast<float>(kStockPlaces)-kGap),y0+kSwatchH};
    }
    static int Count(const rm::Menu* m) noexcept { return m ? (m->palette.count<kMost ? m->palette.count+1 : kMost) : 0; }
    static std::int32_t Colour(const rm::Menu& m,int i) noexcept { return i==0 ? kStockColour : m.palette.rgb[i-1]; }
    // From a palette's top to the next one's.
    static float Height(int n) noexcept { return Swatch(0.f,n-1).y1+14.f; }
    static void Spots(ar::focus::Spots* out,float y,int n,int id,unsigned char zone) noexcept {
        for(int i=0;i<n;++i)out->Add(id+i,Swatch(y,i),zone);
    }
    static void Draw(ar::Layer& b,float y,const rm::Menu& m,const wchar_t* name,const wchar_t* value,std::int32_t now,
                     const ar::focus::Focus& f,int id) noexcept {
        ar::ui::Section(b,ar::ui::kDetail.x0,ar::ui::kDetail.x1,y,name,value);
        for(int i=0;i<Count(&m);++i){
            const std::int32_t c=Colour(m,i);
            ar::ui::Swatch(b,Swatch(y,i),Argb(c),hudtext::Tr(Tx::roomStockColour),c==now,f.Of(id+i));
        }
    }
};

// ---- the units ---------------------------------------------------------------------------------------------------------
// A vehicle unit's model as its loadout makes it (the unified file the battle spawns: its loaded variant EDF6VC_LO_*,
// else its base; room_preview_logic.h VehicleUnified), when the view can show one: false for a crew unit or a body
// without a unified file. `there`: that file is in Mods (Env::fileThere; a loadout edited and not yet generated has none).
inline bool VehicleModelOf(const Env& e,const rm::Unit& u,rp::PreviewSpec* out,bool* there) noexcept {
    if(there)*there=false;
    if(rm::IsCrewUnit(u) || u.kind!=rm::UnitKind::vehicle || !roompreview::VehicleUnified(u.body))return false;
    const rp::PreviewSpec spec=roomui::VehiclePreview(u);
    wchar_t file[96];
    if(there)*there=roompreview::VehicleFileOf(spec.body,spec.load,false,file,sizeof(file)/sizeof(file[0])) &&
                    (!e.fileThere || e.fileThere(file));
    if(out)*out=spec;
    return true;
}

// The units one drawer edits (the squads, or the rest), their host rules and their save batch. Rows are the drawer's
// unit list (the menu's units filtered), the hub's cards count them.
class Units {
public:
    int Rows() const noexcept { return static_cast<int>(index.size()); }
    // Row `row` as the hub's card / the drawer's list says it: dim when the host refuses the call (online).
    void RowLine(int row,ar::Line* out) const noexcept {
        const rm::Unit* u=UnitOfRow(row);
        if(!u)return;
        roomdialog::UnitLine(*u,out->label,ar::kTextMost);
        const HostRule& r=RuleOfRow(row);
        if(model->env.online && model->env.rulesKnown && r.listed && !r.enabled)out->dim=true;
    }
    // These units changed and not yet written (the drawer's edits: Commit writes them as one batch).
    bool Pending() const noexcept {
        if(!model)return false;
        for(int i:index)if(rm::UnitChanged(model->menu.unit[i]))return true;
        return false;
    }
    // These units' changes written as one atomic batch (the drawer closing, a preset operation, the screen taken away:
    // src/armory_edit.h's one save rule); the other drawer's edits stay as they are. Refused, the edits stay kept (never
    // thrown away) and `why` says why.
    bool Commit(wchar_t* why,std::size_t cap) noexcept {
        if(!Pending())return true;
        wchar_t own[160]{};
        if(!why || !cap){why=own;cap=sizeof(own)/sizeof(own[0]);}
        why[0]=0;
        if(!rm::CollectSave(model->menu,&model->set)){ar::CopyText(why,cap,hudtext::Tr(Tx::roomSaveRefused));return false;}
        std::vector<roomui::SaveItem> items(model->set.line.size());
        if(roomui::SaveItems(model->menu,model->set,items.data(),model->set.count)<0){
            ar::CopyText(why,cap,hudtext::Tr(Tx::roomSaveRefused));return false;
        }
        items.erase(std::remove_if(items.begin(),items.end(),[this](const roomui::SaveItem& item){
            return !std::binary_search(index.begin(),index.end(),item.unitIndex);
        }),items.end());
        if(items.empty())return true;
        if(!model->saver){ar::CopyText(why,cap,hudtext::Tr(Tx::roomSaveRefused));return false;}
        wchar_t said[ar::kTextMost]{};
        if(!model->saver(model->saverContext,items.data(),static_cast<int>(items.size()),said,ar::kTextMost)){
            _snwprintf_s(why,cap,_TRUNCATE,hudtext::Tr(Tx::roomSaveFailed),said);
            return false;
        }
        for(const auto& item:items)roomui::MarkItemSaved(model->menu,item);
        return true;
    }
    // The menu unit index of row `row` (-1 none).
    int UnitIndex(int row) const noexcept { return model && row>=0 && row<Rows() ? index[row] : -1; }
    const rm::Unit* UnitOfRow(int row) const noexcept { return model && row>=0 && row<Rows() ? &model->menu.unit[index[row]] : nullptr; }
    const HostRule& RuleOfRow(int row) const noexcept {
        static const HostRule kNone{};
        return model && row>=0 && row<Rows() ? model->env.rule[index[row]] : kNone;
    }
    const Env* EnvOf() const noexcept { return model ? &model->env : nullptr; }
    const rm::Menu* MenuOf() const noexcept { return model ? &model->menu : nullptr; }
    // The yaw the view drew the model with (0 when it cannot say): where a hand-turned 自由 starts.
    float StandYaw() const noexcept {
        rp::Matrix4 m;
        float aspect=0;
        return model && model->env.placed && model->env.placed(&m,&aspect) ? rp::YawOf(m) : 0.f;
    }
protected:
    ~Units()=default;
    template<class Mine> void BindIf(Model* m,Mine mine) noexcept {
        model=m;index.clear();
        if(!m)return;
        m->env.rule.resize(m->menu.unit.size());
        for(int i=0;i<m->menu.unitCount;++i)if(mine(m->menu.unit[i]))index.push_back(i);
    }
    rm::Unit* UnitAt(int row) noexcept { return model && row>=0 && row<Rows() ? &model->menu.unit[index[row]] : nullptr; }
    const rm::Unit* UnitAt(int row) const noexcept { return UnitOfRow(row); }
    // The menu's cursor on unit row `row`, row `r`, field `f`: room_menu.h's editors read them.
    rm::Unit* Aim(int row,int r,int f) noexcept {
        rm::Unit* u=UnitAt(row);
        if(!u)return nullptr;
        model->menu.unitAt=index[row];model->menu.rowAt=r;model->menu.fieldAt=f;
        model->menu.level=rm::Level::fields;
        return u;
    }
    Model* model=nullptr;
    std::vector<int> index;
};

// ---- 支援小队: the squads ----------------------------------------------------------------------------------------------
// Positions are ar::Pos{0,row,item,field}: row the squad call, item its soldiers (or the unit's own load when none),
// then ＋添加士兵, 恢复默认; field a soldier's: kind, colours (with their chips), backpack (the classes that carry one),
// then 复制 / 移除.
class SquadEdit final : public Units {
public:
    void Bind(Model* m) noexcept { BindIf(m,[](const rm::Unit& u) noexcept { return rm::IsSquad(u); }); }
    int Items(const ar::Pos& p) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        return u ? Soldiers(*u)+2 : 0;
    }
    void ItemLine(const ar::Pos& p,ar::Line* out) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        if(!u)return;
        const int s=Soldiers(*u);
        if(p.item<s && u->squad.count>0){
            roomdialog::SoldierLine(*u,p.item,out->label,ar::kTextMost);
            out->chip=Argb(u->squad.look[p.item].primary);
            return;
        }
        if(p.item<s){detail::Say(out,Tx::roomOwnLoad);out->acts=true;return;}
        if(p.item==s){detail::Say(out,Tx::spAddSoldier);out->acts=true;out->dim=u->squad.count>=u->seats;return;}
        detail::Say(out,Tx::spReset);out->acts=true;out->dim=u->squad.count==0;
    }
    int Fields(const ar::Pos& p) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        if(!u || u->squad.count<=0 || p.item<0 || p.item>=u->squad.count)return 0;
        return rm::FieldCount(*u,p.item)+2;
    }
    void FieldLine(const ar::Pos& p,ar::Line* out) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        if(!u || p.item<0 || p.item>=u->squad.count)return;
        const int values=rm::FieldCount(*u,p.item);
        const SupportLook& l=u->squad.look[p.item];
        if(p.field==values){detail::Say(out,Tx::spCopy);out->acts=true;out->dim=u->squad.count>=u->seats;return;}
        if(p.field>values){detail::Say(out,Tx::spRemove);out->acts=true;return;}
        out->steps=true;
        switch(p.field){
        case 0:ar::CopyText(out->label,ar::kTextMost,EDF_TR(L"兵种"));
            ar::CopyText(out->value,ar::kTextMost,roomdialog::KindName(static_cast<int>(u->squad.kind[p.item])));break;
        case 1:ar::CopyText(out->label,ar::kTextMost,EDF_TR(L"主色"));roomdialog::ColourName(model->menu.palette,l.primary,out->value,ar::kTextMost);
            out->chip=Argb(l.primary);break;
        case 2:ar::CopyText(out->label,ar::kTextMost,EDF_TR(L"副色"));roomdialog::ColourName(model->menu.palette,l.secondary,out->value,ar::kTextMost);
            out->chip=Argb(l.secondary);break;
        default:ar::CopyText(out->label,ar::kTextMost,EDF_TR(L"背包武器"));ar::CopyText(out->value,ar::kTextMost,roomdialog::PackName(l.pack));break;
        }
    }
    bool Step(const ar::Pos& p,int delta) noexcept {
        const rm::Unit* u0=UnitAt(p.row);
        if(!u0 || p.item<0 || p.item>=u0->squad.count || p.field<0 || p.field>=rm::FieldCount(*u0,p.item))return false;
        rm::Unit* u=Aim(p.row,p.item,p.field);
        return rm::detail::Change(model->menu,*u,delta)==rm::Act::changed;
    }
    bool Activate(const ar::Pos& p) noexcept {
        const rm::Unit* u0=UnitAt(p.row);
        if(!u0)return false;
        const int s=Soldiers(*u0),count=u0->squad.count;
        if(count>0 && p.item>=0 && p.item<count && p.field>=0){   // a soldier's 复制 / 移除
            const int values=rm::FieldCount(*u0,p.item);
            if(p.field==values)return rm::detail::AddSoldier(model->menu,*Aim(p.row,p.item,0))==rm::Act::changed;
            if(p.field>values)return rm::detail::RemoveSoldier(model->menu,*Aim(p.row,p.item,0))==rm::Act::changed;
            return false;
        }
        if(p.item<s || p.item==s)   // the own load or ＋添加士兵: one more, a copy of the last
            return rm::detail::AddSoldier(model->menu,*Aim(p.row,count>0 ? count-1 : 0,0))==rm::Act::changed;
        if(p.item==s+1 && count>0)return rm::ResetUnit(model->menu,*Aim(p.row,0,0))==rm::Act::changed;
        return false;
    }
    bool PromoteLeader(const ar::Pos& p) noexcept {
        rm::Unit* u=UnitAt(p.row);
        return u && rm::detail::PromoteSquadLeader(*u,p.item)==rm::Act::changed;
    }
    bool ApplySquadColour(const ar::Pos& p) noexcept {
        rm::Unit* u=UnitAt(p.row);
        return u && rm::detail::ApplySquadColour(*u,p.item)==rm::Act::changed;
    }
    bool SetSoldierColour(const ar::Pos& p,bool primary,std::int32_t colour) noexcept {
        rm::Unit* u=UnitAt(p.row);
        if(!u || p.item<0 || p.item>=u->squad.count)return false;
        SupportLook& l=u->squad.look[p.item];
        std::int32_t& dst=primary ? l.primary : l.secondary;
        if(dst==colour)return false;
        dst=colour;
        return true;
    }
    // The soldier at `p` as the 3D shows him (false: none: the unit's own load, ＋添加, 恢复默认).
    bool PreviewOf(const ar::Pos& p,rp::PreviewSpec* out) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        if(!u || p.item<0 || p.item>=u->squad.count)return false;
        if(out)*out=rp::PreviewSpec{u->squad.kind[p.item],p.item%4==0,u->squad.look[p.item]};
        return true;
    }
    // The squad (four soldiers, or the soldiers there are) of the soldier at `p`, left to right, its first a leader:
    // shown side by side (room_preview.h ShowSquad), `out` (null: only counted) the first rp::kSquadMost. Below 2: one
    // model (PreviewOf's).
    int SquadOf(const ar::Pos& p,rp::PreviewSpec* out) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        if(!u || p.item<0 || p.item>=u->squad.count)return 0;
        const int first=p.item/rp::kSquadMost*rp::kSquadMost;
        const int left=u->squad.count-first,soldiers=left<rp::kSquadMost ? left : rp::kSquadMost;
        for(int k=0;out && k<soldiers;++k)
            out[k]=rp::PreviewSpec{u->squad.kind[first+k],(first+k)%4==0,u->squad.look[first+k]};
        return soldiers;
    }
private:
    static int Soldiers(const rm::Unit& u) noexcept { return u.squad.count>0 ? u.squad.count : 1; }
};

// ---- 载具: the vehicles, the mech, the crews ---------------------------------------------------------------------------
// The fire key pylon `i` of vehicle unit `u` fires on, as the drawer says it (Env::storeKey).
inline void PylonFireKey(const Env& e,const rm::Unit& u,int i,wchar_t* out,std::size_t cap) noexcept {
    const int code=i>=0 && i<u.vehicle.count ? u.vehicle.store[i] : 0;
    const int key=rm::IsTank(u) && code>=1 && code<=kLoadStoreCount ? e.storeKey[code] : 0;
    if(key>=kFirstOwnKey && key<=kOwnKeysLast)_snwprintf_s(out,cap,_TRUNCATE,hudtext::Tr(Tx::spFireOwnKey),key,e.ownKey[key]);
    else _snwprintf_s(out,cap,_TRUNCATE,hudtext::Tr(rm::IsTank(u) ? Tx::spFireWithGun : Tx::spFireWithPrimary),e.switchKey);
}
// One callout: the VehicleEdit item it picks and the room_menu.h row that item edits, its box, the point its leader
// goes to (anchored: on the model, inside the viewport).
struct CalloutSpot { skin::Rect box; int item=0,row=0; bool anchored=false; float ax=0,ay=0; };
inline constexpr int kCalloutSpotsMost=kMechCallouts>crew::menucallouts::kPylonCallouts ? kMechCallouts :
    crew::menucallouts::kPylonCallouts;
// Unit `u`'s callouts (`shown`: its model drawn in viewport `view`): a mech's six (item = its row), a jet's pylons
// (item 1+i: after the gun row). Placed by the model (the view's matrix, Env::placed, and every point of its callouts
// file, Env::callouts): each box in the column on its point's side, stacked near the point's height (menu_callouts.h
// Stack). Else a mech's in their schematic places, none for a jet (its pylons
// listed). None for a tank (its rounds leave from the main gun: nothing hangs on it) or a stock vehicle. Returns the
// count written to `out` (kCalloutSpotsMost).
inline int CalloutSpots(const Env& e,const rm::Unit& u,bool shown,CalloutSpot* out,const skin::Rect& view) noexcept {
    namespace mc=crew::menucallouts;
    if(rm::IsCrewUnit(u) || !u.vehicle.On() || rm::IsTank(u) || rm::IsGround(u))return 0;
    const bool mech=rm::IsMech(u);
    const int n=mech ? kMechCallouts : u.vehicle.count<mc::kPylonCallouts ? u.vehicle.count : mc::kPylonCallouts;
    int tag[kCalloutSpotsMost]{};
    for(int k=0;k<n;++k) {
        out[k]=CalloutSpot{};
        out[k].row=mech ? kCalloutRow[k] : k+1;
        out[k].item=out[k].row;
        tag[k]=mech ? CalloutTagOf(out[k].row) : mc::kPylon0+k;
    }
    rp::Matrix4 m;
    float aspect=16.f/9.f;
    static mc::Callouts c;   // off the stack; the UI thread's
    wchar_t file[96];
    const rp::PreviewSpec spec=roomui::VehiclePreview(u);
    bool on=shown && e.placed && e.callouts && roompreview::VehicleFileOf(spec.body,spec.load,false,file,96) &&
        e.placed(&m,&aspect) && e.callouts(file,&c);
    for(int k=0;on && k<n;++k) {
        float xy[2]{};
        on=c.have[tag[k]] && mc::Project(m,c.p[tag[k]],aspect,xy);
        const uifit::Pt at=uifit::FromStretched(xy[0],xy[1],aspect);   // the page is fitted, the matrix spans the screen
        out[k].ax=at.x;out[k].ay=at.y;
    }
    if(!on) {
        if(!mech)return 0;
        for(int k=0;k<n;++k){out[k].box=SchematicCallout(k,view);out[k].ax=out[k].ay=0;}
        return n;
    }
    const float mid=(view.x0+view.x1)*0.5f,w=mech ? kCalloutW : kPylonCalloutW,h=mech ? kCalloutH : kPylonCalloutH;
    for(int side=0;side<2;++side) {
        int idx[kCalloutSpotsMost]{},k2=0;
        float want[kCalloutSpotsMost]{},y0[kCalloutSpotsMost]{};
        for(int k=0;k<n;++k)if((out[k].ax<mid)==(side==0)){idx[k2]=k;want[k2]=out[k].ay;++k2;}
        mc::Stack(want,k2,h,kCalloutGap,view.y0+kCalloutTop,view.y1-kCalloutInset,y0);
        const float x0=side==0 ? view.x0+kCalloutInset : view.x1-kCalloutInset-w;
        for(int j=0;j<k2;++j) {
            CalloutSpot& s=out[idx[j]];
            s.box=skin::Rect{x0,y0[j],x0+w,y0[j]+h};
            s.anchored=view.Contains(s.ax,s.ay);
        }
    }
    return n;
}
enum class It : std::uint8_t { gun, pylon, mech, crew, addPylon, reset };
struct ItemRef { It kind=It::reset; int row=0; };   // row: the room_menu.h row it edits
// One thing item `p` can hold (VehicleEdit::Choices): its value (a table index, -1 as it comes / empty; a store's code; the
// tank's gun 0 HE 1 AP) and, for a part above the build's request, the request it moves to.
struct Choice {
    int value=-1,request=-1;
    bool current=false,usable=true;
    wchar_t name[ar::kTextMost]{},note[ar::kTextMost]{};
};

// Positions are ar::Pos{0,row,item,field}: row the vehicle unit (not a squad), item ItemsOf's, field the item's
// (a tank's gun: AP / HE; a pylon: 挂载, 弹数, 开火键 (shown), 移除; a mech row: its value; a crew: 主色, 副色).
class VehicleEdit final : public Units {
public:
    void Bind(Model* m) noexcept { BindIf(m,[](const rm::Unit& u) noexcept { return !rm::IsSquad(u); }); }
    // The items of unit `u`: a crew unit its crew row; a parts build its rows (those its hull has); a vehicle its gun row
    // and pylons, ＋添加挂架; the crew's colours; 恢复默认.
    static int ItemsOf(const rm::Unit& u,ItemRef* out) noexcept {
        int k=0;
        const auto add=[&](It kind,int row) noexcept { if(out)out[k]=ItemRef{kind,row}; ++k; };
        if(!rm::IsCrewUnit(u)){
            if(rm::IsParts(u)){for(int r=0;r<rm::kPartsFields;++r)if(rm::PartsRowThere(u.vehicle,r))add(It::mech,r);}
            else {add(It::gun,0);for(int i=0;i<u.vehicle.count;++i)add(It::pylon,i+1);}
        }
        if(u.hasCrew)add(It::crew,rm::CrewRow(u));
        if(!rm::IsCrewUnit(u) && !rm::IsParts(u))add(It::addPylon,0);
        add(It::reset,0);
        return k;
    }
    static ItemRef ItemOf(const rm::Unit& u,int item) noexcept {
        ItemRef all[rm::kPartsFields+kPylonsMost+4];
        const int k=ItemsOf(u,all);
        return item>=0 && item<k ? all[item] : ItemRef{};
    }
    int Items(const ar::Pos& p) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        return u ? ItemsOf(*u,nullptr) : 0;
    }
    void ItemLine(const ar::Pos& p,ar::Line* out) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        if(!u)return;
        const ItemRef it=ItemOf(*u,p.item);
        switch(it.kind){
        case It::gun:
            detail::Say(out,rm::IsTank(*u) ? Tx::spMainGun : Tx::spGuns);
            if(rm::IsTank(*u))ar::CopyText(out->value,ar::kTextMost,u->vehicle.apGun ? L"AP" : L"HE");
            break;
        case It::pylon:{
            const int i=it.row-1;
            detail::Put(out->label,L"%d  %ls",i+1,roomdialog::StoreName(u->vehicle.store[i]));
            detail::Put(out->value,L"×%d",kRoundCounts[u->vehicle.rounds[i]&0xF]);
            break;
        }
        case It::mech:
            ar::CopyText(out->label,ar::kTextMost,roomdialog::PartsRowName(u->body,it.row));
            ar::CopyShown(out->value,ar::kTextMost,roomdialog::PartsValueName(u->vehicle,it.row));
            break;
        case It::crew:{
            wchar_t name[ar::kTextMost];
            roomdialog::CrewPrimaryName(model->menu.palette,u->crew,roomdialog::OwnDefault(*u),name,ar::kTextMost);
            ar::CopyText(out->label,ar::kTextMost,EDF_TR(L"乘员配色"));
            ar::CopyText(out->value,ar::kTextMost,name);
            out->chip=u->crew.set ? Argb(u->crew.look.primary) : 0;
            break;
        }
        case It::addPylon:
            if(rm::IsTank(*u))detail::Say(out,Tx::spAddRounds);
            else ar::CopyText(out->label,ar::kTextMost,EDF_TR(L"＋ 添加挂架"));
            out->acts=true;out->dim=!rm::CanAddPylon(*u);
            break;
        case It::reset:detail::Say(out,Tx::spReset);out->acts=true;out->dim=!CanReset(*u);break;
        }
    }
    int Fields(const ar::Pos& p) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        if(!u)return 0;
        switch(ItemOf(*u,p.item).kind){
        case It::gun:return rm::IsTank(*u) ? 1 : 0;
        case It::pylon:return 4;   // 挂载, 弹数, 开火键 (shown), 移除
        case It::mech:return 1;
        case It::crew:return 2;
        default:return 0;
        }
    }
    void FieldLine(const ar::Pos& p,ar::Line* out) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        if(!u)return;
        const ItemRef it=ItemOf(*u,p.item);
        switch(it.kind){
        case It::gun:
            detail::Say(out,Tx::spMainGun);out->steps=true;
            ar::CopyText(out->value,ar::kTextMost,hudtext::Tr(u->vehicle.apGun ? Tx::roomGunAp : Tx::roomGunHe));
            break;
        case It::pylon:{
            const int i=it.row-1;
            if(p.field==0){detail::Say(out,Tx::roomFieldStore);out->steps=true;
                ar::CopyText(out->value,ar::kTextMost,roomdialog::StoreName(u->vehicle.store[i]));}
            else if(p.field==1){detail::Say(out,Tx::spRounds);out->steps=true;
                detail::Put(out->value,L"%d",kRoundCounts[u->vehicle.rounds[i]&0xF]);}
            else if(p.field==2){detail::Say(out,Tx::spFireKey);PylonFireKey(model->env,*u,i,out->value,ar::kTextMost);}
            else {detail::Say(out,Tx::spRemove);out->acts=true;}
            break;
        }
        case It::mech:
            ar::CopyText(out->label,ar::kTextMost,roomdialog::PartsRowName(u->body,it.row));out->steps=true;
            ar::CopyShown(out->value,ar::kTextMost,roomdialog::PartsValueName(u->vehicle,it.row));
            break;
        case It::crew:
            out->steps=true;
            if(p.field==0){
                ar::CopyText(out->label,ar::kTextMost,EDF_TR(L"主色"));
                roomdialog::CrewPrimaryName(model->menu.palette,u->crew,roomdialog::OwnDefault(*u),out->value,ar::kTextMost);
                out->chip=u->crew.set ? Argb(u->crew.look.primary) : 0;
            } else {
                ar::CopyText(out->label,ar::kTextMost,EDF_TR(L"副色"));
                const std::int32_t c=u->crew.set ? u->crew.look.secondary : kStockColour;
                if(u->crew.set)roomdialog::ColourName(model->menu.palette,c,out->value,ar::kTextMost);
                else roomdialog::CrewPrimaryName(model->menu.palette,u->crew,roomdialog::OwnDefault(*u),out->value,ar::kTextMost);   // the default's too
                out->chip=Argb(c);
            }
            break;
        default:break;
        }
    }
    // The key a pylon's store fires with is shown, not stepped (docs/notes/multi-weapon-keys.md: a jet's stores cycle with its
    // main weapon; a tank's extra rounds ride its main gun's control, src/payload.cpp).
    bool Step(const ar::Pos& p,int delta) noexcept {
        const rm::Unit* u0=UnitAt(p.row);
        if(!u0)return false;
        const ItemRef it=ItemOf(*u0,p.item);
        int field=0;
        switch(it.kind){
        case It::gun:if(!rm::IsTank(*u0))return false;break;
        case It::pylon:if(p.field>1)return false;field=p.field;break;
        case It::mech:break;
        case It::crew:field=p.field==1 ? 1 : 0;break;
        default:return false;
        }
        rm::Unit* u=Aim(p.row,it.row,field);
        return rm::detail::Change(model->menu,*u,delta)==rm::Act::changed;
    }
    bool Activate(const ar::Pos& p) noexcept {
        const rm::Unit* u0=UnitAt(p.row);
        if(!u0)return false;
        const ItemRef it=ItemOf(*u0,p.item);
        rm::Unit* u=Aim(p.row,it.row,0);
        switch(it.kind){
        case It::pylon:return p.field==3 && rm::detail::RemovePylon(model->menu,*u)==rm::Act::changed;
        case It::addPylon:return rm::detail::AddPylon(model->menu,*u)==rm::Act::changed;
        case It::reset:
            if(!CanReset(*u))return false;
            return rm::ResetUnit(model->menu,*u)==rm::Act::changed;
        default:return false;
        }
    }
    // 恢复默认 has something to do: the loadout is not the body's default, the crew wears its own colours.
    static bool CanReset(const rm::Unit& u) noexcept {
        return (!rm::IsCrewUnit(u) && (!rm::AtDefault(u) || u.refused)) || u.crew.set;
    }
    // Everything item `p` may hold, in table order: every part that fits its slot (one above the build's request with the
    // request it moves to, one no request the player has allows not usable), every store the body takes within its weight.
    void Choices(const ar::Pos& p,std::vector<Choice>* out) const {
        out->clear();
        const rm::Unit* u=UnitAt(p.row);
        if(!u)return;
        const ItemRef it=ItemOf(*u,p.item);
        if(it.kind==It::gun && rm::IsTank(*u)){
            for(int g=0;g<2;++g){
                Choice c;
                c.value=g;c.current=u->vehicle.apGun==(g==1);
                ar::CopyText(c.name,ar::kTextMost,hudtext::Tr(g ? Tx::roomGunAp : Tx::roomGunHe));
                out->push_back(c);
            }
        }else if(it.kind==It::pylon){
            const int i=it.row-1;
            std::uint8_t allowed[kLoadStoreCount];
            const int n=rm::AllowedStores(*u,allowed);
            for(int k=0;k<n;++k){
                Choice c;
                c.value=allowed[k];c.current=allowed[k]==u->vehicle.store[i];
                ar::CopyText(c.name,ar::kTextMost,roomdialog::StoreName(allowed[k]));
                const int most=rm::MostRoundsFitting(*u,i,allowed[k]);
                c.usable=most>=0;
                if(!c.usable)ar::CopyText(c.note,ar::kTextMost,EDF_TR(L"超重"));
                else if(!rm::IsTank(*u))detail::Put(c.note,EDF_TR(L"最多 %d"),kRoundCounts[most]);
                out->push_back(c);
            }
        }else if(it.kind==It::mech){
            int values[rm::kPartsValuesMost];
            const int n=rm::PartsRowFitting(u->vehicle,it.row,values),now=rm::PartsRowValue(u->vehicle,it.row);
            const int request=rm::PartsRequest(u->vehicle);
            VehicleLoadout own=u->vehicle;   // the row as it comes: named by the part it is, that part not listed twice
            const int comes=n>0 && values[0]==-1 && rm::SetPart(own,it.row,-1,-1) ? rm::PartsShownValue(own,it.row) : -1;
            for(int k=0;k<n;++k){
                if(values[k]>=0 && values[k]==comes)continue;
                Choice c;
                c.value=values[k];c.current=values[k]==now || (c.value<0 && comes>=0 && now==comes);
                if(it.row==rm::kPartsRowRequest){
                    CopyLabel(c.name,u->body,it.row,c.value);
                    c.usable=c.current || Has(u->body,c.value);
                    if(!c.usable)ar::CopyText(c.note,ar::kTextMost,EDF_TR(L"未持有"));
                }else if(c.value<0){
                    ar::CopyShown(c.name,ar::kTextMost,roomdialog::PartsValueName(own,it.row));
                    if(comes>=0)ar::CopyText(c.note,ar::kTextMost,EDF_TR(L"原装"));
                }
                else{
                    CopyLabel(c.name,u->body,it.row,c.value);
                    const int level=rm::PartLevel(u->body,it.row,c.value);
                    if(level>rm::RequestLevel(u->body,request)){
                        const int to=rm::RequestFor(u->body,level,[&](int r) noexcept { return Has(u->body,r); });
                        const int least=to>=0 ? to : rm::RequestFor(u->body,level,[](int) noexcept { return true; });
                        c.request=to;c.usable=to>=0;
                        wchar_t name[ar::kTextMost]{};
                        CopyLabel(name,u->body,rm::kPartsRowRequest,least);
                        detail::Put(c.note,to>=0 ? EDF_TR(L"模板换成 %ls") : EDF_TR(L"需要持有 %ls"),name);
                    }
                }
                out->push_back(c);
            }
        }
    }
    // Item `p` set to choice `c`.
    bool Pick(const ar::Pos& p,const Choice& c) noexcept {
        rm::Unit* u=UnitAt(p.row);
        if(!u || !c.usable || c.current)return false;
        const ItemRef it=ItemOf(*u,p.item);
        switch(it.kind){
        case It::gun:if(!rm::IsTank(*u))return false;u->vehicle.apGun=c.value==1;return true;
        case It::pylon:{
            const int i=it.row-1;
            const auto store=static_cast<std::uint8_t>(c.value);
            const int most=rm::MostRoundsFitting(*u,i,store);
            if(most<0)return false;
            u->vehicle.store[i]=store;
            if(!rm::PylonFits(*u,i,store,u->vehicle.rounds[i]))u->vehicle.rounds[i]=static_cast<std::uint8_t>(most);
            return true;
        }
        case It::mech:return rm::SetPart(u->vehicle,it.row,c.value,c.request);
        default:return false;
        }
    }
    bool DuplicatePylon(const ar::Pos& p) noexcept {
        rm::Unit* u=UnitAt(p.row);
        if(!u)return false;
        const ItemRef it=ItemOf(*u,p.item);
        return it.kind==It::pylon && rm::detail::DuplicatePylon(*u,it.row-1)==rm::Act::changed;
    }
    bool DeletePylon(const ar::Pos& p) noexcept {
        const rm::Unit* u0=UnitAt(p.row);
        if(!u0)return false;
        const ItemRef it=ItemOf(*u0,p.item);
        if(it.kind!=It::pylon)return false;
        rm::Unit* u=Aim(p.row,it.row,0);
        return rm::detail::RemovePylon(model->menu,*u)==rm::Act::changed;
    }
    bool SetCrewColour(const ar::Pos& p,bool primary,std::int32_t colour) noexcept {
        rm::Unit* u=UnitAt(p.row);
        if(!u || !u->hasCrew)return false;
        u->crew.set=true;
        std::int32_t& dst=primary ? u->crew.look.primary : u->crew.look.secondary;
        if(dst==colour)return false;
        dst=colour;
        return true;
    }
    // True when an edited vehicle loadout's variant .SGO is not yet generated while its base 3D model is available.
    // Ground vehicles / crawlers composite their hull + turret/weapons at runtime from static install-time parts,
    // so editing them never waits for offline model generation.
    bool ModelPending(const ar::Pos& p) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        if(!u)return false;
        const ItemRef it=ItemOf(*u,p.item);
        if(it.kind==It::crew || IsGroundBody(u->body))return false;
        bool there=false;
        return VehicleModelOf(model->env,*u,nullptr,&there) && !there && u->vehicle.On();
    }
    // A crew's soldier, or the vehicle as its loadout makes it: if an edited variant's .SGO is not yet generated, fall
    // back to the base vehicle model (never blacking out the 3D viewport) so the user keeps rotating while building.
    bool PreviewOf(const ar::Pos& p,rp::PreviewSpec* out) const noexcept {
        const rm::Unit* u=UnitAt(p.row);
        if(!u)return false;
        const ItemRef it=ItemOf(*u,p.item);
        if(it.kind==It::crew){if(out)*out=roomui::CrewPreview(model->menu,*u,model->env.kinds);return true;}
        rp::PreviewSpec spec{};
        bool there=false;
        if(!VehicleModelOf(model->env,*u,&spec,&there))return false;
        if(there){if(out)*out=spec;return true;}
        // Fallback to base vehicle model when variant file isn't generated yet
        if(spec.load.On()){
            rp::PreviewSpec base=spec;
            base.load=VehicleLoadout{};
            wchar_t file[96]{};
            if(roompreview::VehicleFileOf(base.body,base.load,false,file,sizeof(file)/sizeof(file[0])) &&
               (!model->env.fileThere || model->env.fileThere(file))){
                if(out)*out=base;
                return true;
            }
        }
        return false;
    }
private:
    bool Has(VehicleBody body,int request) const noexcept { return !model->env.hasRequest || model->env.hasRequest(body,request); }
    static void CopyLabel(wchar_t* out,VehicleBody body,int row,int value) noexcept {
        const wchar_t* s=rm::PartsValueLabel(body,row,value,static_cast<int>(hudtext::InUse()));
        ar::CopyShown(out,ar::kTextMost,s ? s : L"?");
    }
};

}  // namespace crew::supportpages
