// A custom request derives its availability and eight star parameters from the current save's source request.
// Row numbers are resolved against the active WEAPONTABLE. Only the alias records are written.
#pragma once
#include <cstring>
#include <map>
#include <string_view>

namespace crew::requestownership {
struct Row { const wchar_t* name; int content; };
struct Position { int index=-1; int content=0; };

template<class Pair,std::size_t N,class RowAt,class Record,class HasContent,class Selected>
void Mirror(const Pair (&pairs)[N],unsigned count,RowAt rowAt,Record record,HasContent hasContent,Selected selected) {
    std::map<std::wstring_view,Position,std::less<>> rows;
    for(const Pair& pair:pairs) {
        rows.try_emplace(pair.source);
        rows.try_emplace(pair.alias);
    }
    for(unsigned i=0;i<count;++i) {
        const Row row=rowAt(i);
        if(!row.name)continue;
        const auto found=rows.find(std::wstring_view(row.name));
        if(found!=rows.end())found->second={found->second.index==-1 ? static_cast<int>(i) : -2,row.content};
    }
    for(const Pair& pair:pairs) {
        const int alias=rows.at(pair.alias).index;
        if(alias<0)continue;
        unsigned char* dst=record(static_cast<unsigned>(alias));
        if(!dst)continue;
        const Position source=rows.at(pair.source);
        const unsigned char* src=source.index<0 ? nullptr : record(static_cast<unsigned>(source.index));
        if(selected(pair) && src && (src[0]&1) && (!source.content || hasContent(source.content))) {
            if(!(dst[0]&1))dst[0]|=4;   // first visible in this save
            dst[0]|=1;
            std::memcpy(dst+4,src+4,8);
        } else {
            dst[0]&=0xf2;               // remove owned, NEW and UP; keep its own use history
            std::memset(dst+4,0,8);
        }
    }
}
} // namespace crew::requestownership
