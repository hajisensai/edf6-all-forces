// src/world_fit_logic.h: what the game puts into its two physics worlds, read back; a world made anew has none of it.
#include "../src/edf41_hitlayer.h"
#include "../src/havok_props_logic.h"
#include "../src/world_fit_logic.h"
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

namespace {
// A memory of blocks at made-up addresses.
struct Memory {
    std::map<std::uintptr_t,std::vector<unsigned char>> blocks;
    std::uintptr_t Make(std::uintptr_t at,std::size_t bytes){blocks[at]=std::vector<unsigned char>(bytes);return at;}
    unsigned char* At(std::uintptr_t at,std::size_t bytes) {
        auto it=blocks.upper_bound(at);
        if(it==blocks.begin())return nullptr;
        --it;
        const std::size_t off=at-it->first;
        return off+bytes<=it->second.size() ? it->second.data()+off : nullptr;
    }
    template<class T> void Put(std::uintptr_t at,T v){if(unsigned char* p=At(at,sizeof v))std::memcpy(p,&v,sizeof v);else std::printf("BAD put %zx\n",static_cast<std::size_t>(at));}
};
}  // namespace

int main() {
    using namespace crew::worldfit;
    int bad=0;
    const auto check=[&](bool ok,const char* what) { if(!ok){std::printf("FAIL %s\n",what);++bad;} };
    const std::uint32_t (&rows)[kLayers]=crew::edf41layer::kEdf6Table.row;
    constexpr std::uintptr_t image=0x180000000;
    const std::uintptr_t worlds[2]={0x10000,0x20000};
    // A scene as 0x704F20 leaves it.
    const auto scene=[&](const Links& links) {
        Memory m;
        for(const auto w:worlds)m.Make(w,0x1000);
        m.Make(image+kFilterWrapper,8);
        m.Put<std::uintptr_t>(image+kFilterWrapper,m.Make(0x30000,0x10));
        const auto filter=m.Make(0x31000,0x100);
        m.Put<std::uintptr_t>(0x30000+kWrapperFilter,filter);
        for(int k=0;k<kLayers;++k)m.Put<std::uint32_t>(filter+kFilterRows+4*static_cast<std::size_t>(k),rows[k]);
        for(const auto w:worlds)m.Put<std::uintptr_t>(w+kWorldFilter,filter);
        const auto events=m.Make(0x40000,0x80),entries=m.Make(0x41000,0x100);
        m.Put<std::uintptr_t>(worlds[0]+kWorldEvents,events);
        m.Put<std::uintptr_t>(events+kEventEntries,entries);
        m.Make(image+kEventCode,4);
        for(std::size_t k=0;k<4;++k)m.Put<unsigned char>(image+kEventCode+k,links.code[k]);
        // entry 2 (0xD, the world's own) -> entry 5 (0x1B); what the other layout would read is what no one wrote: 0xCDCD
        std::memset(m.At(events+0x60,8),0xCD,8);
        const auto put=[&](std::uintptr_t at,std::uint32_t v) {
            if(links.bytes==2)m.Put<std::uint16_t>(at,static_cast<std::uint16_t>(v));
            else m.Put<std::uint32_t>(at,v);
        };
        for(const std::size_t e:{0x20u,0x50u})std::memset(m.At(entries+e,8),0xCD,8);
        put(events+links.any,2);
        put(entries+0x20+links.next,5);m.Put<std::uint16_t>(entries+0x22,0xD);
        put(entries+0x50+links.next,links.none);m.Put<std::uint16_t>(entries+0x52,kDebrisEvent);
        const auto other=m.Make(0x42000,0x20),slot=m.Make(0x43000,0x20);
        m.Put<std::uintptr_t>(entries+0x50+kEntrySignal,other|1u);   // another's callback first, links with flags
        m.Put<std::uintptr_t>(other+kSlotNext,slot|2u);m.Put<std::uintptr_t>(other+kSlotCall,image+0x1234);
        m.Put<std::uintptr_t>(slot+kSlotCall,image+kDebrisCallback);
        const auto mods=m.Make(0x50000,kModifierTable*kModifierKinds);
        m.Put<std::uintptr_t>(worlds[0]+kWorldModifiers,mods);
        const int kinds[kModifiers]={3,3,7};
        for(int i=0;i<kModifiers;++i) {
            const auto object=m.Make(0x60000+0x100*static_cast<std::uintptr_t>(i),8);
            m.Put<std::uintptr_t>(object,image+kStock[i].vtable);
            const auto table=mods+static_cast<std::size_t>(kinds[i])*kModifierTable;
            std::uint32_t n=0;
            std::memcpy(&n,m.At(table+4,4),4);
            m.Put<std::uint32_t>(table+4,n+1);
            m.Put<std::uint32_t>(table+kModifierRows+n*kModifierRow,kStock[i].flag);
            m.Put<std::uintptr_t>(table+kModifierRows+n*kModifierRow+8,object);
        }
        return m;
    };
    const auto stock=[&] { return scene(kLinks[0]); };
    const auto fit=[&](Memory& m) { return FitOf(image,worlds,rows,[&m](std::uintptr_t at,void* out,std::size_t n) {
        const unsigned char* const p=m.At(at,n);
        if(p)std::memcpy(out,p,n);
        return p!=nullptr;
    }); };
    {
        Memory m=stock();
        const Fit f=fit(m);
        check(f.filter==1 && f.layers==32 && f.events==1 && f.modifiers==3 && f.Whole(),"a reset's worlds: all there");
    }
    {   // the plugin's own rewrite of the dispatcher (havok_props.cpp), as every run of ours has it
        Memory m=scene(kLinks[1]);
        const Fit f=fit(m);
        check(f.events==1 && f.Whole(),"the dispatcher widened to u32 links: all there");
        m.Put<std::uint32_t>(0x40000+kLinks[1].any,kLinks[1].none);
        check(fit(m).events==0,"the dispatcher widened, nobody listening");
        m=scene(kLinks[1]);
        m.Put<std::uint32_t>(0x41000+0x20+kLinks[1].next,kLinks[1].none);
        check(fit(m).events==0,"the dispatcher widened, the event's entry not linked");
    }
    {
        Memory m=stock();
        m.Put<unsigned char>(image+kEventCode,0x90);
        check(fit(m).events==-1 && !fit(m).Whole(),"a dispatcher of neither kind: said, not taken for a lost listener");
    }
    for(const Links& l:kLinks) {   // the two are the rewrite's own bytes
        bool found=false;
        for(const auto& s:crew::havokprops::kSites)
            found=found || (s.rva==kEventCode && s.size==4 && !std::memcmp(&l==&kLinks[0] ? s.stock : s.patched,l.code,4));
        check(found,"the code looked for is havok_props_logic.h's");
    }
    {   // what 0x11AD340 leaves when it is called by itself: the new worlds' own fields empty
        Memory m=stock();
        for(const auto w:worlds)m.Put<std::uintptr_t>(w+kWorldFilter,0);
        m.Put<std::uint16_t>(0x41000+0x20,0xFFFF);
        for(int k=0;k<kModifierKinds;++k)m.Put<std::uint32_t>(0x50000+static_cast<std::size_t>(k)*kModifierTable+4,0);
        const Fit f=fit(m);
        check(f.filter==0 && f.layers==0 && f.events==0 && f.modifiers==0 && !f.Whole(),"worlds made anew: nothing there");
    }
    {
        Memory m=stock();
        m.Put<std::uintptr_t>(worlds[1]+kWorldFilter,0);
        check(fit(m).filter==0,"the second world without its filter");
    }
    {
        Memory m=stock();
        m.Put<std::uintptr_t>(worlds[1]+kWorldFilter,0x39000);
        check(fit(m).filter==0,"the last scene's filter still in one");
    }
    {
        Memory m=stock();
        m.Put<std::uint32_t>(0x31000+kFilterRows+4*17,0xFFFFFFFFu);
        const Fit f=fit(m);
        check(f.filter==1 && f.layers==31 && !f.Whole(),"a row of the table changed");
    }
    {
        Memory m=stock();
        m.Put<std::uintptr_t>(0x60200,image+0x99);
        check(fit(m).modifiers==2,"a modifier's object that is another's");
    }
    {
        Memory m=stock();
        m.Put<std::uintptr_t>(0x43000+kSlotCall,image+0x99);
        check(fit(m).events==0,"the event with no debris callback");
    }
    {
        Memory m=stock();
        m.Put<std::uint16_t>(0x41000+0x50,5);   // a ring
        m.Put<std::uintptr_t>(0x43000+kSlotNext,0x42000);m.Put<std::uintptr_t>(0x43000+kSlotCall,0);
        check(fit(m).events==0,"a list that never ends does");
    }
    {
        Memory none;
        const std::uintptr_t nothing[2]={};
        check(!FitOf(image,nothing,rows,[](std::uintptr_t,void*,std::size_t){return false;}).Whole() && !fit(none).Whole(),"no worlds, nothing readable");
    }
    std::printf("world_fit: %s\n",bad ? "failed" : "ok");
    return bad ? 1 : 0;
}
