// The online room's mission pack switch, its pure side (src/room_pack_logic.h) offline: the k= field every member's
// host-settings word carries (its entries written and read back, strictly), which packs a member takes (the host's pack
// list in the room) and a guest's admission to the pack its room is about to follow. Exit code 1 when one fails.
// cmake --build build --target room_pack_test && build\room_pack_test.exe
#include "../src/room_pack_logic.h"
#include <cstdio>
#include <cstring>
#include <string>

namespace {
using namespace crew;
using namespace crew::roompack;
int failures=0,checks=0;
void Expect(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}

packs::Pack MakePack(int id,const char* tag,const char* digest,int rows,const char* mask) {
    packs::Pack p{};
    if(!packs::Make(id,tag,digest,rows,mask,p))std::printf("FAIL the fixture pack %d does not build\n",id);
    return p;
}
std::string Entry(const packs::Pack& p) {
    char out[kTextSize]{};
    return FormatEntry(p,out,sizeof(out)) ? std::string(out) : std::string("<none>");
}

void Entries() {
    // mask: one hex digit per 4 rows, bit (row % 4) of digit row / 4.
    const packs::Pack none=MakePack(65,"EDF5","0123456789abcdef",120,std::string(30,'0').c_str());
    Expect(Entry(none)=="65/EDF5/0123456789abcdef/120/","no placeholder rows: an empty <missing>");
    // rows 0, 2, 3, 4 and 9 missing: digit 0 = 1|4|8 = D, digit 1 = 1 (row 4), digit 2 = 2 (row 9).
    const packs::Pack some=MakePack(67,"P2","fedcba9876543210",12,"D12");
    Expect(Entry(some)=="67/P2/fedcba9876543210/12/0.2-4.9","the placeholder rows as maximal runs");
    const packs::Pack last=MakePack(66,"P1","fedcba9876543210",5,"81");   // rows 3, 4
    Expect(Entry(last)=="66/P1/fedcba9876543210/5/3-4","a run up to the last row");
    for(const packs::Pack* p:{&none,&some,&last}) {
        packs::Pack back{};
        Expect(ParseEntry(Entry(*p),back) && back.id==p->id && !std::strcmp(back.tag,p->tag) && !std::strcmp(back.digest,p->digest) &&
               back.rows==p->rows && !std::memcmp(back.missing,p->missing,sizeof(p->missing)),"an entry reads back the same pack");
    }
    char tiny[20]{};
    Expect(!FormatEntry(some,tiny,sizeof(tiny)) && !tiny[0],"an entry that does not fit: none, nothing half written");

    packs::Pack p{};
    for(const char* bad:{"","65/EDF5/0123456789abcdef/120","65/EDF5/0123456789abcdef/120//","065/EDF5/0123456789abcdef/120/",
                         "64/EDF5/0123456789abcdef/120/","72/EDF5/0123456789abcdef/120/","65//0123456789abcdef/120/",
                         "65/ED-F5/0123456789abcdef/120/","65/EDF5/0123456789abcdeg/120/","65/EDF5/0123456789abcde/120/",
                         "65/EDF5/0123456789abcdef/0/","65/EDF5/0123456789abcdef/513/","65/EDF5/0123456789abcdef/0120/",
                         "65/EDF5/0123456789abcdef/12/12","65/EDF5/0123456789abcdef/12/3.3","65/EDF5/0123456789abcdef/12/3.4",
                         "65/EDF5/0123456789abcdef/12/4.3","65/EDF5/0123456789abcdef/12/3-3","65/EDF5/0123456789abcdef/12/4-3",
                         "65/EDF5/0123456789abcdef/12/3-4.5","65/EDF5/0123456789abcdef/12/3.","65/EDF5/0123456789abcdef/12/.3",
                         "65/EDF5/0123456789abcdef/12/3..5","65/EDF5/0123456789abcdef/12/-3","65/EDF5/0123456789abcdef/12/03",
                         "65/EDF5/0123456789abcdef/12/1-2-3","65/EDF5/0123456789abcdef/12/ 3","65/EDF5/0123456789abcdef/12/3-"})
        Expect(!ParseEntry(bad,p),"an entry not as written is none");
    Expect(ParseEntry("65/EDF5/0123456789abcdef/12/3.5-6.11",p) && p.Missing(3) && !p.Missing(4) && p.Missing(5) && p.Missing(6) &&
           !p.Missing(7) && p.Missing(11),"runs read into rows");
}

void Fields() {
    const packs::Pack a=MakePack(65,"EDF5","0123456789abcdef",8,"00");
    const packs::Pack b=MakePack(67,"P2","fedcba9876543210",8,"01");   // row 4 missing
    const packs::Pack* table[packs::kCount]{&a,nullptr,&b};
    const auto find=[&](int id) -> const packs::Pack* { return packs::Reserved(id) ? table[id-packs::kBase] : nullptr; };
    char out[kTextSize]{};
    int left=-1;
    FormatInstalled(find,out,sizeof(out),&left);
    Expect(!std::strcmp(out,"65/EDF5/0123456789abcdef/8/,67/P2/fedcba9876543210/8/4") && left==0,"the installed packs, in id order");
    Expect(Valid(out),"the field reads");
    packs::Pack got{};
    Expect(Find(out,67,got) && got.Missing(4) && !std::strcmp(got.tag,"P2"),"one pack found in it");
    Expect(!Find(out,66,got),"a pack not installed: not in it");
    char small[40]{};
    FormatInstalled(find,small,sizeof(small),&left);
    Expect(!std::strcmp(small,"65/EDF5/0123456789abcdef/8/") && left==1,"a pack that does not fit: left out and counted");
    FormatInstalled([](int) -> const packs::Pack* { return nullptr; },out,sizeof(out),&left);
    Expect(!out[0] && left==0 && Valid(out),"nothing installed: an empty field, which reads");
    for(const char* bad:{"67/P2/fedcba9876543210/8/,65/EDF5/0123456789abcdef/8/","65/EDF5/0123456789abcdef/8/,65/EDF5/0123456789abcdef/8/",
                         "65/EDF5/0123456789abcdef/8/,","65/EDF5/0123456789abcdef/8/,,67/P2/fedcba9876543210/8/",",65/EDF5/0123456789abcdef/8/"})
        Expect(!Valid(bad) && !Find(bad,65,got),"a field not as written does not read, nothing found in it");
    Expect(!Valid(std::string(kTextSize,'1')),"a field longer than kTextSize does not read");
}

void Admissions() {
    const packs::Pack host=MakePack(66,"P1","0123456789abcdef",8,"01");    // the host lacks row 4: it never chooses it
    const std::string hostText=Entry(host);
    // The member's field: the same pack, lacking row 4 too.
    Expect(Takes(host,Entry(MakePack(66,"P1","0123456789abcdef",8,"01"))),"the same pack, the same placeholders: takes it");
    Expect(Takes(host,Entry(MakePack(66,"P1","0123456789abcdef",8,"00"))),"every row there: takes it");
    Expect(!Takes(host,Entry(MakePack(66,"P1","0123456789abcdef",8,"11"))),"a row the host can choose lacking: does not take it");
    Expect(!Takes(host,Entry(MakePack(66,"P1","fedcba9876543210",8,"01"))),"another version (digest): does not take it");
    Expect(!Takes(host,Entry(MakePack(66,"P1","0123456789abcdef",9,"010"))),"another row count: does not take it");
    Expect(!Takes(host,Entry(MakePack(66,"Q1","0123456789abcdef",8,"01"))),"another tag: does not take it");
    Expect(!Takes(host,Entry(MakePack(65,"P1","0123456789abcdef",8,"01"))),"the pack not installed there: does not take it");
    Expect(!Takes(host,""),"an empty field: does not take it");
    Expect(!Takes(host,"garbage"),"a field that does not read: does not take it");

    const packs::Pack mine=MakePack(66,"P1","0123456789abcdef",8,"00");
    Expect(GuestAdmit(66,hostText,&mine).verdict==packs::Verdict::kOk,"a guest with the host's pack follows");
    Expect(GuestAdmit(66,hostText+",67/P2/fedcba9876543210/8/",&mine).verdict==packs::Verdict::kOk,"the host's other packs do not matter");
    Expect(GuestAdmit(66,hostText,nullptr).verdict==packs::Verdict::kNotInstalled,"not installed here: refused");
    const packs::Pack lacking=MakePack(66,"P1","0123456789abcdef",8,"10");   // row 0 lacking here, chosen by the host
    const packs::Admission rows=GuestAdmit(66,hostText,&lacking);
    Expect(rows.verdict==packs::Verdict::kRowsMissing && rows.missingHere==1 && rows.firstMissingHere==0,"a row the host can choose lacking here");
    const packs::Pack other=MakePack(66,"P1","fedcba9876543210",8,"00");
    Expect(GuestAdmit(66,hostText,&other).verdict==packs::Verdict::kOtherVersion,"another version here: refused");
    Expect(GuestAdmit(66,"",&mine).verdict==packs::Verdict::kNoIdentity,"the host's field without the pack: no identity");
    Expect(GuestAdmit(66,"broken",&mine).verdict==packs::Verdict::kNoIdentity,"the host's field not reading: no identity");
    Expect(GuestAdmit(0,"",nullptr).verdict==packs::Verdict::kOk && GuestAdmit(1,"",nullptr).verdict==packs::Verdict::kOk,
           "EDF6 and its DLC: not ours, always followed");
}

}  // namespace

int main() {
    Entries();
    Fields();
    Admissions();
    std::printf("%d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
