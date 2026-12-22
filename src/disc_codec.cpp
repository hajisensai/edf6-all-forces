#include "disc_codec.h"
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <wmcodecdsp.h>
#include <cstring>

namespace disc_codec {
namespace {
using Microsoft::WRL::ComPtr;
// HEAACWAVEINFO past its WAVEFORMATEX (raw AAC, profile level 2), then AudioSpecificConfig: AAC-LC, 48 kHz, stereo.
constexpr UINT8 kConfig[14]={0,0,0x29,0,0,0,0,0,0,0,0,0,0x11,0x90};

HRESULT Type(const GUID& subtype,ComPtr<IMFMediaType>* out) noexcept {
    ComPtr<IMFMediaType> t;
    HRESULT hr=MFCreateMediaType(&t);
    if(SUCCEEDED(hr))hr=t->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio);
    if(SUCCEEDED(hr))hr=t->SetGUID(MF_MT_SUBTYPE,subtype);
    if(SUCCEEDED(hr))hr=t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,16);
    if(SUCCEEDED(hr))hr=t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,kRate);
    if(SUCCEEDED(hr))hr=t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,kChannels);
    if(SUCCEEDED(hr))*out=t;
    return hr;
}
HRESULT PcmType(ComPtr<IMFMediaType>* out) noexcept {
    HRESULT hr=Type(MFAudioFormat_PCM,out);
    if(SUCCEEDED(hr))hr=(*out)->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,kChannels*2);
    if(SUCCEEDED(hr))hr=(*out)->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,kRate*kChannels*2);
    return hr;
}
}  // namespace

void Transform::Close() noexcept {
    outBuffer_.Reset();out_.Reset();transform_.Reset();
    at_=0;
    if(started_)MFShutdown();
    started_=false;
}
HRESULT Transform::Create(const CLSID& id) noexcept {
    Close();
    HRESULT hr=MFStartup(MF_VERSION,MFSTARTUP_LITE);
    if(FAILED(hr))return hr;
    started_=true;
    return CoCreateInstance(id,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&transform_));
}
HRESULT Transform::Begin() noexcept {
    MFT_OUTPUT_STREAM_INFO info{};
    HRESULT hr=transform_->GetOutputStreamInfo(0,&info);
    if(SUCCEEDED(hr))hr=MFCreateSample(&out_);
    if(SUCCEEDED(hr))hr=MFCreateMemoryBuffer(info.cbSize>sizeof(Pcm) ? info.cbSize : static_cast<DWORD>(sizeof(Pcm)),&outBuffer_);
    if(SUCCEEDED(hr))hr=out_->AddBuffer(outBuffer_.Get());
    if(SUCCEEDED(hr))hr=transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0);
    if(SUCCEEDED(hr))hr=transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0);
    return hr;
}
HRESULT Transform::Put(const void* bytes,unsigned size) noexcept {
    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buffer;
    BYTE* to=nullptr;
    HRESULT hr=MFCreateMemoryBuffer(size,&buffer);
    if(SUCCEEDED(hr))hr=buffer->Lock(&to,nullptr,nullptr);
    if(FAILED(hr))return hr;
    std::memcpy(to,bytes,size);
    buffer->Unlock();
    constexpr LONGLONG kFrame=10000000LL*kSamples/kRate;
    hr=buffer->SetCurrentLength(size);
    if(SUCCEEDED(hr))hr=MFCreateSample(&sample);
    if(SUCCEEDED(hr))hr=sample->AddBuffer(buffer.Get());
    if(SUCCEEDED(hr))hr=sample->SetSampleTime(at_);
    if(SUCCEEDED(hr))hr=sample->SetSampleDuration(kFrame);
    at_+=kFrame;
    return SUCCEEDED(hr) ? transform_->ProcessInput(0,sample.Get(),0) : hr;
}
HRESULT Transform::Take(void* bytes,unsigned most,unsigned* size) noexcept {
    *size=0;
    HRESULT hr=outBuffer_->SetCurrentLength(0);
    if(FAILED(hr))return hr;
    MFT_OUTPUT_DATA_BUFFER output{};
    output.pSample=out_.Get();
    DWORD status=0;
    hr=transform_->ProcessOutput(0,1,&output,&status);
    if(output.pEvents)output.pEvents->Release();
    if(hr==MF_E_TRANSFORM_NEED_MORE_INPUT)return S_FALSE;
    if(FAILED(hr))return hr;
    BYTE* from=nullptr;
    DWORD length=0;
    hr=outBuffer_->Lock(&from,nullptr,&length);
    if(FAILED(hr))return hr;
    if(length>most)hr=MF_E_BUFFERTOOSMALL;
    else { std::memcpy(bytes,from,length);*size=length; }
    outBuffer_->Unlock();
    return hr;
}
HRESULT Transform::Flush() noexcept { return transform_ ? transform_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH,0) : S_FALSE; }

HRESULT Encoder::Open() noexcept {
    ComPtr<IMFMediaType> in,out;
    HRESULT hr=Create(CLSID_AACMFTEncoder);
    if(SUCCEEDED(hr))hr=PcmType(&in);
    if(SUCCEEDED(hr))hr=Type(MFAudioFormat_AAC,&out);
    if(SUCCEEDED(hr))hr=out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,kBytesPerSecond);
    if(SUCCEEDED(hr))hr=out->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE,0);
    if(SUCCEEDED(hr))hr=transform_->SetInputType(0,in.Get(),0);
    if(SUCCEEDED(hr))hr=transform_->SetOutputType(0,out.Get(),0);
    if(SUCCEEDED(hr))hr=Begin();
    if(FAILED(hr))Close();
    return hr;
}

HRESULT Decoder::Open() noexcept {
    ComPtr<IMFMediaType> in,out;
    HRESULT hr=Create(CLSID_CMSAACDecMFT);
    if(SUCCEEDED(hr))hr=Type(MFAudioFormat_AAC,&in);
    if(SUCCEEDED(hr))hr=in->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE,0);
    if(SUCCEEDED(hr))hr=in->SetBlob(MF_MT_USER_DATA,kConfig,sizeof(kConfig));
    if(SUCCEEDED(hr))hr=PcmType(&out);
    if(SUCCEEDED(hr))hr=transform_->SetInputType(0,in.Get(),0);
    if(SUCCEEDED(hr))hr=transform_->SetOutputType(0,out.Get(),0);
    if(SUCCEEDED(hr))hr=Begin();
    if(FAILED(hr))Close();
    return hr;
}
bool Decoder::Decode(const void* bytes,unsigned size,Pcm& pcm) noexcept {
    std::memset(pcm,0,sizeof(pcm));
    if(!transform_ || !bytes || !size || size>kMostPacket)return false;
    bool sound=false;
    HRESULT hr=Put(bytes,size);
    if(SUCCEEDED(hr)) {
        // Room for whatever it holds: a frame is one output, anything past it must not wait for the next packet.
        for(int i=0;i<4;++i) {
            Pcm got;
            unsigned n=0;
            hr=Take(got,sizeof(got),&n);
            if(hr!=S_OK)break;
            if(!sound && n==sizeof(got)) { std::memcpy(pcm,got,sizeof(pcm));sound=true; }
        }
    }
    // Bytes from the room: a packet the decoder refuses costs its own frame, never the ones after it.
    if(FAILED(hr))Flush();
    return sound;
}
}  // namespace disc_codec
