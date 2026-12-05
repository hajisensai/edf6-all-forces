#pragma once
#include <cstdint>

namespace crew::jet::arsenalanim {
constexpr std::uint64_t kReleaseHoldMs=320,kOpenMs=640,kRackExtendMs=240,kRackCloseMs=400;
constexpr std::uint64_t kRackReleaseMs=470,kRackRecoveryMs=340;
constexpr float kFoldNear=30.0f,kFoldFar=90.0f,kRackTravel=1.45f;

constexpr float Ease(float t) noexcept {
    return t<=0.0f ? 0.0f : t>=1.0f ? 1.0f : t*t*(3.0f-2.0f*t);
}
constexpr float LaunchFold(std::uint64_t age) noexcept {
    return age<=kReleaseHoldMs ? 1.0f : 1.0f-Ease(static_cast<float>(age-kReleaseHoldMs)/kOpenMs);
}
constexpr float RecoverFold(float distance) noexcept {
    return Ease((kFoldFar-distance)/(kFoldFar-kFoldNear));
}
constexpr float Rack(std::uint64_t now,std::uint64_t start,std::uint64_t holdUntil) noexcept {
    if(holdUntil==0 || now<start || (now>=holdUntil && now-holdUntil>=kRackCloseMs))return 0.0f;
    const float extend=Ease(static_cast<float>(now-start)/kRackExtendMs);
    return now<=holdUntil ? extend : extend*(1.0f-Ease(static_cast<float>(now-holdUntil)/kRackCloseMs));
}
}  // namespace crew::jet::arsenalanim
