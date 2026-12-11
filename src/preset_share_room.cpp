// 整备方案的一键分享 at run time: preset_share_room.h.
#include "preset_share_room.h"
#include "preset_share.h"
#include "coop_attr.h"
#include "hudtext.h"
#include "plugin_log.h"
#include "room_attr_budget.h"
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include "i18n.h"   // last: T() is a macro

namespace crew::presetshare {
namespace {
namespace ps=crew::preset::share;
static_assert(8+1+ps::kCodeMost<=roomattr::kShareMost,"the room's share value fits its allotment of EDF6Coop's budget (room_attr_budget.h)");
using hudtext::Tx;

void Say(wchar_t* why,std::size_t cap,const wchar_t* text) noexcept { if(why && cap)wcsncpy_s(why,cap,text,_TRUNCATE); }

std::wstring Wide(const std::string& s) {
    if(s.empty())return {};
    const int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);
    if(n<=0)return {};
    std::wstring out(static_cast<std::size_t>(n),L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),out.data(),n);
    return out;
}

coopattr::Beat beat;
coopattr::Publisher publisher{kRoomKey};
ps::Offers offers;
std::uint32_t serial=0;            // this machine's last share's (0: none yet)
bool published=false;              // kRoomKey holds a share of ours
char roomHost[EDF6COOP_MEMBER_ID_SIZE]{};   // the room the offers are of (its host, our id)
char roomSelf[EDF6COOP_MEMBER_ID_SIZE]{};
std::string offer,offerName;       // the room's latest share not taken ("" none)
std::uint32_t badLogs=0;

void ForgetOffers() noexcept {
    offers.Forget();
    offer.clear();offerName.clear();
    roomHost[0]=0;roomSelf[0]=0;
}

struct Seen { wchar_t* news; std::size_t cap; };
void EDF6COOP_MA_CALL Each(void* context,const EDF6CoopMemberValue* m) {
    auto* seen=static_cast<Seen*>(context);
    if(!m || !m->memberId || m->isSelf || !m->hasValue || !m->value)return;
    try {
        std::uint32_t s=0;
        std::string_view code;
        if(!ps::ParseRoomValue(m->value,&s,&code) || !offers.See(m->memberId,s))return;
        preset::Preset p;
        std::string why;
        if(ps::Decode(code,&p,&why)!=ps::Error::none) {
            if(badLogs++<8)Log("PRESET SHARE member %s's share refused: %s",m->memberId,why.c_str());
            return;
        }
        offer.assign(code);
        offerName=p.name;
        Log("PRESET SHARE member %s shared the preset \"%s\" (%zu chars)",m->memberId,p.name.c_str(),offer.size());
        if(seen->news && seen->cap) {
            const std::wstring name=Wide(p.name);
            _snwprintf_s(seen->news,seen->cap,_TRUNCATE,hudtext::Tr(Tx::armoryShareOffer),name.c_str());
        }
    } catch(...) {}
}
}  // namespace

bool PasteText(std::string* out) noexcept {
    out->clear();
    if(!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(nullptr))return false;
    bool ok=false;
    if(HANDLE h=GetClipboardData(CF_UNICODETEXT)) {
        if(const auto* text=static_cast<const wchar_t*>(GlobalLock(h))) {
            const SIZE_T most=GlobalSize(h)/sizeof(wchar_t);
            std::size_t n=0;
            while(n<most && text[n])++n;
            const int bytes=n ? WideCharToMultiByte(CP_UTF8,0,text,static_cast<int>(n),nullptr,0,nullptr,nullptr) : 0;
            try {
                out->assign(static_cast<std::size_t>(bytes>0 ? bytes : 0),'\0');
                if(bytes>0)WideCharToMultiByte(CP_UTF8,0,text,static_cast<int>(n),out->data(),bytes,nullptr,nullptr);
                ok=true;
            } catch(...) { out->clear(); }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return ok;
}

bool CopyText(const std::string& ascii) noexcept {
    HGLOBAL h=GlobalAlloc(GMEM_MOVEABLE,(ascii.size()+1)*sizeof(wchar_t));
    if(!h)return false;
    auto* text=static_cast<wchar_t*>(GlobalLock(h));
    if(!text){GlobalFree(h);return false;}
    for(std::size_t i=0;i<ascii.size();++i)text[i]=static_cast<wchar_t>(static_cast<unsigned char>(ascii[i]));
    text[ascii.size()]=0;
    GlobalUnlock(h);
    if(!OpenClipboard(nullptr)){GlobalFree(h);return false;}
    const bool ok=EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,h);
    CloseClipboard();
    if(!ok)GlobalFree(h);   // taken: the clipboard owns it
    return ok;
}

bool InRoom() noexcept { return coopattr::Room().inRoom!=0; }

bool PublishToRoom(const std::string& code,wchar_t* why,std::size_t cap) noexcept {
    const coopattr::Table* t=coopattr::Usable(coopattr::Api());
    if(!t){Say(why,cap,L"EDF6Coop's member attributes missing");return false;}
    try {
        if(!serial)serial=static_cast<std::uint32_t>(GetTickCount64())|1u;
        else serial=serial+1 ? serial+1 : 1u;
        const std::string value=ps::RoomValue(serial,code);
        std::uint32_t err=0;
        const coopattr::Publisher::Result r=publisher.Publish(t,value.c_str(),&err);
        if(r==coopattr::Publisher::Result::published || r==coopattr::Publisher::Result::same) {
            published=true;
            Log("PRESET SHARE published to the room (%zu chars, serial %08X)",value.size(),serial);
            return true;
        }
        Log("PRESET SHARE EDF6Coop refused the share (%u)",err);
        Say(why,cap,err==EDF6COOP_MA_VALUE_BUDGET ? T(L"房间属性空间不够，没有发给房间（剪贴板里有）") :
                    T(L"EDF6Coop 没收下分享（剪贴板里有）"));
        return false;
    } catch(...) { Say(why,cap,L"out of memory");return false; }
}

bool RoomTick(bool inRoom,wchar_t* news,std::size_t cap) noexcept {
    if(news && cap)news[0]=0;
    if(!inRoom)return false;
    if(beat.Due(GetTickCount64())) {
        const coopattr::Table* t=coopattr::Usable(coopattr::Api());
        const EDF6CoopRoomState room=coopattr::Room();
        if(!t || !room.inRoom){ForgetOffers();return false;}
        if(std::strcmp(room.host,roomHost) || std::strcmp(room.self,roomSelf)) {   // another room: its shares are new
            ForgetOffers();
            strncpy_s(roomHost,room.host,_TRUNCATE);
            strncpy_s(roomSelf,room.self,_TRUNCATE);
        }
        Seen seen{news,cap};
        t->snapshot(kRoomKey,&Each,&seen,nullptr);
    }
    return !offer.empty();
}

bool TakeOffer(std::string* code) noexcept {
    if(offer.empty())return false;
    try { *code=offer; } catch(...) { return false; }
    offer.clear();offerName.clear();
    return true;
}

void LeaveRoom() noexcept {
    ForgetOffers();
    if(!published)return;
    const coopattr::Table* t=coopattr::Usable(coopattr::Api());
    if(t && t->clear)t->clear(kRoomKey);
    publisher.Forget();
    published=false;
    Log("PRESET SHARE the room left: this machine's share withdrawn");
}

}  // namespace crew::presetshare
