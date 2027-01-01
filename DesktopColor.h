#pragma once
#include "Includes.h"
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <memory>
#include <vector>
#pragma comment(lib,"windowscodecs.lib")
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"uuid.lib")

namespace DesktopColor {
namespace Detail {
using Microsoft::WRL::ComPtr;

struct Apartment {
    HRESULT status = CoInitializeEx(nullptr,COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
    ~Apartment() { if (SUCCEEDED(status)) CoUninitialize(); }
};
struct ShellString {
    PWSTR value{};
    ~ShellString() { CoTaskMemFree(value); }
};

// Reject UNC paths, streams, redirected drives and cloud placeholders before
// reading any bytes. Check every component, including parent junctions.
inline bool fixedFile(const std::wstring& path) {
    if (path.size()<4 || path.size()>2048 || path[1]!=L':' || path[2]!=L'\\' ||
        path.find_first_of(L":/*?\"<>|",2)!=path.npos) return false;
    wchar_t device[1024]{};
    if (!QueryDosDeviceW(path.substr(0,2).c_str(),device,_countof(device)) ||
        _wcsnicmp(device,L"\\Device\\HarddiskVolume",22) ||
        GetDriveTypeW(path.substr(0,3).c_str())!=DRIVE_FIXED) return false;
    for (size_t pos=3;;) {
        const auto end=path.find(L'\\',pos);
        const auto component=path.substr(pos,end-pos);
        if (component.empty() || component.back()==L'.' || component.back()==L' ') return false;
        const auto attr=GetFileAttributesW(path.substr(0,end).c_str());
        if (attr==INVALID_FILE_ATTRIBUTES || (attr & (FILE_ATTRIBUTE_REPARSE_POINT |
            FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)))
            return false;
        if (end==path.npos) return !(attr & FILE_ATTRIBUTE_DIRECTORY);
        if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) return false;
        pos=end+1;
    }
}

// Weight prominent hues by chroma. Merge nearby hues across bin boundaries.
// For grayscale or nearly neutral images use the mean visible color.
inline COLORREF representative(const BYTE* bgra,UINT count) {
    struct Group {
        unsigned r{},g{},b{},weight{};
        void add(unsigned red,unsigned green,unsigned blue,unsigned w) {
            r+=red*w; g+=green*w; b+=blue*w; weight+=w;
        }
        COLORREF color() const { return weight ? RGB(r/weight,g/weight,b/weight) : CLR_INVALID; }
    };
    std::array<Group,24> hues{};
    Group mean;
    UINT colored=0;
    for (UINT i=0;i<count;++i,bgra+=4) {
        if (bgra[3]<128) continue;
        const int r=bgra[2],g=bgra[1],b=bgra[0];
        mean.add(r,g,b,1);
        const int high=std::max({r,g,b}), range=high-std::min({r,g,b});
        if (range<18) continue;
        ++colored;
        const int hue=high==r ? 4*(g-b)/range : high==g ? 8+4*(b-r)/range : 16+4*(r-g)/range;
        hues[(hue+24)%24].add(r,g,b,range);
    }
    if (colored*20<=mean.weight) return mean.color();
    Group best;
    for (size_t i=0;i<hues.size();++i) {
        Group group;
        for (size_t j=0;j<3;++j) {
            const auto& h=hues[(i+j)%hues.size()];
            group.r+=h.r; group.g+=h.g; group.b+=h.b; group.weight+=h.weight;
        }
        if (group.weight>best.weight) best=group;
    }
    return best.color();
}

inline COLORREF picture(const std::wstring& path) {
    if (!fixedFile(path)) return CLR_INVALID;
    std::unique_ptr<void,decltype(&CloseHandle)> file(CreateFileW(path.c_str(),GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN,nullptr),CloseHandle);
    if (file.get()==INVALID_HANDLE_VALUE) { file.release(); return CLR_INVALID; }
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(file.get())!=FILE_TYPE_DISK || !GetFileInformationByHandle(file.get(),&info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)) ||
        info.nFileSizeHigh || info.nFileSizeLow<8 || info.nFileSizeLow>24*1024*1024) return CLR_INVALID;
    std::vector<BYTE> bytes(info.nFileSizeLow);
    DWORD got{};
    if (!ReadFile(file.get(),bytes.data(),info.nFileSizeLow,&got,nullptr) || got!=info.nFileSizeLow)
        return CLR_INVALID;
    file.reset();

    // Windows may store a transcoded JPEG without an extension. Use only
    // built-in still-image decoders and never pass a filename to a codec.
    const CLSID* codec=nullptr;
    if (bytes[0]==0xff && bytes[1]==0xd8) codec=&CLSID_WICJpegDecoder;
    else if (bytes[0]=='B' && bytes[1]=='M') codec=&CLSID_WICBmpDecoder;
    else if (!memcmp(bytes.data(),"\x89PNG\r\n\x1a\n",8)) {
        constexpr char animated[]="acTL";
        if (std::search(bytes.begin(),bytes.end(),animated,animated+4)!=bytes.end()) return CLR_INVALID;
        codec=&CLSID_WICPngDecoder;
    } else return CLR_INVALID;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT frames{},width{},height{};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(bytes.data(),got)) ||
        FAILED(CoCreateInstance(*codec,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&decoder))) ||
        FAILED(decoder->Initialize(stream.Get(),WICDecodeMetadataCacheOnDemand)) ||
        FAILED(decoder->GetFrameCount(&frames)) || frames!=1 || FAILED(decoder->GetFrame(0,&frame)) ||
        FAILED(frame->GetSize(&width,&height)) || !width || !height || width>16384 || height>16384 ||
        ULONGLONG(width)*height>36*1024*1024) return CLR_INVALID;
    constexpr UINT edge=48;
    width=std::min(width,edge);
    height=std::min(height,edge);
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    std::array<BYTE,edge*edge*4> pixels{};
    if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(),width,height,WICBitmapInterpolationModeFant)) ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,
            nullptr,0,WICBitmapPaletteTypeCustom)) ||
        FAILED(converter->CopyPixels(nullptr,4*width,4*width*height,pixels.data()))) return CLR_INVALID;
    return representative(pixels.data(),width*height);
}
}

// Called on the color worker. Neither screen pixels nor application windows
// participate in the lookup. An unknown source leaves the Windows accent intact.
inline COLORREF read(HMONITOR monitor) noexcept {
    try {
        MONITORINFO info{sizeof(info)};
        if (!monitor || !GetMonitorInfoW(monitor,&info)) return CLR_INVALID;
        Detail::Apartment apartment;
        if (FAILED(apartment.status) && apartment.status!=RPC_E_CHANGED_MODE) return CLR_INVALID;
        Detail::ComPtr<IDesktopWallpaper> desktop;
        DESKTOP_SLIDESHOW_STATE status{};
        UINT count{};
        if (FAILED(CoCreateInstance(CLSID_DesktopWallpaper,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&desktop))) ||
            FAILED(desktop->GetStatus(&status)) || (status & (DSS_SLIDESHOW | DSS_DISABLED_BY_REMOTE_SESSION)) ||
            FAILED(desktop->GetMonitorDevicePathCount(&count)) || count>128) return CLR_INVALID;
        for (UINT i=0;i<count;++i) {
            Detail::ShellString id, wallpaper;
            RECT area{};
            if (FAILED(desktop->GetMonitorDevicePathAt(i,&id.value)) || !id.value ||
                desktop->GetMonitorRECT(id.value,&area)!=S_OK || !EqualRect(&area,&info.rcMonitor)) continue;
            if (desktop->GetWallpaper(id.value,&wallpaper.value)!=S_OK) return CLR_INVALID;
            if (wallpaper.value && *wallpaper.value) return Detail::picture(wallpaper.value);
            COLORREF solid{};
            return SUCCEEDED(desktop->GetBackgroundColor(&solid)) ? solid : CLR_INVALID;
        }
    } catch (...) {}
    return CLR_INVALID;
}
}
