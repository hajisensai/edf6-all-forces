// The plugin's dolls' voices (doll_voice.h): their lines on the plugin's XAudio2 voices (jetaudio.h OpenDollOnce), heard
// from the camera where the doll is (sound.h SoundAt) as the other positioned sounds are: full within kNear, falling off
// as 1/r past it, the air dulling it far off; no Doppler (a song is not pitched by the drone's speed).
#include "doll_voice.h"
#include "config.h"
#include "jetaudio.h"
#include "sound.h"
#include "surround.h"
#include "vehmix.h"

namespace crew::dollvoice {
namespace {
constexpr float kNear=25.0f;      // m: a doll's line at full volume within this
constexpr float kDollSize=2.0f;   // m: how wide it is heard near (surround.h SpreadAt)
float Volume() noexcept {
    const float v=Cfg().dollVoiceVolume;
    return v>0.0f ? v : 0.0f;
}
}  // namespace

bool There(int group) noexcept { return audio::DollVoiceThere(group); }
int Open(int group,int clip) noexcept { return Volume()>0.0f ? audio::OpenDollOnce(group,clip) : -1; }
float Seconds(int group,int clip) noexcept { return audio::DollSeconds(group,clip); }
void Place(int voice,const float* pos) noexcept {
    if(voice<0 || !pos)return;
    if(audio::Running())audio::Beat(GameEffectVolume());   // its own beat: the jets' and vehicles' sounds may be off
    SoundPlace p{};
    if(!SoundAt(pos,nullptr,&p)){audio::SetLoop(voice,audio::Heard{0.0f,0.0f,1.0f,0.0f,1.0f,16000.0f,false});return;}
    const float d=p.distance,g=Volume()*vmix::Falloff(d,kNear,1.0f);
    audio::SetLoop(voice,audio::Heard{g,p.side,p.front,surround::SpreadAt(d,kDollSize,0.0f),1.0f,
                                      audio::AirCutoff(d/vmix::kFarAt),false});
}
void Close(int voice) noexcept { audio::CloseLoop(voice); }
}  // namespace crew::dollvoice
