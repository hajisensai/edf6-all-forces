#pragma once
#include "render_coverage.h"
#include <utility>
#if defined(EDF6VehicleCrew_EXPORTS)
#include <type_traits>
struct ID3D11DeviceContext;
#endif

namespace crew::coverage {
// Instrument the immediate-context call, never the recording of a D3D12
// list. The recorder borrows a receiver only for the enclosing expression.
// No refcount, state pull, driver query, wait or submission is introduced.
template<class Context>
class HostOperations {
#if defined(EDF6VehicleCrew_EXPORTS)
    static_assert(std::is_base_of_v<ID3D11DeviceContext,Context>,"D3D11 contexts only");
#endif
    Context* object_;
    HostStage stage_;
    void Record(HostOp op,bool failed=false) const noexcept {
#if defined(EDF_RENDER_COVERAGE) && EDF_RENDER_COVERAGE
        if(Enabled())detail::HostTransfer(object_,stage_,op,failed);
#else
        (void)op;(void)failed;
#endif
    }
public:
    constexpr HostOperations(HostStage stage,Context* receiver) noexcept:object_(receiver),stage_(stage){}
#define EDF_TRANSFER_11_VOID(method) \
    template<class... A> void method(A&&... args) const { \
        object_->method(std::forward<A>(args)...); \
        Record(HostOp::method); \
    }
    EDF_TRANSFER_11_VOID(CopyResource)
    EDF_TRANSFER_11_VOID(CopySubresourceRegion)
    EDF_TRANSFER_11_VOID(CopyStructureCount)
    EDF_TRANSFER_11_VOID(CopyTiles)
    EDF_TRANSFER_11_VOID(ResolveSubresource)
    EDF_TRANSFER_11_VOID(UpdateSubresource)
    EDF_TRANSFER_11_VOID(Flush)
#undef EDF_TRANSFER_11_VOID
    template<class F,class V> auto Signal(F* fence,V value) const {
        const auto hr=object_->Signal(fence,value);
        Record(HostOp::Signal,hr<0);
        return hr;
    }
    template<class F,class V> auto Wait(F* fence,V value) const {
        const auto hr=object_->Wait(fence,value);
        Record(HostOp::Wait,hr<0);
        return hr;
    }
};
template<class C> inline HostOperations<C> Host11(HostStage stage,C* context) noexcept {
    return {stage,context};
}
template<class Pointer>
inline auto Host11(HostStage stage,const Pointer& context) noexcept -> decltype(Host11(stage,context.Get())) {
    return Host11(stage,context.Get());
}
} // namespace crew::coverage
