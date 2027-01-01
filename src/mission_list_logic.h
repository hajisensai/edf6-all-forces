#pragma once
// The world map's mission list (docs/plans/plan-2026-11-28-armory-redesign.md §2 选关, the design board Map.dc.html): the left
// column is the select's main control. The stock display list (HUiHQMissionSelect +0x798, one entry a mission in list
// order) cut into chapters of kChapterSize, a chapter's missions shown in three sections (已通关 / 接下来 / 未开放),
// filtered by not cleared, and searched by mission and place name as the player types. ↑↓ walk the rows
// (on past a chapter's end into the next one), LB / RB step the chapters; the map pans to the row's place.
// Pure logic: no game memory, no drawing (worldmap.cpp draws and feeds it); tests/worldmap_test.cpp checks it offline.

#include "ui_chrome_logic.h"
#include <cstdint>
#include <cwchar>

namespace worldmap::list {

// The top bar's filters (全部 / 未通关). A display list is one mission pack's (the current mode's: docs/re/mission-list-re.md),
// so the packs are not filters: the 任务包 menu beside them switches the mode (pack_switch.cpp AskMissionPack).
enum class Filter : std::uint8_t { all, open };
inline constexpr int kFilterCount=2;

// The list's three sections from the stock state (+0x798 entry +8: 0 cleared, 1 open, 2 open branch, 3 shown locked).
// Ordered with Next (接下来) FIRST so the player's next playable mission sits immediately at the top.
enum class Section : std::uint8_t { next, cleared, locked };
inline constexpr int kSectionCount=3;
inline Section SectionOf(int state) noexcept {
    return state==1 || state==2 ? Section::next : state==0 ? Section::cleared : Section::locked;
}

// One display list entry as the list sees it: its state, title (the stock title; the not-open text for a locked row, no
// spoiler) and place name (null: not on the map).
struct Item { int state; const wchar_t* title; const wchar_t* place; };

inline bool PassesFilter(const Item& it,Filter f) noexcept {
    switch(f) {
    case Filter::all: return true;
    case Filter::open: return it.state!=0;
    }
    return false;
}

// Case blind for Latin (half and full width); everything else as typed.
inline wchar_t Fold(wchar_t c) noexcept {
    if(c>=0xFF01 && c<=0xFF5E)c=static_cast<wchar_t>(c-0xFF01+0x21);
    if(c>=L'A' && c<=L'Z')c=static_cast<wchar_t>(c-L'A'+L'a');
    return c;
}
inline bool Contains(const wchar_t* hay,const wchar_t* needle) noexcept {
    if(!needle || !*needle)return true;
    if(!hay)return false;
    for(;*hay;++hay) {
        const wchar_t* h=hay;
        const wchar_t* n=needle;
        while(*h && *n && Fold(*h)==Fold(*n)){++h;++n;}
        if(!*n)return true;
    }
    return false;
}
inline bool Matches(const Item& it,Filter f,const wchar_t* search) noexcept {
    return PassesFilter(it,f) && (!search || !*search || Contains(it.title,search) || Contains(it.place,search));
}
// A filter with nothing in this list (未通关 with every mission cleared) is drawn dim and not chosen.
inline bool FilterHasAny(const Item* items,int n,Filter f) noexcept {
    for(int i=0;i<n;++i)if(PassesFilter(items[i],f))return true;
    return false;
}

// Chapters: the list order in runs of kChapterSize (the data has no chapters of its own).
inline constexpr int kChapterSize=10;
inline int ChapterCount(int n) noexcept { return n>0 ? (n+kChapterSize-1)/kChapterSize : 0; }
inline int ChapterOf(int entry) noexcept { return entry>=0 ? entry/kChapterSize : -1; }

// What the list shows: a section heading or a mission row. Searching shows every chapter's matches at once.
struct Line { bool heading; Section section; int entry; };
struct Query { Filter filter=Filter::all; const wchar_t* search=nullptr; int chapter=0; };
inline bool Searching(const Query& q) noexcept { return q.search && *q.search; }
inline bool InQuery(const Item* items,int n,const Query& q,int entry) noexcept {
    if(entry<0 || entry>=n || !Matches(items[entry],q.filter,q.search))return false;
    return Searching(q) || ChapterOf(entry)==q.chapter;
}
// The lines in order: each section that has rows, its heading then its rows in list order. Returns the count.
inline int Build(const Item* items,int n,const Query& q,Line* out,int capacity) noexcept {
    int k=0;
    for(int s=0;s<kSectionCount;++s) {
        bool headed=false;
        for(int i=0;i<n;++i) {
            if(!InQuery(items,n,q,i) || static_cast<int>(SectionOf(items[i].state))!=s)continue;
            if(!headed){if(k<capacity)out[k]=Line{true,static_cast<Section>(s),-1};++k;headed=true;}
            if(k<capacity)out[k]=Line{false,static_cast<Section>(s),i};
            ++k;
        }
    }
    return k<capacity ? k : capacity;
}
inline int LineOf(const Line* lines,int count,int entry) noexcept {
    for(int i=0;i<count;++i)if(!lines[i].heading && lines[i].entry==entry)return i;
    return -1;
}
// Where a chapter is entered: its first 接下来 row, else its first row; -1 none.
inline int Landing(const Line* lines,int count) noexcept {
    int first=-1;
    for(int i=0;i<count;++i) {
        if(lines[i].heading)continue;
        if(lines[i].section==Section::next)return lines[i].entry;
        if(first<0)first=lines[i].entry;
    }
    return first;
}
inline bool ChapterHasRows(const Item* items,int n,Filter f,int chapter) noexcept {
    const int a=chapter*kChapterSize;
    for(int i=a;i<n && i<a+kChapterSize;++i)if(Matches(items[i],f,nullptr))return true;
    return false;
}
// The next chapter in dir with rows (LB / RB); `chapter` itself when there is none that way.
inline int StepChapter(const Item* items,int n,Filter f,int chapter,int dir) noexcept {
    const int chapters=ChapterCount(n);
    for(int c=chapter+dir;dir!=0 && c>=0 && c<chapters;c+=dir)if(ChapterHasRows(items,n,f,c))return c;
    return chapter;
}

// The list's cursor: the chapter shown and the chosen entry (-1 none, the list empty).
struct Cursor { int chapter=0; int entry=-1; };
inline constexpr int kMostLines=kChapterSize+kSectionCount;   // a chapter's lines; searching shows the whole list
// The cursor made valid for the query: the entry kept while shown, else the chapter's landing; an empty chapter left
// for the nearest one with rows (on, then back); nothing anywhere: entry -1.
inline Cursor Settle(const Item* items,int n,Filter f,const wchar_t* search,Cursor c,Line* scratch,int capacity) noexcept {
    Query q{f,search,c.chapter};
    if(Searching(q)) {
        const int count=Build(items,n,q,scratch,capacity);
        if(LineOf(scratch,count,c.entry)<0)c.entry=Landing(scratch,count);
        if(c.entry>=0)c.chapter=ChapterOf(c.entry);
        return c;
    }
    const int chapters=ChapterCount(n);
    if(c.chapter<0)c.chapter=0;
    if(c.chapter>=chapters)c.chapter=chapters>0 ? chapters-1 : 0;
    if(!ChapterHasRows(items,n,f,c.chapter)) {
        const int on=StepChapter(items,n,f,c.chapter,1);
        c.chapter=on!=c.chapter ? on : StepChapter(items,n,f,c.chapter,-1);
    }
    q.chapter=c.chapter;
    const int count=Build(items,n,q,scratch,capacity);
    if(LineOf(scratch,count,c.entry)<0)c.entry=Landing(scratch,count);
    return c;
}
// The cursor following an entry chosen elsewhere (the stock cursor: the opening one, the host's in a room, a pin
// clicked): its chapter shown. False when the query hides it (the caller clears the search / filter then).
inline bool Show(const Item* items,int n,Filter f,const wchar_t* search,int entry,Cursor& c) noexcept {
    if(entry<0 || entry>=n || !Matches(items[entry],f,search))return false;
    c.entry=entry;
    c.chapter=ChapterOf(entry);
    return true;
}
// ↑↓: the next row in dir; past the chapter's last (first) row the next (previous) chapter with rows, its first
// (last) row. Searching: stops at both ends.
inline Cursor Move(const Item* items,int n,Filter f,const wchar_t* search,Cursor c,int dir,Line* scratch,int capacity) noexcept {
    Query q{f,search,c.chapter};
    int count=Build(items,n,q,scratch,capacity);
    const int at=LineOf(scratch,count,c.entry);
    if(at<0){c.entry=Landing(scratch,count);return c;}
    for(int i=at+dir;i>=0 && i<count;i+=dir)
        if(!scratch[i].heading){c.entry=scratch[i].entry;return c;}
    if(Searching(q) || dir==0)return c;
    const int next=StepChapter(items,n,f,c.chapter,dir);
    if(next==c.chapter)return c;
    q.chapter=c.chapter=next;
    count=Build(items,n,q,scratch,capacity);
    for(int i=dir>0 ? 0 : count-1;i>=0 && i<count;i+=dir>0 ? 1 : -1)
        if(!scratch[i].heading){c.entry=scratch[i].entry;break;}
    return c;
}
// LB / RB: the chapter in dir with rows, landed on.
inline Cursor Chapter(const Item* items,int n,Filter f,Cursor c,int dir,Line* scratch,int capacity) noexcept {
    const int next=StepChapter(items,n,f,c.chapter,dir);
    if(next==c.chapter)return c;
    c.chapter=next;
    const int count=Build(items,n,Query{f,nullptr,next},scratch,capacity);
    c.entry=Landing(scratch,count);
    return c;
}

// Typing (WM_CHAR while the map has the input). With nothing typed the map's command letters stay commands (W A S D
// walk, Q E workspaces, R the current mission, Y the medals, F the buttons, [ ] the preset) and any other printable
// character starts a search; while the search box has the focus every printable character is typed (the arrows and the pad still walk). Backspace takes one back.
enum class Typed : std::uint8_t { ignore, append, erase, command };
inline bool CommandLetter(wchar_t c) noexcept {
    const wchar_t u=c>=L'a' && c<=L'z' ? static_cast<wchar_t>(c-L'a'+L'A') : c;
    return u==L'W' || u==L'A' || u==L'S' || u==L'D' || u==L'Q' || u==L'E' || u==L'R' ||
           u==L'Y' || u==L'F' || u==L'[' || u==L']';
}
inline Typed Classify(wchar_t c,bool searching) noexcept {
    if(c==0x08)return searching ? Typed::erase : Typed::ignore;
    if(c<0x20 || c==0x7F)return Typed::ignore;
    if(!searching && (c==L' ' || CommandLetter(c)))return Typed::command;
    return Typed::append;
}
inline constexpr int kSearchMost=24;   // characters (the search box's width)
inline bool Apply(wchar_t* search,int capacity,wchar_t c,Typed t) noexcept {
    int len=0;
    while(len<capacity && search[len])++len;
    if(t==Typed::erase){if(len==0)return false;search[len-1]=0;return true;}
    if(t!=Typed::append || len+1>=capacity || len>=kSearchMost)return false;
    search[len]=c;
    search[len+1]=0;
    return true;
}

// Layout (1920 x 1080 design pixels, Map.dc.html). The top bar, the list on the left, the mission on the right, the
// key bar at the bottom; the map shows between the columns.
struct Box { float x0,y0,x1,y1; };
inline bool InBox(Box b,float x,float y) noexcept { return x>=b.x0 && x<b.x1 && y>=b.y0 && y<b.y1; }
// the bars: src/ui_chrome_logic.h (the same on every plugin page)
inline constexpr Box kTopBar{0.f,0.f,crew::uichrome::kWidth,crew::uichrome::Top(crew::uichrome::TopKind::map).height};
// The shell's tabs, where the loadout screen has them (armory_nav.h geo::kTopTab): 房间, 武器与外观, 支援, 地图.
inline constexpr int kShellTabs=5;
inline constexpr Box ShellTab(int i) noexcept {
    constexpr float x[kShellTabs][2]={{48.f,152.f},{156.f,362.f},{366.f,476.f},{480.f,574.f},{578.f,674.f}};
    return Box{x[i][0],14.f,x[i][1],66.f};
}
inline int ShellTabAt(float x,float y) noexcept {
    for(int i=0;i<kShellTabs;++i)if(InBox(ShellTab(i),x,y))return i;
    return -1;
}
// Completion % + Class/All-Class medal scope badge (clickable mirror of Y key)
inline constexpr Box kMedalToggle{680.f,19.f,990.f,61.f};
inline constexpr Box kListPanel{48.f,112.f,568.f,944.f};
inline constexpr Box kChapterPrev{kListPanel.x1-104.f,kListPanel.y0+12.f,kListPanel.x1-60.f,kListPanel.y0+52.f};
inline constexpr Box kChapterNext{kListPanel.x1-56.f,kListPanel.y0+12.f,kListPanel.x1-12.f,kListPanel.y0+52.f};
// All three stock window skins have a decorative left rail inside the unscaled edge.
// Keep the briefing and its interactive controls together in the stretchable centre.
inline constexpr auto kWindowEdge=crew::uiskin::GeometryOf(crew::uiskin::Piece::window,0);
inline constexpr Box kSidePanel{1528.f,112.f,1872.f,944.f};
inline constexpr Box kKeyBar{0.f,crew::uichrome::kFootTop,crew::uichrome::kWidth,crew::uichrome::kHeight};
inline constexpr Box kSearchBox{1562.f,19.f,1830.f,61.f};
inline constexpr Box kSearchClear{1834.f,19.f,1872.f,61.f};
inline constexpr float kChipW=106.f,kChipGap=10.f;
inline constexpr Box FilterChip(int i) noexcept {
    const float x1=kSearchBox.x0-16.f-static_cast<float>(kFilterCount-1-i)*(kChipW+kChipGap);
    return Box{x1-kChipW,19.f,x1,61.f};
}
inline int FilterAt(float x,float y) noexcept {
    for(int i=0;i<kFilterCount;++i)if(InBox(FilterChip(i),x,y))return i;
    return -1;
}
// The list's lines: under the chapter heading, above the hint at the bottom.
inline constexpr float kListHeader=64.f,kListFooter=64.f;
inline constexpr float kHeadingH=34.f,kRowH=62.f,kRowGap=6.f;
inline constexpr float kListTop=kListPanel.y0+kListHeader,kListBottom=kListPanel.y1-kListFooter;
inline float LineHeight(const Line& l) noexcept { return l.heading ? kHeadingH : kRowH; }
// The first line drawn: kept while the cursor's line is inside the window, else moved just enough (a row first in its
// section brings its heading along).
inline int Scroll(const Line* lines,int count,int cursorLine,int first,float height=kListBottom-kListTop) noexcept {
    if(count<=0)return 0;
    if(first<0)first=0;
    if(first>=count)first=count-1;
    if(cursorLine<0)return first;
    if(cursorLine<first)first=cursorLine;
    if(first==cursorLine && first>0 && lines[first-1].heading)--first;
    for(;;) {
        float y=0.f;
        for(int i=first;i<=cursorLine;++i)y+=LineHeight(lines[i]);
        if(y<=height || first>=cursorLine)break;
        ++first;
    }
    // the top filled when the window is past the end
    for(;;) {
        float y=0.f;
        for(int i=first;i<count;++i)y+=LineHeight(lines[i]);
        if(first==0 || y+LineHeight(lines[first-1])>height)break;
        --first;
    }
    return first;
}
inline float LineTop(const Line* lines,int first,int line) noexcept {
    float y=kListTop;
    for(int i=first;i<line;++i)y+=LineHeight(lines[i]);
    return y;
}
// The row whose line starts at `top`: what is drawn and what is clicked.
inline Box RowBox(float top) noexcept { return Box{kListPanel.x0+12.f,top,kListPanel.x1-12.f,top+kRowH-kRowGap}; }
// The row under the pointer (-1: none, or a heading).
inline int RowAt(const Line* lines,int count,int first,float x,float y) noexcept {
    float top=kListTop;
    for(int i=first;i<count;++i) {
        const float h=LineHeight(lines[i]);
        if(top+h>kListBottom)break;
        if(!lines[i].heading && InBox(RowBox(top),x,y))return i;
        top+=h;
    }
    return -1;
}
// The right column: the difficulty grid (three a row), the presets, the 出击 button.
inline constexpr float kSideX0=kSidePanel.x0+kWindowEdge.left,kSideX1=kSidePanel.x1-kWindowEdge.right;
inline constexpr float kDiffTop=420.f,kDiffH=48.f,kDiffGap=6.f;
inline constexpr int kDifficulties=5;
// The difficulties' names as the game shows them (the same in every language); out of range: empty.
inline const wchar_t* DifficultyName(int d) noexcept {
    static const wchar_t* const kName[kDifficulties]={L"EASY",L"NORMAL",L"HARD",L"HARDEST",L"INFERNO"};
    return d>=0 && d<kDifficulties ? kName[d] : L"";
}
inline constexpr Box DifficultyBox(int d) noexcept {
    const float w=(kSideX1-kSideX0-2.f*kDiffGap)/3.f;
    const float x=kSideX0+static_cast<float>(d%3)*(w+kDiffGap),y=kDiffTop+static_cast<float>(d/3)*(kDiffH+kDiffGap);
    return Box{x,y,x+w,y+kDiffH};
}
inline constexpr float kPresetTop=kDiffTop+2.f*(kDiffH+kDiffGap)+62.f,kPresetH=42.f,kPresetGap=6.f;
inline constexpr Box kUnbindPreset{kSideX1-88.f,kPresetTop-46.f,kSideX1,kPresetTop-6.f};
inline constexpr int kPresetRow=3;
inline constexpr Box PresetBox(int i) noexcept {
    const float w=(kSideX1-kSideX0-2.f*kPresetGap)/static_cast<float>(kPresetRow);
    const float x=kSideX0+static_cast<float>(i%kPresetRow)*(w+kPresetGap),y=kPresetTop+static_cast<float>(i/kPresetRow)*(kPresetH+kPresetGap);
    return Box{x,y,x+w,y+kPresetH};
}
inline constexpr Box kLaunchButton{kSideX0,kSidePanel.y1-kWindowEdge.bottom-64.f,kSideX1,kSidePanel.y1-kWindowEdge.bottom};
// The difficulties the stock dialog offers: five once GS+0x300 is set, else EASY to HARD (its constructor 0x885DE0
// clamps the focus to 2 and hides ButtonHardest when GS+0x300 is 0).
inline int DifficultyCount(bool allOpen) noexcept { return allOpen ? kDifficulties : 3; }
inline int StepDifficulty(int d,int dir,int count) noexcept {
    if(count<=0)return -1;
    if(d<0 || d>=count)return dir<0 ? count-1 : 0;
    const int next=d+dir;
    return next<0 ? 0 : next>=count ? count-1 : next;
}

// What the mouse is on (the pad's buttons too): the index a tab's, chip's, preset's, difficulty's or pack's own, an entry
// of a row or marker, the lead entry of a gathered marker. list / side / stack / away: a panel with no button there (away:
// outside the open pack menu). A click is a press and its release on the same spot.
enum class Spot : std::uint8_t { none, tab, medal, searchBox, searchClear, packChip, chip, chapterPrev, chapterNext, row,
    difficulty, unbind, preset, launch, stackRow, marker, gathered, map, list, side, stack, pack, away };
struct On { Spot spot=Spot::none; int index=0; };
inline bool Same(On a,On b) noexcept { return a.spot==b.spot && a.index==b.index; }
inline bool OnMap(On a) noexcept { return a.spot==Spot::marker || a.spot==Spot::gathered || a.spot==Spot::map; }
// The left button on the screen: pressed on a spot, a click when let go on it; on the map (a marker too) moved past
// kDragStart it drags the map instead.
inline constexpr float kDragStart=6.f;
struct Mouse {
    On pressed{};
    float x=0.f,y=0.f;   // the press; dragging: where the drag was last taken to
    bool held=false,dragging=false;
    // One frame: `down` now, `was` last frame (true: a press before this screen had the input). *dx, *dy: the map dragged
    // by. The spot clicked (none: nothing).
    On Step(bool down,bool was,On at,float px,float py,float* dx,float* dy) noexcept {
        *dx=*dy=0.f;
        if(down && !was){pressed=at;held=at.spot!=Spot::none;x=px;y=py;dragging=false;return {};}
        if(!down) {
            const On hit=held && !dragging && Same(at,pressed) ? pressed : On{};
            *this=Mouse{};
            return hit;
        }
        if(!held || !OnMap(pressed))return {};
        const float mx=px-x,my=py-y;
        if(!dragging && mx*mx+my*my<kDragStart*kDragStart)return {};
        dragging=true;*dx=mx;*dy=my;x=px;y=py;
        return {};
    }
};

// The camera's target: the row's place centred between the columns.
inline constexpr float kFocusX=(kListPanel.x1+kSidePanel.x0)/2.f,kFocusY=(kListPanel.y0+kListPanel.y1)/2.f;
// Where the map is seen and taken (drag, wheel, pins): between the columns, under the top bar, over the key bar.
inline constexpr Box kMapArea{kListPanel.x1,kTopBar.y1,kSidePanel.x0,kKeyBar.y0};

// The 任务包 chip left of the filters (the current pack's name) and its menu under it: the offline story packs the
// player has (pack_switch.cpp MissionPacks), one a row; at most kPackRows (more scroll to the cursor's).
inline constexpr float kPackChipW=300.f;
inline constexpr Box kPackChip{FilterChip(0).x0-18.f-kPackChipW,19.f,FilterChip(0).x0-18.f,61.f};
inline constexpr float kPackMenuW=440.f,kPackRowH=44.f,kPackMenuPad=8.f;
inline constexpr int kPackRows=12;
inline constexpr Box PackMenuBox(int rows) noexcept {
    const int shown=rows<0 ? 0 : rows>kPackRows ? kPackRows : rows;
    return Box{kPackChip.x1-kPackMenuW,kPackChip.y1+8.f,kPackChip.x1,
               kPackChip.y1+8.f+2.f*kPackMenuPad+kPackRowH*static_cast<float>(shown)};
}
inline constexpr float PackRowTop(Box b,int row) noexcept { return b.y0+kPackMenuPad+kPackRowH*static_cast<float>(row); }
inline constexpr Box PackRowBox(Box b,int row) noexcept {
    return Box{b.x0+4.f,PackRowTop(b,row),b.x1-4.f,PackRowTop(b,row)+kPackRowH-2.f};
}
// The menu's row under the pointer (of `rows` shown), -1 none.
inline int PackRowAt(Box b,int rows,float x,float y) noexcept {
    if(rows>kPackRows)rows=kPackRows;
    for(int r=0;r<rows;++r)if(InBox(PackRowBox(b,r),x,y))return r;
    return -1;
}
// The first row shown so the cursor's is in view.
inline int PackFirst(int cursor,int count) noexcept {
    if(count<=kPackRows || cursor<kPackRows)return 0;
    const int first=cursor-(kPackRows-1);
    return first>count-kPackRows ? count-kPackRows : first;
}
// ↑↓ in the menu: stops at both ends.
inline int StepPack(int cursor,int dir,int count) noexcept {
    if(count<=0)return -1;
    const int next=cursor+dir;
    return next<0 ? 0 : next>=count ? count-1 : next;
}

// The briefing's lines, broken by an estimate of the drawn width (a CJK / kana character a full em, anything else
// kLatinEm of one; the label shrinks what still runs over): at its own line breaks, else before the character that
// would pass maxW (a Latin line at its last space). Up to `most` lines (start, length); *more: text left over.
inline constexpr float kLatinEm=0.56f;
inline float CharWidth(wchar_t c,float size) noexcept {
    const bool wide=(c>=0x2E80 && c<=0xA4CF) || (c>=0xAC00 && c<=0xD7A3) || (c>=0xF900 && c<=0xFAFF) || (c>=0xFE30 && c<=0xFE4F) ||
                    (c>=0xFF00 && c<=0xFF60) || (c>=0xFFE0 && c<=0xFFE6);
    return wide ? size : size*kLatinEm;
}
inline int Wrap(const wchar_t* text,float maxW,float size,int* start,int* length,int most,bool* more) noexcept {
    *more=false;
    if(!text || most<=0)return 0;
    int k=0,i=0;
    while(text[i]) {
        while(text[i]==L'\r' || text[i]==L'\n' || (k>0 && text[i]==L' '))++i;   // (a new line starts on a character)
        if(!text[i])break;
        if(k==most){*more=true;break;}
        const int a=i;
        int space=-1;
        float w=0.f;
        while(text[i] && text[i]!=L'\n' && text[i]!=L'\r') {
            const float cw=CharWidth(text[i],size);
            if(w+cw>maxW && i>a) {
                if(space>a && CharWidth(text[i],size)<size)i=space;   // a Latin word: broken at its space
                break;
            }
            if(text[i]==L' ')space=i;
            w+=cw;
            ++i;
        }
        start[k]=a;
        length[k]=i-a;
        ++k;
    }
    return k;
}

}  // namespace worldmap::list
