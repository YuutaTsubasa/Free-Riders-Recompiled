// SPDX-License-Identifier: GPL-3.0-or-later
#include "display_info.h"
#include <windows.h>
#include <dwmapi.h>
#include <algorithm>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>

namespace core::live {
namespace {
bool checksum(std::span<const uint8_t> block) {
    unsigned sum=0;for(auto b:block)sum+=b;return (sum&255)==0;
}
std::optional<RefreshRange> range(unsigned min,unsigned max) {
    if(!min || max<=min)return std::nullopt;return RefreshRange{double(min),double(max)};
}
std::optional<RefreshRange> monitor_range(std::wstring_view path) {
    constexpr std::wstring_view prefix=L"\\\\?\\DISPLAY#";
    if(path.size()<prefix.size() || _wcsnicmp(path.data(),prefix.data(),prefix.size()))return std::nullopt;
    path.remove_prefix(prefix.size());const auto first=path.find(L'#');
    if(first==path.npos || !first)return std::nullopt;
    const auto last=path.find(L'#',first+1);
    if(last==path.npos || last==first+1 || path.substr(0,last).find_first_of(L"\\/")!=path.npos)return std::nullopt;
    std::wstring key=L"SYSTEM\\CurrentControlSet\\Enum\\DISPLAY\\";
    key.append(path.substr(0,first));key+=L'\\';key.append(path.substr(first+1,last-first-1));key+=L"\\Device Parameters";
    struct Key {HKEY value=nullptr;~Key(){if(value)RegCloseKey(value);}} opened;
    if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,key.c_str(),0,KEY_READ,&opened.value)!=ERROR_SUCCESS)return std::nullopt;
    DWORD type=0,size=0;
    if(RegQueryValueExW(opened.value,L"EDID",nullptr,&type,nullptr,&size)!=ERROR_SUCCESS || type!=REG_BINARY || size<128 || size>32768)return std::nullopt;
    std::vector<uint8_t> edid(size);
    if(RegQueryValueExW(opened.value,L"EDID",nullptr,&type,edid.data(),&size)!=ERROR_SUCCESS || type!=REG_BINARY)return std::nullopt;
    return parse_edid_range(std::span<const uint8_t>(edid.data(),size));
}
}
std::optional<RefreshRange> parse_edid_range(std::span<const uint8_t> edid) {
    constexpr uint8_t header[]={0,255,255,255,255,255,255,0};
    if(edid.size()<128 || !std::equal(header,header+8,edid.begin()) || !checksum(edid.first(128)))return std::nullopt;
    std::optional<RefreshRange> amd,hf;
    for(size_t index=1;index<=edid[126] && index<edid.size()/128;++index) {
        const auto block=edid.subspan(index*128,128);const size_t end=block[2];
        if(block[0]!=2 || block[1]<3 || !checksum(block) || end<4 || end>127)continue;
        size_t at=4;while(at<end){const size_t next=at+1+(block[at]&31);if(next>end)break;at=next;}
        if(at!=end)continue;
        // CTA-861: byte 2 ends the data block collection; each header is tag:3, length:5, then little-endian OUI.
        for(at=4;at<end;at+=1+(block[at]&31)) {
            const size_t size=block[at]&31;if((block[at]>>5)!=3 || size<3)continue;
            const auto p=block.subspan(at+1,size);const unsigned oui=p[0]|(unsigned(p[1])<<8)|(unsigned(p[2])<<16);
            // Linux drivers/gpu/drm/drm_edid.c: amd_vsdb_v*_payload, drm_parse_amd_vsdb_v1/v3 (payload offsets).
            if(!amd && oui==0x00001a && size>=8) {
                const unsigned version=p[3];
                if(version==1 || (version==2 && size>=13))amd=range(p[5],p[6]);
                else if(version==3 && size>=15)amd=range(p[5],p[13]|((p[14]&3)<<8)|(size>=21?(p[20]&3)<<10:0));
            }
            // Linux drm_edid.c: drm_parse_hdmi_gaming_info; db[9:10] include the header, hence payload[8:9].
            if(!hf && oui==0xc45dd8 && size>=10)hf=range(p[8]&0x3f,((p[8]&0xc0)<<2)|p[9]);
        }
    }
    if(amd)return amd;if(hf)return hf;
    if(!(edid[24]&1))return std::nullopt;
    // EDID 1.4 / Linux drm_edid.c: mode_in_vsync_range; descriptor[4] bits 0/1 add 255 to [5]/[6].
    for(size_t at=54;at<126;at+=18) {
        const auto d=edid.subspan(at,18);if(d[0] || d[1] || d[2] || d[3]!=0xfd)continue;
        const unsigned flags=edid[18]==1 && edid[19]>=4?d[4]:0;
        const auto r=range(d[5]+((flags&1)?255:0),d[6]+((flags&2)?255:0));
        if(r && r->max_hz-r->min_hz>20)return r; // Exclude narrow fixed-panel ranges, including 56..76 Hz.
    }
    return std::nullopt;
}
DisplayInfo query_display(void* hwnd) noexcept {
    DisplayInfo result;
    try {
        const auto monitor=MonitorFromWindow(static_cast<HWND>(hwnd),hwnd?MONITOR_DEFAULTTONEAREST:MONITOR_DEFAULTTOPRIMARY);
        MONITORINFOEXW info{};info.cbSize=sizeof(info);
        if(!monitor || !GetMonitorInfoW(monitor,&info))return result;
        // A topology change can invalidate the sizes between these two calls.
        for(unsigned attempt=0;attempt<3;++attempt) {
            UINT32 path_count=0,mode_count=0;
            if(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&path_count,&mode_count)!=ERROR_SUCCESS || !path_count)return result;
            std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
            const auto status=QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&path_count,paths.data(),&mode_count,modes.data(),nullptr);
            if(status==ERROR_INSUFFICIENT_BUFFER)continue;if(status!=ERROR_SUCCESS)return result;
            for(UINT32 i=0;i<path_count;++i) {
                const auto& path=paths[i];DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
                source.header={DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,sizeof(source),path.sourceInfo.adapterId,path.sourceInfo.id};
                if(DisplayConfigGetDeviceInfo(&source.header)!=ERROR_SUCCESS || _wcsicmp(source.viewGdiDeviceName,info.szDevice))continue;
                const auto rate=path.targetInfo.refreshRate;
                if(rate.Numerator && rate.Denominator){result.refresh_numerator=rate.Numerator;result.refresh_denominator=rate.Denominator;}
                DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
                target.header={DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,sizeof(target),path.targetInfo.adapterId,path.targetInfo.id};
                if(DisplayConfigGetDeviceInfo(&target.header)==ERROR_SUCCESS)result.vrr=monitor_range(target.monitorDevicePath);
                return result;
            }
            return result;
        }
    }catch(...){}
    return result;
}
std::optional<VblankTime> query_vblank() noexcept {
    DWM_TIMING_INFO timing{};timing.cbSize=sizeof(timing);LARGE_INTEGER frequency{};
    if(FAILED(DwmGetCompositionTimingInfo(nullptr,&timing)) || !timing.qpcRefreshPeriod || !QueryPerformanceFrequency(&frequency) || frequency.QuadPart<=0)return std::nullopt;
    return VblankTime{double(timing.qpcRefreshPeriod)/double(frequency.QuadPart),double(timing.qpcVBlank)/double(frequency.QuadPart)};
}
}
