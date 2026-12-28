// The inactive AssultSoldier ragdoll. Pure predicates and numeric
// snapshots. No pointer obtained in one physics epoch is used in another.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace swshift::reserve {
constexpr unsigned count=18;
constexpr std::uint32_t flags=0x20082;
struct Region {unsigned first,last;std::uint64_t hash;};
constexpr Region native[]{
    {0xE84620,0xE84922,0x797CEA97008650B2ull}, // motion, previous box, body
    {0x56CCCA,0x56CCD6,0xA61F6FCC4C56FAE4ull}, // HumanBase +D90
    {0x6E40B0,0x6E4153,0xFBA322CB0B302D80ull}, // enter 4
    {0x6E93B0,0x6E94D6,0xA7175CE5B03D8A7Cull}, // return to 1
    {0x6ED480,0x6ED62F,0x18F5EF00740FE90Cull}, // state transitions
    {0x6E4A20,0x6E4A6A,0xF90D5738522D5D53ull}, // transform before AddToWorld
    {0x6EC230,0x6EC44E,0x1698CDE8696C4FF7ull}, // mode 1 writes the instance, 4 writes the body
    {0x17E720,0x17E793,0x7A4F3FCDA7AB578Full}, // includes pending adds
    {0x11B0940,0x11B097F,0x88966819EB40990Bull},
    {0x11B1710,0x11B1757,0x6832758B425063DBull},
    {0x109B50,0x109B7A,0xAE9EA9E428BFFDF8ull},
    {0xDAC150,0xDAC19F,0xD3F063CA8592DCABull}
};
// Validate the dispatch and data instructions independently of optional
// logging at the original quality and instance bookkeeping call sites.
constexpr Region guard[]{
    {0x6ED480,0x6ED4B7,0xED112EEC433FC793ull},
    {0x6ED53E,0x6ED560,0x3B7412818F9D011Bull},
    {0x6ED598,0x6ED5C8,0x5D5C17A5E3938F53ull},
    {0x6E4A41,0x6E4A64,0xB8D82D9255AC2EFEull},
    {0x6EC26B,0x6EC279,0xB0CD10E839DB8BC6ull},
    {0x6EC39F,0x6EC41A,0x1C6AF2B65C740346ull},
    {0x6E40D2,0x6E4109,0x21B29DC7010628C8ull},
    {0x6E93D8,0x6E942A,0x5BB5ADA1536F1180ull},
    {0xE846E4,0xE8470E,0x704A16E0A179993Cull},
    {0xE8478B,0xE847B7,0xD9C3A6F90337E6E3ull},
    {0xE84837,0xE848D5,0x27201E089E1BE554ull},
    {0x17E720,0x17E793,0x7A4F3FCDA7AB578Full},
    {0x11B0940,0x11B097F,0x88966819EB40990Bull},
    {0x11B1710,0x11B1757,0x6832758B425063DBull},
    {0x109B50,0x109B7A,0xAE9EA9E428BFFDF8ull},
    {0xDAC150,0xDAC19F,0xD3F063CA8592DCABull}
};
constexpr unsigned kPoseEntry=0x6ED480,kPoseSite=0x6ED48A;
inline unsigned Mismatch(const unsigned char* base,const unsigned char (*verified)[9]=nullptr) noexcept {
    for(const auto& area:guard) {
        std::uint64_t h=0xcbf29ce484222325ull;
        for(unsigned i=area.first;i<area.last;++i) {
            const bool displaced=verified && area.first==kPoseEntry && i>=kPoseSite && i<kPoseSite+9;
            const auto b=displaced ? (*verified)[i-kPoseSite] : base[i];
            h=(h^b)*1099511628211ull;
        }
        if(h!=area.hash)return area.first;
    }
    return 0;
}
inline bool Version(const unsigned char* base) noexcept {
    for(const auto& area:native) {
        std::uint64_t h=0xcbf29ce484222325ull;
        for(unsigned i=area.first;i<area.last;++i)h=(h^base[i])*1099511628211ull;
        if(h!=area.hash)return false;
    }
    return true;
}

struct Identity {
    std::uint32_t id=0,motion=0,next=0,state=0;
    int part=-1,mode=-1,status=0;
    unsigned users=0,layer=0;
    bool enabled=false,added=false,pending=false,human=false,wrapper=false,standing=false,group=false;
    bool Eligible() const noexcept {
        return (id&0xffffffu)!=0xffffffu && motion && next==id && state==flags &&
            part>=0 && part<int(count) && mode==1 && status==1 && users==1 && layer==6 &&
            enabled && !added && !pending && human && wrapper && standing && group;
    }
    bool Same(const Identity& other) const noexcept {
        return Eligible() && other.Eligible() && id==other.id && motion==other.motion && part==other.part;
    }
};
// A list of full motion indices, not slot-only body IDs. Count uses
// including inactive and attached bodies. Even deliberately colliding
// indices are compared exactly. Rebuild on each side of a shift.
struct MotionUsers {
    static constexpr unsigned buckets=64;
    std::uint32_t key[count]{};
    unsigned first[buckets]{},next[count]{},uses[count]{};

    bool Add(unsigned row,std::uint32_t motion) noexcept {
        if(row>=count || !motion || key[row])return false;
        auto& head=first[motion&(buckets-1u)];
        for(unsigned i=head;i;i=next[i-1])if(key[i-1]==motion)return false;
        key[row]=motion;next[row]=head;head=row+1;
        return true;
    }
    void Visit(std::uint32_t motion) noexcept {
        if(!motion)return;
        for(unsigned i=first[motion&(buckets-1u)];i;i=next[i-1]) {
            if(key[i-1]==motion){++uses[i-1];return;}
        }
    }
};
enum class Placement {Reject,Carry,Hold};

// The stand-by motion may retain a real, nonzero velocity after the
// soldier has recovered. Never infer rest just because he looks up.
inline bool Resting(const unsigned char* motion) noexcept {
    if(!motion || motion[0x5F]!=1)return false;
    float rate[3];
    std::memcpy(rate,motion+0x60,sizeof rate);
    return rate[0]==0.f && rate[1]==0.f && rate[2]==0.f;
}
struct Pose {
    float high[3]{},low[3]{},box[6]{},previous[6]{};
    double centre[3]{};
    void Read(const unsigned char* body,const unsigned char* move,const float* prior) noexcept {
        std::memcpy(high,body+0x30,sizeof high);std::memcpy(low,body+0x40,sizeof low);
        std::memcpy(box,body+0x60,sizeof box);std::memcpy(previous,prior,sizeof previous);
        std::memcpy(centre,move+0x10,sizeof centre);
    }
    // If all active coordinates remain safe, keep the native shift.
    // Reject an already outlying pose. Keeping such an anchor cannot
    // repair a previous failure, and must not mask one in observation.
    Placement Plan(const float* delta,const float* lower,const float* upper,double margin) const noexcept {
        if(delta[1]!=0.f || !std::isfinite(margin) || margin<0.)return Placement::Reject;
        Placement result=Placement::Carry;
        const bool previousEmpty=previous[4]>previous[0] || previous[5]>previous[1] || previous[3]>previous[2];
        for(unsigned i=0;i<3;++i) {
            const unsigned minAt=i==2 ? 3 : i+4;
            const double shift=delta[i];
            const double room=i==1 ? 0. : margin;
            const double lowBound=double(lower[i])+room,highBound=double(upper[i])-room;
            if(!std::isfinite(lowBound+highBound+shift) || !(lowBound<highBound) ||
               !(box[minAt]<=box[i]) || !std::isfinite(previous[minAt]) || !std::isfinite(previous[i]))
                return Placement::Reject;
            const auto fits=[&](double position,double projected) noexcept {
                if(!(position>=lowBound && position<=highBound) || !std::isfinite(projected))return false;
                if(projected<lowBound || projected>highBound)result=Placement::Hold;
                return true;
            };
            const double at=double(high[i])+low[i];
            if(!fits(at,at+shift) || !fits(centre[i],centre[i]+shift) ||
               !fits(box[minAt],box[minAt]+delta[i]) || !fits(box[i],box[i]+delta[i]) ||
               (!previousEmpty && (!fits(previous[minAt],previous[minAt]+delta[i]) ||
                                   !fits(previous[i],previous[i]+delta[i]))))return Placement::Reject;
        }
        return result;
    }
    bool NativeTranslation(const Pose& after,const float* delta) const noexcept {
        for(int i=0;i<3;++i) {
            const double now=double(high[i])+low[i]+delta[i];
            const auto hi=static_cast<float>(now);
            if(!std::isfinite(now) || !std::isfinite(centre[i]) || after.high[i]!=hi ||
               after.low[i]!=static_cast<float>(now-hi) || after.centre[i]!=centre[i]+delta[i])return false;
        }
        for(int i=0;i<6;++i) {
            const int a=i<3 ? i : i==3 ? 2 : i-4;
            if(!std::isfinite(box[i]) || !std::isfinite(previous[i]) ||
               after.box[i]!=box[i]+delta[a] || after.previous[i]!=previous[i]+delta[a])return false;
        }
        return delta[1]==0.f;
    }
    // Only the horizontal scalars that shiftWorld actually moved.
    // Every flag, handle, quaternion, velocity, joint and other field stays intact.
    void Horizontal(unsigned char* body,unsigned char* move,float* prior) const noexcept {
        for(int axis:{0,2}) {
            std::memcpy(body+0x30+axis*4,high+axis,4);
            std::memcpy(body+0x40+axis*4,low+axis,4);
            std::memcpy(move+0x10+axis*8,centre+axis,8);
        }
        for(int i:{0,2,3,4}) {
            std::memcpy(body+0x60+i*4,box+i,4);
            prior[i]=previous[i];
        }
    }
};
// Decide once for the whole set. A bad or missing member vetoes
// every hold. The explicit offline journey still proves every epoch.
struct Envelope {
    unsigned checked=0,exposed=0;
    void Include(Placement p) noexcept {
        if(p!=Placement::Reject)++checked;
        if(p==Placement::Hold)++exposed;
    }
    bool Needed(bool journey,bool online) const noexcept {
        return !online && checked==count && (journey || exposed>0);
    }
};
} // namespace swshift::reserve
