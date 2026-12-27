#pragma once
#include "gpufx_world_detail.h"
#include <Windows.h>
#include <new>

namespace crew::gpufx::worldgeo {
struct DetailWork {
    static inline std::atomic<unsigned> pending{0};
    std::weak_ptr<DetailTicket> recipient;
    std::shared_ptr<const Mesh> base;
    HMODULE module{};
    static void CALLBACK Run(PTP_CALLBACK_INSTANCE instance,void* data) noexcept {
        std::unique_ptr<DetailWork> job(static_cast<DetailWork*>(data));
        FreeLibraryWhenCallbackReturns(instance,job->module);
        if(!rays::moduleDetaching.load(std::memory_order_acquire))
            if(const auto ticket=job->recipient.lock())CompleteDetail(ticket,job->base);
        job.reset();
        pending.fetch_sub(1,std::memory_order_release);
    }
    static bool Start(const Details& ticket,const std::shared_ptr<Mesh>& base) noexcept {
        // Never wait for capacity. Two views can each have work in flight.
        if(rays::moduleDetaching.load(std::memory_order_acquire))return false;
        if(pending.fetch_add(1,std::memory_order_acq_rel)>=2) {
            pending.fetch_sub(1,std::memory_order_release);return false;
        }
        auto* work=new(std::nothrow) DetailWork{ticket,base};
        if(work && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                     reinterpret_cast<LPCWSTR>(&Run),&work->module)) {
            if(TrySubmitThreadpoolCallback(&Run,work,nullptr))return true;
            FreeLibrary(work->module);
        }
        delete work;
        pending.fetch_sub(1,std::memory_order_release);
        return false;
    }
};
} // namespace crew::gpufx::worldgeo
