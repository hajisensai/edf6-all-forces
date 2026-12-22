// 「共享唱片」的来源列表（src/look_source.h 的 SourcePicker）离线测试：假的来源。列表没好 / 为空 / 选中 / 已停止发声 /
// 换了一份列表 / 返回。按键和鼠标：armory_walk_test 的 look-source。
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
constexpr skin::Rect kArea=ui::kDetail;
enum { kId=10,kBackId=99 };
struct Rig {
    Fake fake;
    SourcePicker picker;
    focus::Spots Spots() { focus::Spots s;picker.Spots(&s,kArea,kId,kBackId,0);return s; }
    bool Says(const wchar_t* s) {
        static Layer b;
        b=Layer{};
        picker.Build(b,kArea,focus::Focus{},kId,kBackId);
        for(int i=0;i<b.nt;++i)if(!std::wcscmp(b.texts[i].s,s))return true;
        return false;
    }
};
}  // namespace

int main() {
    i18n::Use(i18n::kSource);
    using hudtext::Tr;
    using hudtext::Tx;
    {
        Rig r;
        r.picker.Open(&r.fake);
        Check(r.picker.Follow()<0 && r.picker.Up() && r.Says(Tr(Tx::discPickWait)) && r.Spots().n==1,"the list is on its way: only the way back");
        r.fake.list.serial=1;
        Check(r.picker.Follow()<0 && r.Says(Tr(Tx::discPickNone)) && r.Spots().n==1,"nothing sounds");
        r.fake.Add(L"Fushi");r.fake.Add(L"Spotify");r.fake.Add(L"Chrome");
        Check(r.picker.Follow()==0 && r.picker.Follow()<0,"it came: the focus to its first, once");
        Check(r.Says(L"Fushi") && r.Says(L"Chrome") && r.fake.shared<0 && r.Spots().n==4,"shown, not shared by being shown");
        r.fake.list.apps[2].live=false;
        r.picker.Follow();
        Check(!r.picker.Use(2) && r.picker.Up() && r.fake.shared<0 && r.Says(Tr(Tx::discPickSilent)),"one that stopped is not picked");
        Check(!r.picker.Use(3) && !r.picker.Use(-1),"nor one that is not there");
        r.fake.list.serial=2;
        Check(!r.picker.Use(1) && r.fake.shared<0,"nor one of an older list");
        r.picker.Follow();
        Check(r.picker.Use(1) && !r.picker.Up() && r.fake.shared==1,"picked: closed");
        r.picker.Open(&r.fake);
        Check(r.picker.Follow()==1,"opens on the current source");
        r.picker.Close();
        Check(!r.picker.Up() && r.fake.shared==1,"back changes nothing");
    }
    {
        Rig r;
        r.fake.list.serial=4;
        for(int i=0;i<disc_source::kMostApps;++i){wchar_t name[16];swprintf_s(name,L"app %d",i);r.fake.Add(name);}
        r.picker.Open(&r.fake);
        r.picker.Follow();
        const focus::Spots all=r.Spots();
        for(int i=0;i<all.n;++i){
            const skin::Rect& a=all.s[i].r;
            Check(a.x1<=kArea.x1 && a.y1<=kArea.y1+0.5f && a.H()>=ui::kHit,"a full list fits the panel");
            for(int k=0;k<i;++k)Check(a.x0>=all.s[k].r.x1 || a.x1<=all.s[k].r.x0 || a.y0>=all.s[k].r.y1 || a.y1<=all.s[k].r.y0,"apart");
        }
    }
    std::printf("look_source: %d failures\n",failures);
    return failures ? 1 : 0;
}
