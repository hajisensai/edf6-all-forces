#pragma once
#include <atomic>
#include <cstdint>

namespace crew::gpufx {
struct WeatherSync {
    static constexpr const char* Name="weather";
    static constexpr std::uint32_t Magic=0x31584657,Version=1;
    // A guest can reset its map locally after the last reliable packet
    // without leaving the room. Refresh even constant (including dry) weather.
    static constexpr std::uint64_t RefreshMs=3000;
    struct State {std::uint32_t rain,shower;};
    inline static std::atomic<unsigned> rain{0},shower{0},remoteRain{0},remoteShower{0};
    static State Read() noexcept {return {rain.load(),shower.load()};}
    static bool Valid(State s) noexcept {return s.rain<=100 && s.shower<=1;}
    // Zero rain is an authoritative clear sky, distinct from no host
    // weather yet. The script still records its own weather for fallback.
    inline static std::atomic<bool> remote{false};
    static void Apply(State s) noexcept {
        if(!Valid(s))return;
        remoteRain=s.rain;remoteShower=s.shower;remote=true;
    }
    static void Clear() noexcept {remote=false;remoteRain=0;remoteShower=0;}
    static unsigned Rain() noexcept {return remote ? remoteRain.load() : rain.load();}
    static float Shower(float local) noexcept {
        if(!remote)return local;
        return remoteShower ? (local>1.f ? local : 1.f) : 0.f;
    }
};
inline std::atomic<bool> meteorPublished{false};

// Visual phase only. Separate from WeatherSync's original rain/meteor wire
// format so a peer that has never heard of cloud motion can ignore it.
// Callers are the game-thread simulation and plugin_net::AutoSnapshot.
struct SkyClockSync {
    static constexpr const char* Name="sky motion";
    static constexpr std::uint32_t Magic=0x31594B53u,Version=1; // SKY1
    struct State {std::uint32_t elapsedMs;};
    static constexpr std::uint32_t kInterval=1000,kTimeout=8000;
    static constexpr std::uint32_t kLimit=7u*24*3600*1000;
    static State Read() noexcept {return {advertised};}
    static bool Valid(State s) noexcept {return s.elapsedMs<=kLimit;}
    static void Apply(State s) noexcept {
        if(!Valid(s) || (synced && s.elapsedMs<=sample))return;
        const double error=double(s.elapsedMs)-phase;
        // A new player joins an already moving bank. Normal packets
        // only steer phase; never jump on a slightly late heartbeat.
        if(!synced || error>5000.0 || error< -5000.0)phase=s.elapsedMs;
        sample=s.elapsedMs;received=local;synced=true;
    }
    // Peer departure: continue on this machine, with no position jump.
    static void Clear() noexcept {synced=false;received=sample=0;}
    static void Reset() noexcept {
        Clear();initialized=false;last=0;local=advertised=0;phase=0.0;
    }
    static void Tick(std::uint64_t gameMs) noexcept {
        const auto elapsed=initialized && gameMs>last ? gameMs-last : 0;
        last=gameMs;initialized=true;
        if(!elapsed)return; // includes pause, when GameMs stands still
        const auto dt=elapsed>kLimit ? kLimit : static_cast<std::uint32_t>(elapsed);
        local+=dt;
        phase+=dt;
        if(synced && local-received>kTimeout)Clear();
        if(synced) {
            const double error=double(sample)+(local-received)-phase;
            const double limit=double(dt)*.18;
            phase+=error>limit ? limit : error< -limit ? -limit : error;
        }
        if(phase>kLimit)phase=kLimit;
        if(phase>=double(advertised)+kInterval || phase<double(advertised))
            advertised=static_cast<std::uint32_t>(phase);
    }
    static double Seconds() noexcept {return phase*.001;}
    static bool Synced() noexcept {return synced;}
private:
    inline static bool initialized=false,synced=false;
    inline static std::uint64_t last=0;
    inline static std::uint32_t local=0,received=0,sample=0,advertised=0;
    inline static double phase=0.0;
};
}
