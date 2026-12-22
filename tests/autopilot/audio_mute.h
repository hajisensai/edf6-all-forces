// The autopilot's silence (the user: "测试的时候不要放出来声音，很吵"): every audio packet this process hands Windows is
// marked AUDCLNT_BUFFERFLAGS_SILENT, so a test run plays nothing while the game's and the plugins' audio code runs with
// its own timing. Nothing outside the process changes and nothing is remembered: no session / endpoint volume or mute
// (Windows keeps those per exe), no setting of the game.
// All of a process's shared and exclusive output ends in IAudioRenderClient::ReleaseBuffer (EDF.dll's CRI opens
// IAudioClient itself; XAudio2, waveOut, DirectSound and Media Foundation open it in-process too). Its implementation is
// not one documented class, so three vtable entries are taken, each leading to the next: IMMDevice::Activate gives every
// audio client class, IAudioClient::GetService every render client class, ReleaseBuffer the packets. The classes in use
// are taken at once through clients made here and never started; whatever exists already shares those vtables.
#pragma once
#include <Windows.h>
#include <mmdeviceapi.h>

namespace autopilot {
using AudioLog=void(*)(const char*,...) noexcept;

// Takes `device`'s Activate and the audio / render client classes it hands out (clients opened, never started). False
// (said in the log) unless ReleaseBuffer of a real render client is taken: the caller must then not let the game run.
bool MuteDevice(IMMDevice* device,AudioLog log) noexcept;
// The packets marked silent so far.
unsigned long long MutedPackets() noexcept;

// For the plugin's load: with `audible` nothing is touched (one line in the log). Otherwise the default output's
// classes taken (MuteDevice) before this returns, and a thread that reads this process's audio session peaks
// (IAudioMeterInformation) from then on: "AUDIO muted peak=0.000 ..." every ten seconds. False: not silenced. A peak
// over 0 (sound got past the hook) is logged as "AUDIO LEAK" and ends the process there and then.
bool StartAudioMute(bool audible,AudioLog log) noexcept;
}  // namespace autopilot
