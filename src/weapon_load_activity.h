#pragma once
#include <Windows.h>
#include <atomic>
#include <cstddef>

namespace crew::weaponload {
inline std::atomic<bool> allSites{false};

constexpr wchar_t KeyChar(wchar_t c) noexcept {
    return c>=L'a' && c<=L'z' ? static_cast<wchar_t>(c-(L'a'-L'A')) : c==L'/' ? L'\\' : c;
}

// One stack node for each executing app:/weapon/ load, including recursive calls and helper workers.
// The caller owns the native path until the load returns. The lock only protects this list, never a game call.
class Active {
    inline static SRWLOCK lock=SRWLOCK_INIT;
    inline static Active* head=nullptr;
    Active* next=nullptr;
    const wchar_t* path=nullptr;
    std::size_t size=0;
public:
    Active(const wchar_t* raw,std::size_t n) noexcept {
        constexpr wchar_t prefix[]=L"APP:\\WEAPON\\";
        constexpr std::size_t prefixLen=sizeof(prefix)/sizeof(wchar_t)-1;
        if(!raw || n<=prefixLen)return;
        for(std::size_t i=0;i<prefixLen;++i)if(KeyChar(raw[i])!=prefix[i])return;
        path=raw;size=n;
        AcquireSRWLockExclusive(&lock);next=head;head=this;ReleaseSRWLockExclusive(&lock);
    }
    Active(const Active&)=delete;
    Active& operator=(const Active&)=delete;
    ~Active() {
        if(!path)return;
        AcquireSRWLockExclusive(&lock);
        Active** link=&head;
        while(*link!=this)link=&(*link)->next;
        *link=next;
        ReleaseSRWLockExclusive(&lock);
    }
    static bool Contains(const wchar_t* key,std::size_t n) noexcept {
        bool found=false;
        AcquireSRWLockShared(&lock);
        for(const Active* p=head;p && !found;p=p->next) {
            if(p->size!=n)continue;
            std::size_t i=0;
            while(i<n && KeyChar(p->path[i])==key[i])++i;
            found=i==n;
        }
        ReleaseSRWLockShared(&lock);
        return found;
    }
};
}  // namespace crew::weaponload
