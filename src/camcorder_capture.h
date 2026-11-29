// The camcorder's photos and recordings (src/camcorder_capture.cpp): the frame as the display gets it (the HUD drawn),
// taken at the swap chain's Present on the render thread (swap_flip.cpp SwapFlipBeforePresent), copied into staging
// textures and read two frames later (the GPU done with them), then written on a worker thread of its own: a PNG
// (WIC) or an H.264 MP4 (Media Foundation's sink writer). No program outside Windows. Files: the game's folder's
// Captures\EDF6_<date>_<time>.png / .mp4.
// The region: the whole screen or the picture-in-picture's share of it (camcorder_logic.h PipShare), as the back
// buffer's pixels (camcorder::PixelRect). A recording's region is fixed at its start: a back buffer of another size ends
// it (the file kept).
#pragma once
#include "camcorder_logic.h"
#include <Windows.h>

namespace crew::camcap {
// At load: the Present's callback. False (logged): no photo, no recording.
bool Install() noexcept;
// Game thread: a photo of `region` at the next Present.
void Photo(const camcorder::Share& region) noexcept;
// Game thread: a recording of `region` at `fps` frames a second at most, from the next Present; Stop ends it (the file
// finished once the frames in flight are written).
void Start(const camcorder::Share& region,int fps) noexcept;
void Stop(const char* why) noexcept;
// Game thread: a recording going on (false again when the render thread could not start or keep it).
bool Recording() noexcept;
// Its region is the picture-in-picture's (not the whole screen).
bool RecordingPip() noexcept;

struct Status {
    bool recording;
    float seconds;        // the recording's length so far
    int saved;            // the last result: 1 a photo saved, 2 a recording saved, -1 a failure, 0 none
    ULONGLONG savedAt;    // its GetTickCount64 (0: none)
};
Status Read() noexcept;
}  // namespace crew::camcap
