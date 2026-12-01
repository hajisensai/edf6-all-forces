// The load probe's buckets, the slowest loads and the shader cache keys' parts (src/loadtime_logic.h).
#include "loadtime_logic.h"
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>

namespace {
int failures=0;
void Expect(bool ok,const char* what) {
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
using namespace crew::loadtime;

std::string Ext(const wchar_t* path) {
    char out[kExtChars];
    ExtensionOf(path,std::wcslen(path),out);
    return out;
}

void Extensions() {
    Expect(Ext(L"app:/Object/E601_MARTIAN.mrab")=="MRAB","the extension upper cased");
    Expect(Ext(L"app:/sound/se.awb")=="AWB","a short one");
    Expect(Ext(L"app:/a.b/NOEXT")=="-","a dot in a directory is no extension");
    Expect(Ext(L"NOEXT")=="-","no dot: '-'");
    Expect(Ext(L"x.")=="-","a trailing dot: '-'");
    Expect(Ext(L"x.ABCDEFGHIJ")=="ABCDEFG","at most 7 characters");
    Expect(Ext(L"a\\b.c\\file.sgo")=="SGO","backslashes are separators too");
}

void BucketsByKind() {
    Buckets b;
    b.Add("MRAB",10);b.Add("MRAB",5);b.Add("SGO",3);
    Expect(b.used==2 && b.kinds[0].n==2 && b.kinds[0].ticks==15 && b.kinds[1].n==1,"one bucket a kind");
    char name[8];
    for(int i=0;i<30;++i){std::snprintf(name,sizeof(name),"K%d",i);b.Add(name,1);}
    Expect(b.used==kBuckets,"at most kBuckets kinds");
    Expect(!std::strcmp(b.kinds[kBuckets].ext,"other") && b.kinds[kBuckets].n==32-kBuckets,"the rest in other");
    Expect(b.Count()==33 && b.Ticks()==18+30,"the totals over every bucket");
    Buckets c;
    c.Add("ABCDEFGHIJK",1);   // longer than an extension can be: cut, terminated
    Expect(std::strlen(c.kinds[0].ext)==kExtChars-1,"a long name is cut and terminated");
}

void SlowestFirst() {
    Slowest s;
    const wchar_t* names[]={L"a",L"b",L"c",L"d",L"e",L"f",L"g"};
    const std::uint64_t ticks[]={5,9,1,7,3,8,2};
    for(int i=0;i<7;++i)s.Add(ticks[i],names[i],1);
    Expect(s.top[0].ticks==9 && !std::wcscmp(s.top[0].path,L"b"),"the slowest first");
    Expect(s.top[1].ticks==8 && s.top[2].ticks==7 && s.top[3].ticks==5 && s.top[4].ticks==3,"five kept, in order");
    std::wstring longPath(300,L'x');
    longPath+=L"END.MRAB";
    s.Add(100,longPath.c_str(),longPath.size());
    const std::wstring kept=s.top[0].path;
    Expect(kept.size()==kSlowPath-1 && kept.substr(kept.size()-8)==L"END.MRAB","a long path keeps its tail");
}

void LayoutNames() {
    // two meshes' copies of the same names at different addresses: one key; another name: another
    char posA[]="POSITION",posB[]="POSITION",normal[]="NORMAL";
    ElementDesc a[2]{},b[2]{},out1[kMaxElements],out2[kMaxElements];
    a[0].name=reinterpret_cast<std::uintptr_t>(posA);a[0].format=6;
    b[0].name=reinterpret_cast<std::uintptr_t>(posB);b[0].format=6;
    a[1].name=reinterpret_cast<std::uintptr_t>(normal);a[1].offset=12;
    b[1]=a[1];
    Expect(NormaliseElements(a,2,out1) && NormaliseElements(b,2,out2),"two elements normalised");
    Expect(!std::memcmp(out1,out2,sizeof(ElementDesc)*2),"the same names at other addresses: the same bytes");
    Expect(out1[0].name!=out1[1].name,"other names: other hashes");
    Expect(out1[0].format==6 && out1[1].offset==12,"the rest copied as it was");
    Expect(!NormaliseElements(a,kMaxElements+1,out1),"more elements than D3D11 takes: refused");
    Expect(NameHash("")!=0 && NameHash(nullptr)!=0,"a hash is never a null pointer");
    char longName[200];
    std::memset(longName,'A',sizeof(longName)-1);longName[sizeof(longName)-1]=0;
    char cut[kMaxNameChars+1];
    std::memset(cut,'A',kMaxNameChars);cut[kMaxNameChars]=0;
    Expect(NameHash(longName)==NameHash(cut),"a name is read to kMaxNameChars at most");
}

void KeysAndDuplicates() {
    unsigned char shader[kShaderEntry*3]{},layout[kLayoutEntry*2]{};
    const std::uint32_t h=0x1234;const std::uint64_t size=0x400;
    for(int i=0;i<3;++i) {
        std::memcpy(shader+i*kShaderEntry+kEntryKey,&h,4);
        std::memcpy(shader+i*kShaderEntry+kEntryKey+8,&size,8);
    }
    // the garbage dword (+4 of the key) differs: still the same key's fields
    shader[kShaderEntry+kEntryKey+4]=0x77;
    shader[2*kShaderEntry+kEntryKey]=0x35;   // another hash
    std::vector<KeyFields> keys{ShaderFields(shader),ShaderFields(shader+kShaderEntry),ShaderFields(shader+2*kShaderEntry)};
    Expect(Duplicates(keys)==1,"a second entry of one bytecode is a duplicate, the garbage dword aside");
    const std::uint32_t h2=0x99;const std::uint64_t count=3;
    for(int i=0;i<2;++i) {
        std::memcpy(layout+i*kLayoutEntry+kEntryKey,&h,4);
        std::memcpy(layout+i*kLayoutEntry+kEntryKey+8,&size,8);
        std::memcpy(layout+i*kLayoutEntry+kEntryKey+0x18,&count,8);
    }
    std::memcpy(layout+kEntryKey+0x10,&h2,4);
    std::vector<KeyFields> two{LayoutFields(layout),LayoutFields(layout+kLayoutEntry)};
    Expect(two[0].hash2==h2 && two[0].count==3 && Duplicates(two)==0,"the layout's elements' hash tells two layouts apart");
    std::vector<KeyFields> none;
    Expect(Duplicates(none)==0,"no entries, no duplicates");
}

void FirstSeconds() {
    FirstFrames f;
    for(const double ms:{16.0,40.0,60.0,120.0,16.0})f.Add(ms);
    Expect(f.frames==5 && f.over50==2 && f.over100==1 && f.worst==120.0,"the frames over 50 and 100 ms, the worst");
}
}  // namespace

int main() {
    Extensions();
    BucketsByKind();
    SlowestFirst();
    LayoutNames();
    KeysAndDuplicates();
    FirstSeconds();
    if(failures){std::printf("%d failed\n",failures);return 1;}
    std::printf("loadtime: all passed\n");
    return 0;
}
