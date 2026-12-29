// A grid's bytes (src/voxel_codec.cpp): there and back the same; bytes nobody wrote are refused, whatever they say.
#include "voxel_core_fixture.h"

using namespace voxeltest;

namespace {
bool Equal(const Grid& a,const Grid& b) {
    return a.size==b.size && a.cell==b.cell && a.origin==b.origin && a.version==b.version && a.cells==b.cells && a.health==b.health;
}
Grid Marker() {
    Grid g=Blank({2,1,1},{200,200,200},{5,6,7});
    g.version=77;
    return g;
}
// Refused, and `out` as it was; or taken, and then what it says encodes to the very same bytes.
bool Honest(const std::vector<unsigned char>& bytes,bool* taken) {
    Grid out=Marker();
    // A buffer of its own, no longer than the bytes: a read past them is the sanitizer's or the heap's to see.
    const std::vector<unsigned char> copy(bytes);
    *taken=Decode(copy.data(),copy.size(),&out);
    return *taken ? Encode(out)==bytes : Equal(out,Marker());
}
void Refused(const std::vector<unsigned char>& bytes,const char* what) {
    bool taken=false;
    Check(Honest(bytes,&taken) && !taken,what);
}
void Set32(std::vector<unsigned char>& b,std::size_t at,std::uint32_t v) { for(std::size_t i=0;i<4;++i)b[at+i]=static_cast<unsigned char>(v>>(8*i)); }
}  // namespace

int main() {
    Rng rng{5};
    // There and back, a building in every state of repair.
    Grid g=Office({28,43,28});
    const auto whole=Encode(g).size();
    for(int i=0;i<200;++i) {
        Apply(g,RandomEvent(g,rng),nullptr);
        Solved solved;
        Resolve(g,{},nullptr,&solved);
        const auto bytes=Encode(g);
        Grid back;
        Check(Decode(bytes.data(),bytes.size(),&back) && Equal(g,back) && HashOf(g,{})==HashOf(back,{}) && Encode(back)==bytes,"there and back");
    }
    // The hash sees everything the bytes carry.
    const std::uint64_t h=HashOf(g,{});
    Grid other=g;++other.version;Check(HashOf(other,{})!=h,"the hash: version");
    other=g;++other.origin.y;Check(HashOf(other,{})!=h,"the hash: origin");
    other=g;other.cells[100]^=kShell;Check(HashOf(other,{})!=h,"the hash: a cell");
    other=g;other.health[100]^=1;Check(HashOf(other,{})!=h,"the hash: health");
    Check(HashOf(g,{})==h && HashOf(g,{3u})!=h && HashOf(g,{3u})!=HashOf(g,{4u}) && HashOf(g,{3u,4u})!=HashOf(g,{3u}),"the hash: the lost ground");
    // The greatest grid, one run; one cell more is none.
    Grid most=Blank({1024,1,1024});
    const auto one=Encode(most);
    Grid back;
    Check(one.size()==64+5 && Decode(one.data(),one.size(),&back) && Equal(back,most),"2^20 cells in one run");
    Check(Encode(Grid{}).empty(),"no grid, no bytes");

    // A small grid: every shorter piece of it, and every byte changed to every other value.
    Grid small=Blank({5,4,3},{128,136,128},{-1000,20,3});
    Fill(small,{1,0,1},{4,3,2},Solid(Material::masonry,true));
    Put(small,{2,1,1},Empty(Void::carved));
    Put(small,{0,3,0},RubbleIn(Empty(Void::outside),true));
    Put(small,{1,3,0},RubbleIn(Empty(Void::inside),false));
    Put(small,{2,3,0},RubbleIn(Empty(Void::carved),false));
    small.health[small.Index(1,1,1)]=9;
    small.version=12;
    const auto good=Encode(small);
    bool taken=false;
    Check(Honest(good,&taken) && taken,"the small one");
    for(std::size_t n=0;n<good.size();++n)Refused({good.begin(),good.begin()+static_cast<std::ptrdiff_t>(n)},"cut short");
    Refused({},"nothing");
    Check(!Decode(nullptr,100,&back) && !Decode(good.data(),good.size(),nullptr),"no pointer");
    int took=0;
    for(std::size_t i=0;i<good.size();++i)for(int v=0;v<256;++v) {
        auto bad=good;
        bad[i]=static_cast<unsigned char>(v);
        Check(Honest(bad,&taken),"a changed byte");
        took+=taken && v!=good[i];
    }
    Check(took>0,"some changes are another grid");
    // Two bytes at once and pure noise after a good header.
    for(int i=0;i<200000;++i) {
        auto bad=good;
        for(int k=0;k<3;++k)bad[static_cast<std::size_t>(rng.Below(static_cast<std::int32_t>(bad.size())))]=static_cast<unsigned char>(rng.Next());
        Check(Honest(bad,&taken),"changed bytes");
    }
    for(int i=0;i<20000;++i) {
        std::vector<unsigned char> bad(good.begin(),good.begin()+(i%2==0 ? 64 : 4));
        for(std::int32_t k=rng.Below(80);k>0;--k)bad.push_back(static_cast<unsigned char>(rng.Next()));
        Check(Honest(bad,&taken),"noise");
    }

    // Each rule by name.
    const auto head=std::vector<unsigned char>(good.begin(),good.begin()+64);
    const auto runs=[&](std::initializer_list<int> tail,Int3 size={4,1,1}) {
        auto b=head;
        Set32(b,4,static_cast<std::uint32_t>(size.x));Set32(b,8,static_cast<std::uint32_t>(size.y));Set32(b,12,static_cast<std::uint32_t>(size.z));
        for(const int v:tail)b.push_back(static_cast<unsigned char>(v));
        return b;
    };
    Check(Honest(runs({0,0,4}),&taken) && taken,"four empty cells");
    Check(Honest(runs({1,255,1,0,0,3}),&taken) && taken,"a cell and three");
    Refused(runs({0,0,4,0}),"a byte left over");
    Refused(runs({0,0,4,1,255,1}),"a run left over");
    Refused(runs({0,0,3}),"too few cells");
    Refused(runs({0,0,5}),"too many cells");
    Refused(runs({0,0,0,0,0,4}),"a run of none");
    Refused(runs({0,0,2,0,0,2}),"one run as two");
    Refused(runs({0,0,0x84,0}),"a number too long");
    Refused(runs({0,0,0x84,0x80,0x80,0}),"a number without end");
    Refused(runs({0,0,0xFF,0xFF,0xFF,0x7F}),"a number past 21 bits");
    Refused(runs({static_cast<int>(kMaterials),255,4}),"no such material");
    Refused(runs({0x30,0,4}),"no such void");
    Refused(runs({0x11,255,4}),"a solid cell with a void");
    Refused(runs({0x25,255,4}),"a column with a void");
    Check(Honest(runs({0x26,255,4}),&taken) && taken,"rubble in a hole");
    Refused(runs({0x36,255,4}),"rubble in no such void");
    Refused(runs({kAnchored,0,4}),"an anchored void");
    Refused(runs({kShell,0,4}),"a shell of nothing");
    Refused(runs({1,0,4}),"a solid cell with no health");
    Refused(runs({0,1,4}),"an empty cell with health");
    for(const Int3 size:{Int3{0,1,1},Int3{-4,1,-1},Int3{4097,1,1},Int3{1024,2,1024},Int3{65536,65536,1}})Refused(runs({0,0,4},size),"no such size");
    for(const std::size_t at:{std::size_t{16},std::size_t{20},std::size_t{24}})for(const std::uint32_t v:{0u,31u,1025u,0x80000000u,0xFFFFFFFFu}) {
        auto b=runs({0,0,4});Set32(b,at,v);Refused(b,"no such cell length");
    }
    for(const std::size_t at:{std::size_t{28},std::size_t{32},std::size_t{36}})for(const std::uint32_t v:{0x80000000u,0x7FFFFFFFu,0x01000001u}) {
        auto b=runs({0,0,4});Set32(b,at,v);Refused(b,"no such origin");
    }
    std::printf("voxel_codec: %zu bytes the office whole, %zu damaged\n",whole,Encode(g).size());
    return Done("voxel_codec");
}
