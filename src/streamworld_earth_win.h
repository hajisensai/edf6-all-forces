// Open the project's existing EDWM satellite pyramid beside WORLDHIRES.
// The synchronous file is shared by terrain readers. The cache serializes
// tile misses and uses WIC only at a miss, never per vertex.
#pragma once
#include "streamworld_surface.h"
#include "worldmap_tiles.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <objbase.h>
#include <string>

namespace crew::streamworld::site {
namespace image_detail {
inline bool JpegSize(const unsigned char* data,std::size_t size,unsigned width,unsigned height) noexcept {
    if(!data || size<4 || data[0]!=0xff || data[1]!=0xd8)return false;
    std::size_t pos=2;
    while(pos<size) {
        if(data[pos]!=0xff)return false;
        while(pos<size && data[pos]==0xff)++pos;
        if(pos==size)return false;
        const auto marker=data[pos++];
        if(marker==0xda || marker==0xd9 || size-pos<2)return false;
        const unsigned n=unsigned(data[pos])*256+data[pos+1];
        if(n<2 || n>size-pos)return false;
        if(marker==0xc0 || marker==0xc1 || marker==0xc2)
            return n>=8 && data[pos+2]==8 &&
                   unsigned(data[pos+3])*256+data[pos+4]==height && unsigned(data[pos+5])*256+data[pos+6]==width;
        pos+=n;
    }
    return false;
}
inline bool Decode(const unsigned char* data,std::size_t size,unsigned width,unsigned height,unsigned first,unsigned rows,
                   std::vector<std::uint32_t>& pixels) {
    if(!JpegSize(data,size,width,height))return false;
    struct Apartment {
        HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        ~Apartment(){if(SUCCEEDED(result))EarthImage::DecodeBatch::Balance([]() noexcept {CoUninitialize();});}
    } apartment;
    if(FAILED(apartment.result) && apartment.result!=RPC_E_CHANGED_MODE)return false;
    worldmap::TilePixels block;
    if(!worldmap::DecodeJpegRows(data,size,first,rows,block) || block.w!=int(width) || block.h!=int(rows))return false;
    pixels.swap(block.bgra);
    return true;
}
class File {
    HANDLE handle_;
public:
    explicit File(const wchar_t* path) noexcept : handle_(CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,
                                                                     OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_RANDOM_ACCESS,nullptr)) {}
    File(const File&)=delete;
    File& operator=(const File&)=delete;
    ~File(){if(handle_!=INVALID_HANDLE_VALUE)CloseHandle(handle_);}
    bool Opened() const noexcept {return handle_!=INVALID_HANDLE_VALUE;}
    std::uint64_t Size() const noexcept {
        LARGE_INTEGER n{};
        return handle_!=INVALID_HANDLE_VALUE && GetFileSizeEx(handle_,&n) && n.QuadPart>0 ? std::uint64_t(n.QuadPart) : 0;
    }
    bool Read(std::uint64_t off,std::size_t n,unsigned char* dst) const noexcept {
        OVERLAPPED seek{};seek.Offset=DWORD(off);seek.OffsetHigh=DWORD(off>>32);
        DWORD got=0;
        return n<=MAXDWORD && ReadFile(handle_,dst,DWORD(n),&got,&seek) && got==n;
    }
};
} // namespace image_detail

inline std::shared_ptr<const EarthCover> OpenCoverFile(const wchar_t* path) noexcept {
    if(!path)return {};
    try {
        const auto file=std::make_shared<image_detail::File>(path);
        return surface::EarthCoverFile::Open([file](std::uint64_t off,std::size_t n,unsigned char* p){return file->Read(off,n,p);},
                                             file->Size());
    } catch(...) {return {};}
}
inline EarthImage::LandClass OpenWorldCover(const wchar_t* path) noexcept {
    if(!path)return {};
    try {
        const auto file=std::make_shared<image_detail::File>(path);
        const auto atlas=surface::WorldCover::Open(
            [file](std::uint64_t off,std::size_t n,unsigned char* p){return file->Read(off,n,p);},file->Size());
        if(atlas)return [atlas](double lat,double lon,bool io){return atlas->ClassAt(lat,lon,io);};
    } catch(...) {}
    return {};
}
inline std::shared_ptr<const EarthImage> OpenImageFile(const wchar_t* path,const wchar_t* cover=nullptr,
                                                       const wchar_t* raster=nullptr) noexcept {
    try {
        const auto file=std::make_shared<image_detail::File>(path);
        return EarthImage::Open([file](std::uint64_t off,std::size_t n,unsigned char* p){return file->Read(off,n,p);},
                                file->Size(),&image_detail::Decode,OpenCoverFile(cover),OpenWorldCover(raster));
    } catch(...) {return {};}
}
inline std::shared_ptr<const WorldDem> OpenWorldDem(const std::wstring& heightPack) noexcept {
    try {
        const auto separator=heightPack.find_last_of(L"\\/");
        const auto dir=heightPack.substr(0,separator==std::wstring::npos ? 0 : separator+1);
        const auto file=std::make_shared<image_detail::File>((dir+L"EDF6VehicleCrew.worlddem.bin").c_str());
        if(!file->Opened())return {};
        auto reader=WorldDem::Open([file](std::uint64_t off,std::size_t n,unsigned char* p){return file->Read(off,n,p);},
                                   file->Size());
        return reader ? reader : WorldDem::Rejected();
    } catch(...) {return {};}
}
inline std::shared_ptr<const EarthImage> OpenImagery(const std::wstring& heightPack) noexcept {
    try {
        const auto separator=heightPack.find_last_of(L"\\/");
        const auto dir=heightPack.substr(0,separator==std::wstring::npos ? 0 : separator+1);
        return OpenImageFile((dir+L"EDF6VehicleCrew.worldmap.bin").c_str(),
                             (dir+L"EDF6VehicleCrew.worldsurface.bin").c_str(),
                             (dir+L"EDF6VehicleCrew.worldcover.bin").c_str());
    } catch(...) {return {};}
}
} // namespace crew::streamworld::site
