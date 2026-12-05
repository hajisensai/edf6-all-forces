#pragma once

#include "support_loadout.h"
#include <cwchar>

namespace crew {

// The transporter's object path identifies the dedicated equipment even when the template,
// requested level and hull also match a stock request. For ground vehicles the index is in
// kGroundRequests (which contains both vehicles and crawlers).
inline bool CustomRequestOfPath(const wchar_t* path,VehicleBody* body,int* request) noexcept {
    if(body)*body=VehicleBody::none;
    if(request)*request=-1;
    if(!path)return false;
    const wchar_t* file=path;
    for(const wchar_t* c=path;*c;++c)
        if(*c==L'/' || *c==L'\\')file=c+1;
    constexpr wchar_t prefix[]=L"EDF6VC_OWN_";
    constexpr std::size_t prefixSize=sizeof(prefix)/sizeof(*prefix)-1;
    if(_wcsnicmp(file,prefix,prefixSize)!=0)return false;
    const wchar_t* token=file+prefixSize;
    const auto length=std::wcslen(token);
    if(length<=4 || _wcsicmp(token+length-4,L".SGO")!=0)return false;
    const wchar_t* end=token+length-4;
    VehicleBody family=VehicleBody::mech;
    int index=MechIndexOf(kMechRequests,token,end);
    if(index<0) {
        index=GroundIndexOf(kGroundRequests,token,end);
        if(index<0)return false;
        family=GroundFamilyOfRequest(index)==GroundFamily::crawler ? VehicleBody::crawler : VehicleBody::ground;
    }
    if(body)*body=family;
    if(request)*request=index;
    return true;
}

} // namespace crew
