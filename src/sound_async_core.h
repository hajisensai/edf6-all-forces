#pragma once
#include <Windows.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace crew::soundasync {

constexpr int kPlayers=3;
constexpr std::uint32_t kNoPlayback=0xFFFFFFFFu;
constexpr unsigned kSlotBits=13,kSlots=1u<<kSlotBits;     // token = generation << 13 | slot
constexpr unsigned kGenerations=(1u<<(31-kSlotBits))-1;   // 1..kGenerations: a token is positive and never kNoPlayback
constexpr DWORD kIdlePollMs=16;

enum class IntSet : std::uint8_t { kVoicePool,kPitchMode,kGroup,kPriority,kStartMode,kFormat,kChannels,kSampleRate,kCount };
enum class FloatSet : std::uint8_t { kPitch,kVolume,kPanAngle,kPanInterior,kCount };
enum class BusSet : std::uint8_t { kLevel,kOffset,kCount };

// Playback has one executor at a time. Time and inline status queries use CRI's own locking.
struct CriTable {
    void(__fastcall* reset)(void* player);
    void(__fastcall* clear)(void* player);
    void(__fastcall* setInt[static_cast<std::size_t>(IntSet::kCount)])(void* player,int value);
    void(__fastcall* setFloat[static_cast<std::size_t>(FloatSet::kCount)])(void* player,float value);
    void(__fastcall* setBus[static_cast<std::size_t>(BusSet::kCount)])(void* player,int bus,float value);
    void(__fastcall* sendLevel)(void* player,int channel,int speaker,float value);
    void(__fastcall* startTime)(void* player,std::int64_t ms);
    void(__fastcall* setCue)(void* player,void* acb,int cue);
    void(__fastcall* setWave)(void* player,void* awb,int wave);
    std::uint32_t(__fastcall* start)(void* player);
    void(__fastcall* update)(void* player,std::uint32_t playback);
    void(__fastcall* stop)(std::uint32_t playback);          // with the release time
    void(__fastcall* stopNow)(std::uint32_t playback);       // without it
    void(__fastcall* pause)(std::uint32_t playback,int paused);
    void(__fastcall* category)(std::uint32_t category,float volume);
    void(__fastcall* lock)();
    void(__fastcall* unlock)();
    int(__fastcall* statusLocked)(std::uint32_t playback);   // 3: ended or unknown; called between lock and unlock
    std::int64_t(__fastcall* timeMs)(std::uint32_t playback);   // takes its own lock; -1: ended or unknown
};

struct Stats {
    std::uint64_t commands,batches,starts,startFailed,exhausted,drains;
    std::uint64_t threadCommands,inlineCommands;
    std::uint32_t mostPending,mostLive;
};

class Engine {
public:
    using WorkerState=void(*)(bool running) noexcept;  // on the worker, from entry until just before the end signal
    explicit Engine(const CriTable& cri,WorkerState state=nullptr) noexcept;
    ~Engine();                                    // Close() when it has not been called
    Engine(const Engine&)=delete;
    Engine& operator=(const Engine&)=delete;

    bool Open() noexcept;                         // starts the thread once; false: it could not be made (nothing queued)
    void Close() noexcept;                        // everything queued has run, the thread has ended; idempotent
    void Drain() noexcept;                        // returns when everything queued before it has run
    void SetInline(bool on) noexcept;             // game thread only, for measurement
    bool Inline() const noexcept;

    // one shared player's calls, in the caller's order
    void Reset(void* player) noexcept;
    void Clear(void* player) noexcept;
    void Set(void* player,IntSet which,int value) noexcept;
    void Set(void* player,FloatSet which,float value) noexcept;
    void Set(void* player,BusSet which,int bus,float value) noexcept;
    void SendLevel(void* player,int channel,int speaker,float value) noexcept;
    void StartTime(void* player,std::int64_t ms) noexcept;
    void SetCue(void* player,void* acb,int cue) noexcept;
    void SetWave(void* player,void* awb,int wave) noexcept;
    std::uint32_t Start(void* player) noexcept;   // a token, or kNoPlayback (closed, or no slot left)
    void Update(void* player,std::uint32_t token) noexcept;

    void Stop(std::uint32_t token,bool now) noexcept;
    void Pause(std::uint32_t token,int paused) noexcept;
    void Category(std::uint32_t category,float volume) noexcept;
    void Tick() noexcept;                         // once a game frame: the playbacks' states are read back after it
    void MarkEnded(std::uint32_t token) noexcept; // publish a status result without releasing the slot

    bool Playing(std::uint32_t token) const noexcept;             // memory only, no lock
    std::int64_t TimeMs(std::uint32_t token) noexcept;            // CRI's own answer, from the first ask; -1 when not playing. Drains when the start is still queued
    std::uint32_t Real(std::uint32_t token) const noexcept;       // the CRI id once started, else kNoPlayback
    Stats Read() const noexcept;
private:
    friend struct EngineTest;                     // tests/sound_async_core_test.cpp: a slot's generation set near its end
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}  // namespace crew::soundasync
