#pragma once
#include <atomic>
#include <cstdint>

namespace crew::gpufx {
struct WeatherSync {
    static constexpr const char* Name="weather";
    static constexpr std::uint32_t Magic=0x31584657,Version=1;
    struct State {std::uint32_t rain,shower;};
    inline static std::atomic<unsigned> rain{0},shower{0},remoteRain{0},remoteShower{0};
    static State Read() noexcept {return {rain.load(),shower.load()};}
    static bool Valid(State s) noexcept {return s.rain<=100 && s.shower<=1;}
    static void Apply(State s) noexcept {remoteRain=s.rain;remoteShower=s.shower;}
    static void Clear() noexcept {remoteRain=0;remoteShower=0;}
};
inline std::atomic<bool> meteorPublished{false};
}
