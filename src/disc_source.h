// The app a shared disc plays: picked on the look page from the apps sounding now, kept for this run of the game only.
// Nothing here reads or writes the ini, a preset or the network. The list is made on its own thread (audio sessions,
// process trees, version resources: any of them can take a while), the callers read a copy.
#pragma once
#include "disc_source_logic.h"
#include <windows.h>

namespace disc_source {
// The list, for the frames that show it: call it every frame. Entries keep their place while it is watched.
void Watch(List* out) noexcept;
// App `index` of list `serial` becomes the source. False: another list by now, or it stopped sounding.
bool Choose(unsigned serial,int index) noexcept;
void Clear() noexcept;
bool Chosen() noexcept;
void Name(wchar_t (&out)[kNameChars]) noexcept;   // "" none

// The capture thread's (inside CoInitializeEx): the chosen app's top process now, null when it is not running. The one
// picked while it lives, then whatever runs from the same file, one with an audio session first. The caller closes it.
HANDLE Open() noexcept;
}  // namespace disc_source
