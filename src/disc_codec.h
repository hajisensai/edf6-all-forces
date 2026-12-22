// The shared disc's sound on the wire: AAC-LC, 48 kHz stereo, 128 kbit/s, by the Media Foundation transforms Windows
// ships (nothing to install; the camcorder's MP4s use the same component).
// Why: 1.x sent 16 kHz mono as 8-bit samples, 364 bytes 50 times a second (18.2 kB/s a listener), nothing above 8 kHz.
// The same budget holds 32 kHz mono ADPCM at best; AAC gives it the whole audible band in stereo for 16 kB/s plus
// 12 bytes a packet (16.6 kB/s). The price is about 60 ms more delay, which music does not mind, and a lost packet
// costs 21 ms of sound instead of 20.
// An Encoder / Decoder belongs to the one thread that opens it, inside its CoInitializeEx.
#pragma once
#include <mftransform.h>
#include <wrl/client.h>

namespace disc_codec {
constexpr int kRate=48000,kChannels=2,kSamples=1024;   // a frame: 1024 samples a channel, 21.3 ms
constexpr int kBytesPerSecond=16000;
constexpr unsigned kMostPacket=1008;                   // with the sound header inside EDF6Coop's 1024 bytes a message
using Pcm=short[kSamples*kChannels];
struct Packet { unsigned size=0; unsigned char data[kMostPacket]{}; };

class Transform {
public:
    Transform() noexcept=default;
    Transform(const Transform&)=delete;
    Transform& operator=(const Transform&)=delete;
    ~Transform() { Close(); }
    bool Opened() const noexcept { return transform_!=nullptr; }
    void Close() noexcept;
protected:
    HRESULT Create(const CLSID& id) noexcept;
    HRESULT Begin() noexcept;
    HRESULT Put(const void* bytes,unsigned size) noexcept;
    // S_OK: `size` bytes copied. S_FALSE: nothing ready. MF_E_BUFFERTOOSMALL: that output was over `most` and is gone.
    HRESULT Take(void* bytes,unsigned most,unsigned* size) noexcept;
    HRESULT Flush() noexcept;
    Microsoft::WRL::ComPtr<IMFTransform> transform_;
private:
    Microsoft::WRL::ComPtr<IMFSample> out_;
    Microsoft::WRL::ComPtr<IMFMediaBuffer> outBuffer_;
    LONGLONG at_=0;
    bool started_=false;
};

class Encoder final : public Transform {
public:
    HRESULT Open() noexcept;
    HRESULT Put(const Pcm& pcm) noexcept { return Transform::Put(pcm,sizeof(Pcm)); }
    HRESULT Take(Packet* out) noexcept { return Transform::Take(out->data,kMostPacket,&out->size); }
};

class Decoder final : public Transform {
public:
    HRESULT Open() noexcept;
    // One packet to one frame. False: no sound from it (the first after Restart, or bytes that are not AAC), `pcm` silent.
    bool Decode(const void* bytes,unsigned size,Pcm& pcm) noexcept;
    void Restart() noexcept { Flush(); }   // another stream begins
};
}  // namespace disc_codec
