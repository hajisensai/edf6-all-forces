#pragma once
#include "../render_coverage.h"

namespace crew::coverage::geometry {
// Attribute the terminal call in the original program, not the start
// of its argument setup or the shader/LOD dispatcher.
inline constexpr unsigned field=0x10F8CE;
inline constexpr unsigned modelA=0x10FF559,modelB=0x10FF5C4;

inline void Original(unsigned source) noexcept {
    Count(source,Op::DrawIndexed,Path::Game11);
}
inline void FieldReference() noexcept {
    Count(field,Op::DrawIndexed,Path::Proof11);
}
inline void Pack(bool proof) noexcept {
    // One transfer dispatch may contain rows from several call sites.
    Count(Channel::geometry_pack,Op::Dispatch,proof ? Path::Proof11 : Path::Bridge11);
}
inline void Submitted(unsigned source,unsigned calls,bool proof,bool published=true) noexcept {
    // A private D32 whose return failed never replaced the host draw.
    // The submitted work still happened, separately from the DX11 replay.
    Count(source,Op::DrawIndexedInstanced,proof ? Path::Proof12 : published ? Path::Native12 : Path::Extra12,calls);
    if(!proof && published && calls)Published(source,Op::DrawIndexedInstanced,calls,calls);
}
template<class Draws>
inline void MeshSubmitted(const Draws& rows,bool proof,bool published) noexcept {
    if(!Enabled())return;
    // Use the current submission, even when reusing a recorded list.
    // A new LOD can occupy the same GPU addresses with a different source.
    for(const auto& row:rows)Submitted(row.origin,1,proof,published);
}
} // namespace crew::coverage::geometry
