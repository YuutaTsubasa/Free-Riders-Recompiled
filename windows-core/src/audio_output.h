// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string_view>

namespace core {
constexpr uint32_t audio_samples=256, audio_channels=6, audio_rate=48000;
constexpr uint32_t audio_bytes=audio_samples*audio_channels*4;
using AudioFrame=std::array<float,audio_samples*2>;
inline AudioFrame downmix_audio(const uint8_t* planar) {
    AudioFrame stereo{};
    const auto channel=[&](unsigned index,unsigned sample) {
        const auto* p=planar+(index*audio_samples+sample)*4;
        const float value=std::bit_cast<float>(uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3]);
        return std::isfinite(value) ? value : 0.0f;
    };
    for (unsigned i=0;i<audio_samples;++i) {
        const float centre=channel(2,i)*0.70710678f;
        stereo[i*2]=channel(0,i)+centre+channel(4,i)*0.70710678f;
        stereo[i*2+1]=channel(1,i)+centre+channel(5,i)*0.70710678f;
    }
    return stereo;
}
struct AudioOptions { bool enabled; float volume; };
inline AudioOptions audio_options(bool interactive,const char* enabled,const char* race,const char* volume) {
    AudioOptions options{interactive && !(race && std::string_view(race)=="1"),1};
    if (enabled) {
        if (std::string_view(enabled)!="0" && std::string_view(enabled)!="1") throw std::runtime_error("CORE_AUDIO must be 0 or 1");
        options.enabled=*enabled=='1';
    }
    if (volume) {
        unsigned percent=0;
        const auto end=volume+std::char_traits<char>::length(volume);
        const auto parsed=std::from_chars(volume,end,percent);
        if (parsed.ec!=std::errc{} || parsed.ptr!=end || percent>100) throw std::runtime_error("CORE_AUDIO_VOLUME must be 0..100");
        options.volume=float(percent)/100;
    }
    return options;
}

// One guest producer, one output consumer. Atomic payloads allow oldest-frame
// replacement during a read; the generation check rejects a torn snapshot.
class AudioRing {
public:
    static constexpr uint64_t capacity=12, cushion=6; // 64 ms bounded queue, 32 ms initial cushion.
    void push(const AudioFrame& frame) {
        const uint64_t sequence=written_.load();
        if (sequence-consumed_.load()>=capacity) ++overruns_;
        auto& slot=slots_[sequence%capacity];
        slot.generation.store(sequence*2+1);
        for (size_t i=0;i<frame.size();++i) slot.samples[i].store(frame[i]);
        slot.generation.store(sequence*2+2);
        written_.store(sequence+1);
    }
    bool pop(AudioFrame& frame) {
        for (unsigned attempt=0;attempt<3;++attempt) {
            const uint64_t written=written_.load();
            const uint64_t sequence=std::max(consumed_.load(),written>capacity ? written-capacity : 0);
            if (sequence==written) break;
            auto& slot=slots_[sequence%capacity];
            const uint64_t expected=sequence*2+2;
            if (slot.generation.load()!=expected) continue;
            for (size_t i=0;i<frame.size();++i) frame[i]=slot.samples[i].load();
            if (slot.generation.load()!=expected) continue;
            consumed_.store(sequence+1);
            return true;
        }
        frame.fill(0); ++underruns_; return false;
    }
    uint64_t available() const { return std::min(written_.load()-consumed_.load(),capacity); }
    uint64_t underruns() const { return underruns_.load(); }
    uint64_t overruns() const { return overruns_.load(); }
private:
    static_assert(std::atomic<float>::is_always_lock_free && std::atomic<uint64_t>::is_always_lock_free);
    struct Slot { std::atomic<uint64_t> generation{0}; std::array<std::atomic<float>,audio_samples*2> samples{}; };
    std::array<Slot,capacity> slots_{};
    std::atomic<uint64_t> written_{0}, consumed_{0}, underruns_{0}, overruns_{0};
};
}
