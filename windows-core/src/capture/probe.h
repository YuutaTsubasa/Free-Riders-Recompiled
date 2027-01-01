// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "observer.h"
#include "recorder.h"
#if CORE_CAPTURE_MODE >= 2
#include <cstddef>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <tuple>
#include <thread>

namespace core::capture {
class Probe {
public:
    static constexpr size_t device_size=0x5E8C;
    enum Volume { unlock,ring,up,shader };
    using Masks=core::capture::Masks;
    using MaskView=core::capture::MaskView;
    struct Sample {
        uint64_t frame=1,draws=0,priming_draws=0;
        std::array<uint64_t,5> bits{},zero{};
        uint64_t all_zero=0,bool_draws=0,fetch_slots=0,dirty_misses=0,miss_chunks=0,miss_fields=0;
        std::array<uint64_t,4> bytes{},events{};
        std::array<uint64_t,4> inside{},outside{};
        uint64_t record_bytes=0,commands=0;
        uint64_t mask_writer_exits=0,guest_view_mismatch=0,reader_draws=0,miss_examples_logged=0;
        double estimate() const { return draws?(record_bytes*.0001+commands*.06)/draws:0; }
    };
    struct HostDraw {
        const Probe* previous;
        explicit HostDraw(const Probe*);
        ~HostDraw();
    };
    void begin_draw(std::span<std::byte> current,std::span<const std::byte> previous,bool baseline,uint32_t lr,uint32_t device=0);
    static bool reader(uint32_t pc);
    static bool probe_only_reader(uint32_t pc);
    void reader_enter(uint32_t pc,uint32_t device,std::span<std::byte>);
    void reader_leave(uint32_t device,std::span<std::byte>);
    void changed_chunk(uint32_t offset,std::span<const std::byte> previous,std::span<const std::byte> current);
    void producer(uint32_t pc,uint32_t lr,const std::array<uint64_t,8>&);
    void volume(Volume,uint64_t bytes,uint64_t events=1);
    void end_frame();
    void window(uint64_t first,uint64_t last);
    void report_summary();
    Sample sample() const;
    // +16 uses four rotated masks at 824F9FC4/9FF4/A038/A07C, not one word table.
    static constexpr int render_offset(unsigned bit) {
        return bit<12?10548+4*(11-bit):bit<17?10528+4*(16-bit):
               bit>=21 && bit<42?10444+4*(41-bit):bit>=42 && bit<58?10368+4*(57-bit):-1;
    }
private:
    static thread_local const Probe* host_draw_;
    mutable std::mutex mutex_;
    Sample current_;
    std::vector<Sample> frames_;
    std::array<std::array<uint64_t,65>,4> hist_{};
    std::array<bool,device_size> claimed_{};
    std::map<uint32_t,uint64_t> misses_;
    std::map<std::tuple<uint32_t,uint32_t,bool>,uint64_t> callers_;
    std::map<std::tuple<uint32_t,uint32_t,uint64_t>,uint64_t> triples_;
    std::map<uint32_t,MaskView> views_;
    std::map<uint32_t,uint64_t> readers_;
    uint32_t lr_=0;
    unsigned logged_=0;
    bool baseline_=false;
    uint64_t first_=0,last_=0;
    static std::vector<std::pair<std::string,double>> metrics(const Sample&);
    static std::string frame_fields(const Sample&);
};
}
#endif
