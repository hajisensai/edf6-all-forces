// 「共享唱片」的来源列表（src/look_source.h 的 SourcePicker）离线测试：假的来源。列表没好 / 为空 / 选中 / 已停止发声 /
// 换了一份列表 / 返回，以及按键和鼠标。
#include "../src/look_source.h"
#include "../src/i18n_lang.h"
#include <cstdio>
#include <cwchar>

namespace {
int failures=0;
void Check(bool ok,const char* why) { if(!ok){std::printf("FAIL %s\n",why);++failures;} }
using namespace crew;
using namespace crew::armory;
using look::SourcePicker;

struct Fake final : look::Sources {
    disc_source::List list;
    int shared=-1;
    void Add(const wchar_t* name,bool live=true) { auto& a=list.apps[list.count++];wcscpy_s(a.name,name);a.live=live; }
    void Watch(disc_source::List* out) noexcept override { *out=list; }
    bool Share(unsigned serial,int app) noexcept override {
        if(serial!=list.serial || !list.apps[app].live)return false;
        shared=app;list.chosen=app;return true;
    }
    void Name(wchar_t (&out)[disc_source::kNameChars]) const noexcept override { wcscpy_s(out,shared<0 ? L"" : list.apps[shared].name); }
};
constexpr skin::Rect kArea{1016,136,1872,996};
struct Rig {
    Fake fake;
    SourcePicker picker;
    Input in;
    void Tap(int key=-1) { bool press[kKeyCount]{};if(key>=0)press[key]=true;picker.Frame(in,press,kArea); }
    bool Says(const wchar_t* s) {
        static Layer b;
        b=Layer{};
        picker.Build(b,kArea);
        for(int i=0;i<b.nt;++i)if(!std::wcscmp(b.texts[i].s,s))return true;
        return false;
    }
};
}  // namespace

int main() {
    using hudtext::Tr;
    using hudtext::Tx;
    {
        Rig r;
        r.picker.Open(&r.fake);
        r.Tap(kConfirm);
        Check(r.picker.Up() && r.fake.shared<0 && r.Says(Tr(Tx::discPickWait)),"the list is on its way: nothing to pick");
        r.fake.list.serial=1;
        r.Tap(kConfirm);
        Check(r.picker.Up() && r.fake.shared<0 && r.Says(Tr(Tx::discPickNone)),"nothing sounds");
        uichrome::Key keys[4];
        Check(r.picker.Hints(L"a",L"b",L"c",keys,4)==1,"only back in an empty list");
        r.fake.Add(L"Fushi");r.fake.Add(L"Spotify");r.fake.Add(L"Chrome");
        r.Tap();
        Check(r.Says(L"Fushi") && r.Says(L"Chrome") && r.fake.shared<0,"shown, not shared by being shown");
        Check(r.picker.Hints(L"a",L"b",L"c",keys,4)==3,"hints");
        r.Tap(kDown);
        Check(r.picker.At()==2,"down a row");
        r.Tap(kRight);
        Check(r.picker.At()==2,"stays inside");
        r.fake.list.apps[2].live=false;
        r.Tap(kConfirm);
        Check(r.picker.Up() && r.fake.shared<0 && r.Says(Tr(Tx::discPickSilent)),"one that stopped is not picked");
        r.Tap(kUp);r.Tap(kRight);r.Tap(kConfirm);
        Check(!r.picker.Up() && r.fake.shared==1,"picked");
        r.picker.Open(&r.fake);
        r.Tap();
        Check(r.picker.At()==1,"opens on the current source");
        r.Tap(kCancel);
        Check(!r.picker.Up() && r.fake.shared==1,"back changes nothing");
    }
    {
        Rig r;
        r.fake.list.serial=4;
        for(int i=0;i<disc_source::kMostApps;++i){wchar_t name[16];swprintf_s(name,L"app %d",i);r.fake.Add(name);}
        r.picker.Open(&r.fake);
        const skin::Rect last=SourcePicker::Tile(kArea,disc_source::kMostApps-1);
        Check(last.x1<=kArea.x1 && last.y1<=kArea.y1,"a full list fits the panel");
        r.in.pointer=true;r.in.x=(last.x0+last.x1)/2;r.in.y=(last.y0+last.y1)/2;
        r.Tap();
        Check(r.picker.At()==15 && r.fake.shared<0,"the pointer moves the cursor only");
        r.Tap(kMouseLeft);
        Check(!r.picker.Up() && r.fake.shared==15,"a click picks");
        r.picker.Open(&r.fake);
        r.in.x=100;r.in.y=300;
        r.Tap(kMouseLeft);
        Check(r.picker.Up() && r.fake.shared==15,"a click beside it does nothing");
        r.Tap(kMouseRight);
        Check(!r.picker.Up(),"the right button goes back");
    }
    std::printf("look_source: %d failures\n",failures);
    return failures ? 1 : 0;
}
