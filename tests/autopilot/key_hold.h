// The autopilot's held keys against the game's frames: a key the driver holds is seen by at least one whole frame.
// The driver holds a key for wall-clock time (drive.py key: 300 ms by default), the game and the plugins read keys once
// a frame (EDF.dll's GetKeyboardState twice a frame, the plugins' debug keys once, at their frame tick). A frame longer
// than the hold (IG_CRATER601, 2026-12-01: 45 enemies in, frames of 17.6, 12.8 and 16.3 s, the game's pad read 3 times
// in 10 s) took the key down and up again between two reads: four F10 presses, nothing read, nothing logged. So a key
// let go stays held until the game has read the keyboard kReadsForAFrame times since it went down: reads come twice a
// frame at fixed points, so four of them span one frame from its first read to the next frame's, every read and every
// tick of that frame inside the hold. Pure (no Windows): tests/key_hold_test.cpp.
#pragma once
#include <cstdint>

namespace autopilot {
constexpr std::uint64_t kReadsForAFrame=4;   // GetKeyboardState reads: two a frame (autopilot.cpp, the virtual pad)

struct KeyHold {
    bool wanted=false;          // the driver's keys file holds it
    bool down=false;            // the game is told it is down
    std::uint64_t downAt=0;     // the keyboard reads when it went down
};
// The driver's wish `want` for the key at `reads` keyboard reads so far: whether the game is told it is down. Down at
// once; up once the driver let go and the game has read kReadsForAFrame times since it went down (pressed again before
// that: one longer press, the game never saw it up).
inline bool Hold(KeyHold& k,bool want,std::uint64_t reads) noexcept {
    k.wanted=want;
    if(want && !k.down){k.down=true;k.downAt=reads;}
    else if(!want && k.down && reads-k.downAt>=kReadsForAFrame)k.down=false;
    return k.down;
}
// Let go by the driver, still down for the game: the frame has not read it yet.
inline bool Waiting(const KeyHold& k) noexcept { return k.down && !k.wanted; }
}  // namespace autopilot
