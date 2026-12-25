// The stream world objects probe's pure part (src/streamworld_objects.cpp, docs/re/streamworld-objects-re.md §4): the
// request the autopilot's `probe swobj ...` passes on, the grid the buildings are laid on, the map fragment a spawned
// building is read from (a fake mapb / mapo pair with one record, its def, its mapo entry and one part), and the verdict
// on each of the five unknowns (§6) that the analyzer (tests/autopilot/streamworld_objects_analyze.py) reads back.
// No game, no Windows: tools/streamworld_objects_check.cpp drives it.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace swobj {
// --- the request ---
enum class Thread : std::uint8_t { kWorker,kGame,kBoth };   // where 0x1169B0 runs: both = round 0 worker, round 1 game
inline const char* ThreadName(Thread t) noexcept { return t==Thread::kWorker ? "worker" : t==Thread::kGame ? "game" : "both"; }
inline bool RoundOnWorker(Thread t,int round) noexcept { return t==Thread::kWorker || (t==Thread::kBoth && round==0); }

constexpr int kMostBuildings=16;
constexpr int kStemMax=48;
constexpr int kRounds=2;          // spawn, despawn, spawn again, despawn (unknown 3)
constexpr int kMostRow=6;         // models in a row (Request::row)
constexpr int kMostParts=16;      // parts of one model (a generated building: one per slab, `<stem>_sK`)
struct Request {
    int n=4;                      // buildings a model
    float d=200.0f;               // metres ahead of the player, the grid's centre
    float spacing=60.0f;          // metres between grid points
    bool modelA=true,modelB=true; // a: a model of the open map; b: one the map has not (stemB)
    Thread thread=Thread::kBoth;
    float durability=50.0f;       // def +0x18 of the spawned buildings
    float damage=100000.0f,radius=8.0f;   // the area hit on building 0 of each model's first round
    float hitY=3.0f;              // its centre's height over building 0's ground point
    // Building 0 registered with the storey collapse (a generated building of storeys): the hit instead, inside its lowest
    // storey (the generator's are 3 m and more: the sphere's top at sy + sr stays under the next one). A blast under 3 m
    // carries no "break buildings" flag (GDI +0x60 bit 0, set at 0x2320FF only from radius 3), and an ordinary building
    // (class 1, not in 0x1268C1's mask 0x74) takes no durability from it, natively and in the plugin: sr is 3 m and more.
    float storeyRadius=3.2f,storeyHitY=-0.5f;
    char stemB[kStemMax]="ksm_ym_parkbridge01";
    int stemBParts=0;             // stemB's part count: 0 = one part named by the stem (a stock model), N = slab parts `<stemB>_s0..`
    // The extra resource pack (src/map_packs.h: Mods/MAP/<pack>.MAC / .RAB / .MAD / .IDX) model b's names are expected
    // to be found in: the probe does not name it to map_packs, it asks for the names (mappacks::Ensure, the packs'
    // indexes choose) and checks this is the pack chosen. Empty for none (b then finds only the open map's own pack).
    char pack[kStemMax]="";
    // After the rounds: the pack's lease let go and the pack closed (once nothing holds its resources), a wait until the
    // memory has settled (Settle; not settled in time: no cycles, logged), then this many cycles of the same pack asked for / model b's round built, hit, deleted, released / the pack let go
    // and closed, the memory logged after each close (0: none).
    int cycles=0;
    // A row of model b's (docs/notes/streamworld-buildings.md, the orientation shots): slot i is rowStem[i] turned rowYaw[i]
    // degrees (record +0x14, the same matrix the factory gets: PlaceMatrix), the slots along world +x (RowOffset), not
    // the grid. n is the row's length. 0: no row (every slot stemB, unturned, on the grid).
    int rowCount=0;
    char rowStem[kMostRow][kStemMax]{};
    float rowYaw[kMostRow]{};
    // Slot i's part count: 0 = one part named by the stem itself (StemNames, a stock model); N = N slab parts
    // `<stem>_s0 .. <stem>_s{N-1}` (SlabNames, a generated building: the pack's buildings.json lists them), no LOD.
    int rowParts[kMostRow]{};
    // With a row: model b's first round photographed from a fixed view of each slot (ShotView) before the placement,
    // once placed and once building 0 was hit, the buildings' tops surveyed by rays from above each time (SurveyChar).
    bool shot=false;
};

namespace detail {
inline bool Number(const char* v,std::size_t len,double& out) noexcept {
    if(!len || len>31)return false;
    char buf[32];
    std::memcpy(buf,v,len);
    buf[len]=0;
    char* end=nullptr;
    out=std::strtod(buf,&end);
    return end==buf+len && std::isfinite(out);
}
inline bool Key(const char* k,std::size_t klen,const char* name) noexcept {
    return std::strlen(name)==klen && std::memcmp(k,name,klen)==0;
}
inline bool StemChars(const char* v,std::size_t len) noexcept {
    for(std::size_t i=0;i<len;++i) {
        const char c=v[i];
        if(!((c>='a' && c<='z') || (c>='0' && c<='9') || c=='_'))return false;
    }
    return true;
}
// "stem@yaw#parts,stem,...": at most kMostRow, the yaw optional (0), -360..360 degrees, the part count optional (0, else 1..kMostParts).
inline bool Row(const char* v,std::size_t len,Request& r,const char** why) noexcept {
    r.rowCount=0;
    std::size_t at=0;
    while(at<=len) {
        std::size_t end=at;
        while(end<len && v[end]!=',')++end;
        if(r.rowCount==kMostRow){*why="row is at most 6 models";return false;}
        std::size_t partsAt=at;
        while(partsAt<end && v[partsAt]!='#')++partsAt;
        double parts=0.0;
        if(partsAt<end && (!Number(v+partsAt+1,end-partsAt-1,parts) || parts!=std::floor(parts) || parts<1 || parts>kMostParts)){*why="a row's part count is 1..16";return false;}
        const std::size_t yawEnd=partsAt;   // the yaw ends where the part count starts
        std::size_t stemEnd=at;
        while(stemEnd<yawEnd && v[stemEnd]!='@')++stemEnd;
        const std::size_t slen=stemEnd-at;
        if(!slen || slen>=static_cast<std::size_t>(kStemMax)-8 || !StemChars(v+at,slen)){*why="a row stem is 1..39 of [a-z0-9_]";return false;}
        double yaw=0.0;
        if(stemEnd<yawEnd && (!Number(v+stemEnd+1,yawEnd-stemEnd-1,yaw) || yaw<-360.0 || yaw>360.0)){*why="a row yaw is -360..360";return false;}
        std::memcpy(r.rowStem[r.rowCount],v+at,slen);
        r.rowStem[r.rowCount][slen]=0;
        r.rowYaw[r.rowCount]=static_cast<float>(yaw);
        r.rowParts[r.rowCount]=static_cast<int>(parts);
        ++r.rowCount;
        at=end+1;
    }
    return true;
}
}  // namespace detail

// "n=4 d=200 spacing=60 models=ab thread=both dur=50 dmg=100000 r=8 b=ksm_ym_parkbridge01": every token optional, any
// order. False (and `why`) on an unknown key, a value out of range, a stem with characters other than [a-z0-9_].
inline bool ParseRequest(const char* text,Request& out,const char** why) noexcept {
    const char* dummy=nullptr;
    if(!why)why=&dummy;
    if(!text){*why="no text";return false;}
    Request r;
    const char* p=text;
    for(;;) {
        while(*p==' ' || *p=='\t')++p;
        if(!*p)break;
        const char* tok=p;
        while(*p && *p!=' ' && *p!='\t')++p;
        const std::size_t len=static_cast<std::size_t>(p-tok);
        const char* eq=static_cast<const char*>(std::memchr(tok,'=',len));
        if(!eq){*why="a token without '='";return false;}
        const std::size_t klen=static_cast<std::size_t>(eq-tok),vlen=len-klen-1;
        const char* v=eq+1;
        if(!vlen){*why="an empty value";return false;}
        double x=0.0;
        if(detail::Key(tok,klen,"n")) {
            if(!detail::Number(v,vlen,x) || x!=std::floor(x) || x<1 || x>kMostBuildings){*why="n is 1..16";return false;}
            r.n=static_cast<int>(x);
        } else if(detail::Key(tok,klen,"d")) {
            if(!detail::Number(v,vlen,x) || x<20.0 || x>2000.0){*why="d is 20..2000 m";return false;}
            r.d=static_cast<float>(x);
        } else if(detail::Key(tok,klen,"spacing")) {
            if(!detail::Number(v,vlen,x) || x<5.0 || x>500.0){*why="spacing is 5..500 m";return false;}
            r.spacing=static_cast<float>(x);
        } else if(detail::Key(tok,klen,"dur")) {
            if(!detail::Number(v,vlen,x) || x<=0.0 || x>1.0e7){*why="dur is over 0";return false;}
            r.durability=static_cast<float>(x);
        } else if(detail::Key(tok,klen,"dmg")) {
            if(!detail::Number(v,vlen,x) || x<0.0 || x>1.0e9){*why="dmg is 0..1e9";return false;}
            r.damage=static_cast<float>(x);
        } else if(detail::Key(tok,klen,"r")) {
            if(!detail::Number(v,vlen,x) || x<0.5 || x>100.0){*why="r is 0.5..100 m";return false;}
            r.radius=static_cast<float>(x);
        } else if(detail::Key(tok,klen,"sr")) {
            if(!detail::Number(v,vlen,x) || x<3.0 || x>100.0){*why="sr is 3..100 m (a smaller blast breaks no building)";return false;}
            r.storeyRadius=static_cast<float>(x);
        } else if(detail::Key(tok,klen,"sy")) {
            if(!detail::Number(v,vlen,x) || x<-10.0 || x>200.0){*why="sy is -10..200 m";return false;}
            r.storeyHitY=static_cast<float>(x);
        } else if(detail::Key(tok,klen,"models")) {
            r.modelA=r.modelB=false;
            for(std::size_t i=0;i<vlen;++i) {
                const char c=v[i];
                if((c=='a' || c=='A') && !r.modelA)r.modelA=true;
                else if((c=='b' || c=='B') && !r.modelB)r.modelB=true;
                else {*why="models is a, b or ab";return false;}
            }
        } else if(detail::Key(tok,klen,"thread")) {
            if(detail::Key(v,vlen,"worker"))r.thread=Thread::kWorker;
            else if(detail::Key(v,vlen,"game"))r.thread=Thread::kGame;
            else if(detail::Key(v,vlen,"both"))r.thread=Thread::kBoth;
            else {*why="thread is worker, game or both";return false;}
        } else if(detail::Key(tok,klen,"b")) {
            if(vlen>=static_cast<std::size_t>(kStemMax)-8){*why="the stem is too long";return false;}
            if(!detail::StemChars(v,vlen)){*why="the stem is [a-z0-9_]";return false;}
            std::memcpy(r.stemB,v,vlen);
            r.stemB[vlen]=0;
        } else if(detail::Key(tok,klen,"bparts")) {
            double bp=0.0;
            if(!detail::Number(v,vlen,bp) || bp!=std::floor(bp) || bp<1 || bp>kMostParts){*why="bparts is 1..16";return false;}
            r.stemBParts=static_cast<int>(bp);
        } else if(detail::Key(tok,klen,"pack")) {
            if(vlen>=static_cast<std::size_t>(kStemMax)-8){*why="the pack name is too long";return false;}
            for(std::size_t i=0;i<vlen;++i) {
                const char c=v[i];
                if(!((c>='A' && c<='Z') || (c>='a' && c<='z') || (c>='0' && c<='9') || c=='_')){*why="the pack name is [A-Za-z0-9_]";return false;}
            }
            std::memcpy(r.pack,v,vlen);
            r.pack[vlen]=0;
        } else if(detail::Key(tok,klen,"cycles")) {
            if(!detail::Number(v,vlen,x) || x<0.0 || x>50.0 || x!=static_cast<double>(static_cast<int>(x))){*why="cycles is a whole 0..50";return false;}
            r.cycles=static_cast<int>(x);
        } else if(detail::Key(tok,klen,"row")) {
            if(!detail::Row(v,vlen,r,why))return false;
        } else if(detail::Key(tok,klen,"shot")) {
            if(detail::Key(v,vlen,"1"))r.shot=true;
            else if(detail::Key(v,vlen,"0"))r.shot=false;
            else {*why="shot is 0 or 1";return false;}
        } else {*why="an unknown key";return false;}
    }
    if(r.rowCount) {
        if(!r.modelB){*why="a row is model b's: models must have b";return false;}
        r.n=r.rowCount;
    }
    if(r.shot && !r.rowCount){*why="shot needs a row";return false;}
    out=r;
    return true;
}

// The probe's storeys file, Mods/MAP/<pack>.STOREYS (tools/swobj_pack.py storeys_file): the storey structure of each
// generated building of the pack, so the storey collapse (building_structure_runtime.cpp) takes the probe's buildings as
// it takes the laid-out props (streamworld_props.h StreamPropProbeAdd). "SWST", u32 version, u32 count, then per model
// char stem[kStemMax] (NUL-padded) + u32 bytes + its structure (pylib/streamworld_props.py storey_structure, every part
// of kind 0: the probe's parts are, Run's model b). Little-endian.
constexpr std::uint32_t kStoreysVersion=1,kStoreysMost=1u<<20;
enum class Storeys : std::uint8_t { kFound,kNone,kBad };
inline Storeys FindStoreys(const unsigned char* data,std::size_t size,const char* stem,std::size_t& at,std::uint32_t& bytes) noexcept {
    const auto u32=[&](std::size_t o){std::uint32_t v;std::memcpy(&v,data+o,4);return v;};
    if(!data || size<12 || size>kStoreysMost || std::memcmp(data,"SWST",4)!=0 || u32(4)!=kStoreysVersion)return Storeys::kBad;
    const std::uint32_t count=u32(8);
    std::size_t o=12;
    Storeys found=Storeys::kNone;
    for(std::uint32_t i=0;i<count;++i) {
        if(size-o<static_cast<std::size_t>(kStemMax)+4)return Storeys::kBad;
        const char* name=reinterpret_cast<const char*>(data+o);
        const void* nul=std::memchr(name,0,kStemMax);
        if(!nul)return Storeys::kBad;
        const std::uint32_t n=u32(o+kStemMax);
        o+=static_cast<std::size_t>(kStemMax)+4;
        if(size-o<n)return Storeys::kBad;
        if(found==Storeys::kNone && std::strcmp(name,stem)==0){at=o;bytes=n;found=Storeys::kFound;}
        o+=n;
    }
    return o==size ? found : Storeys::kBad;
}

// The hit on building 0 photographed as it goes (streamworld_objects.cpp BurstStep, pylib/building_shots.py collapse):
// a photo this long after it, each logged as a shot of this label.
constexpr int kBurstShots=3;
constexpr std::uint64_t kBurstMs[kBurstShots]={500,1000,2000};
constexpr const char* kBurstLabels[kBurstShots]={"hit05","hit10","hit20"};

// Slot i of a row of n: its offset along world +x from the row's centre (the other axes 0).
inline float RowOffset(int i,int n,float spacing) noexcept {
    return (static_cast<float>(i)-static_cast<float>(n-1)*0.5f)*spacing;
}

// The object's matrix (row vectors, translation in the last row) for a turn of `yawDeg` about +y and a position: what the
// stock pass makes of a record's rotation (+0x10 / +0x14 / +0x18 floats, degrees: 0x1169B0 at 0x116B63..0x116C4D
// scales each by pi / 180 and composes them) with x and z 0: rows (cos, 0, -sin), (0, 1, 0), (sin, 0, cos). So a yaw
// turns +x towards -z (counter-clockwise seen from above with x = -east, z = north: pylib/building_gen.py's frame).
inline void PlaceMatrix(float yawDeg,const float* pos,float* m) noexcept {
    const float a=yawDeg*3.14159265358979f/180.0f,c=std::cos(a),s=std::sin(a);
    const float rows[16]={c,0.0f,-s,0.0f, 0.0f,1.0f,0.0f,0.0f, s,0.0f,c,0.0f, pos[0],pos[1],pos[2],1.0f};
    std::memcpy(m,rows,sizeof rows);
}

// The orientation shots' fixed view of a slot at `pos`: from the south (+z) and above, looking north and down at a
// point kShotLookUp over it, so the screen's right is world +x and its up is mostly -z (north).
constexpr float kShotUp=70.0f,kShotBack=50.0f,kShotLookUp=6.0f;
inline void ShotView(const float* pos,float* eye,float* look) noexcept {
    eye[0]=pos[0];eye[1]=pos[1]+kShotUp;eye[2]=pos[2]+kShotBack;
    look[0]=pos[0];look[1]=pos[1]+kShotLookUp;look[2]=pos[2];
}

// The survey of a slot: down rays on a (2 kSurveyHalf + 1)^2 grid of kSurveyStep m around its position, x across a
// line, z down the lines, each hit written as one character (SurveyChar) of its height over the slot's ground point.
constexpr int kSurveyHalf=27;
constexpr float kSurveyStep=1.0f;
constexpr int kSurveySide=2*kSurveyHalf+1;
// '.' no hit; else the height rounded to a whole metre, 0..61 as 0-9 A-Z a-z (under 0: 0, over 61: z).
inline char SurveyChar(bool hit,float h) noexcept {
    static const char kDigits[]="0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    if(!hit || !std::isfinite(h))return '.';
    long k=std::lround(h);
    if(k<0)k=0;
    if(k>61)k=61;
    return kDigits[k];
}

// Grid point i of n (row-major, ceil(sqrt n) columns), centred on (0, 0): x across, z along the facing.
// Before the pack cycles (Request::cycles): wait until the process's memory has settled, or the cycles' memory would
// carry whatever the scene is still loading (the sixth run's fixed 30 s window took +1750 MB private / -412 MB heap of
// the test range's own load, and any rate taken off with it let everything pass). One sample a second (private and
// CRT heap MB); settled once the last kSettleSamples samples (kSettleSamples-1 seconds) each span under kSettleSpanMb.
// The caller gives up (the cycles not run, u6 invalid) after kSettleMostMs.
constexpr int kSettleSamples=11;
constexpr double kSettleSpanMb=4.0;
constexpr unsigned long long kSettleEveryMs=1000,kSettleMostMs=180000;
struct Settle {
    double priv[kSettleSamples]{},heap[kSettleSamples]{};
    int count=0;   // samples taken (the ring holds the last kSettleSamples)
    // One sample in; true when the window is full and both spans are under kSettleSpanMb.
    bool Feed(double p,double h) noexcept {
        priv[count%kSettleSamples]=p;
        heap[count%kSettleSamples]=h;
        ++count;
        return count>=kSettleSamples && Span(priv)<kSettleSpanMb && Span(heap)<kSettleSpanMb;
    }
    static double Span(const double (&v)[kSettleSamples]) noexcept {
        double lo=v[0],hi=v[0];
        for(double x:v){lo=x<lo ? x : lo;hi=x>hi ? x : hi;}
        return hi-lo;
    }
};

inline void GridPoint(int i,int n,float spacing,float* across,float* along) noexcept {
    int cols=1;
    while(cols*cols<n)++cols;
    const int rows=(n+cols-1)/cols;
    const int c=i%cols,row=i/cols;
    *across=(static_cast<float>(c)-static_cast<float>(cols-1)*0.5f)*spacing;
    *along=(static_cast<float>(row)-static_cast<float>(rows-1)*0.5f)*spacing;
}

// The record numbers (docs/re/streamworld-objects-re.md §2): `local` is what 0x1169B0 is given (the fragment's own
// index: at or past the map's record count, so building_structure_runtime's Find(Preload +0x3C) has no entry and the
// object stays on the stock destruction path); `external` goes to cinfo +0x58 -> MapObject +0x1A8 (0xEC160's hkai
// obstacle lookup misses it: never a stock record number).
constexpr std::uint32_t kExternalFlag=0x40000000u;
inline std::uint32_t LocalIndex(std::uint32_t stockRecords,int slot) noexcept { return stockRecords+static_cast<std::uint32_t>(slot); }
inline std::uint32_t ExternalId(int slot) noexcept { return kExternalFlag|static_cast<std::uint32_t>(slot); }

// --- the fragment ---
// Layouts (docs/re/streamworld-objects-re.md §1, offline dumps of IG_HEIGEN601 / NW_KOUSOUBLD601):
//   mapb header: +0x20 int32 = records' offset from the header (0x1169B0 reads no other header field).
//   record 0x48: +0 def (relative to the record), +4 position, +0x10 rotation (3 floats, degrees: PlaceMatrix), +0x20 (3 on a linked record,
//     unread here), +0x2C linked list (relative: {+0 the record numbers, +4 their count}; 0 = none: 0x1278F0 reads it
//     through MapObject +0x1C0 = the record), +0x34 GUID. Everything before the GUID is rewritten (zero but def / pos / yaw).
//   def 0x3C: +0 type, +4 SGO attributes (relative to the field), +0xC wide name (relative to the field), +0x18 durability.
//   mapo header: +8 int32 = entries' offset from the header. entry 0x1C: +4 the part pointer array (relative to the
//     entry), +8 its count; +0x10 / +0x14 / +0x18 relative or 0.
//   part 0x3C: +0 kind, +4 / +0x14 / +0x18 / +0x20 / +0x28 / +0x30 wide names (relative to the part), +0xC vec3 and
//     +0x10 vec4 (relative to the part), +0x1C / +0x24 / +0x2C floats.
constexpr std::size_t kRecordSize=0x48,kDefSize=0x3C,kEntrySize=0x1C,kPartSize=0x3C;
constexpr std::size_t kMapbRecords=0x20,kMapbRecordCount=0x24,kMapoEntries=8;
constexpr std::size_t kRecDef=0,kRecPos=4,kRecRot=0x10,kRecChildCount=0x20,kRecChildren=0x2C,kRecGuid=0x34;
constexpr std::size_t kDefType=0,kDefSgo=4,kDefName=0xC,kDefDurability=0x18;
constexpr std::size_t kEntryParts=4,kEntryPartCount=8;
constexpr std::size_t kPartNameOffsets[6]={4,0x14,0x18,0x20,0x28,0x30};
constexpr std::size_t kPartKind=0,kPartVec3=0xC,kPartVec4=0x10,kPartF1C=0x1C,kPartF24=0x24,kPartF2C=0x2C;
constexpr int kNameLen=64;        // wide chars a name, the terminator included

struct Part {
    std::int32_t kind=0;
    wchar_t names[6][kNameLen]{};   // "" = the field stays 0
    float f1C=0.0f,f24=-1.0f,f2C=0.0f;
    float v3[3]{},v4[4]{};
};
struct FragmentIn {
    unsigned char record[kRecordSize]{};   // the stock record copied (GUID kept; the rest rewritten)
    unsigned char def[kDefSize]{};         // the stock def copied (type, SGO, name and durability rewritten)
    std::uintptr_t sgo=0;                  // absolute address of the SGO attributes (the stock def's), 0 = none
    wchar_t defName[kNameLen]{};
    std::int32_t type=1;
    float durability=50.0f;
    float pos[3]{};
    float yaw=0.0f;                        // degrees about +y: record +0x14 (PlaceMatrix)
    std::uint32_t local=0;                 // the index 0x1169B0 is given
    Part part;                             // the first part
    int partCount=1;                       // parts of the entry: part, then more[0 .. partCount-2]
    Part more[kMostParts-1];
    const Part& PartAt(int k) const noexcept { return k==0 ? part : more[k-1]; }
    Part& PartAt(int k) noexcept { return k==0 ? part : more[k-1]; }
};
struct FragmentOut {
    std::size_t mapb=0,mapo=0,record=0,def=0,entry=0,part=0,size=0;   // offsets in the buffer (part: the first one's)
};
// One part's stride in the fragment: the part, its vec3 and vec4.
constexpr std::size_t kPartStride=0x60;

namespace detail {
inline std::size_t Align(std::size_t x,std::size_t a) noexcept { return (x+a-1)&~(a-1); }
inline void Put32(unsigned char* b,std::size_t at,std::int32_t v) noexcept { std::memcpy(b+at,&v,4); }
inline void PutF(unsigned char* b,std::size_t at,float v) noexcept { std::memcpy(b+at,&v,4); }
inline std::size_t WideLen(const wchar_t* s) noexcept {
    std::size_t n=0;
    while(n<static_cast<std::size_t>(kNameLen) && s[n])++n;
    return n;
}
// The relative distance `to - from` in an int32; false when it does not fit.
inline bool Rel(std::int64_t to,std::int64_t from,std::int32_t& out) noexcept {
    const std::int64_t d=to-from;
    if(d<INT32_MIN || d>INT32_MAX)return false;
    out=static_cast<std::int32_t>(d);
    return true;
}
}  // namespace detail

// What BuildFragment needs at most (FragmentIn's names at their longest).
constexpr std::size_t kFragmentMost=0x200+kMostParts*kPartStride+(6*kMostParts+1)*kNameLen*2+0x40;

// Lays the fragment out in `buf` (address `at` in the game's memory, for the SGO's relative offset): zero first, then
// the fake mapb header, its record, def and name, the fake mapo header, its entry, part pointer array, part, vectors and
// names. False when `cap` is short or a relative offset does not fit in 32 bits (the SGO out of +-2 GB).
inline bool BuildFragment(unsigned char* buf,std::size_t cap,std::uintptr_t at,const FragmentIn& in,FragmentOut& out) noexcept {
    using namespace detail;
    if(!buf || cap<kFragmentMost)return false;
    std::memset(buf,0,cap);
    FragmentOut o;
    o.mapb=0;
    o.mapo=0x40;
    o.record=0x60;
    o.def=Align(o.record+kRecordSize,16);
    o.entry=Align(o.def+kDefSize,16);
    const std::size_t array=Align(o.entry+kEntrySize,16);
    const int count=in.partCount;
    if(count<1 || count>kMostParts)return false;
    o.part=Align(array+4*static_cast<std::size_t>(count),16);
    std::size_t s=o.part+kPartStride*static_cast<std::size_t>(count);
    std::int32_t rel=0;
    // mapb: header +0x20 such that header + rel + local * 0x48 = the record.
    const std::int64_t recordsAt=static_cast<std::int64_t>(o.record)-static_cast<std::int64_t>(in.local)*static_cast<std::int64_t>(kRecordSize);
    if(!Rel(recordsAt,static_cast<std::int64_t>(o.mapb),rel))return false;
    Put32(buf,o.mapb+kMapbRecords,rel);
    Put32(buf,o.mapb+kMapbRecordCount,1);
    const std::int64_t entriesAt=static_cast<std::int64_t>(o.entry)-static_cast<std::int64_t>(in.local)*static_cast<std::int64_t>(kEntrySize);
    if(!Rel(entriesAt,static_cast<std::int64_t>(o.mapo),rel))return false;
    Put32(buf,o.mapo+kMapoEntries,rel);
    // The record.
    std::memcpy(buf+o.record,in.record,kRecordSize);
    unsigned char* const rec=buf+o.record;
    std::memset(rec,0,kRecGuid);
    Put32(buf,o.record+kRecDef,static_cast<std::int32_t>(o.def-o.record));
    for(int i=0;i<3;++i)PutF(buf,o.record+kRecPos+4*static_cast<std::size_t>(i),in.pos[i]);
    PutF(buf,o.record+kRecRot+4,in.yaw);
    // The def.
    std::memcpy(buf+o.def,in.def,kDefSize);
    Put32(buf,o.def+kDefType,in.type);
    PutF(buf,o.def+kDefDurability,in.durability);
    if(in.sgo) {
        if(!Rel(static_cast<std::int64_t>(in.sgo),static_cast<std::int64_t>(at+o.def+kDefSgo),rel))return false;
        Put32(buf,o.def+kDefSgo,rel);
    } else Put32(buf,o.def+kDefSgo,0);
    auto name=[&](const wchar_t* w,std::size_t base,std::size_t field) noexcept {
        const std::size_t n=WideLen(w);
        if(!n){Put32(buf,field,0);return;}
        s=Align(s,2);
        std::memcpy(buf+s,w,n*2);
        Put32(buf,field,static_cast<std::int32_t>(static_cast<std::int64_t>(s)-static_cast<std::int64_t>(base)));
        s+=n*2+2;
    };
    name(in.defName,o.def+kDefName,o.def+kDefName);
    // The mapo entry and its one part.
    Put32(buf,o.entry+kEntryParts,static_cast<std::int32_t>(array-o.entry));
    Put32(buf,o.entry+kEntryPartCount,count);
    PutF(buf,o.entry+0xC,1000.0f);
    for(int k=0;k<count;++k) {
        const Part& pt=in.PartAt(k);
        const std::size_t at0=o.part+kPartStride*static_cast<std::size_t>(k);
        const std::size_t v3=at0+0x40,v4=at0+0x50;
        Put32(buf,array+4*static_cast<std::size_t>(k),static_cast<std::int32_t>(static_cast<std::int64_t>(at0)-static_cast<std::int64_t>(array+4*static_cast<std::size_t>(k))));
        Put32(buf,at0+kPartKind,pt.kind);
        for(int i=0;i<6;++i)name(pt.names[i],at0,at0+kPartNameOffsets[i]);
        Put32(buf,at0+kPartVec3,static_cast<std::int32_t>(v3-at0));
        Put32(buf,at0+kPartVec4,static_cast<std::int32_t>(v4-at0));
        for(int i=0;i<3;++i)PutF(buf,v3+4*static_cast<std::size_t>(i),pt.v3[i]);
        for(int i=0;i<4;++i)PutF(buf,v4+4*static_cast<std::size_t>(i),pt.v4[i]);
        PutF(buf,at0+kPartF1C,pt.f1C);
        PutF(buf,at0+kPartF24,pt.f24);
        PutF(buf,at0+kPartF2C,pt.f2C);
    }
    o.size=Align(s,16);
    if(o.size>cap)return false;
    out=o;
    return true;
}

// The part names of a model stem the way the stock maps name them (NW_KOUSOUBLD601's ksm_nw_pbridge01.mosb):
// <stem>.hkt, <stem>_hk.mdb, <stem>_hk.hkt, <stem>.mdb, <stem>_lod.mdb, no lod2.
inline void StemNames(const char* stem,Part& p,bool lod=true) noexcept {
    const char* const kSuffix[6]={".hkt","_hk.mdb","_hk.hkt",".mdb",lod ? "_lod.mdb" : nullptr,nullptr};
    const std::size_t n=std::strlen(stem);
    for(int i=0;i<6;++i) {
        p.names[i][0]=0;
        if(!kSuffix[i])continue;
        const std::size_t m=std::strlen(kSuffix[i]);
        if(n+m+1>static_cast<std::size_t>(kNameLen))continue;
        for(std::size_t k=0;k<n;++k)p.names[i][k]=static_cast<wchar_t>(stem[k]);
        for(std::size_t k=0;k<m;++k)p.names[i][n+k]=static_cast<wchar_t>(kSuffix[i][k]);
        p.names[i][n+m]=0;
    }
    p.f2C=0.0f;
}

// The part names of slab k of a generated building (tools/worldmap_buildings.py: one part a storey slab, `<stem>_sK`):
// the same suffixes, no LOD (the far group draws the building from afar; docs/notes/streamworld-buildings.md).
inline void SlabNames(const char* stem,int k,Part& p) noexcept {
    char name[kStemMax+8];
    std::snprintf(name,sizeof name,"%s_s%d",stem,k);
    StemNames(name,p,false);
}

// The resources the Preload ctor (0x157580) asks the map's resource cache (0x18DD30) for by a part's names, in its order:
// the model (+0x20, "mb": 0x158D40 hands it to 0x1705A0 unchecked, a miss faults at 0x172EDD), the LODs (+0x28 / +0x30,
// "mb", unchecked too: 0x171E10; asked when the name is there and max(a render setting's float, the part's +0x24 / +0x2C)
// > 0, 0x158E40..0x158E71: the setting is not the part's, so any LOD name present counts) and the collision (+4, "hkt": a miss
// is checked, 0x157E8C, and leaves the part without a body). (The "<model>.mab" lookup at 0x15818B is checked as well and
// optional: not asked here.) Every one must be in the open map's pack for the building to be whole
// (docs/re/streamworld-objects-re.md §5.3). Returns how many were written to `out` (names[] indices; the type each).
enum class Res : std::uint8_t { kModel,kCollision };
struct Need { int name; Res type; };
constexpr int kMostNeeds=4;
inline int PreloadNeeds(const Part& p,Need (&out)[kMostNeeds]) noexcept {
    int n=0;
    if(p.names[3][0])out[n++]={3,Res::kModel};
    if(p.names[4][0])out[n++]={4,Res::kModel};
    if(p.names[5][0])out[n++]={5,Res::kModel};
    if(p.names[0][0])out[n++]={0,Res::kCollision};
    return n;
}

// --- the verdicts (docs/re/streamworld-objects-re.md §6; the analyzer's PASS set is the first word of each) ---
struct RoundStats {
    int asked=0,built=0,placed=0,attached=0;   // Preloads made, objects made, slot 0 called
    // Buildings hit by a building-layer ray from above (the hit higher than the ground under it: the ground may be on that
    // layer too; over the origin or, when that misses, just inside the wall the across ray met: an origin in a courtyard or
    // an L's notch has no roof over it) / across (where the same ray hit nothing before the spawn), render registered.
    int rayDown=0,rayAcross=0,umbra=0;
    // Live Havok bodies, both worlds: the whole scene's (debris, ragdolls, the battle go in and out), for the log only.
    long bodies0=-1,bodiesSpawned=-1,bodiesDeleted=-1,bodiesReleased=-1;
    // The round's own bodies: collision entries of its Preloads' havok_Bodies whose body is in the world (0x17E720) once
    // attached / once the objects expired (their dtor ran Preload slot 1, which takes them out). And for the log: the
    // live-body count the Preloads' release took off within the tick (the dtor freeing them).
    int ownAttached=-1,ownLeft=-1;
    long releaseRemoved=-1;
    int raysAfterRelease=-1;                    // RaysLeft: buildings still hit after the Preloads were released
    int expired=0;                              // objects whose weak_ptr expired after Delete
    bool ran=false;
};
struct ModelStats {
    bool asked=false,lookupHkt=false;   // 0x18DD30 found "<part>.hkt" by name before the spawn
    // A name of the model's part (.mdb as "mb", .hkt as "hkt") the open map's resource cache does not have: nothing built
    // (the Preload would take its null model, docs/re/streamworld-objects-re.md §5.3), the model's rounds not run.
    bool notInPack=false;
    // the model's names asked of the packs' indexes (Request::pack set) / the pack expected chosen and opened before the
    // model's lookups
    bool packAsked=false,packOpen=false;
    RoundStats round[kRounds];
    bool damaged=false,destroyed=false;   // building 0 took the area hit / its destroyed flag set
    float hpBefore=NAN,hpAfter=NAN;
    long stockDestroyedBefore=-1,stockDestroyedAfter=-1;   // stock map objects (MapMgr +0x140) with +0x188 set
    std::size_t runtimeParts=0;          // building_structure_runtime's BuildingModelParts(local): 0 = native path
    std::size_t storeys=0;               // building 0's parts registered with the storey collapse (0: none asked for)
};
// The rays that say something of the round's was left in after its release: not building 0's once it was hit. What it
// broke into are the native's CrashModel pieces, no part of the Preload, on the building layer for their own lifetime.
inline int RaysLeft(int down,bool slot0,bool slot0Hit) noexcept { return down-(slot0 && slot0Hit ? 1 : 0); }

// U1: a model the map never referenced loads by name mid-mission (model b's lookup, collision and render).
inline const char* VerdictU1(const ModelStats& b) noexcept {
    if(!b.asked)return "skipped";
    if(b.notInPack)return b.packAsked && !b.packOpen ? "pack_not_open" : "not_in_pack";
    const RoundStats& r=b.round[0];
    if(!r.ran)return "no_run";
    if(r.placed<r.asked)return "no_object";
    if(b.lookupHkt && r.rayDown==r.placed && r.umbra==r.placed)return "yes";
    if(r.rayDown==r.placed && r.umbra==r.placed)return "yes_after_build";   // the Preload loaded it, the bare lookup not
    if(r.umbra==r.placed)return "render_only";
    if(r.rayDown==r.placed)return "collision_only";
    return "no";
}
// U2: where the Preload was made. "worker": every round on the worker built all; "game": only the game thread ran.
inline const char* VerdictU2(const ModelStats* models,int count,Thread t) noexcept {
    bool workerRan=false,workerAll=true,gameRan=false,gameAll=true;
    for(int m=0;m<count;++m) {
        if(!models[m].asked || models[m].notInPack)continue;
        for(int k=0;k<kRounds;++k) {
            const RoundStats& r=models[m].round[k];
            if(!r.ran)continue;
            bool& ran=RoundOnWorker(t,k) ? workerRan : gameRan;
            bool& all=RoundOnWorker(t,k) ? workerAll : gameAll;
            ran=true;
            if(r.built<r.asked)all=false;
        }
    }
    if(workerRan)return workerAll ? "worker" : "worker_short";
    if(gameRan)return gameAll ? "game" : "game_short";
    return "no_run";
}
// U3: Delete -> expiry -> Preload release leaves none of the round's own bodies and no ray hit, and the respawn attaches
// no more bodies than the first.
inline const char* VerdictU3(const ModelStats* models,int count) noexcept {
    bool any=false;
    for(int m=0;m<count;++m) {
        if(!models[m].asked || models[m].notInPack)continue;
        const RoundStats* r=models[m].round;
        for(int k=0;k<kRounds;++k) {
            if(!r[k].ran)return "no_run";
            if(r[k].expired<r[k].placed)return "not_expired";
            // Its own bodies only (the scene's count moves with debris and the battle): none in the world past expiry.
            if(r[k].ownAttached<0 || r[k].ownLeft<0)return "no_run";
            // The count must see the bodies it later finds gone: at least one a placed building at verify, else a
            // later 0 says nothing (the first collision entry is inline in havok_Body +0x18, missed when only the
            // +0xA8 list was read).
            if(r[k].ownAttached<r[k].placed)return "own_uncounted";
            if(r[k].ownLeft>0)return "bodies_left";
            if(r[k].raysAfterRelease!=0)return "ray_left";
            any=true;
        }
        if(r[1].ownAttached>r[0].ownAttached)return "doubled";
    }
    return any ? "clean" : "no_run";
}
// U4: the hit building took it, no stock map object went with it, and it went the way it was registered: by the storey
// collapse with every one of its parts, or (no storeys) the stock way with the runtime kept off it.
inline const char* VerdictU4(const ModelStats* models,int count) noexcept {
    bool any=false;
    for(int m=0;m<count;++m) {
        const ModelStats& s=models[m];
        if(!s.asked || s.notInPack || !s.damaged)continue;
        if(s.stockDestroyedAfter!=s.stockDestroyedBefore)return "stock_hit";
        if(s.storeys==0 && s.runtimeParts!=0)return "runtime_took_it";
        if(s.runtimeParts!=s.storeys)return "runtime_missed_it";
        if(!(s.hpAfter<s.hpBefore) && !s.destroyed)return "no_damage";
        any=true;
    }
    return any ? "safe" : "no_damage_run";
}
// U5: no network group (the MapMgr +0xD8 entry is made: the attach reads it, docs/re/streamworld-objects-re.md §5.2): the run
// reached its end.
inline const char* VerdictU5(bool reachedEnd) noexcept { return reachedEnd ? "safe" : "no_end"; }
}  // namespace swobj
