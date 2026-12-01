#pragma once
// The plugin's dolls' voices (doll_voice.cpp): where jet_carrier.cpp DollVoices plays a doll's lines (doll_logic.h says
// when and which). A line is heard where its doll is (sound.h SoundAt), at Cfg().dollVoiceVolume (0: none opened); the
// game's master and effect volume is the plugin's master voice's (jetaudio.h Beat).
namespace crew::dollvoice {
bool There(int group) noexcept;               // its lines read (the first call has the clips read)
int Open(int group,int clip) noexcept;        // line `clip` started, silent until Place; -1: none (volume 0, no voice free)
float Seconds(int group,int clip) noexcept;   // its length (s)
void Place(int voice,const float* pos) noexcept;   // once a frame while it plays: heard at `pos`
void Close(int voice) noexcept;               // stopped and let go of
}  // namespace crew::dollvoice
