// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "registry.h"
#include "../trace/reader.h"
#include <fstream>

namespace core::capture {
// Diagnostic only. Complete selected frames, with rebased initial versions.
class Writer {
public:
    Writer(trace::Bytes header,uint64_t first,uint64_t frames,uint64_t budget=128ull<<20);
    static std::unique_ptr<Writer> from_environment();
    void packet(const c::RingSlot&,std::span<const BlockPtr>);
    trace::Bytes finish();
    bool done() const { return done_; }
private:
    trace::Bytes header_,body_,frame_bytes_;
    uint64_t first_,limit_,budget_,ordinal_=0,sequence_=0,frame_=1,defs_=0,packets_=0,frames_=0;
    uint64_t frame_defs_=0,snapshot_=0,first_sequence_=0,counts_[8]{};
    std::map<uint64_t,uint64_t> ids_,versions_,latest_;
    uint64_t next_id_=0,native_first_sequence_=0;
    bool done_=false;
    std::filesystem::path output_;
    void append(uint32_t kind,uint64_t frame,uint64_t sequence,trace::Bytes);
    void definitions(std::span<const BlockPtr>,uint64_t native_sequence);
    void close_frame();
};
}
