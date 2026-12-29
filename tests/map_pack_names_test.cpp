// The map packs' indexes read by the plugin's own reader (src/map_pack_names.h).
//   map_pack_names_test                    the reader's rules
//   map_pack_names_test INDEX [INDEX ...]  those files, each a pack; prints the names the voxel buildings ask for, each as
//                                          "<name as asked>\t<the pack that answers it, or ->"; exit 1 when one has none
// The second is run on what the generators really write (tests/voxel_fracture_pack_test.py).
#include "map_pack_names.h"
#include "voxel_render.h"
#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>

using crew::mappacks::Kind;
using crew::mappacks::Names;
static int failures=0,checks=0;
#define CHECK(c) do { ++checks;if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

static void Rules() {
    Names names;
    int told=0;
    const auto said=[&](const wchar_t* name,int whose) { ++told;CHECK(std::wstring(name)==L"a.mdb" && whose==0); };
    const std::string head="EDF6 map pack index 1\n";
    CHECK(Names::IsIndex(head) && Names::IsIndex(head+"mb\ta.mdb\n"));
    CHECK(!Names::IsIndex("EDF6 map pack index 1") && !Names::IsIndex("EDF6 map pack index 10\n") && !Names::IsIndex("") && !Names::IsIndex("POOL"));
    Names::Taken t=names.Take(head+"mb\tA.mdb\nmb\tb.mdb\nhkt\ta.hkt\n",0,said);
    CHECK(t.ok && t.names==3 && t.twice==0);
    CHECK(names.Of(Kind::kModel,L"a.MDB")==0 && names.Of(Kind::kCollision,L"a.hkt")==0);
    CHECK(names.Of(Kind::kModel,L"a")==-1 && names.Of(Kind::kModel,L"a.hkt")==-1 && names.Of(Kind::kCollision,L"a.mdb")==-1 && names.Of(Kind::kModel,nullptr)==-1);
    t=names.Take(head+"mb\ta.mdb\nmb\tc.mdb",1,said);       // no line end at the last one
    CHECK(t.ok && t.names==1 && t.twice==1 && told==1);
    CHECK(names.Of(Kind::kModel,L"a.mdb")==0 && names.Of(Kind::kModel,L"c.mdb")==1);
    t=names.Take(head+"mb\td.mdb\nmb e.mdb\n",2,said);
    CHECK(!t.ok && t.badAt==head.size()+9 && names.Of(Kind::kModel,L"d.mdb")==-1 && names.Of(Kind::kModel,L"c.mdb")==1);
    names.DropFrom(1);
    CHECK(names.Of(Kind::kModel,L"c.mdb")==-1 && names.Of(Kind::kModel,L"b.mdb")==0);
    names.Clear();
    CHECK(names.Of(Kind::kModel,L"b.mdb")==-1);
}

static int Asked(int count,char** files) {
    Names names;
    for(int i=0;i<count;++i) {
        std::ifstream f(files[i],std::ios::binary);
        std::ostringstream all;
        all<<f.rdbuf();
        const std::string text=all.str();
        if(!f || !Names::IsIndex(text) || !names.Take(text,i,[](const wchar_t*,int) {}).ok){std::printf("FAIL %s: not an index\n",files[i]);return 1;}
    }
    int missing=0;
    for(const wchar_t* const name:{crew::voxel::kFractureModel}) {
        const int pack=names.Of(Kind::kModel,name);
        std::printf("%ls\t%s\n",name,pack<0 ? "-" : files[pack]);
        missing+=pack<0 ? 1 : 0;
    }
    return missing!=0 ? 1 : 0;
}

int main(int argc,char** argv) {
    if(argc>1)return Asked(argc-1,argv+1);
    Rules();
    std::printf("map_pack_names_test: %d checks, %d failures\n",checks,failures);
    return failures!=0 ? 1 : 0;
}
