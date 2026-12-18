// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace core::trace {
using Bytes = std::vector<uint8_t>;
// Scalars are decoded explicitly, including unaligned section entries.
uint32_t u32(std::span<const uint8_t>, size_t);
uint64_t u64(std::span<const uint8_t>, size_t);
void put(Bytes&, size_t, uint64_t, unsigned width = 8);
uint64_t hash(std::span<const uint8_t>);
struct Error : std::runtime_error {
    uint64_t offset, frame, sequence;
    Error(std::string reason, uint64_t offset, uint64_t frame, uint64_t sequence);
};
struct Record {
    uint32_t kind;
    uint64_t frame, sequence, offset;
    Bytes payload;
    // Offsets of typed block/ticket/lease references, for ID-independent comparison.
    std::vector<size_t> refs, tickets, batches;
};
struct Definition {
    size_t record;
    uint32_t kind;
    std::vector<uint64_t> dependencies;
};
struct Frame {
    uint64_t id, first, last, definitions, snapshot_bytes;
    uint64_t counts[8]{};
};
class Trace {
public:
    const Bytes& header() const { return header_; }
    const std::vector<Record>& records() const { return records_; }
    const std::map<uint64_t, Definition>& definitions() const { return definitions_; }
    const std::vector<Frame>& frames() const { return frames_; }
    const std::vector<std::string>& unverified() const { return unverified_; }
    bool replayable() const { return unverified_.empty() && !frames_.empty(); }
private:
    Bytes header_;
    std::vector<Record> records_;
    std::map<uint64_t, Definition> definitions_;
    std::vector<Frame> frames_;
    std::vector<std::string> unverified_;
    friend class Validator;
};
// Budget includes encoded input and conservatively charged registry/record metadata.
// Definitions remain owned after Release. No callbacks or guest-memory access exist here.
Trace read(const std::filesystem::path&, uint64_t memory_budget = 256ull * 1024 * 1024);
Trace decode(std::span<const uint8_t>, uint64_t memory_budget = 256ull * 1024 * 1024);
Bytes encode(const Trace&);
std::string report(const Trace&);
// Empty means equal semantics; policy differences are reported before operations.
std::string compare(const Trace&, const Trace&);
}
