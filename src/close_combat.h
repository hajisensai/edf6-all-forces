#pragma once
#include "close_combat_logic.h"
#include "objref.h"
#include <atomic>
namespace crew::closecombat {
// Only pass identities across the damage observer. No callbacks or object
// reads on its thread. Each attack consumes at most one positive HP change.
struct Receipt {
    std::atomic<const void*> source{},target{};
    std::atomic<bool> pending{};
    void Arm(const void* who,const void* victim) noexcept {
        source.store(nullptr);pending.store(false);target.store(victim);source.store(who);
    }
    void Hit(const void* who,const void* victim) noexcept {
        if(who && who==source.load() && victim==target.load())pending.store(true);
    }
    bool Take() noexcept {return pending.exchange(false);}
};
inline Receipt fists,runes;
struct Aim { WeakRef enemy{};V at{}; };
Aim Pick(const unsigned char* owner,V origin,float yaw,float range,float high,float cone,const void* only=nullptr) noexcept;
void Impact(V at,V dir,bool heavy) noexcept;
struct WalkerInput {
    unsigned char* seat=nullptr;
    float drive=0,turn=0;
    int channel=0;
    explicit WalkerInput(unsigned char* v) noexcept;
    void Restore(unsigned char* v) noexcept;
};
void WalkerFrame(unsigned char* v) noexcept;
void InstallWalkerCues() noexcept;
void ResetWalkers() noexcept;
void ComposeForDraw(unsigned char* skeleton) noexcept;
}
