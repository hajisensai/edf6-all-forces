// 整备方案的分享码 (src/preset_share.h), offline: a preset round-trips through its code (with and without the player, a
// UTF-8 name, support entries), the code is short and found inside a pasted chat line, every broken code is refused
// whole (none, another version, cut short, a character changed: the checksum, a code whose checksum is right but whose
// bytes are not a preset), what the importing machine lacks is left out and counted, the room's value round-trips and a
// member's share is an offer once. A random walk of mutated codes never decodes into an invalid preset.
#include "../src/preset_share.h"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew::preset;
using namespace crew::preset::share;

bool Same(const Preset& a,const Preset& b) { return a.name==b.name && a.support==b.support && a.player==b.player; }

Preset Full() {
    Preset p;
    p.name="空降 突击队 A";
    p.player.cls=1;
    const char* names[]={"W_Ranger_AssaultRifle_AF14","W_Ranger_AssaultRifle_AF20","W_Ranger_Rocket_Goliath",
                         "W_Wing_LaserLance","W_Wing_LaserLance_Z","W_Fencer_Blade","W_Air_Limpet","W_Vehicler_Rail"};
    int k=0;
    for(int c=0;c<kClasses;++c)
        for(int s=0;s<kSlots;++s)
            if((c+s)%2==0)p.player.weapon[c][s]=names[(k++)%8];
    p.support={{"SupportCrewColour","FF0000"},{"SupportCrewColour_MISSION","00FF00"},{"SupportPreset_SQUAD","rifle*2,rocket*2"},
               {"SupportVehicle_OWN_MECH","GUNS"},{"SupportVehicle_TANK_CREWED","AP,HE"}};
    return p;
}

// A code of these bytes (version byte first), its checksum and prefix as Encode makes them.
std::string Craft(crew::preset::share::detail::Writer w) {
    const std::uint32_t crc=crew::preset::share::detail::Crc32(w.b.data(),w.b.size());
    for(int k=0;k<4;++k)w.U8((crc>>(8*k))&0xFFu);
    return kPrefix+crew::preset::share::detail::B64(w.b);
}

void RoundTrip() {
    const Preset full=Full();
    const std::string code=Encode(full);
    Check(!code.empty() && code.rfind(kPrefix,0)==0,"a preset encodes with the prefix");
    Check(code.size()<kCodeMost,"the code fits the room's attribute");
    for(char c:code)Check(c>0x20 && c<0x7F,"the code is printable ASCII without spaces");
    std::printf("full preset: %zu chars\n",code.size());
    Preset back;
    std::string why;
    Check(Decode(code,&back,&why)==Error::none && why.empty(),"its code decodes");
    Check(Same(full,back),"to the same preset");

    // no player, no support
    Preset bare;
    bare.name="x";
    Check(Decode(Encode(bare),&back,&why)==Error::none && Same(bare,back),"a bare preset round-trips");
    // the player held, every slot empty
    Preset empty;
    empty.name="空";
    empty.player.cls=5;
    Check(Decode(Encode(empty),&back,&why)==Error::none && Same(empty,back),"an empty player round-trips");

    // found inside a chat line, with a line break and text after it
    const std::string chat="洛水: 我的方案 "+code+"\r\n快试试";
    Check(Decode(chat,&back,&why)==Error::none && Same(full,back),"a code inside pasted text");

    // an invalid preset does not encode
    Preset bad=full;bad.name.clear();
    Check(Encode(bad).empty(),"an invalid preset has no code");
    Preset noCls=full;noCls.player.cls=-1;
    Check(Encode(noCls).empty(),"weapons without a class have no code");
}

void Broken() {
    const std::string code=Encode(Full());
    Preset out;out.name="kept";
    std::string why;
    Check(Decode("",&out,&why)==Error::notFound && !why.empty(),"empty: no code");
    Check(Decode("hello EDF6",&out,&why)==Error::notFound,"no prefix: no code");
    Check(Decode("EDF6P-abc",&out,&why)==Error::malformed,"no version digits");
    std::string v2=code;v2[5]='2';
    Check(Decode(v2,&out,&why)==Error::version,"another version");
    Check(Decode(code.substr(0,code.size()-6),&out,&why)!=Error::none,"cut short");
    Check(Decode(code.substr(0,std::string(kPrefix).size()+3),&out,&why)==Error::malformed,"almost nothing");
    std::string flipped=code;
    char& c=flipped[flipped.size()/2];
    c=c=='A' ? 'B' : 'A';
    Check(Decode(flipped,&out,&why)==Error::checksum,"a character changed: the checksum");
    Check(out.name=="kept","a refused code leaves *out as it was");

    // the checksum right, the bytes not a preset
    {
        crew::preset::share::detail::Writer w;w.U8(kVersion+1);w.Str("a");w.U8(0);w.Var(0);w.Var(0);
        Check(Decode(Craft(w),&out,&why)==Error::version,"another version byte");
    }
    {
        crew::preset::share::detail::Writer w;w.U8(kVersion);w.Str("a");w.U8(0);w.Var(0);w.Var(0);w.U8(7);
        Check(Decode(Craft(w),&out,&why)==Error::malformed,"bytes after the end");
    }
    {
        crew::preset::share::detail::Writer w;w.U8(kVersion);w.Str("a");w.U8(kClasses+1);w.Var(0);
        Check(Decode(Craft(w),&out,&why)==Error::malformed,"a class past the classes");
    }
    {
        crew::preset::share::detail::Writer w;w.U8(kVersion);w.Str("a");w.U8(0);w.Var(1);w.Var(0);w.Str("SupportPreset_SQUAD");w.Var(1);w.Var(0);w.Var(3);
        Check(Decode(Craft(w),&out,&why)==Error::malformed,"a string index past the table");
    }
    {
        crew::preset::share::detail::Writer w;w.U8(kVersion);w.Str("a");w.U8(0);w.Var(2);w.Var(0);w.Str("b");w.Var(0);w.Str("a");w.Var(0);
        Check(Decode(Craft(w),&out,&why)==Error::malformed,"a table out of order");
    }
    {
        crew::preset::share::detail::Writer w;w.U8(kVersion);w.Str("a");w.U8(0);w.Var(1);w.Var(4);w.Str("x");w.Var(0);
        Check(Decode(Craft(w),&out,&why)==Error::malformed,"a shared prefix longer than the string before");
    }
    {
        crew::preset::share::detail::Writer w;w.U8(kVersion);w.Str("");w.U8(0);w.Var(0);w.Var(0);
        Check(Decode(Craft(w),&out,&why)==Error::invalid && !why.empty(),"an empty name: not a valid preset");
    }
    {
        crew::preset::share::detail::Writer w;w.U8(kVersion);w.Str("a");w.U8(0);w.Var(2);w.Var(0);w.Str("Enabled");w.Var(0);w.Str("one");w.Var(1);w.Var(0);w.Var(1);
        Check(Decode(Craft(w),&out,&why)==Error::invalid,"a key that is not a support key: not a valid preset");
    }
    {
        crew::preset::share::detail::Writer w;w.U8(kVersion);w.Str("a");w.U8(0);w.Var(0);w.b.push_back(0x80);w.b.push_back(0x00);
        Check(Decode(Craft(w),&out,&why)==Error::malformed,"an overlong varint");
    }
    Check(out.name=="kept","*out still as it was");
}

void Fitting() {
    Preset p=Full();
    const Fit f=FitHere(p,[](const std::string& n){return n.find("Wing")==std::string::npos;},
                        [](const std::string& k,const std::string&){return k!="SupportVehicle_OWN_MECH";});
    int wing=0;
    const Preset full=Full();
    for(int c=0;c<kClasses;++c)for(int s=0;s<kSlots;++s)if(full.player.weapon[c][s].find("Wing")!=std::string::npos)++wing;
    Check(wing>0 && f.weapons==wing,"every slot of an unknown weapon counted");
    for(int c=0;c<kClasses;++c)for(int s=0;s<kSlots;++s)
        Check(p.player.weapon[c][s].find("Wing")==std::string::npos,"an unknown weapon's slot is empty");
    Check(f.support==1 && p.support.size()==full.support.size()-1,"a refused support entry dropped");
    Check(ValidPreset(p,nullptr),"what is left is still a valid preset");
    Check(p.player.cls==full.player.cls,"the class kept");
    Preset q=Full();
    const Fit none=FitHere(q,[](const std::string&){return true;},[](const std::string&,const std::string&){return true;});
    Check(none.weapons==0 && none.support==0 && Same(q,Full()),"a machine that has all keeps all");
}

void Room() {
    const std::string code=Encode(Full());
    const std::string v=RoomValue(0x00ABCDEFu,code);
    Check(v.size()<=999,"the room value fits EDF6Coop's 999 bytes");
    std::uint32_t serial=0;
    std::string_view back;
    Check(ParseRoomValue(v,&serial,&back) && serial==0x00ABCDEFu && back==code,"the room value round-trips");
    Check(!ParseRoomValue("12345678",&serial,&back),"no code");
    Check(!ParseRoomValue("1234567g;x",&serial,&back),"a serial not hex");
    Check(!ParseRoomValue("123456789x",&serial,&back),"no separator");
    Offers o;
    Check(o.See("A",1),"a member's first share is an offer");
    Check(!o.See("A",1),"the same one again is not");
    Check(o.See("B",1),"another member's is");
    Check(o.See("A",2),"a member's next share is");
    o.Forget();
    Check(o.See("A",2),"after another room, seen again");
    for(int i=0;i<200;++i)o.See(std::to_string(i),1);
    Check(o.See("A",2),"an old member forgotten past the limit is seen again");
}

void Walk() {
    std::mt19937 rng(1129);
    const std::string code=Encode(Full());
    const std::string alphabet=crew::preset::share::detail::kB64;
    int decoded=0;
    for(int i=0;i<20000;++i) {
        std::string m=code;
        const int edits=1+static_cast<int>(rng()%3);
        for(int e=0;e<edits;++e) {
            const std::size_t at=std::string(kPrefix).size()+rng()%(m.size()-std::string(kPrefix).size());
            switch(rng()%3) {
            case 0: m[at]=alphabet[rng()%64];break;
            case 1: m.erase(at,1);break;
            default: m.insert(at,1,alphabet[rng()%64]);break;
            }
        }
        Preset out;
        std::string why;
        if(Decode(m,&out,&why)==Error::none){if(m!=code)++decoded;Check(ValidPreset(out,nullptr),"whatever decodes is valid");}
        else Check(!why.empty(),"a refusal says why");
    }
    // A changed code decodes only past a CRC-32 collision: none in 20000.
    Check(decoded<=1,"mutations are refused");
}
}  // namespace

int main() {
    RoundTrip();
    Broken();
    Fitting();
    Room();
    Walk();
    std::printf("preset_share: %d checks passed\n",checks);
    return 0;
}
