// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <chrono>
#include <filesystem>
#include <future>
#include <span>
#include <stdexcept>
#include <string_view>
#include <string>
#include <vector>

struct PPCContext;
namespace core::photo_ring {
bool cancel_pause(PPCContext&,uint8_t* base,bool start,bool photo_active);
constexpr uint32_t action=0x50484F54, label=40;
constexpr std::string_view icon_name="icon\\icon_op_posing", label_text="Photo Mode";
std::vector<uint8_t> load_icon_asset(const std::filesystem::path& path,std::string_view name);

class IconAsset {
    std::shared_future<std::vector<uint8_t>> pending_;
public:
    void start(const std::filesystem::path& path,std::string_view name) {
        if(pending_.valid())return;
        pending_=std::async(std::launch::async,[path,name=std::string(name)] {return load_icon_asset(path,name);});
    }
    std::span<const uint8_t> bytes() {
        if(!pending_.valid())throw std::runtime_error("icon preload unavailable");
        if(pending_.wait_for(std::chrono::milliseconds(10))!=std::future_status::ready)
            throw std::runtime_error("icon preload pending");
        const auto& bytes=pending_.get();
        if(bytes.empty())throw std::runtime_error("empty icon DDS");
        return bytes;
    }
};
extern IconAsset icon_asset;

inline std::span<const uint8_t> icon_dds(std::span<const uint8_t> asset,std::string_view wanted=icon_name) {
    const auto need=[](bool ok) { if(!ok)throw std::runtime_error("invalid a00 icon"); };
    const auto be=[&](size_t at,unsigned bytes) {
        need(at<=asset.size() && bytes<=asset.size()-at);
        uint32_t value=0;
        for(unsigned i=0;i<bytes;++i)value=(value<<8)|asset[at+i];
        return value;
    };
    // shortcut: pinned a00 group 53000/section 2; re-audit this layout if the asset revision changes.
    constexpr size_t bundle=0x256E50, count=474;
    need(be(0,4)==0x7061636B && be(bundle,2)==count && be(bundle+2,2)==1);
    const size_t first=be(bundle+4,4);
    size_t name=bundle+4+count*9;
    need(first>=4+count*9 && first<=asset.size()-bundle);
    const size_t names_end=bundle+first;
    size_t slot=count;
    for(size_t i=0;i<count;++i) {
        const size_t start=name;
        while(name<names_end && asset[name])++name;
        need(name<names_end);
        if(std::string_view(reinterpret_cast<const char*>(asset.data()+start),name-start)==wanted)slot=i;
        ++name;
    }
    need(slot<count);
    const size_t offset=be(bundle+4+slot*4,4), size=be(bundle+4+count*4+slot*4,4);
    need(offset>=first && offset<=asset.size()-bundle && size>=128 && size<=asset.size()-bundle-offset);
    const auto dds=asset.subspan(bundle+offset,size);
    const auto le=[&](size_t at) {return uint32_t(dds[at])|uint32_t(dds[at+1])<<8|uint32_t(dds[at+2])<<16|uint32_t(dds[at+3])<<24;};
    need(le(0)==0x20534444 && le(4)==124 && le(12)==256 && le(16)==256 && le(76)==32);
    need(le(8)==0x81007 && le(20)==65536 && le(24)==0 && le(28)<=1 && le(80)==4 &&
         le(84)==0x35545844 && le(108)==0x1000 && le(112)==0 && size==128+256*256);
    return dds;
}
}
