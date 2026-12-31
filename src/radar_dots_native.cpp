// The stock radar's eight dot lists (HUiHudRader::Draw 0x82B4D0) drawn by
// Batch. The first dot of a list still goes through the stock function: that
// leaves every constant, texture, blend and raster binding of this colour
// flushed on the context, and the engine's own record of them true.
#include "radar_dots_native.h"
#include "radar_dots_draw.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include <cstring>
#include <new>

namespace crew {
namespace {
constexpr unsigned kDots=0x82A890;
constexpr unsigned kCalls[]={0x82B8F6,0x82B932,0x82B975,0x82BB3D,0x82BB7B,0x82BBDC,0x82BC18,0x82BD2E};
constexpr unsigned kAtan2=0x12DA90C,kSin=0x12DA8B8,kCos=0x12DA8B2;   // the game's own CRT: the same bits
struct List { void* own; const float* data; std::uint64_t capacity,count; };
static_assert(sizeof(List)==0x20);
using Dots=void(__fastcall*)(const unsigned char* hud,const unsigned char* ctx,const List* list,const float* pose,
                             const float* colour,const float* centre);
// The render thread's alone. Never destroyed: at process exit the device is already gone.
radar::Batch* batch=nullptr;

void __fastcall DotsHook(const unsigned char* hud,const unsigned char* ctx,const List* list,const float* pose,
                         const float* colour,const float* centre) noexcept {
    const auto stock=reinterpret_cast<Dots>(image+kDots);
    if(list->count<2){stock(hud,ctx,list,pose,colour,centre);return;}
    ID3D11DeviceContext* context=nullptr;
    std::memcpy(&context,ctx+8,sizeof(context));
    if(!batch->Ready(context)) {
        static bool told=false;
        if(!told){told=true;Log("RADAR dots: no batch on this context, drawn by the game");}
        stock(hud,ctx,list,pose,colour,centre);
        return;
    }
    List first=*list;
    first.count=1;
    stock(hud,ctx,&first,pose,colour,centre);
    radar::Frame frame{pose,centre,0.0f,0.0f,0.0f,0.0f};
    std::memcpy(&frame.scale,hud+0x8B0,4);
    std::memcpy(&frame.size,hud+0x8B4,4);
    const radar::Trig trig{reinterpret_cast<float(*)(float,float)>(image+kAtan2),
                           reinterpret_cast<float(*)(float)>(image+kSin),reinterpret_cast<float(*)(float)>(image+kCos)};
    const std::uint64_t drawn=1+batch->Draw(frame,trig,list->data+4,static_cast<std::uint32_t>(list->count-1));
    if(drawn>=list->count)return;
    static bool told=false;
    if(!told){told=true;Log("RADAR dots: %llu of %llu drawn by the game (raster state, viewport or memory)",list->count-drawn,list->count);}
    List rest=*list;
    rest.data+=4*drawn;
    rest.count-=drawn;
    stock(hud,ctx,&rest,pose,colour,centre);
}
}
bool InstallRadarDots() noexcept {
    batch=new(std::nothrow) radar::Batch;
    if(!batch)return false;
    unsigned done=0;
    for(unsigned at:kCalls) {
        bool changed=false;
        done+=edf::RedirectCall(image+at,image+kDots,reinterpret_cast<void*>(&DotsHook),changed) && changed;
    }
    // Each call is whole by itself: one left stock draws the same picture.
    Log("RADAR dots batched calls=%u/8",done);
    return done==8;
}
}  // namespace crew
