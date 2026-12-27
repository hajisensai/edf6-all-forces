// The streamed world's site props, pure part (docs/notes/streamworld-props.md; the runtime is streamworld_props.cpp): no
// Windows, no game, standard library only, so tools/streamworld_props_check.cpp drives all of it.
//  - Table: the install-time props file Mods\MAP\<MAP>.PROPS (pylib/streamworld_props.py writes it, the same rules):
//    templates (a stock record's def, SGO, map.mapo entry and parts), buckets by terrain block, props (id, world
//    position over the base ground, yaw, template);
//  - TemplateNeeds: the resource names a template's Preload asks the resource cache for (the extra packs' indexes
//    open them by name);
//  - BuildPropFragment: one prop's map fragment (a fake mapb / mapo with one record, its def, its SGO, its entry and its
//    parts) that 0x1169B0 builds the Preload from, laid out in one buffer (the SGO copied in: no +-2 GB reach needed);
//  - States: the destruction state keyed by prop id (destroyed, hp left, parts broken off), built from numbered events
//    whose order does not matter, serialised and hashed like streamworld::Edits (the same room channel carries both);
//  - PrefetchBlocks: the blocks whose props are made ready ahead (their packs opened, Preloads built) before the
//    terrain block itself is published;
//  - a template's structure (v4): the storeys of a generated building as a DSTR model (building_structure_data.h), a
//    plain stack (storey k carries k + 1), that the plugin's storey-by-storey collapse runs on (docs/notes/streamworld-props.md
//    §9); BuildFor rebuilds such a prop as the storeys still carried.
#pragma once
#include "building_structure_data.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "streamworld_logic.h"

namespace crew::swprops {
namespace sw=crew::streamworld;

// ---------------------------------------------------------------------------------------------------- the table
constexpr char kMagic[4]={'S','W','P','R'};
constexpr std::uint32_t kVersion=7;
constexpr std::size_t kHeadBytes=32,kTemplateHead=860,kPartBytes=836,kBucketBytes=16,kPropBytes=48,kFarBytes=40;
constexpr std::size_t kNameBytes=48;
constexpr int kWide=64;                        // UTF-16 units a name field, the terminator included
constexpr std::size_t kRecordBytes=0x48;
constexpr std::uint32_t kMostTemplates=65535,kMostParts=64,kMostSgo=1u<<20,kMostStructure=1u<<16,kMostBuckets=1u<<16,kMostProps=1u<<20,kMostFars=1u<<20;
constexpr double kMostDy=1000.0,kMostCoord=1.0e8;
// The template's hull (the AI's obstacle, docs/notes/streamworld-props.md §5): 0 or 3..16 points in the template's own frame
// (before the prop's yaw, from its base), |coordinate| <= 1000, the unused slots zero.
constexpr std::uint32_t kMostHull=16;
constexpr double kMostHullCoord=1000.0;
// The trunks of a tree or a clump, x, z and radius in the same frame: what of it stands in one's way (its hull is a box round them all).
constexpr std::uint32_t kMostStems=16;
constexpr double kMostStemRadius=10.0;
constexpr std::size_t kStemBytes=12;
constexpr double kPi=3.14159265358979323846;
// Template head fields.
constexpr std::size_t kTSize=0,kTParts=4,kTSgo=8,kTDefType=12,kTDurability=16,kTEntryC=20,kTHullCount=24,kTStructure=28,kTName=32,
                      kTDefName=80,kTRecord=208,kTEntryNames=280,kTHull=664,kTStems=856;
// Part fields.
constexpr std::size_t kPKind=0,kPF1C=4,kPF24=8,kPF2C=12,kPFlags=16,kPV3=20,kPV4=32,kPRot=48,kPMode=64,kPNames=68;
// The part's six names in map.mapo order (+4 collision, +0x14 _hk model, +0x18 _hk collision, +0x20 model, +0x28 /
// +0x30 LODs) and the record fields the plugin writes (def, position, linked list, GUID: zero in the file).
constexpr int kNameHkt=0,kNameHkMdb=1,kNameHkHkt=2,kNameMdb=3,kNameLod1=4,kNameLod2=5;
constexpr std::size_t kRecZero[4][2]={{0x00,4},{0x04,12},{0x2C,4},{0x34,16}};

namespace detail {
template<class T> T Get(const unsigned char* p) noexcept { T v;std::memcpy(&v,p,sizeof v);return v; }
inline bool Finite(double v) noexcept { return std::isfinite(v); }
// A UTF-16 name field: its length (units before the terminator), -1 when there is none or anything follows it.
inline int WideField(const unsigned char* p) noexcept {
    int n=-1;
    for(int i=0;i<kWide;++i)
        if(!p[2*i] && !p[2*i+1]){n=i;break;}
    if(n<0)return -1;
    for(std::size_t i=2*static_cast<std::size_t>(n);i<2*static_cast<std::size_t>(kWide);++i)if(p[i])return -1;
    return n;
}
// The UTF-16 name ends with ".mosb", any ASCII case.
inline bool EndsMosb(const unsigned char* p) noexcept {
    const int n=WideField(p);
    if(n<5)return false;
    const char* const tail=".mosb";
    for(int i=0;i<5;++i) {
        const unsigned c=static_cast<unsigned>(p[2*(n-5+i)]|(p[2*(n-5+i)+1]<<8));
        const unsigned lower=c>='A' && c<='Z' ? c-'A'+'a' : c;
        if(lower!=static_cast<unsigned char>(tail[i]))return false;
    }
    return true;
}
// A template's structure (its bytes past the SGO): null when it is a DSTR model of the template's parts stacked one on
// the next (model part k = template part k; part 0 alone on the ground; contact k: part k carries k + 1, nothing else;
// every part a solid type-0 shell of the template part's kind), else what breaks the rule. `out` gets the model.
inline const char* StoreyStructure(const unsigned char* data,std::size_t bytes,const unsigned char* parts,std::uint32_t count,
                                   buildingdata::Model& out) {
    buildingdata::Reader r(data,bytes);
    buildingdata::Model m;
    if(!buildingdata::ParseModel(r,m) || r.Remaining())return "a template's structure is not one DSTR model";
    if(m.parts.size()!=count || m.links.size()+1!=count)return "a template's structure does not have its parts (a contact each storey)";
    for(std::uint32_t k=0;k<count;++k) {
        std::int32_t kind;
        std::memcpy(&kind,parts+static_cast<std::size_t>(k)*kPartBytes,4);
        if(m.VisualOnly(k) || (m.parts[k].anchored!=0)!=(k==0))return "a template's structure: not part 0 alone on the ground (or a visual part)";
        if(m.sourceModes[k]!=static_cast<std::uint16_t>(kind) || (m.sourceModes[k]&255u)!=0)
            return "a template's structure: a part is not a type-0 shell of the template part's kind";
        if(k+1<count) {
            const auto& l=m.links[k];
            if(l.a!=k || l.b!=k+1 || l.kind!=buildingdata::kACarriesB)return "a template's structure: contact k is not part k carrying k + 1";
        }
    }
    out=std::move(m);
    return nullptr;
}
inline bool NameOk(const unsigned char* p) noexcept {
    std::size_t n=0;
    while(n<kNameBytes && p[n])++n;
    if(!n || n>=kNameBytes)return false;
    for(std::size_t i=0;i<n;++i) {
        const unsigned char c=p[i];
        if(!((c>='0' && c<='9') || (c>='A' && c<='Z') || (c>='a' && c<='z') || c=='_' || c=='.' || c=='-'))return false;
    }
    for(std::size_t i=n;i<kNameBytes;++i)if(p[i])return false;
    return true;
}
}  // namespace detail

struct Prop {
    std::uint64_t id=0;
    double x=0,dy=0,z=0;
    float yaw=0.0f,scale=1.0f;
    std::uint16_t tpl=0;
    std::uint32_t group=0;              // its far group + 1 (0: none, seen near only)
};
struct Bucket { sw::BlockKey key; std::uint32_t first=0,count=0; };
// A far group (docs/notes/streamworld-props.md §8): one merged low model standing in for its members (the props naming it)
// while none of them is near and none is destroyed or broken.
struct Far {
    double x=0,dy=0,z=0;
    float yaw=0.0f;
    std::uint16_t tpl=0;
    std::uint32_t members=0;
    sw::BlockKey key;
};

// A template inside the table's bytes (valid while the Table lives).
struct TemplateView {
    const unsigned char* at=nullptr;
    std::uint32_t size=0,parts=0,sgoBytes=0,structureBytes=0;
    std::int32_t defType=0;
    float durability=0.0f,entryC=0.0f;
    std::uint32_t hull=0,stems=0;
    // Hull point i: x, y, z.
    void HullPoint(std::uint32_t i,float out[3]) const noexcept { std::memcpy(out,at+kTHull+static_cast<std::size_t>(i)*12,12); }
    const char* Name() const noexcept { return reinterpret_cast<const char*>(at+kTName); }
    const unsigned char* DefName() const noexcept { return at+kTDefName; }
    const unsigned char* Record() const noexcept { return at+kTRecord; }
    const unsigned char* EntryName(int i) const noexcept { return at+kTEntryNames+static_cast<std::size_t>(i)*2*kWide; }
    const unsigned char* Part(std::uint32_t k) const noexcept { return at+kTemplateHead+static_cast<std::size_t>(k)*kPartBytes; }
    const unsigned char* PartName(std::uint32_t k,int i) const noexcept { return Part(k)+kPNames+static_cast<std::size_t>(i)*2*kWide; }
    const unsigned char* Sgo() const noexcept { return at+kTemplateHead+static_cast<std::size_t>(parts)*kPartBytes; }
    // The storeys' DSTR model (structureBytes long; 0: none, the prop breaks the stock way only).
    const unsigned char* Structure() const noexcept { return Sgo()+sgoBytes; }
    // Trunk i: x, z, radius.
    void Stem(std::uint32_t i,float out[3]) const noexcept { std::memcpy(out,Structure()+structureBytes+static_cast<std::size_t>(i)*kStemBytes,kStemBytes); }
};

class Table {
public:
    // Takes the file's bytes; false (why set, the table left empty) when they break a rule of the format.
    bool Parse(std::vector<unsigned char> bytes,const char** why) {
        Clear();
        const char* w=Check(bytes);
        if(w){if(why)*why=w;Clear();return false;}
        bytes_=std::move(bytes);
        Index();
        return true;
    }
    void Clear() { bytes_.clear();templates_.clear();buckets_.clear();props_.clear();fars_.clear();structures_.clear();byId_.clear();spill_=0.; }
    bool Empty() const noexcept { return bytes_.empty(); }
    bool VisualOnly(std::size_t i) const noexcept {
        return i<templates_.size() && !CheckFarTemplate(templates_[i]);
    }
    std::size_t Templates() const noexcept { return templates_.size(); }
    std::size_t Props() const noexcept { return props_.size(); }
    const std::vector<Bucket>& Buckets() const noexcept { return buckets_; }
    const TemplateView& Template(std::size_t i) const noexcept { return templates_[i]; }
    const Prop& PropAt(std::size_t i) const noexcept { return props_[i]; }
    std::size_t Fars() const noexcept { return fars_.size(); }
    const Far& FarAt(std::size_t i) const noexcept { return fars_[i]; }
    // The block's far groups: [first, first + count) of FarAt (the section is by block).
    Bucket FarsOf(const sw::BlockKey& k) const noexcept {
        const auto lo=std::lower_bound(fars_.begin(),fars_.end(),k,[](const Far& f,const sw::BlockKey& key){return f.key<key;});
        auto hi=lo;
        while(hi!=fars_.end() && hi->key==k)++hi;
        return Bucket{k,static_cast<std::uint32_t>(lo-fars_.begin()),static_cast<std::uint32_t>(hi-lo)};
    }
    // The block's props: [first, first + count) of PropAt; count 0 when the block has none.
    Bucket Find(const sw::BlockKey& k) const noexcept {
        const auto it=std::lower_bound(buckets_.begin(),buckets_.end(),k,[](const Bucket& b,const sw::BlockKey& key){return b.key<key;});
        if(it==buckets_.end() || it->key!=k)return Bucket{k,0,0};
        return *it;
    }
    // The draw unit of an authored far model and all its near members
    // must have a single owner. Reprojection may carry a few members
    // over a 1 km edge. Spatial searches include that overhang, while
    // lifetime and destruction remain tied to the source identities.
    sw::BlockKey Owner(const Prop& p) const noexcept {
        return p.group && p.group<=fars_.size() ? fars_[p.group-1].key : sw::BlockOf(p.x,p.z);
    }
    double Spill() const noexcept {return spill_;}
    // The source ID includes only a local block and row, so separate
    // places can legitimately share it. Reserve a disjoint ID for each
    // immutable EDWH place ordinal and pre-projection SWPR source row.
    static constexpr std::uint64_t EarthId(unsigned place,std::size_t row) noexcept {
        return place<4096 && row<kMostProps ? (1ull<<61)|(std::uint64_t(place)<<20)|row : 0;
    }
    template<class Projection> bool Reproject(const Projection& frame) {
        if(!frame || !frame.PreservesHandedness() || Empty())return false;
        const double angle=frame.Rotation();
        const auto point=[&](auto& row) {
            double x=0,z=0;
            if(!frame.ToWorld(row.x,row.z,x,z) ||
               !(std::abs(x)<kMostCoord && std::abs(z)<kMostCoord))return false;
            row.x=x;row.z=z;
            row.yaw=float(std::remainder(double(row.yaw)+angle,2.*kPi));
            return std::isfinite(row.yaw);
        };
        // Build in private. A failed projection must never publish a
        // mix of local and global positions or mutate the source bytes.
        auto projected=fars_;
        std::vector<std::uint32_t> order(projected.size()),remap(projected.size());
        for(std::uint32_t i=0;i<projected.size();++i) {
            auto& f=projected[i];
            if(!point(f))return false;
            f.key=sw::BlockOf(f.x,f.z);
            order[i]=i;
        }
        std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){return projected[a].key<projected[b].key;});
        std::vector<Far> fars;
        fars.reserve(projected.size());
        for(const auto i:order) {
            fars.push_back(projected[i]);
            remap[i]=std::uint32_t(fars.size());
        }
        const auto owner=[&](const Prop& p){return p.group ? fars[p.group-1].key : sw::BlockOf(p.x,p.z);};
        auto props=props_;
        double spill=0.;
        for(std::size_t i=0;i<props.size();++i) {
            auto& p=props[i];
            p.id=EarthId(frame.Ordinal(),i);
            if(!p.id || !point(p))return false;
            if(!p.group)continue;
            p.group=remap[p.group-1];
            const auto key=owner(p);
            const double excess=(std::max)(std::abs(p.x-sw::BlockCentreX(key)),std::abs(p.z-sw::BlockCentreZ(key)))-sw::kBlock*.5;
            spill=(std::max)(spill,excess);
        }
        std::stable_sort(props.begin(),props.end(),[&](const auto& p,const auto& q){return owner(p)<owner(q);});
        std::vector<Bucket> buckets;
        std::vector<std::pair<std::uint64_t,std::uint32_t>> ids;
        ids.reserve(props.size());
        for(std::uint32_t i=0;i<props.size();++i) {
            const auto key=owner(props[i]);
            if(buckets.empty() || buckets.back().key!=key)buckets.push_back({key,i,0});
            ++buckets.back().count;
            ids.emplace_back(props[i].id,i);
        }
        if(buckets.size()>kMostBuckets || spill>2.*sw::kBlock)return false;
        std::sort(ids.begin(),ids.end());
        props_.swap(props);fars_.swap(fars);buckets_.swap(buckets);byId_.swap(ids);spill_=spill;
        return true;
    }
    // The template's storey structure (null: none).
    const buildingdata::Model* Structure(std::size_t tpl) const noexcept {
        return tpl<structures_.size() && !structures_[tpl].parts.empty() ? &structures_[tpl] : nullptr;
    }
    // A prop by id (its index into PropAt; -1 none).
    std::int64_t PropNamed(std::uint64_t id) const noexcept {
        const auto it=std::lower_bound(byId_.begin(),byId_.end(),id,[](const std::pair<std::uint64_t,std::uint32_t>& e,std::uint64_t key){return e.first<key;});
        return it!=byId_.end() && it->first==id ? static_cast<std::int64_t>(it->second) : -1;
    }
    // A template by name (its index; -1 none).
    int TemplateNamed(const char* name) const noexcept {
        for(std::size_t i=0;i<templates_.size();++i)
            if(std::strncmp(templates_[i].Name(),name,kNameBytes)==0)return static_cast<int>(i);
        return -1;
    }

private:
    static TemplateView ViewAt(const unsigned char* p) noexcept {
        using detail::Get;
        TemplateView t;
        t.at=p;
        t.size=Get<std::uint32_t>(p+kTSize);t.parts=Get<std::uint32_t>(p+kTParts);t.sgoBytes=Get<std::uint32_t>(p+kTSgo);
        t.defType=Get<std::int32_t>(p+kTDefType);t.durability=Get<float>(p+kTDurability);t.entryC=Get<float>(p+kTEntryC);
        t.hull=Get<std::uint32_t>(p+kTHullCount);t.structureBytes=Get<std::uint32_t>(p+kTStructure);t.stems=Get<std::uint32_t>(p+kTStems);
        return t;
    }
    static const char* CheckTemplate(const unsigned char* p,std::size_t room) noexcept {
        using detail::Get;
        if(room<kTemplateHead)return "a template runs past its section";
        const TemplateView t=ViewAt(p);
        const std::uint64_t need=kTemplateHead+static_cast<std::uint64_t>(t.parts)*kPartBytes+t.sgoBytes+t.structureBytes+static_cast<std::uint64_t>(t.stems)*kStemBytes;
        if(t.parts<1 || t.parts>kMostParts || t.sgoBytes>kMostSgo || t.structureBytes>kMostStructure || t.stems>kMostStems || t.size%16 ||
           t.size<need || t.size>room)
            return "a template's size, part count, SGO, structure or trunk count is wrong";
        if(t.hull>kMostHull || t.hull==1 || t.hull==2)return "a template's hull is not 0 or 3..16 points";
        for(std::uint32_t i=0;i<kMostHull*3;++i) {
            const float v=Get<float>(p+kTHull+std::size_t{i}*4);
            if(i>=t.hull*3 ? v!=0.0f || std::signbit(v) : !(std::isfinite(v) && std::fabs(v)<=kMostHullCoord))
                return "a template's hull point is out of range (or an unused slot is not 0)";
        }
        if(!detail::NameOk(p+kTName))return "a template's name is not [A-Za-z0-9_.-] 1..47";
        if(detail::WideField(t.DefName())<=0)return "a template's def name is empty or not terminated";
        if(!detail::EndsMosb(t.DefName()))return "a template's def is not a .mosb (stock structures only)";
        for(int i=0;i<3;++i)if(detail::WideField(t.EntryName(i))<0)return "a template's entry name is not terminated";
        if(!(std::isfinite(t.durability) && t.durability>0.0f) || !std::isfinite(t.entryC))return "a template's durability is not > 0";
        for(const auto& z:kRecZero)
            for(std::size_t i=0;i<z[1];++i)if(t.Record()[z[0]+i])return "a template's record has def / position / links / GUID set";
        for(std::uint32_t k=0;k<t.parts;++k) {
            const unsigned char* const part=t.Part(k);
            if(Get<std::uint32_t>(part+kPFlags)&~7u)return "a part's vector flags are not 0..7";
            for(std::size_t f=kPF1C;f<kPMode;f+=4)
                if(f!=kPFlags && !std::isfinite(Get<float>(part+f)))return "a part's value is not finite";
            if(Get<std::uint32_t>(part+kPFlags)&4u) {
                double q=0.0;
                for(std::size_t f=kPRot;f<kPMode;f+=4)q+=static_cast<double>(Get<float>(part+f))*Get<float>(part+f);
                if(std::fabs(q-1.0)>1e-3)return "a part's rotation is not a unit quaternion";
            }
            for(int i=0;i<6;++i)if(detail::WideField(t.PartName(k,i))<0)return "a part's name is not terminated";
            if(detail::WideField(t.PartName(k,kNameMdb))<=0)return "a part has no model (+0x20)";
        }
        if(t.sgoBytes && std::memcmp(t.Sgo(),"SGO\0",4)!=0)return "a template's SGO does not start with SGO";
        if(t.structureBytes) {
            buildingdata::Model m;
            if(const char* w=detail::StoreyStructure(t.Structure(),t.structureBytes,t.Part(0),t.parts,m))return w;
        }
        for(std::uint32_t i=0;i<t.stems;++i) {
            float v[3];
            t.Stem(i,v);
            if(!(std::isfinite(v[0]) && std::isfinite(v[1]) && std::fabs(v[0])<=kMostHullCoord && std::fabs(v[1])<=kMostHullCoord && v[2]>0.0f && v[2]<=kMostStemRadius))
                return "a template's trunk is out of range";
        }
        for(std::size_t i=static_cast<std::size_t>(need);i<t.size;++i)if(p[i])return "a template's padding is not 0";
        return nullptr;
    }
    // A far group's template: a low model and nothing else (no hull, no `_gr` ground, no collision, no `_hk` pieces).
    static const char* CheckFarTemplate(const TemplateView& t) noexcept {
        if(t.hull || t.stems)return "a far template has a hull or trunks";
        if(t.structureBytes)return "a far template has a structure";
        for(int i=0;i<3;++i)if(detail::WideField(t.EntryName(i))!=0)return "a far template has a map.mapo entry name (a _gr ground)";
        for(std::uint32_t k=0;k<t.parts;++k)
            for(int i:{kNameHkt,kNameHkMdb,kNameHkHkt})
                if(detail::WideField(t.PartName(k,i))!=0)return "a far template's part has collision or _hk pieces";
        return nullptr;
    }
    static const char* Check(const std::vector<unsigned char>& b) noexcept {
        using detail::Get;
        if(b.size()<kHeadBytes || std::memcmp(b.data(),kMagic,4)!=0 || Get<std::uint32_t>(b.data()+4)!=kVersion)
            return "not an SWPR version 7 file";
        const std::uint32_t nt=Get<std::uint32_t>(b.data()+8),nb=Get<std::uint32_t>(b.data()+12),np=Get<std::uint32_t>(b.data()+16),
                            tbytes=Get<std::uint32_t>(b.data()+20),nf=Get<std::uint32_t>(b.data()+24);
        if(Get<std::uint32_t>(b.data()+28))return "the header's reserved field is not 0";
        if(nt>kMostTemplates || nb>kMostBuckets || np>kMostProps || nf>kMostFars || tbytes%16)return "counts over the limits";
        if(b.size()!=kHeadBytes+std::uint64_t{tbytes}+std::uint64_t{nb}*kBucketBytes+std::uint64_t{np}*kPropBytes+std::uint64_t{nf}*kFarBytes)
            return "the size does not match the counts";
        std::size_t at=kHeadBytes;
        const std::size_t end=kHeadBytes+tbytes;
        std::vector<std::string> names;
        std::vector<std::size_t> tplAt;
        for(std::uint32_t i=0;i<nt;++i) {
            if(const char* w=CheckTemplate(b.data()+at,end-at))return w;
            names.emplace_back(reinterpret_cast<const char*>(b.data()+at+kTName));
            tplAt.push_back(at);
            at+=Get<std::uint32_t>(b.data()+at+kTSize);
        }
        if(at!=end)return "the templates do not fill their section";
        std::sort(names.begin(),names.end());
        if(std::adjacent_find(names.begin(),names.end())!=names.end())return "two templates share a name";
        const unsigned char* const buckets=b.data()+end;
        const unsigned char* const props=buckets+std::size_t{nb}*kBucketBytes;
        std::uint32_t expect=0;
        sw::BlockKey last{};
        std::vector<std::uint64_t> ids;
        ids.reserve(np);
        // Per template: 1 a prop's, 2 a far group's (never both). Per far group: its members counted, its block.
        std::vector<unsigned char> use(nt,0);
        std::vector<std::uint32_t> members(nf,0);
        std::vector<sw::BlockKey> memberBlock(nf);
        for(std::uint32_t i=0;i<nb;++i) {
            const unsigned char* const q=buckets+std::size_t{i}*kBucketBytes;
            const sw::BlockKey key{Get<std::int32_t>(q),Get<std::int32_t>(q+4)};
            const std::uint32_t first=Get<std::uint32_t>(q+8),count=Get<std::uint32_t>(q+12);
            if(i && !(last<key))return "buckets out of order or twice";
            last=key;
            if(!count || first!=expect || count>np-expect)return "a bucket's props are not the next ones";
            std::uint64_t prev=0;
            for(std::uint32_t k=first;k<first+count;++k) {
                const unsigned char* const p=props+std::size_t{k}*kPropBytes;
                const std::uint64_t id=Get<std::uint64_t>(p);
                const double x=Get<double>(p+8),dy=Get<double>(p+16),z=Get<double>(p+24);
                const float yaw=Get<float>(p+32),scale=Get<float>(p+36);
                if(!id || id<=prev)return "a bucket's ids are not ascending (or 0)";
                if(id>>63)return "a prop's id has its top bit set (the room's building ids keep it for the props)";
                prev=id;
                ids.push_back(id);
                if(!(std::isfinite(x) && std::isfinite(dy) && std::isfinite(z) && std::isfinite(yaw)))return "a prop's value is not finite";
                if(std::fabs(x)>=kMostCoord || std::fabs(z)>=kMostCoord || std::fabs(dy)>kMostDy)return "a prop is out of range";
                if(std::fabs(static_cast<double>(yaw))>kPi+1e-6)return "a prop's yaw is outside [-pi, pi]";
                if(scale!=1.0f)return "a prop's scale is not 1 (stock sizes only)";
                const std::uint16_t tpl=Get<std::uint16_t>(p+40);
                if(tpl>=nt)return "a prop's template is not in the table";
                use[tpl]|=1;
                if(Get<std::uint16_t>(p+42))return "a prop's flags are not 0";
                if(!(sw::BlockOf(x,z)==key))return "a prop is not in its bucket's block";
                const std::uint32_t grp=Get<std::uint32_t>(p+44);
                if(grp>nf)return "a prop's far group is not in the table";
                if(grp) {
                    if(members[grp-1] && !(memberBlock[grp-1]==key))return "a far group's members are in two blocks";
                    memberBlock[grp-1]=key;
                    ++members[grp-1];
                }
            }
            expect=first+count;
        }
        if(expect!=np)return "the buckets do not cover every prop";
        std::sort(ids.begin(),ids.end());
        if(std::adjacent_find(ids.begin(),ids.end())!=ids.end())return "two props share an id";
        const unsigned char* const fars=props+std::size_t{np}*kPropBytes;
        sw::BlockKey lastFar{};
        for(std::uint32_t i=0;i<nf;++i) {
            const unsigned char* const f=fars+std::size_t{i}*kFarBytes;
            const double x=Get<double>(f),dy=Get<double>(f+8),z=Get<double>(f+16);
            const float yaw=Get<float>(f+24);
            const std::uint16_t tpl=Get<std::uint16_t>(f+28);
            if(!(std::isfinite(x) && std::isfinite(dy) && std::isfinite(z) && std::isfinite(yaw)))return "a far group's value is not finite";
            if(std::fabs(x)>=kMostCoord || std::fabs(z)>=kMostCoord || std::fabs(dy)>kMostDy)return "a far group is out of range";
            if(std::fabs(static_cast<double>(yaw))>kPi+1e-6)return "a far group's yaw is outside [-pi, pi]";
            if(tpl>=nt)return "a far group's template is not in the table";
            if(Get<std::uint16_t>(f+30) || Get<std::uint32_t>(f+36))return "a far group's flags / reserved are not 0";
            const sw::BlockKey key=sw::BlockOf(x,z);
            if(i && key<lastFar)return "the far groups are not by block";
            lastFar=key;
            const std::uint32_t n=Get<std::uint32_t>(f+32);
            if(!n || n!=members[i])return "a far group's member count is not the props naming it (or 0)";
            if(!(memberBlock[i]==key))return "a far group is not in its members' block";
            use[tpl]|=2;
            if(const char* w=CheckFarTemplate(ViewAt(b.data()+tplAt[tpl])))return w;
        }
        for(unsigned char u:use)if(u==3)return "a template is both a prop's and a far group's";
        return nullptr;
    }
    void Index() {
        using detail::Get;
        const unsigned char* const b=bytes_.data();
        const std::uint32_t nt=Get<std::uint32_t>(b+8),nb=Get<std::uint32_t>(b+12),np=Get<std::uint32_t>(b+16),tbytes=Get<std::uint32_t>(b+20);
        std::size_t at=kHeadBytes;
        for(std::uint32_t i=0;i<nt;++i){templates_.push_back(ViewAt(b+at));at+=templates_.back().size;}
        structures_.resize(nt);
        for(std::uint32_t i=0;i<nt;++i) {
            const TemplateView& t=templates_[i];
            if(t.structureBytes)detail::StoreyStructure(t.Structure(),t.structureBytes,t.Part(0),t.parts,structures_[i]);
        }
        const unsigned char* const buckets=b+kHeadBytes+tbytes;
        for(std::uint32_t i=0;i<nb;++i) {
            const unsigned char* const q=buckets+std::size_t{i}*kBucketBytes;
            buckets_.push_back(Bucket{{Get<std::int32_t>(q),Get<std::int32_t>(q+4)},Get<std::uint32_t>(q+8),Get<std::uint32_t>(q+12)});
        }
        const unsigned char* const props=buckets+std::size_t{nb}*kBucketBytes;
        for(std::uint32_t i=0;i<np;++i) {
            const unsigned char* const p=props+std::size_t{i}*kPropBytes;
            Prop r;
            r.id=Get<std::uint64_t>(p);r.x=Get<double>(p+8);r.dy=Get<double>(p+16);r.z=Get<double>(p+24);
            r.yaw=Get<float>(p+32);r.scale=Get<float>(p+36);r.tpl=Get<std::uint16_t>(p+40);r.group=Get<std::uint32_t>(p+44);
            props_.push_back(r);
            byId_.emplace_back(r.id,i);
        }
        const std::uint32_t nf=Get<std::uint32_t>(b+24);
        const unsigned char* const fars=props+std::size_t{np}*kPropBytes;
        for(std::uint32_t i=0;i<nf;++i) {
            const unsigned char* const f=fars+std::size_t{i}*kFarBytes;
            Far r;
            r.x=Get<double>(f);r.dy=Get<double>(f+8);r.z=Get<double>(f+16);r.yaw=Get<float>(f+24);r.tpl=Get<std::uint16_t>(f+28);
            r.members=Get<std::uint32_t>(f+32);r.key=sw::BlockOf(r.x,r.z);
            fars_.push_back(r);
        }
        std::sort(byId_.begin(),byId_.end());
    }
    std::vector<unsigned char> bytes_;
    std::vector<TemplateView> templates_;
    std::vector<buildingdata::Model> structures_;                  // per template (no parts: none)
    std::vector<std::pair<std::uint64_t,std::uint32_t>> byId_;     // (prop id, index), by id
    std::vector<Bucket> buckets_;
    std::vector<Prop> props_;
    std::vector<Far> fars_;
    double spill_=0.;
};

// ---------------------------------------------------------------------------------------------------- the names
// What the template's Preload asks the resource cache (0x18DD30) for: per part the model (+0x20), the LODs (+0x28 /
// +0x30), the _hk model (+0x14), the collision (+4) and _hk collision (+0x18) (docs/re/streamworld-objects-re.md §5.3:
// the model and LODs are read unchecked, a miss faults), and the entry's `_gr` model (+0x10) and collision (+0x14).
// Each once, in that order; `collision` false for a model.
struct NeedName { std::u16string name; bool collision=false; };
inline std::u16string WideString(const unsigned char* p) {
    std::u16string s;
    for(int i=0;i<kWide;++i) {
        const char16_t c=static_cast<char16_t>(p[2*i]|(p[2*i+1]<<8));
        if(!c)break;
        s.push_back(c);
    }
    return s;
}
inline void TemplateNeeds(const TemplateView& t,std::vector<NeedName>& out) {
    out.clear();
    auto add=[&](const unsigned char* field,bool collision) {
        std::u16string s=WideString(field);
        if(s.empty())return;
        for(const NeedName& n:out)if(n.collision==collision && n.name==s)return;
        out.push_back(NeedName{std::move(s),collision});
    };
    for(std::uint32_t k=0;k<t.parts;++k)
        for(int i:{kNameMdb,kNameLod1,kNameLod2,kNameHkMdb})add(t.PartName(k,i),false);
    add(t.EntryName(0),false);
    for(std::uint32_t k=0;k<t.parts;++k)
        for(int i:{kNameHkt,kNameHkHkt})add(t.PartName(k,i),true);
    add(t.EntryName(1),true);
}

// Single-slab generated buildings have no storey graph. Their template's
// true hull still bounds the descriptor, independently of any parsed MDB.
// This one-part view is strictly for air and reflection, never for damage.
inline std::shared_ptr<const buildingdata::Model> SingleStoreyView(const TemplateView& t) {
    if(t.parts!=1 || t.structureBytes || t.stems || t.hull<3 || t.defType!=1 ||
       detail::WideField(t.PartName(0,kNameHkt))<=0 || detail::WideField(t.PartName(0,kNameMdb))<=0)return {};
    buildingdata::Part p{};
    for(std::uint32_t i=0;i<t.hull;++i) {
        float q[3]{};t.HullPoint(i,q);
        for(unsigned j=0;j<3;++j) {
            p.lo[j]=i ? (std::min)(p.lo[j],q[j]) : q[j];
            p.hi[j]=i ? (std::max)(p.hi[j],q[j]) : q[j];
        }
    }
    for(unsigned j=0;j<3;++j) {
        if(!(p.hi[j]>p.lo[j]))return {};
        p.centre[j]=(p.lo[j]+p.hi[j])*.5f;
    }
    p.mass=1.f;p.anchored=1;
    auto view=std::make_shared<buildingdata::Model>();
    view->parts.push_back(p);
    return view;
}

// ---------------------------------------------------------------------------------------------------- the fragment
// The layouts are the stock ones (src/streamworld_objects_logic.h, docs/re/streamworld-objects-re.md §1).
constexpr std::size_t kRecordSize=0x48,kDefSize=0x3C,kEntrySize=0x1C,kPartSize=0x3C;
constexpr std::size_t kMapbRecords=0x20,kMapbRecordCount=0x24,kMapoEntries=8;
constexpr std::size_t kRecDef=0,kRecPos=4,kRecRot=0x10;
constexpr std::size_t kDefType=0,kDefSgo=4,kDefName=0xC,kDefDurability=0x18;
constexpr std::size_t kEntryParts=4,kEntryPartCount=8,kEntryC=0xC,kEntryNameFields[3]={0x10,0x14,0x18};
constexpr std::size_t kPartNameFields[6]={4,0x14,0x18,0x20,0x28,0x30};
constexpr std::size_t kPartKind=0,kPartRot=8,kPartMode=0x38,kPartVec3=0xC,kPartVec4=0x10,kPartF1C=0x1C,kPartF24=0x24,kPartF2C=0x2C;
constexpr std::size_t kFragmentHeads=0x60;     // the fake mapb header (0x40) and mapo header (0x20)

struct Place {
    std::uint32_t local=0;          // the index 0x1169B0 is given (past the map's records: no stock lookup matches it)
    float pos[3]{};                 // the physics world's position (world minus the origin)
    float yaw=0.0f;                 // radians about +y
    std::uint64_t omit=0;           // parts left out (bit k: part k; broken off, or all of them when destroyed)
};
struct Layout { std::size_t mapb=0,mapo=0,record=0,def=0,entry=0,sgo=0,size=0; std::uint32_t parts=0; };

namespace detail {
inline std::size_t Align(std::size_t x,std::size_t a) noexcept { return (x+a-1)&~(a-1); }
inline void Put32(unsigned char* b,std::size_t at,std::int32_t v) noexcept { std::memcpy(b+at,&v,4); }
inline void PutF(unsigned char* b,std::size_t at,float v) noexcept { std::memcpy(b+at,&v,4); }
inline bool Rel(std::int64_t to,std::int64_t from,std::int32_t& out) noexcept {
    const std::int64_t d=to-from;
    if(d<INT32_MIN || d>INT32_MAX)return false;
    out=static_cast<std::int32_t>(d);
    return true;
}
}  // namespace detail

// The buffer a prop of this template needs at most (every part kept, every name at its longest).
inline std::size_t FragmentSize(const TemplateView& t) noexcept {
    using detail::Align;
    std::size_t s=kFragmentHeads+Align(kRecordSize,16)+Align(kDefSize,16)+Align(kEntrySize,16);
    s+=Align(4*static_cast<std::size_t>(t.parts),16);
    s+=static_cast<std::size_t>(t.parts)*(Align(kPartSize,16)+48+15);      // each part 16-aligned, its three vectors
    s+=(static_cast<std::size_t>(t.parts)*6+4)*(2*kWide+1);                 // the names, each 2-aligned
    s+=Align(t.sgoBytes,16)+16;
    return Align(s,16);
}

// Lays the prop's fragment out in `buf` (zeroed first): the fake mapb header, the record (the template's, with the def,
// position and rotation written), the def (type, SGO, name, durability), the SGO, the fake mapo header, the entry (its
// +0xC and names), the parts kept and their vectors and names. All offsets are inside the buffer. False when `cap` is
// short or the local index does not fit.
inline bool BuildPropFragment(unsigned char* buf,std::size_t cap,const TemplateView& t,const Place& place,Layout& out) noexcept {
    using namespace detail;
    if(!buf || cap<FragmentSize(t))return false;
    std::memset(buf,0,cap);
    Layout o;
    o.mapb=0;
    o.mapo=0x40;
    o.record=kFragmentHeads;
    o.def=Align(o.record+kRecordSize,16);
    o.entry=Align(o.def+kDefSize,16);
    std::uint32_t kept=0;
    for(std::uint32_t k=0;k<t.parts;++k)if(!(k<64 && (place.omit>>k)&1u))++kept;
    o.parts=kept;
    const std::size_t array=Align(o.entry+kEntrySize,16);
    std::size_t s=Align(array+4*static_cast<std::size_t>(kept),16);
    std::int32_t rel=0;
    const std::int64_t recordsAt=static_cast<std::int64_t>(o.record)-static_cast<std::int64_t>(place.local)*static_cast<std::int64_t>(kRecordSize);
    if(!Rel(recordsAt,static_cast<std::int64_t>(o.mapb),rel))return false;
    Put32(buf,o.mapb+kMapbRecords,rel);
    Put32(buf,o.mapb+kMapbRecordCount,1);
    const std::int64_t entriesAt=static_cast<std::int64_t>(o.entry)-static_cast<std::int64_t>(place.local)*static_cast<std::int64_t>(kEntrySize);
    if(!Rel(entriesAt,static_cast<std::int64_t>(o.mapo),rel))return false;
    Put32(buf,o.mapo+kMapoEntries,rel);
    // The record: the template's (its rotation's x / z and the fields after it kept), the def, position and yaw written.
    std::memcpy(buf+o.record,t.Record(),kRecordSize);
    Put32(buf,o.record+kRecDef,static_cast<std::int32_t>(o.def-o.record));
    for(int i=0;i<3;++i)PutF(buf,o.record+kRecPos+4*static_cast<std::size_t>(i),place.pos[i]);
    PutF(buf,o.record+kRecRot+4,static_cast<float>(static_cast<double>(place.yaw)*180.0/kPi));
    // The def.
    Put32(buf,o.def+kDefType,t.defType);
    PutF(buf,o.def+kDefDurability,t.durability);
    auto wide=[&](const unsigned char* field,std::size_t base,std::size_t at) noexcept {
        const int n=WideField(field);
        if(n<=0){Put32(buf,at,0);return;}
        s=Align(s,2);
        std::memcpy(buf+s,field,2*static_cast<std::size_t>(n));
        Put32(buf,at,static_cast<std::int32_t>(static_cast<std::int64_t>(s)-static_cast<std::int64_t>(base)));
        s+=2*static_cast<std::size_t>(n)+2;
    };
    wide(t.DefName(),o.def+kDefName,o.def+kDefName);
    // The entry.
    Put32(buf,o.entry+kEntryParts,static_cast<std::int32_t>(array-o.entry));
    Put32(buf,o.entry+kEntryPartCount,static_cast<std::int32_t>(kept));
    PutF(buf,o.entry+kEntryC,t.entryC);
    for(int i=0;i<3;++i)wide(t.EntryName(i),o.entry,o.entry+kEntryNameFields[i]);
    // The parts kept.
    std::uint32_t slot=0;
    for(std::uint32_t k=0;k<t.parts;++k) {
        if(k<64 && (place.omit>>k)&1u)continue;
        const unsigned char* const src=t.Part(k);
        s=Align(s,16);
        const std::size_t part=s;
        s+=Align(kPartSize,16);
        Put32(buf,array+4*static_cast<std::size_t>(slot),static_cast<std::int32_t>(part-(array+4*static_cast<std::size_t>(slot))));
        ++slot;
        Put32(buf,part+kPartKind,Get<std::int32_t>(src+kPKind));
        PutF(buf,part+kPartF1C,Get<float>(src+kPF1C));
        PutF(buf,part+kPartF24,Get<float>(src+kPF24));
        PutF(buf,part+kPartF2C,Get<float>(src+kPF2C));
        const std::uint32_t flags=Get<std::uint32_t>(src+kPFlags);
        if(flags&1u) {
            const std::size_t v=s;s+=16;
            std::memcpy(buf+v,src+kPV3,12);
            Put32(buf,part+kPartVec3,static_cast<std::int32_t>(v-part));
        }
        if(flags&2u) {
            const std::size_t v=s;s+=16;
            std::memcpy(buf+v,src+kPV4,16);
            Put32(buf,part+kPartVec4,static_cast<std::int32_t>(v-part));
        }
        if(flags&4u) {
            const std::size_t v=s;s+=16;
            std::memcpy(buf+v,src+kPRot,16);
            Put32(buf,part+kPartRot,static_cast<std::int32_t>(v-part));
        }
        Put32(buf,part+kPartMode,Get<std::int32_t>(src+kPMode));
        for(int i=0;i<6;++i)wide(t.PartName(k,i),part,part+kPartNameFields[i]);
    }
    // The SGO, whole (its offsets are its own), the def pointing at it.
    if(t.sgoBytes) {
        s=Align(s,16);
        o.sgo=s;
        std::memcpy(buf+s,t.Sgo(),t.sgoBytes);
        s+=t.sgoBytes;
        Put32(buf,o.def+kDefSgo,static_cast<std::int32_t>(o.sgo-(o.def+kDefSgo)));
    }
    o.size=Align(s,16);
    if(o.size>cap)return false;
    out=o;
    return true;
}

// The object's matrix (row-major, rows x, y, z, translation, the game's D3D layout) for a yaw about +y at `pos`.
inline void YawMatrix(float yaw,const float pos[3],float m[16]) noexcept {
    const float c=std::cos(yaw),s=std::sin(yaw);
    const float r[16]={c,0,-s,0, 0,1,0,0, s,0,c,0, pos[0],pos[1],pos[2],1};
    std::memcpy(m,r,sizeof r);
}

// ---------------------------------------------------------------------------------------------------- the states
// A prop's destruction state. Built from events whose effect does not depend on their order (destroyed is sticky, hp
// only goes down, broken parts only add), so the host's numbered events give every machine the same state however they
// arrive (the room channel carries them beside the terrain edits: docs/notes/streamworld-props.md §4).
struct State { bool destroyed=false; float hp=-1.0f; std::uint64_t broken=0; };   // hp < 0: untouched (the def's)
enum class EventKind : std::uint8_t { kHp=1,kBroken=2,kDestroyed=3 };
struct StateEvent {
    std::uint32_t seq=0;            // the host's running number (applied once)
    std::uint64_t id=0;             // the prop
    EventKind kind=EventKind::kHp;
    float hp=0.0f;                  // kHp: the hp left (>= 0)
    std::uint64_t parts=0;          // kBroken: the parts broken off (bit k: part k)
};
constexpr char kStateMagic[4]={'S','W','P','S'};
constexpr std::uint32_t kStateVersion=1;
constexpr std::size_t kStateEventBytes=4+8+1+4+8;

inline bool ValidStateEvent(const StateEvent& e) noexcept {
    if(!e.seq || !e.id)return false;
    switch(e.kind) {
    case EventKind::kHp: return std::isfinite(e.hp) && e.hp>=0.0f;
    case EventKind::kBroken: return e.parts!=0;
    case EventKind::kDestroyed: return true;
    }
    return false;
}

class States {
public:
    // False (nothing done) when invalid or its seq was applied.
    bool Apply(const StateEvent& e) {
        if(!ValidStateEvent(e) || all_.count(e.seq))return false;
        all_.emplace(e.seq,e);
        State& s=byId_[e.id];
        switch(e.kind) {
        case EventKind::kHp: s.hp=s.hp<0.0f ? e.hp : (std::min)(s.hp,e.hp);break;
        case EventKind::kBroken: s.broken|=e.parts;break;
        case EventKind::kDestroyed: s.destroyed=true;break;
        }
        return true;
    }
    State Of(std::uint64_t id) const {
        const auto it=byId_.find(id);
        return it==byId_.end() ? State{} : it->second;
    }
    // f(id, state) for every prop an event named, by id.
    template<class F> void Each(F&& f) const { for(const auto& kv:byId_)f(kv.first,kv.second); }
    std::size_t Count() const noexcept { return all_.size(); }
    std::uint32_t LastSeq() const noexcept { return all_.empty() ? 0u : all_.rbegin()->first; }
    void Clear() { all_.clear();byId_.clear(); }
    // "SWPS", version, count, then per event seq u32, id u64, kind u8, hp f32, parts u64 (seq order, little-endian).
    std::vector<unsigned char> Serialize() const {
        std::vector<unsigned char> b;
        b.reserve(12+all_.size()*kStateEventBytes);
        b.insert(b.end(),kStateMagic,kStateMagic+4);
        Put(b,kStateVersion,4);Put(b,static_cast<std::uint32_t>(all_.size()),4);
        for(const auto& kv:all_) {
            const StateEvent& e=kv.second;
            std::uint32_t hp;std::memcpy(&hp,&e.hp,4);
            Put(b,e.seq,4);Put(b,e.id,8);b.push_back(static_cast<unsigned char>(e.kind));Put(b,hp,4);Put(b,e.parts,8);
        }
        return b;
    }
    // Adds a serialised table's events. False (and nothing added) on a malformed buffer.
    bool Deserialize(const unsigned char* p,std::size_t n) {
        if(n<12 || std::memcmp(p,kStateMagic,4)!=0 || Take(p+4,4)!=kStateVersion)return false;
        const std::uint64_t count=Take(p+8,4);
        if((n-12)%kStateEventBytes || (n-12)/kStateEventBytes!=count)return false;
        std::vector<StateEvent> evs;
        for(std::uint64_t i=0;i<count;++i) {
            const unsigned char* q=p+12+i*kStateEventBytes;
            StateEvent e;
            e.seq=static_cast<std::uint32_t>(Take(q,4));e.id=Take(q+4,8);e.kind=static_cast<EventKind>(q[12]);
            const std::uint32_t hp=static_cast<std::uint32_t>(Take(q+13,4));std::memcpy(&e.hp,&hp,4);
            e.parts=Take(q+17,8);
            if(!ValidStateEvent(e))return false;
            evs.push_back(e);
        }
        for(const StateEvent& e:evs)Apply(e);
        return true;
    }
    std::uint64_t Hash() const {
        const std::vector<unsigned char> b=Serialize();
        return terraindig::Fnv1a64(b.data(),b.size());
    }
private:
    static void Put(std::vector<unsigned char>& b,std::uint64_t v,int bytes) { for(int i=0;i<bytes;++i)b.push_back(static_cast<unsigned char>(v>>(8*i))); }
    static std::uint64_t Take(const unsigned char* p,int bytes) noexcept { std::uint64_t v=0;for(int i=0;i<bytes;++i)v|=std::uint64_t{p[i]}<<(8*i);return v; }
    std::map<std::uint32_t,StateEvent> all_;
    std::map<std::uint64_t,State> byId_;
};

// A state event's data on the room's block state channel (streamworld_net.h StateChannel::objects; the seq and the
// prop's world x / z are the channel's own fields): u8 version 1, u8 kind, u64 id, f32 hp, u64 parts.
constexpr std::size_t kEventDataBytes=22;
constexpr std::uint8_t kEventDataVersion=1;
inline void EncodeEventData(const StateEvent& e,unsigned char out[kEventDataBytes]) noexcept {
    out[0]=kEventDataVersion;
    out[1]=static_cast<unsigned char>(e.kind);
    std::memcpy(out+2,&e.id,8);
    std::memcpy(out+10,&e.hp,4);
    std::memcpy(out+14,&e.parts,8);
}
// False when the data is not a version 1 event or the event is not valid (the seq given).
inline bool DecodeEventData(std::uint32_t seq,const unsigned char* p,std::size_t n,StateEvent& e) noexcept {
    if(!p || n!=kEventDataBytes || p[0]!=kEventDataVersion)return false;
    StateEvent r;
    r.seq=seq;
    r.kind=static_cast<EventKind>(p[1]);
    std::memcpy(&r.id,p+2,8);
    std::memcpy(&r.hp,p+10,4);
    std::memcpy(&r.parts,p+14,8);
    if(!ValidStateEvent(r))return false;
    e=r;
    return true;
}

// What a live object's state says against what the table holds (the host posts the difference): destroyed newly; parts
// broken off that the table does not have (`broken`: the template's part bits); the hp down by at least `hpStep` of the
// def's (small hits are not worth an event each; the destroyed one carries hp 0 and stands for everything else).
struct Seen { bool destroyed=false; float hp=0.0f; std::uint64_t broken=0; };
inline int NewEvents(const State& known,const Seen& now,float durability,float hpStep,StateEvent out[2]) noexcept {
    int n=0;
    if(now.destroyed && !known.destroyed){out[n]=StateEvent{};out[n].kind=EventKind::kDestroyed;++n;return n;}
    if(known.destroyed)return 0;
    if(now.broken & ~known.broken){out[n]=StateEvent{};out[n].kind=EventKind::kBroken;out[n].parts=now.broken|known.broken;++n;}
    if(!std::isfinite(now.hp))return n;
    const float was=known.hp<0.0f ? durability : known.hp;
    const float hp=(std::max)(now.hp,0.0f);
    if(was-hp>=hpStep*durability && hp<was){out[n]=StateEvent{};out[n].kind=EventKind::kHp;out[n].hp=hp;++n;}
    return n;
}
// A standing single another machine felled falls here too: the room has it destroyed, and nothing else plays its fall
// (`managed`: the storey collapse's, whose falls BULD plays).
inline bool FollowsFall(const State& room,bool managed) noexcept { return room.destroyed && !managed; }
// Whether a single is marked as one there is nothing of (never built, nothing to follow): its state builds nothing (Build::none)
// and nothing of it is here (`idle`). One still being built or standing is not: a fall another machine reports has to be played
// on it first (Fall), and it is asked again once it is gone. `was`: marked already.
inline bool NothingOf(bool buildsNothing,bool idle,bool was) noexcept { return buildsNothing && (idle || was); }
// What a single makes of the room's fall of it.
enum class Fall : std::uint8_t { kNone,kWait,kNow };   // nothing to do; asked again (not standing yet); falls now
struct Standing { bool nothing=false,fell=false,ruin=false,building=false,placed=false; };   // NothingOf's; fell here; built destroyed; queued or ready
inline Fall FallOf(const State& room,bool managed,const Standing& s) noexcept {
    if(s.nothing || s.fell || s.ruin || !(s.building || s.placed) || !FollowsFall(room,managed))return Fall::kNone;
    return s.placed ? Fall::kNow : Fall::kWait;
}
// The template part the j-th part of what was built is: the j-th part `omit` kept (-1: none, j past them).
inline int TemplatePart(std::uint32_t parts,std::uint64_t omit,std::uint32_t j) noexcept {
    std::uint32_t seen=0;
    for(std::uint32_t k=0;k<parts && k<kMostParts;++k) {
        if(omit>>k&1u)continue;
        if(seen++==j)return static_cast<int>(k);
    }
    return -1;
}

// The template's parts a built Preload's records show broken off: `drawn(j)` 0 a hidden record, `entry(j)` which part of
// what was built record j is (-1 none: the root, record 0 of every Preload).
template<class Drawn,class Entry> std::uint64_t BrokenMask(std::uint32_t parts,std::uint64_t omit,std::uint64_t records,Drawn&& drawn,Entry&& entry) {
    std::uint64_t broken=0;
    for(std::uint64_t j=0;j<records;++j) {
        if(drawn(j)!=0)continue;
        const int at=entry(j);
        const int k=at<0 ? -1 : TemplatePart(parts,omit,static_cast<std::uint32_t>(at));
        if(k>=0)broken|=std::uint64_t{1}<<k;
    }
    return broken;
}

// What a prop is built as from its state: nothing (destroyed and the template has no `_gr` ground: nothing of it is
// left standing), or the template with the parts in `omit` left out (destroyed: every part, the `_gr` ground alone --
// the stock end state, docs/notes/streamworld-props.md §3), and the hp to write after the object is made (< 0: the def's).
// A template with a storey structure keeps the storeys still carried: from the lowest one broken off up, none is
// (the collapse's end state, whatever of it was still falling when the block went); all of them gone is destroyed.
// Its omit is so always the top storeys: the Preload's part j is the template's part j.
struct Build { bool none=false; std::uint64_t omit=0; float hp=-1.0f; bool destroyed=false; };
inline Build BuildFor(const TemplateView& t,const State& s) noexcept {
    Build b;
    const std::uint64_t all=t.parts>=64 ? ~std::uint64_t{0} : ((std::uint64_t{1}<<t.parts)-1);
    if(s.destroyed) {
        b.destroyed=true;
        b.omit=all;
        b.hp=0.0f;
        b.none=detail::WideField(t.EntryName(0))<=0;
        return b;
    }
    b.omit=s.broken&all;
    if(t.structureBytes && b.omit) {
        std::uint32_t low=0;
        while(!(b.omit>>low&1u))++low;
        b.omit=all&~((std::uint64_t{1}<<low)-1);
        if(b.omit==all) {
            b.destroyed=true;b.hp=0.0f;
            b.none=detail::WideField(t.EntryName(0))<=0;
            return b;
        }
    }
    if(b.omit==all){b.omit&=~std::uint64_t{1};}   // every part broken off but not destroyed: the first stays (the root)
    b.hp=s.hp;
    return b;
}

// ---------------------------------------------------------------------------------------------------- motion
// The mover's velocity for the look-ahead: each step (at least `minDt` s apart) its raw Δpos/dt eased in with time
// constant `tauS` (a slow frame's one long step does not swing the lead by its noise). A step farther than `jumpM` m
// plus what `mostSpeed` covers in it is a jump (a warp, a respawn, a script's teleport: run 2, 2026-12-14, the
// terrain racetrack's front warp checks put the soldier 2.5–4.3 km off at once, 70072 m/s by Δpos/dt): its position
// taken, the velocity zeroed, no speed made of it.
struct MotionParams { double jumpM=300.0,mostSpeed=400.0,tauS=1.0,minDt=0.05; };
struct Motion { bool have=false; double x=0.0,z=0.0,vx=0.0,vz=0.0; std::uint64_t ms=0; };
enum class Moved { kWait, kStart, kStep, kJump };
inline Moved TrackMotion(Motion& m,double x,double z,std::uint64_t ms,const MotionParams& p,double* jumped=nullptr) noexcept {
    if(!std::isfinite(x) || !std::isfinite(z))return Moved::kWait;
    if(!m.have){m.have=true;m.x=x;m.z=z;m.vx=m.vz=0.0;m.ms=ms;return Moved::kStart;}
    if(ms<m.ms)return Moved::kWait;
    const double dt=static_cast<double>(ms-m.ms)*0.001;
    const double dx=x-m.x,dz=z-m.z,d=std::sqrt(dx*dx+dz*dz);
    // A jump is taken on the sample it shows in, `minDt` or not: waiting it out (up to 50 ms, 3 steps at 60 /s) left
    // the frames already at the new spot judged as a run's (swprops6: the near singles missing there counted outside
    // the jump, `ready jump=0` for the block laid under the player) and the lead at the old spot.
    if(d>p.jumpM+p.mostSpeed*dt) {
        m.x=x;m.z=z;m.ms=ms;
        if(jumped)*jumped=d;
        m.vx=m.vz=0.0;
        return Moved::kJump;
    }
    if(dt<p.minDt)return Moved::kWait;
    m.x=x;m.z=z;m.ms=ms;
    const double a=1.0-std::exp(-dt/p.tauS);
    m.vx+=a*(dx/dt-m.vx);
    m.vz+=a*(dz/dt-m.vz);
    return Moved::kStep;
}

// ---------------------------------------------------------------------------------------------------- ahead
// The blocks whose props are made ready ahead of their terrain: within `reach` m of the mover now or where it will be
// `leadS` s from now (its speed capped at `mostSpeed`), nearest to that point first. The terrain ring is the player's
// kPlayerRadius (1536 m, src/streamworld.cpp); `reach` adds the margin the pack opens and Preload builds need.
// How many of a block's `n` items its watch reads this tick: all of them every `ticks` ticks, never all in one (every
// block of a mission's start is published in one tick: 1448 standing singles read together were 2 ms, 4 on a busy machine).
inline constexpr std::size_t WatchShare(std::size_t n,std::size_t ticks) noexcept { return ticks ? (n+ticks-1)/ticks : n; }

struct LeadParams { double reach=2048.0,leadS=6.0,mostSpeed=400.0; };
inline void PrefetchBlocks(double px,double pz,double vx,double vz,const LeadParams& lp,std::vector<sw::BlockKey>& out) {
    out.clear();
    double speed=std::sqrt(vx*vx+vz*vz);
    if(!std::isfinite(speed))speed=0.0,vx=0.0,vz=0.0;
    const double k=speed>lp.mostSpeed && speed>0.0 ? lp.mostSpeed/speed : 1.0;
    const double ax=px+vx*k*lp.leadS,az=pz+vz*k*lp.leadS;
    auto nearest=[](double x,double z,const sw::BlockKey& b) noexcept {
        const double x0=sw::BlockOriginX(b),z0=sw::BlockOriginZ(b);
        const double dx=x<x0 ? x0-x : (x>x0+sw::kBlock ? x-(x0+sw::kBlock) : 0.0);
        const double dz=z<z0 ? z0-z : (z>z0+sw::kBlock ? z-(z0+sw::kBlock) : 0.0);
        return std::sqrt(dx*dx+dz*dz);
    };
    const double lx=(std::min)(px,ax)-lp.reach,hx=(std::max)(px,ax)+lp.reach,lz=(std::min)(pz,az)-lp.reach,hz=(std::max)(pz,az)+lp.reach;
    std::vector<std::pair<double,sw::BlockKey>> got;
    for(std::int32_t bx=sw::BlockIndex(lx);bx<=sw::BlockIndex(hx);++bx)
        for(std::int32_t bz=sw::BlockIndex(lz);bz<=sw::BlockIndex(hz);++bz) {
            const sw::BlockKey b{bx,bz};
            const double d=(std::min)(nearest(px,pz,b),nearest(ax,az,b));
            if(d<=lp.reach)got.emplace_back(nearest(ax,az,b),b);
        }
    std::sort(got.begin(),got.end(),[](const auto& a,const auto& b){return a.first!=b.first ? a.first<b.first : a.second<b.second;});
    for(const auto& g:got)out.push_back(g.second);
}

// ---------------------------------------------------------------------------------------------------- tiers
// docs/notes/streamworld-props.md §8. A unit is a far group with its members, or a prop with none. Near (within `near` m of
// the mover's lead segment: where it is to where it will be `leadS` s on, its speed capped) a unit's members are the
// single props (collision, destruction, the AI's obstacle); otherwise its far group's low model, unless a member is
// destroyed or broken (then the singles stay, in their state); a prop with no far group is not there at all. A unit
// leaves near only past `near` + `leave` m (no flicker at the edge).
// The singles are built ahead (made ready, not placed) within `near` + `prep` m of the player, whatever the lead: the
// lead follows the eased velocity, so after a sharp turn (the racetrack's right-angle corners, a vehicle's) it points
// the old way and a unit on the new way came within `near` with nothing built (swprops6: a single missing for the frame
// its batch took, once a lap at the same corner). `prep` covers the build's frames at up to `mostSpeed`.
struct NearParams { double radius=500.0,leave=150.0,leadS=4.0,mostSpeed=400.0,prep=150.0; };
inline void LeadPoint(double px,double pz,double vx,double vz,const NearParams& np,double& ax,double& az) noexcept {
    double speed=std::sqrt(vx*vx+vz*vz);
    if(!std::isfinite(speed)){ax=px;az=pz;return;}
    const double k=speed>np.mostSpeed && speed>0.0 ? np.mostSpeed/speed : 1.0;
    ax=px+vx*k*np.leadS;az=pz+vz*k*np.leadS;
}
// Box: x0, z0, x1, z1 (world xz).
inline double PointBoxDistance(double x,double z,const double box[4]) noexcept {
    const double dx=x<box[0] ? box[0]-x : (x>box[2] ? x-box[2] : 0.0);
    const double dz=z<box[1] ? box[1]-z : (z>box[3] ? z-box[3] : 0.0);
    return std::sqrt(dx*dx+dz*dz);
}
inline double PointSegmentDistance(double x,double z,double px,double pz,double ax,double az) noexcept {
    const double ux=ax-px,uz=az-pz,uu=ux*ux+uz*uz;
    double t=uu>0.0 ? ((x-px)*ux+(z-pz)*uz)/uu : 0.0;
    t=t<0.0 ? 0.0 : (t>1.0 ? 1.0 : t);
    const double dx=px+ux*t-x,dz=pz+uz*t-z;
    return std::sqrt(dx*dx+dz*dz);
}
// The segment p..a against the box: 0 when they meet, else the nearest of the segment's ends to the box and the box's
// corners to the segment (a convex box and a segment apart are nearest there).
inline double SegmentBoxDistance(double px,double pz,double ax,double az,const double box[4]) noexcept {
    double t0=0.0,t1=1.0;
    const double d[2]={ax-px,az-pz},o[2]={px,pz},lo[2]={box[0],box[1]},hi[2]={box[2],box[3]};
    bool meet=true;
    for(int i=0;i<2 && meet;++i) {
        if(d[i]==0.0){if(o[i]<lo[i] || o[i]>hi[i])meet=false;continue;}
        double a=(lo[i]-o[i])/d[i],b=(hi[i]-o[i])/d[i];
        if(a>b)std::swap(a,b);
        t0=(std::max)(t0,a);t1=(std::min)(t1,b);
        if(t0>t1)meet=false;
    }
    if(meet)return 0.0;
    double best=(std::min)(PointBoxDistance(px,pz,box),PointBoxDistance(ax,az,box));
    const double cx[4]={box[0],box[2],box[2],box[0]},cz[4]={box[1],box[1],box[3],box[3]};
    for(int i=0;i<4;++i)best=(std::min)(best,PointSegmentDistance(cx[i],cz[i],px,pz,ax,az));
    return best;
}
// A prop's footprint in world xz: its hull turned by its yaw (YawMatrix: x' = x c + z s, z' = -x s + z c) about its
// position; the position alone when it has no hull.
inline void PropBox(const TemplateView& t,const Prop& p,double box[4]) noexcept {
    box[0]=box[2]=p.x;box[1]=box[3]=p.z;
    const double c=std::cos(static_cast<double>(p.yaw)),s=std::sin(static_cast<double>(p.yaw));
    const std::uint32_t n=(std::min)(t.hull,kMostHull);
    for(std::uint32_t i=0;i<n;++i) {
        float v[3];
        t.HullPoint(i,v);
        const double x=v[0]*c+v[2]*s+p.x,z=-v[0]*s+v[2]*c+p.z;
        box[0]=(std::min)(box[0],x);box[1]=(std::min)(box[1],z);box[2]=(std::max)(box[2],x);box[3]=(std::max)(box[3],z);
    }
}
inline void Grow(double box[4],const double other[4]) noexcept {
    box[0]=(std::min)(box[0],other[0]);box[1]=(std::min)(box[1],other[1]);
    box[2]=(std::max)(box[2],other[2]);box[3]=(std::max)(box[3],other[3]);
}
inline bool NearNow(bool was,double d,const NearParams& np) noexcept { return was ? d<=np.radius+np.leave : d<=np.radius; }
// Built ahead: `dNow` the unit's distance to the player (not the lead segment). Let go only past `leave` more, except
// on leaving near (`leftNear`): its singles are taken down then, and kept built ahead they would be built again at once.
inline bool PrepNow(bool was,bool leftNear,double dNow,const NearParams& np) noexcept {
    return was && !leftNear ? dNow<=np.radius+np.prep+np.leave : dNow<=np.radius+np.prep;
}
// A member's state that the far model cannot show: destroyed, or a part broken off.
inline bool Marked(const State& s) noexcept { return s.destroyed || s.broken; }
// What a unit shows (placed, or being placed): singles its members as props, far its far group's model. Handing over
// (near to far or back) the outgoing side stays until the incoming one is in: `singlesIn` every member that can be
// built placed, `farIn` the far model placed.
// `keep`: the singles already placed stay (the far model not in yet), none more is built for it.
// `held`: the player jumped away from it moments ago (kHoldMs): whole, it stands as it is, no far model made for it.
struct Show { bool singles=false,farModel=false,keep=false; };
inline Show UnitShow(bool hasFar,bool isNear,bool marked,bool singlesIn,bool farIn,bool held=false) noexcept {
    Show s;
    if(held && singlesIn && !isNear){s.keep=true;return s;}
    const bool wantSingles=isNear || (hasFar && marked);
    const bool wantFar=hasFar && !wantSingles;
    s.singles=wantSingles;
    s.keep=wantFar && !farIn;
    s.farModel=wantFar || (hasFar && farIn && !singlesIn);
    return s;
}
inline bool ItemWant(bool singles,bool keep,bool placed) noexcept { return singles || (keep && placed); }
// What a single is to be this frame: `want` it stands, `prep` it is made ready though not wanted (its unit's PrepNow; bound to `want` it
// was never made ahead, and each lap of run 23 missed one frame at a corner). `off`: the probe holds it down (RoomHold), neither.
struct ItemUse { bool want=false,prep=false; };
inline ItemUse UseOf(const Show& s,bool placed,bool unitPrep,bool off) noexcept {
    return off ? ItemUse{} : ItemUse{ItemWant(s.singles,s.keep,placed),unitPrep};
}
// The buildings round every living unit stand as those round the player do, wherever the player is: a unit fighting kilometres off walks
// round them, not into the place of one that then cannot come up when the player returns (run 21 of 2026-12-24: five buildings kept
// back for 0.4 to 15 s, one never up again). A unit of props with walls (Hollow) is warded while a body is within kWardNear of one of
// them, kept to kWardLeave more. 48 m: a vehicle at 40 m/s is over a second away, a batch is built and attached in 2 to 5 frames. One
// flying is as far as it is over the roof. Measured over the real tables (56 units): one fight 40 to 250 props more, eight of them 220
// to 530, every unit on its own 730 to 1140; within 500 m of a player in a city stand 680 to 1450. So kWardMost is past what a fight takes; the
// nearest first when it is not. Asked every kWardTicks (a unit covers 5 m in it) and whenever a block comes live.
inline constexpr double kWardNear=48.0,kWardLeave=16.0;
inline constexpr std::size_t kWardMost=2048;
inline constexpr std::uint64_t kWardTicks=8;
// From a body to a building: `flat` to its footprint, and up over its roof.
inline double WardGap(double flat,double y,double roof) noexcept { return std::hypot(flat,(std::max)(0.0,y-roof)); }
inline bool WardNow(bool was,double gap) noexcept { return gap<=kWardNear+(was ? kWardLeave : 0.0); }
// One to be warded: `cost` the singles it adds (0: the player's near has them standing anyway).
struct WardAsk { double gap=0.0; std::size_t cost=0; bool was=false; void* of=nullptr; bool on=false; };
// Which of them are, the nearest first while they come to kWardMost singles (one standing counts as kWardLeave nearer: no swapping back
// and forth). How many are not.
inline std::size_t GrantWards(std::vector<WardAsk>& asks,std::size_t most=kWardMost) {
    const auto turn=[](const WardAsk& a){return a.gap-(a.was ? kWardLeave : 0.0);};
    std::sort(asks.begin(),asks.end(),[&](const WardAsk& a,const WardAsk& b){return turn(a)<turn(b);});
    std::size_t sum=0,refused=0;
    for(WardAsk& a:asks) {
        a.on=a.cost==0 || sum+a.cost<=most;
        if(a.on)sum+=a.cost;else ++refused;
    }
    return refused;
}
// How far a single is for the build's and the attach's order: its own way to the player's lead, one warded (`gap`>=0) no farther than
// just past the player's near radius: after what stands round the player, before what is only on its way.
inline double TurnDist(double lead,double gap,double radius) noexcept { return gap<0.0 ? lead : (std::min)(lead,radius+gap); }

// The stock AI's command ring (docs/re/npc-navmesh-re.md §7): 0x2800 bytes of 16 less 0x400 kept, so 576 cells, handed on and handed back 256 at
// a time. The AI's thread takes nothing from it while it works out a step, and a push into a full one waits for it on the game's
// thread (0x51D00): run 21, 1448 obstacles of 6 cells told at 64 a tick, each tick waiting 1 to 4.6 s. An obstacle is only told while
// the ring has the room and kRingKeep besides for the game's own commands of the frame; the rest stay owed, and nobody waits.
inline constexpr int kRingCells=576,kRingBatch=256,kObstacleCells=6,kRingKeep=128;
static_assert(kRingCells-(kRingBatch-1)>kObstacleCells+kRingKeep,"an idle AI holds back up to 255 cells it has read: there must still be room");
inline bool RingTakes(int room) noexcept { return room>=kObstacleCells+kRingKeep; }

// The worker's order: the wanted before what is only built ahead (PrepNow), the nearest first.
inline bool BuildFirst(bool want,double dist,bool otherWant,double otherDist) noexcept {
    return want!=otherWant ? want : dist<otherDist;
}
// A batch and how many are out at once (one being built, the next behind it: no wait for a tick between).
inline constexpr std::size_t kBatchMost=32,kBatches=2;
// What stands in the near radius of the player now is attached whatever else the tick took, this many of it at least (10-20 us each on the
// thread's own clock: under a millisecond), before anything further off. The tick's budget is the wall clock's: a tick another program
// took the processor from (82 ms in run 10 of 2026-12-23), or a landing's that waited for the worker (4.6 ms there), had none of it left,
// so one was attached, and four laid out, and the walls beside the player came four a frame.
inline constexpr std::size_t kAttachLeast=64;
inline std::size_t AttachLeast(std::size_t here) noexcept { return (std::max)(std::size_t{1},(std::min)(here,kAttachLeast)); }
// One kept back for a body in its place comes after those not, whichever was looked at longest ago first: a look counts as one attached
// (it costs as much), so a row of them neither runs on past the budget nor keeps the ones behind them out.
struct AttachTurn { bool here=false,waits=false; std::uint64_t looked=0; double dist=0; };
inline bool AttachFirst(const AttachTurn& a,const AttachTurn& b) noexcept {
    if(a.here!=b.here)return a.here;
    if(a.waits!=b.waits)return b.waits;
    if(a.waits && a.looked!=b.looked)return a.looked<b.looked;
    return a.dist<b.dist;
}

// ---------------------------------------------------------------------------------------------------- let go and back
// An item's life: idle (nothing laid out) -> queued (laid out, in the worker's batch) -> ready (its Preload built) ->
// placed (its object attached) -> going (Delete asked, waited for to expire) -> idle. failed: not tried again until its
// block is published anew; stuck: its object would not expire (what it holds waits for that among the leftovers).
enum class ItemSt : std::uint8_t { kIdle,kQueued,kReady,kPlaced,kGoing,kFailed,kStuck };
// What stood round the player when it jumped is held this long: neither handed to its far model nor let go with its block. A whole
// city block takes some 50 ticks to build again (a worker batch of 32 a tick), and one who comes right back stood in it without walls.
inline constexpr std::uint64_t kHoldMs=3000;
// Whether a block is held when the player jumps: one live a tick ago (`tornNow`: let go in this very tick, before the jump was seen),
// however often it was held before. One let go earlier was not near the player any more: its units' near is of then.
inline bool HoldAnew(bool active,bool tearing,bool tornNow) noexcept { return active || (tearing && tornNow); }
// Whether a block whose record went (every item of it let go since `tornAt`) was flown away from, so the same way round takes it down
// again: it had props standing, and the player had not jumped within `windowMs` before (`jumpAt`; 0: never). A block that only left the
// stream's window and stayed within the prefetch's reach never comes here: it is brought back with all that stood in it.
inline bool FlownFrom(bool placed,std::uint64_t jumpAt,std::uint64_t tornAt,std::uint64_t windowMs) noexcept {
    return placed && !(jumpAt && tornAt<jumpAt+windowMs);
}
// A block's items let go, a share a tick: `take(i)` for each placed or ready one while `more()`, those held passed over until the hold
// ends (`holding`). True: none left to take (the going ones may still be about).
struct TearWalk {
    std::size_t to=0;
    bool passed=false;   // a held one was passed over
    template<class StOf,class HeldOf,class More,class Take>
    bool Step(std::size_t n,bool holding,StOf stOf,HeldOf heldOf,More more,Take take) {
        if(passed && !holding){to=0;passed=false;}
        for(;to<n && more();++to) {
            const ItemSt st=stOf(to);
            if(st!=ItemSt::kPlaced && st!=ItemSt::kReady)continue;
            if(holding && heldOf(to)){passed=true;continue;}
            take(to);
        }
        return to>=n && !passed;
    }
};
// An item of a block wanted again while it was being let go: what still stands or is built stays, what is going goes on (then it is
// idle: built again like any other), one given up on is tried anew, as a new record would.
inline ItemSt BackSt(ItemSt s) noexcept { return s==ItemSt::kFailed || s==ItemSt::kStuck ? ItemSt::kIdle : s; }
// A single still standing in a block that is back, felled by the room while nobody was there: what is left of it takes its place, no
// collapse played for one who comes back to it. It is out of the draw at once, and taken down by the tick's share (TakeNearest).
inline bool RuinAtOnce(ItemSt s,Fall room) noexcept { return s==ItemSt::kPlaced && room==Fall::kNow; }
// `take` of each of `all` (`dist` to the player), the nearest first, while `more()`: what is left waits for the next tick. How many.
template<class T,class More,class Take> std::size_t TakeNearest(std::vector<T>& all,More more,Take take) {
    std::sort(all.begin(),all.end(),[](const T& a,const T& b){return a.dist<b.dist;});
    std::size_t n=0;
    for(;n<all.size() && more();++n)take(all[n]);
    return n;
}

// ---------------------------------------------------------------------------------------------------- at the player's feet
// What is wanted within this of the player is built and attached in the very tick (the ground under it is laid the same way): nobody walks into a building's place before the building. Only a landing has any; walking, it was built 500 m ahead.
// The tick waits for the worker so long after each landing, no longer: kFeetWaitMs in all, whatever ticks it is spread over. At most the
// two batches out and the landing's own are waited for, and a batch of 32 took no more than a frame in run 7 (1448 built in 46 ticks,
// 750 ms): three frames at 60 fps. What is not there by then comes by the ordinary batches, the nearest first.
inline constexpr double kFeetWaitMs=50.0;
enum class FeetDo : std::uint8_t { kDone,kBegin,kWait };
// What the landing's tick does next: `queued` of its buildings in a batch out, `idle` in none; `out` of `most` batches; `begin`: one more
// may be tried (a slot is free, and no try has laid nothing out yet); `left` ms to wait.
inline FeetDo FeetNext(std::size_t queued,std::size_t idle,std::size_t out,std::size_t most,bool begin,double left) noexcept {
    if(!(left>0.0))return FeetDo::kDone;
    if(idle && begin && out<most)return FeetDo::kBegin;
    return out && (queued || (idle && begin)) ? FeetDo::kWait : FeetDo::kDone;
}
inline constexpr double kFootReach=10.0,kCloseReach=60.0;   // the second: what the probe reads apart (`SWPROP return close_ms`)
// A prop's hull as a rectangle on the ground under its yaw (YawMatrix's rows: x (c, 0, -s), z (s, 0, c)), and its height over the prop's place.
struct Footprint {
    double x=0,z=0,yaw=0,lo[2]{1,1},hi[2]{-1,-1},foot=0,top=0;   // lo > hi: none
    bool Holds(double wx,double wz,double margin) const noexcept {
        const double c=std::cos(yaw),s=std::sin(yaw),dx=wx-x,dz=wz-z,u=dx*c-dz*s,v=dx*s+dz*c;
        return lo[0]<=hi[0] && u>=lo[0]-margin && u<=hi[0]+margin && v>=lo[1]-margin && v<=hi[1]+margin;
    }
};
inline Footprint FootprintOf(const TemplateView& t,const Prop& p) noexcept {
    Footprint f;
    f.x=p.x;f.z=p.z;f.yaw=p.yaw;
    const std::uint32_t n=(std::min)(t.hull,kMostHull);
    for(std::uint32_t i=0;i<n;++i) {
        float v[3];
        t.HullPoint(i,v);
        if(!i){f.lo[0]=f.hi[0]=v[0];f.lo[1]=f.hi[1]=v[2];f.foot=f.top=v[1];}
        f.lo[0]=(std::min)(f.lo[0],double{v[0]});f.hi[0]=(std::max)(f.hi[0],double{v[0]});
        f.lo[1]=(std::min)(f.lo[1],double{v[2]});f.hi[1]=(std::max)(f.hi[1],double{v[2]});
        f.foot=(std::min)(f.foot,double{v[1]});f.top=(std::max)(f.top,double{v[1]});
    }
    return f;
}
// Whether a prop is walls round a hollow (def types 1 and 11, a map's buildings): its collision is the faces alone, so one inside it
// when it comes up is shut in for good. A tree or a clump (type 6) is trunks one walks between, whatever its hull's box holds.
inline bool Hollow(const TemplateView& t) noexcept { return t.defType==1 || t.defType==11; }
inline constexpr double kBodyTall=1.8,kBodyRadius=0.6,kRoofSkin=0.5;   // m; the last: feet this little under the roof stand on it
// Whether a body with its feet at (wx, y, wz) would be shut in by a building coming up at `base` (world): within its hull's outline
// (not only the rectangle round it) and its height.
inline bool ShutsIn(const TemplateView& t,const Prop& p,double base,double wx,double y,double wz) {
    if(!Hollow(t) || t.hull<3)return false;
    const Footprint f=FootprintOf(t,p);
    if(y>=base+f.top-kRoofSkin || y+kBodyTall<=base+f.foot || !f.Holds(wx,wz,0.0))return false;
    // Outside a convex outline all its points lie within half a turn round the body.
    const double c=std::cos(f.yaw),s=std::sin(f.yaw),dx=wx-p.x,dz=wz-p.z,u=dx*c-dz*s,v=dx*s+dz*c;
    double angle[kMostHull];
    std::uint32_t n=0;
    for(std::uint32_t i=0;i<t.hull && i<kMostHull;++i) {
        float q[3];
        t.HullPoint(i,q);
        if(std::hypot(q[0]-u,q[2]-v)>1.0e-6)angle[n++]=std::atan2(q[2]-v,q[0]-u);
    }
    if(n<3)return false;
    std::sort(angle,angle+n);
    double gap=angle[0]+2.0*kPi-angle[n-1];
    for(std::uint32_t i=1;i<n;++i)gap=(std::max)(gap,angle[i]-angle[i-1]);
    return gap<kPi;
}
// A building, or a trunk, as WayOut sees it: `stands`: in the world already (what is under one there is its roof or its inside).
struct Solid { Footprint at; bool stands=false; };
// What of a prop stands on the ground: a building's rectangle, a tree's or a clump's trunks each on its own. solid(const Footprint&).
template<class F> void EachSolid(const TemplateView& t,const Prop& p,F&& solid) {
    if(Hollow(t) && t.hull)solid(FootprintOf(t,p));
    for(std::uint32_t i=0;i<t.stems;++i) {
        float v[3];
        t.Stem(i,v);
        Footprint f;
        f.x=p.x;f.z=p.z;f.yaw=p.yaw;
        f.lo[0]=double{v[0]}-v[2];f.hi[0]=double{v[0]}+v[2];f.lo[1]=double{v[1]}-v[2];f.hi[1]=double{v[1]}+v[2];
        solid(f);
    }
}
// An intercepted round no longer has a native explosion. Resolve it
// against persistent oriented hulls, once per prop even for a grove.
inline bool BlastTouches(const Footprint& f,const sw::FarShell& shot,double base,bool trunk) noexcept {
    const double c=std::cos(f.yaw),s=std::sin(f.yaw),x=shot.x-f.x,z=shot.z-f.z;
    const double u=x*c-z*s,v=x*s+z*c;
    if(f.lo[0]>f.hi[0] || f.lo[1]>f.hi[1])return false;
    const double dy=shot.y-base-std::clamp(shot.y-base,f.foot,f.top);
    if(trunk) {
        // The stored trunk is a circle in plan and has no crown height.
        return std::hypot(u-.5*(f.lo[0]+f.hi[0]),v-.5*(f.lo[1]+f.hi[1]))<=
            .5*(f.hi[0]-f.lo[0])+std::sqrt((std::max)(0.,shot.radius*shot.radius-dy*dy)) && std::abs(dy)<=shot.radius;
    }
    const double du=u-std::clamp(u,f.lo[0],f.hi[0]),dv=v-std::clamp(v,f.lo[1],f.hi[1]);
    return du*du+dv*dv+dy*dy<=shot.radius*shot.radius;
}
inline bool BlastState(const sw::FarShell& shot,const State& state,float durability,StateEvent& e) noexcept {
    if(state.destroyed || !(shot.damage>0) || !std::isfinite(shot.damage))return false;
    const float hp=state.hp>=0 ? state.hp : durability;
    const auto power=terraindig::DemolitionStrength(shot.flags);
    if(!power || (!(hp>0) && power<2))return false;
    e.hp=power==2 ? 0.f : (std::max)(0.f,hp-shot.damage);
    e.kind=e.hp>0 ? EventKind::kHp : EventKind::kDestroyed;
    return e.hp!=hp || e.kind==EventKind::kDestroyed;
}
struct Spot { bool ok=false; double x=0,y=0,z=0; };
// What is to be put clear of the solids: a body (a circle), or a vehicle: its box along the world's axes (half its size) and air round it.
struct Shape {
    double hx=0,hz=0,r=kBodyRadius;
    double Along(double dx,double dz) const noexcept { return hx*std::fabs(dx)+hz*std::fabs(dz)+r; }   // from its middle, along (dx, dz)
    double Reach() const noexcept { return std::hypot(hx,hz)+r; }
    // Whether it touches the footprint with its middle at (x, z).
    bool Touches(const Footprint& f,double x,double z) const noexcept {
        const double c=std::cos(f.yaw),s=std::sin(f.yaw),dx=x-f.x,dz=z-f.z,u=dx*c-dz*s,v=dx*s+dz*c,gu=Along(c,s),gv=Along(s,c);
        return f.lo[0]<=f.hi[0] && u>=f.lo[0]-gu && u<=f.hi[0]+gu && v>=f.lo[1]-gv && v<=f.hi[1]+gv;
    }
};
inline constexpr double kVehicleAir=0.3;   // m
// A unit's, by the ball or capsule its controller moves it by (gravity::Round): run 25, an ant put a body's 0.6 m off the wall had its 2 m ball
// 1.4 m into it, and was pushed off or up it by the next step.
inline Shape RoundOf(double radius) noexcept { return {0,0,(std::max)(kBodyRadius,radius+kVehicleAir)}; }
// The standing surface under all of a vehicle at (x, z): the highest of `floor` under its middle and its corners. False: none under one of
// them, or a step or a drop of more than kVehicleStep between them.
inline constexpr double kVehicleStep=2.5;   // m
template<class Floor> bool VehicleFloor(const Shape& of,double x,double y,double z,Floor&& floor,double& h) {
    double lo=0,hi=0;
    if(!floor(x,y,z,lo))return false;
    hi=lo;
    for(const double u:{-of.hx,of.hx})for(const double v:{-of.hz,of.hz}) {
        double at=0;
        if(!floor(x+u,y,z+v,at))return false;
        lo=(std::min)(lo,at);hi=(std::max)(hi,at);
    }
    h=hi;
    return hi-lo<=kVehicleStep;
}
// Whether a vehicle with its lowest point at `bottom` is in the air: over kAloft off the ground under it (`found`: there is any). It is moved
// level then: put on the ground, an empty helicopter or a tank on its way down is dropped or stopped short.
inline constexpr double kAloft=3.0;   // m
inline bool Aloft(double bottom,bool found,double ground) noexcept { return !found || bottom-ground>kAloft; }
// Where one in the place of a building about to come up is put first: back along the line it came (to where it landed), the first
// point with ground to stand on and in no building's footprint, this one's, any other's, those holding the landing too. `floor`
// (x, y, z, &h): the standing surface nearest height y there (a crater's bottom, a bridge, a platform), false: none. The height goes
// along with the way walked, so under a bridge it stays under it. None within `most`: not ok.
inline constexpr double kWayStep=0.25,kWayMost=64.0;
template<class Floor> Spot WayOut(double landX,double landZ,double x,double y,double z,const std::vector<Solid>& solid,Floor&& floor,
                                    double most=kWayMost,const Shape& of=Shape{}) {
    const double d=std::hypot(landX-x,landZ-z);
    for(double at=0.0;;at+=kWayStep) {
        at=(std::min)(at,(std::min)(d,most));
        const double px=d>0.0 ? x+(landX-x)*at/d : x,pz=d>0.0 ? z+(landZ-z)*at/d : z;
        bool in=false,under=false;
        for(const Solid& s:solid)if(of.Touches(s.at,px,pz)){in=true;under=under || s.stands;}
        double h=0.0;
        if(!under && floor(px,y,pz,h)) {
            double all=h;
            if(!in && (of.hx<=0.0 || VehicleFloor(of,px,y,pz,floor,all)))return {true,px,all,pz};
            y=h;
        }
        if(at>=d || at>=most)return {};
    }
}

// A footprint grown by the shape (and a hair), as a turned rectangle round its middle.
struct GrownBox {
    double x=0,z=0,c=1,s=0,hu=0,hv=0,r=0;   // (c, -s) the u axis, (s, c) the v axis (Footprint::Holds)
    GrownBox(const Footprint& f,const Shape& of) noexcept : c(std::cos(f.yaw)),s(std::sin(f.yaw)) {
        const double u=(f.lo[0]+f.hi[0])*0.5,v=(f.lo[1]+f.hi[1])*0.5;
        x=f.x+u*c+v*s;z=f.z-u*s+v*c;
        hu=(f.hi[0]-f.lo[0])*0.5+of.Along(c,s)+0.01;hv=(f.hi[1]-f.lo[1])*0.5+of.Along(s,c)+0.01;
        r=std::hypot(hu,hv);
    }
    // The part of (ax, az) + t (dx, dz) inside it, a hair off its walls (they are free): false: none.
    bool Cuts(double ax,double az,double dx,double dz,double& t0,double& t1) const noexcept {
        const double px=ax-x,pz=az-z,o[2]={px*c-pz*s,px*s+pz*c},d[2]={dx*c-dz*s,dx*s+dz*c},h[2]={hu-1e-3,hv-1e-3};
        t0=-1e30;t1=1e30;
        for(int i=0;i<2;++i) {
            if(std::fabs(d[i])<1e-12){if(std::fabs(o[i])>=h[i])return false;continue;}
            const double a=(-h[i]-o[i])/d[i],b=(h[i]-o[i])/d[i];
            t0=(std::max)(t0,(std::min)(a,b));t1=(std::min)(t1,(std::max)(a,b));
        }
        return t0<t1;
    }
};
struct Exit { double x=0,z=0,d=0; };
// The points on the outline of what the solids cover together nearest to (x, z), the nearest to each side (eight of them), over `past` and
// at most `reach` m away, the nearest first. `solid`: all that is within `reach`.
inline std::vector<Exit> Exits(double x,double z,const std::vector<Solid>& solid,double past,double reach,const Shape& of) {
    std::vector<GrownBox> b;
    b.reserve(solid.size());
    for(const Solid& s:solid)b.emplace_back(s.at,of);
    Exit side[8];
    bool have[8]{};
    std::vector<const GrownBox*> by;
    std::vector<std::pair<double,double>> cut;
    for(const GrownBox& q:b) {
        if(std::hypot(q.x-x,q.z-z)-q.r>reach)continue;
        by.clear();
        for(const GrownBox& o:b)if(&o!=&q && std::hypot(o.x-q.x,o.z-q.z)<o.r+q.r)by.push_back(&o);
        for(int e=0;e<4;++e) {
            const bool alongU=e<2;
            const double sign=e&1 ? 1.0 : -1.0,h=alongU ? q.hu : q.hv,out=sign*(alongU ? q.hv : q.hu);
            const double dx=alongU ? q.c : q.s,dz=alongU ? -q.s : q.c;                       // the edge's direction, one metre
            const double ax=q.x+(alongU ? q.s : q.c)*out,az=q.z+(alongU ? q.c : -q.s)*out;   // its middle
            const double near0=(x-ax)*dx+(z-az)*dz,off=std::hypot(ax+near0*dx-x,az+near0*dz-z);
            if(off>reach)continue;
            cut.clear();
            for(const GrownBox* o:by) {
                double t0,t1;
                if(o->Cuts(ax,az,dx,dz,t0,t1) && t1>-h && t0<h)cut.emplace_back(t0,t1);
            }
            std::sort(cut.begin(),cut.end());
            cut.emplace_back(h,h);
            double from=-h;
            for(const auto& c:cut) {
                if(c.first>=from) {   // free from `from` to c.first
                    const double t=(std::min)((std::max)(near0,from),c.first),px=ax+t*dx,pz=az+t*dz,d=std::hypot(px-x,pz-z);
                    const int i=static_cast<int>(std::lround(std::atan2(pz-z,px-x)/(kPi/4.0)))&7;
                    if(d>past && d<=reach && (!have[i] || d<side[i].d)){side[i]={px,pz,d};have[i]=true;}
                }
                from=(std::max)(from,c.second);
            }
        }
    }
    std::vector<Exit> exits;
    for(int i=0;i<8;++i)if(have[i])exits.push_back(side[i]);
    std::sort(exits.begin(),exits.end(),[](const Exit& p,const Exit& q){return p.d<q.d;});
    return exits;
}

// One the player's way in is not known for (a soldier, an enemy), or the player with none back along it: out of all that stands wall to
// wall round it, to the nearest point outside with ground to stand on. `round`(reach): what is within reach of (x, z); looked at twice as
// far each time (to `most`), so one by a wall costs the buildings beside it alone and one amid a whole block's is still let out. The ground is asked
// along the straight way there (WayOut), for kWayTries of them at most. None within `most`: not ok. A vehicle goes no farther than kVehicleWayMost: one put half a kilometre off is lost
// to whoever parked it, and its building comes up over it after kRoomMostMs.
inline constexpr double kWayFirst=16.0,kWayEnd=512.0,kVehicleWayMost=128.0;
inline constexpr int kWayTries=16;
template<class Round,class Floor> Spot WayOutRound(double x,double y,double z,Round&& round,Floor&& floor,const Shape& of=Shape{},
                                                                       double most=kWayEnd) {
    int tries=0;
    std::vector<Solid> along;
    for(double past=-1.0,reach=kWayFirst;reach<=most;past=reach,reach*=2.0) {
        const std::vector<Solid> solid=round(reach+of.Reach());
        if(past<0.0 && std::none_of(solid.begin(),solid.end(),[&](const Solid& s){return of.Touches(s.at,x,z);})) {
            const Spot here=WayOut(x,z,x,y,z,solid,floor,kWayMost,of);
            if(here.ok)return here;
        }
        for(const Exit& e:Exits(x,z,solid,past,reach,of)) {
            if(++tries>kWayTries)return {};
            along.clear();
            for(const Solid& s:solid) {
                const GrownBox b(s.at,of);
                const double t=e.d>0.0 ? (std::min)((std::max)(((b.x-x)*(e.x-x)+(b.z-z)*(e.z-z))/(e.d*e.d),0.0),1.0) : 0.0;
                if(std::hypot(x+(e.x-x)*t-b.x,z+(e.z-z)*t-b.z)<=b.r)along.push_back(s);
            }
            const Spot to=WayOut(e.x,e.z,x,y,z,along,floor,e.d,of);
            if(to.ok)return to;
        }
    }
    return {};
}
// Where a member of a group a script makes stands on a place, by the place's data alone: (x, z), or the nearest point in no building's
// footprint and at no trunk. The game's ray from the sky (0x1D8D80, y 1000) puts one on the roof of a building this machine has standing
// and on the ground of one it has not, and every machine of a room makes its own copy. False: it stays (nothing over it, or nothing open
// within kWayEnd). A place's ground is one height a point, its bridges embankments (pylib/worldsurface.py), so the point is all there is to it.
class OpenGround {
public:
    // A generated landscape supplies a private batch per request. A loader
    // thread must never look into the game thread's resident block cache.
    using Resolve=std::function<void(const sw::BlockKey&,std::vector<Prop>&)>;
    explicit OpenGround(std::shared_ptr<const Table> table,Resolve resolve={}) :
        table_(std::move(table)),reach_(table_->Templates()),resolve_(std::move(resolve)) {
        for(std::size_t i=0;i<reach_.size();++i) {
            EachSolid(table_->Template(i),Prop{},[&](const Footprint& f){
                for(const double u:{f.lo[0],f.hi[0]})for(const double v:{f.lo[1],f.hi[1]})reach_[i]=(std::max)(reach_[i],std::hypot(u,v));});
            most_=(std::max)(most_,reach_[i]);
        }
    }
    // What stands within `reach` of (x, z), as if all of it were up.
    template<class Visit> void Nearby(double x,double z,double reach,Visit visit) const {
        const double extent=reach+most_+table_->Spill();
        const sw::BlockKey lo=sw::BlockOf(x-extent,z-extent),hi=sw::BlockOf(x+extent,z+extent);
        const auto consider=[&](const Prop& p) {
            if(reach_[p.tpl]>0.0 && std::hypot(p.x-x,p.z-z)<=reach_[p.tpl]+reach)
                visit(p,table_->Template(p.tpl));
        };
        std::vector<Prop> batch;
        for(std::int32_t bx=lo.x;bx<=hi.x;++bx)for(std::int32_t bz=lo.z;bz<=hi.z;++bz) {
            if(resolve_) {
                batch.clear();
                resolve_({bx,bz},batch);
                for(const auto& p:batch)consider(p);
            } else {
                const Bucket b=table_->Find({bx,bz});
                for(std::uint32_t i=b.first;i<b.first+b.count;++i)consider(table_->PropAt(i));
            }
        }
    }
    std::vector<Solid> Round(double x,double z,double reach) const {
        std::vector<Solid> solid;
        Nearby(x,z,reach,[&](const Prop& p,const TemplateView& t){
            EachSolid(t,p,[&](const Footprint& f){solid.push_back({f,false});});
        });
        return solid;
    }
    bool Of(double x,double z,double& ox,double& oz) const {
        const std::vector<Solid> here=Round(x,z,kBodyRadius);
        if(std::none_of(here.begin(),here.end(),[&](const Solid& s){return s.at.Holds(x,z,kBodyRadius);}))return false;
        const Spot to=WayOutRound(x,0.0,z,[&](double reach){return Round(x,z,reach);},[](double,double,double,double& h){h=0.0;return true;});
        if(to.ok){ox=to.x;oz=to.z;}
        return to.ok;
    }
private:
    std::shared_ptr<const Table> table_;
    std::vector<double> reach_;
    Resolve resolve_;
    double most_=0.0;
};
// Who of `bodies` is where a building comes up (in(u)): units, and people: the soldier of a player of any machine, or the vehicle one is
// aboard. x, z: one of them, a person if any.
struct Inside { bool unit=false,person=false; double x=0,z=0; };
template<class Bodies,class In> Inside WhoIsIn(const Bodies& bodies,In&& in) {
    Inside r;
    for(const auto& u:bodies) {
        if(!in(u))continue;
        if(u.player || !r.person){r.x=u.x;r.z=u.z;}
        if(u.player){r.person=true;continue;}
        r.unit=true;
    }
    return r;
}
// What RoomFor does with a building ready to come up. A person in its place (on foot or aboard, whoever's) is never moved and never shut in:
// it waits for as long as they stay, and moves nobody else either (run 23: the units that walked in were put out every half a second
// while a player sat there in a tank, and it could not come up all the same). Nobody but units there: it is about to come up, so they are
// put out of it, again after kPutAgainMs if one is still in, and it comes up as soon as none is. One that nothing here can move (another
// machine's, no way out) is waited for kRoomMostMs from then; its walls can be shot down from within. `alone`: ms with units and no person
// in it, `tried`: ms since they were last put out (either < 0: not yet).
enum class RoomDo { up, clear, wait };
inline constexpr std::int64_t kRoomMostMs=10000,kPutAgainMs=500;
inline RoomDo RoomNext(bool unit,bool person,std::int64_t alone,std::int64_t tried) noexcept {
    if(person)return RoomDo::wait;
    if(!unit)return RoomDo::up;
    if(tried<0 || tried>=kPutAgainMs)return alone>=kRoomMostMs && tried>=0 ? RoomDo::up : RoomDo::clear;
    return RoomDo::wait;
}

// The probe's five in a building's place (streamworld_props.cpp RoomTick, `probe swprops room=1`): who goes out of it at once (a soldier, an
// empty tank, the player on foot, an ant), and the player aboard, for whom it stays down however long: kRoomPersonMs, then their tank is put
// beside it and it comes up within kRoomLeftTicks. `ms`: since the building was let come up; `placed`: it is up; `left`: ticks since the
// player was put beside it (< 0: not yet); `out`: somebody was put out for it (by then, for the player's).
enum class RoomKind { goes, person };
enum class RoomEnd { going, good, bad };
struct RoomSeen { bool placed=false,out=false,inside=false; std::uint64_t ms=0; std::int64_t left=-1; };
inline constexpr std::uint64_t kRoomGoesMs=5000,kRoomPersonMs=45000;
inline constexpr std::int64_t kRoomLeftTicks=5;   // a step for the tank, one for who is in it, two for a unit put out after them, one to be seen
inline RoomEnd RoomOf(RoomKind k,const RoomSeen& s) noexcept {
    const auto end=[](bool good){return good ? RoomEnd::good : RoomEnd::bad;};
    if(k==RoomKind::goes)return s.placed ? end(s.out && !s.inside) : s.ms>kRoomGoesMs ? RoomEnd::bad : RoomEnd::going;
    if(s.out || (s.placed && s.left<0))return RoomEnd::bad;
    if(s.placed)return end(!s.inside && s.left<=kRoomLeftTicks);
    return s.left>kRoomLeftTicks ? RoomEnd::bad : RoomEnd::going;
}

// The parts of a template a single still has, `gone` the bits of those broken off or left out.
inline std::uint32_t PartsLeft(std::uint32_t parts,std::uint64_t gone) noexcept {
    std::uint32_t n=0;
    for(std::uint32_t i=0;i<parts && i<64;++i)n+=gone>>i&1u ? 0u : 1u;
    return n;
}
// % of all the machine's processors that the others took: busy without this process's own time.
inline double OthersShare(std::uint64_t idle,std::uint64_t busy,std::uint64_t own) noexcept {
    return idle+busy ? static_cast<double>(busy>own ? busy-own : 0)*100.0/static_cast<double>(idle+busy) : 0.0;
}

// Whether a step of the tick takes its next item: `done` so far, `least` whatever the time (it always gets on), else while the
// tick, all its steps together, is within the frame's budget.
inline bool StepMore(std::size_t done,std::size_t least,double tickUs,double budgetUs) noexcept { return done<least || tickUs<budgetUs; }

// A single within `near` of the player missing from the frame's draw: one that builds something, not placed, not given
// up on (failed / stuck). Counted after the frame's attaches (streamworld_props.cpp CountNearMissing).
inline bool NearMissing(bool none,bool placed,bool givenUp) noexcept { return !none && !placed && !givenUp; }

// What a let-go item leaves for the render thread (docs/notes/streamworld-props.md §3.6). The render thread draws the frame
// the game thread recorded last while the game thread runs the next one's steps (docs/re/frame-pacing-re.md: the frame's
// end 0x111CC20 records a signal and waits for it), and that draw walks the Preload's render units (Preload +0xC0 /
// +0x180 / +0x240, RenderObject +0x30). A Preload released in the steps (its object gone this frame or the last) runs
// its units' dtors under the draw: a unit's vptr set back to the abstract MapRenderer::ModelRenderer::RenderUnit
// (0x176B9C0, slot 1 purecall) and its memory freed while 0x175C67 still calls through it (the 4344 m jump's abort).
// So the Preload, the fragment it was read from and the map record slot it names are kept together until the frame
// ends have passed `kRetireFences` times after it left the culling (each pass: every draw recorded before it done); the
// first pass ends the draw that may have been running, the second is the margin.
// Out of the culling first: a Preload's three render objects are in it from the build on (its ctor queues them, the
// next step's start registers them), and only an attached one is taken out by its object's dtor (slot 1 0x159370). One
// never attached (ready when its block went, or laid out again) stayed in, so every draw collected it anew and no count
// of frame ends made it free to go: the place run's abort. The queue therefore stamps an entry when `leave` took it out,
// not when it was let go.
// `fences` counts the frame end's completed waits (frame_pacing.cpp FenceWait).
constexpr std::uint64_t kRetireFences=2;
inline bool RetireDue(std::uint64_t at,std::uint64_t now) noexcept { return now>=at && now-at>=kRetireFences; }
// The retired, in the order let go. Capacity reserved up front (Reserve may throw; Push never does: a let-go runs in
// noexcept code), the caller's bound being the live slots (each retired keeps its slot until freed).
template<class T> class RetireQueue {
    static_assert(std::is_trivially_copyable<T>::value,"a retired entry is copied without throwing");
public:
    void Reserve(std::size_t n) { q_.reserve(n); }
    std::size_t Capacity() const noexcept { return q_.capacity(); }
    std::size_t Size() const noexcept { return q_.size(); }
    // false: no room (the caller's bound broken): nothing taken.
    bool Push(const T& v) noexcept {
        if(q_.size()>=q_.capacity())return false;
        q_.push_back(Entry{v,0,false});   // within capacity: no allocation
        return true;
    }
    // Each one not out of the culling yet handed to leave(T&) (true: out now, its fences counted from here; false: not
    // possible yet, asked again next time); each one out and due at `now` to free(T&), while more(how many of either so far):
    // a jump lets go of 2000 at once, and all of them freed in one tick took it 12 ms. The rest kept in order. The number freed.
    template<class L,class F,class M> std::size_t Release(std::uint64_t now,L&& leave,F&& free,M&& more) noexcept {
        std::size_t out=0,kept=0,did=0;
        bool on=true;
        for(std::size_t i=0;i<q_.size();++i) {
            const bool work=!q_[i].left || RetireDue(q_[i].at,now);
            on=on && (!work || more(did));
            if(!on || !work){q_[kept++]=q_[i];continue;}
            ++did;
            if(!q_[i].left) {
                if(leave(q_[i].v)){q_[i].left=true;q_[i].at=now;}
            } else {free(q_[i].v);++out;continue;}
            q_[kept++]=q_[i];
        }
        q_.resize(kept);
        return out;
    }
    template<class L,class F> std::size_t Release(std::uint64_t now,L&& leave,F&& free) noexcept {
        return Release(now,leave,free,[](std::size_t){return true;});
    }
    // Every one freed now (a scene's end, on the game thread): out of the culling, then `pass()` waits a fence out (false:
    // it cannot, the rest stay queued). The number freed.
    template<class L,class P,class F> std::size_t Settle(std::uint64_t now,L&& leave,P&& pass,F&& free) noexcept {
        std::size_t out=Release(now,leave,free);
        for(std::uint64_t k=0;k<kRetireFences && Size();++k) {
            if(!pass())return out;
            out+=Release(++now,leave,free);
        }
        return out;
    }
    // All of them handed to f(T&) whatever the count (their map gone already), the queue emptied.
    template<class F> void Drain(F&& f) noexcept {
        for(Entry& e:q_)f(e.v);
        q_.clear();
    }
private:
    struct Entry { T v; std::uint64_t at; bool left; };
    std::vector<Entry> q_;
};
// What is still held of the items no block has any more: a block's whose object would not expire, a whole scene's at its
// end. The stock reads an object's Preload in the object's dtor, so each waits for its object, then goes the way of every
// other (RetireQueue). None is given up while its map is up: a Preload kept keeps its map pack open for good, and the
// packs' slots are few. Room made ahead as there (one a live slot).
template<class T> class Leftovers {
    static_assert(std::is_trivially_copyable<T>::value,"an entry is copied without throwing");
public:
    void Reserve(std::size_t n) { v_.reserve(n); }
    std::size_t Capacity() const noexcept { return v_.capacity(); }
    std::size_t Size() const noexcept { return v_.size(); }
    bool Push(const T& v) noexcept {
        if(v_.size()>=v_.capacity())return false;
        v_.push_back(v);
        return true;
    }
    // Each one not alive(T&) handed to letGo(T&) and dropped, the rest kept.
    template<class A,class G> void Step(A&& alive,G&& letGo) noexcept {
        std::size_t kept=0;
        for(std::size_t i=0;i<v_.size();++i) {
            if(alive(v_[i]))v_[kept++]=v_[i];
            else letGo(v_[i]);
        }
        v_.resize(kept);
    }
private:
    std::vector<T> v_;
};
}  // namespace crew::swprops
