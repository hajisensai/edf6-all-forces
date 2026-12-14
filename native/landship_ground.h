#pragma once
#include "edf/layout.h"
#include "../src/map_floor.h"
#include <cmath>
#include <initializer_list>
#include <cstddef>
#include <cstdint>
#include <cstring>

// A synchronous batch. Only point coordinates and results cross the
// plugin boundary. No aircraft, bones or application callbacks do.
namespace landship::terrain {
constexpr unsigned kAxles=4,kRows=9,kColumns=4,kPerAxle=kRows*kColumns,kPoints=kAxles*kPerAxle;
struct Sample {float x,y,z,height;unsigned hit;};
static_assert(sizeof(Sample)==20);
using BatchFn=bool(__cdecl*)(const void*,Sample*,unsigned);
constexpr char kBatchName[]="EDF6VehicleCrew_LandshipGroundV1";
constexpr std::size_t kCast=0x11A7EE0,kReset=0xFDF00,kCollector=0x179CBE8;

inline void Footprint(Sample* out,const float* pose,float c,float s) noexcept {
    for(int i=-4;i<=4;++i) {
        const float z=4.375f*i;
        for(float x:{-10.7f,-2.72f,2.72f,10.7f})
            *out++={pose[12]+c*x+s*z,pose[13],pose[14]-s*x+c*z,0.f,0};
    }
}
inline bool Independent(const unsigned* axles,const unsigned* parents,std::size_t count) noexcept {
    for(unsigned i=0;i<kAxles;++i) {
        if(axles[i]>=count || parents[i]>=axles[i])return false;
        for(unsigned j=0;j<i;++j)if(axles[j]==axles[i] || axles[j]==parents[i])return false;
    }
    return true;
}

struct alignas(16) Ray {
    float from[4],to[4];
    std::uint32_t layer,unused;
    std::uint64_t pad;
};

inline bool Ground(unsigned char* image,unsigned char* physics,const unsigned char* world,float x,float y,float z,float& height) noexcept {
    const float top[]={x,y+24.f,z},bottom[]={x,y-60.f,z};
    const auto cast=[&](const float* from,const float* to,float* hit,std::uint32_t* id) {
        const Ray ray{{x,from[1],z,1.f},{x,to[1],z,1.f},0x16,0,0};
        alignas(16) unsigned char result[0xA0]{};
        edf::Put(result,0,image+kCollector);
        reinterpret_cast<void(*)(void*)>(image+kReset)(result);
        reinterpret_cast<void(*)(void*,void*,const Ray*)>(image+kCast)(physics+0x10,result,&ray);
        if(!edf::At<int>(result,0x0C))return -1.f;
        std::memcpy(hit,result+0x30,12);
        *id=edf::At<std::uint32_t>(result,0x78);
        return from[1]-hit[1];
    };
    const auto kind=[&](std::uint32_t id) {
        const auto index=id&0xFFFFFFu;
        const auto bodies=edf::At<const unsigned char*>(world,0x18);
        if(!bodies || index>=edf::At<std::uint32_t>(world,0x20))return mapfloor::Body::moving;
        const auto body=bodies+std::size_t{index}*0xB0;
        return (edf::At<std::uint32_t>(body,0x50)&0xFFFFFFu)==index &&
               mapfloor::BodyOf(edf::At<std::uint32_t>(body,0x54))==mapfloor::Body::fixed
               ? mapfloor::Body::fixed : mapfloor::Body::moving;
    };
    float hit[3]{};
    if(mapfloor::Fixed(top,bottom,cast,kind,hit)<0.f || !std::isfinite(hit[1]))return false;
    height=hit[1];
    return true;
}

} // namespace landship::terrain
