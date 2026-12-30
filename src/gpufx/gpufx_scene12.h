// GPU dependencies within one view. All three references are borrowed
// until the next Prepare/Trace. Consumers keep strong references in their
// own fence-protected slots. No cross-adapter or CPU pixel transfer.
#pragma once
#include <cstdint>
struct ID3D12Resource;
struct ID3D12Fence;
namespace crew::gpufx::scene12 {
struct Packed {
    ID3D12Resource* target=nullptr;
    ID3D12Fence* written=nullptr;
    std::uint64_t value=0;
    bool Describes(ID3D12Resource* destination) const noexcept {
        return destination && target==destination && written && value && value!=UINT64_MAX;
    }
};
struct History {
    ID3D12Resource* input=nullptr;
    ID3D12Resource* light=nullptr;
    ID3D12Fence* traced=nullptr;
    std::uint64_t value=0;
    bool Complete() const noexcept {
        return input && light && input!=light && traced && value && value!=UINT64_MAX;
    }
};
} // namespace crew::gpufx::scene12
