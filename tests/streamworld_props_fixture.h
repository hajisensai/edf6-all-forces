// A PROPS table written byte by byte, the format of src/streamworld_props_logic.h again, independently of its parser.
#pragma once
#include "streamworld_props_logic.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace swpropstest {
namespace sp=crew::swprops;
namespace sw=crew::streamworld;
inline void Put(std::vector<unsigned char>& b,const void* p,std::size_t n) { const auto* c=static_cast<const unsigned char*>(p);b.insert(b.end(),c,c+n); }
template<class T> void PutV(std::vector<unsigned char>& b,T v) { Put(b,&v,sizeof v); }
inline void PutWide(std::vector<unsigned char>& b,const char* s) {
    unsigned char f[2*sp::kWide]{};
    for(std::size_t i=0;s[i] && i<sp::kWide-1;++i)f[2*i]=static_cast<unsigned char>(s[i]);
    Put(b,f,sizeof f);
}
struct TPart { const char* names[6]; bool v3=true,v4=false,rot=false; std::int32_t mode=0,kind=0; };
struct TTemplate {
    const char* name;
    const char* defName;
    const char* entry[3];
    std::vector<TPart> parts;
    std::size_t sgo=0;
    std::vector<float> hull={-5,0,-5, 5,0,-5, 5,0,5, -5,0,5, -5,20,-5, 5,20,-5, 5,20,5, -5,20,5};   // x y z each
    std::vector<unsigned char> recipe={};
    std::vector<float> stems={};   // x z radius each
    int type=1;
};
inline std::vector<unsigned char> TemplateBytes(const TTemplate& t) {
    std::vector<unsigned char> body;
    for(const TPart& p:t.parts) {
        PutV<std::int32_t>(body,p.kind);PutV<float>(body,0.0f);PutV<float>(body,-1.0f);PutV<float>(body,0.0f);
        PutV<std::uint32_t>(body,(p.v3 ? 1u : 0u)|(p.v4 ? 2u : 0u)|(p.rot ? 4u : 0u));
        const float v3[3]={0,0,16},v4[4]={1,1,1,0};
        const float rot[4]={0,0.6f,0,p.rot ? 0.8f : 0.0f};
        Put(body,v3,12);Put(body,v4,16);Put(body,rot,16);PutV(body,p.mode);
        for(const char* n:p.names)PutWide(body,n ? n : "");
    }
    if(t.sgo) {
        std::vector<unsigned char> s(t.sgo);
        std::memcpy(s.data(),"SGO\0",4);
        for(std::size_t i=4;i<s.size();++i)s[i]=static_cast<unsigned char>(i*7);
        Put(body,s.data(),s.size());
    }
    if(!t.stems.empty())Put(body,t.stems.data(),t.stems.size()*sizeof(float));
    if(!t.recipe.empty())Put(body,t.recipe.data(),t.recipe.size());
    const std::size_t size=(sp::kTemplateHead+body.size()+15)&~std::size_t{15};
    std::vector<unsigned char> b;
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(size));PutV<std::uint32_t>(b,static_cast<std::uint32_t>(t.parts.size()));
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(t.sgo));PutV<std::int32_t>(b,t.type);PutV<float>(b,300.0f);PutV<float>(b,1000.0f);
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(t.hull.size()/3));PutV<std::uint32_t>(b,0);
    unsigned char name[sp::kNameBytes]{};
    std::memcpy(name,t.name,std::strlen(t.name));
    Put(b,name,sizeof name);
    PutWide(b,t.defName);
    unsigned char rec[sp::kRecordBytes]{};
    const float rot[3]={0,90,0};
    std::memcpy(rec+0x10,rot,12);
    rec[0x20]=3;
    Put(b,rec,sizeof rec);
    for(const char* e:t.entry)PutWide(b,e ? e : "");
    std::vector<float> hull(t.hull);
    hull.resize(sp::kMostHull*3,0.0f);
    Put(b,hull.data(),hull.size()*sizeof(float));
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(t.stems.size()/3));PutV<std::uint32_t>(b,static_cast<std::uint32_t>(t.recipe.size()));
    Put(b,body.data(),body.size());
    b.resize(size);
    return b;
}
struct TProp { std::uint64_t id; double x,dy,z; float yaw; std::uint16_t tpl; float scale=1.0f; std::uint32_t group=0; };
struct TFar { double x,dy,z; float yaw; std::uint16_t tpl; std::uint32_t members; };
inline std::vector<unsigned char> TableBytes(const std::vector<TTemplate>& ts,std::vector<TProp> props,const std::vector<TFar>& fars={}) {
    std::vector<unsigned char> section;
    for(const TTemplate& t:ts){const auto tb=TemplateBytes(t);section.insert(section.end(),tb.begin(),tb.end());}
    std::sort(props.begin(),props.end(),[](const TProp& a,const TProp& b){
        const sw::BlockKey ka=sw::BlockOf(a.x,a.z),kb=sw::BlockOf(b.x,b.z);
        return ka<kb || (ka==kb && a.id<b.id);
    });
    std::vector<std::pair<sw::BlockKey,std::uint32_t>> buckets;
    for(const TProp& p:props) {
        const sw::BlockKey k=sw::BlockOf(p.x,p.z);
        if(buckets.empty() || buckets.back().first!=k)buckets.emplace_back(k,0);
        ++buckets.back().second;
    }
    std::vector<unsigned char> b;
    Put(b,"SWPR",4);PutV<std::uint32_t>(b,sp::kVersion);PutV<std::uint32_t>(b,static_cast<std::uint32_t>(ts.size()));
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(buckets.size()));PutV<std::uint32_t>(b,static_cast<std::uint32_t>(props.size()));
    PutV<std::uint32_t>(b,static_cast<std::uint32_t>(section.size()));PutV<std::uint32_t>(b,static_cast<std::uint32_t>(fars.size()));
    PutV<std::uint32_t>(b,0);
    Put(b,section.data(),section.size());
    std::uint32_t first=0;
    for(const auto& bk:buckets){PutV(b,bk.first.x);PutV(b,bk.first.z);PutV(b,first);PutV(b,bk.second);first+=bk.second;}
    for(const TProp& p:props) {
        PutV(b,p.id);PutV(b,p.x);PutV(b,p.dy);PutV(b,p.z);PutV(b,p.yaw);PutV(b,p.scale);PutV(b,p.tpl);
        PutV<std::uint16_t>(b,0);PutV<std::uint32_t>(b,p.group);
    }
    for(const TFar& f:fars) {
        PutV(b,f.x);PutV(b,f.dy);PutV(b,f.z);PutV(b,f.yaw);PutV(b,f.tpl);PutV<std::uint16_t>(b,0);PutV(b,f.members);
        PutV<std::uint32_t>(b,0);
    }
    return b;
}
}  // namespace swpropstest
