// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../gfx/contract/blocks.h"
#include "../gfx/contract/completion.h"
#include "../gfx/contract/packets.h"
#include <Windows.h>
#include <array>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <thread>
#include <vector>

namespace core::m6 {
namespace c = gfx::contract;
#ifdef CORE_M6_DIAGNOSTICS
struct GpuTiming { uint64_t logical_frame; double milliseconds; };
#endif

struct CapacityError : std::runtime_error { using std::runtime_error::runtime_error; };
struct Stopped : std::runtime_error { using std::runtime_error::runtime_error; };
struct Bytes {
    // All three fields are bytes; descriptor storage uses the native descriptor stride.
    uint64_t payload = 0, upload = 0, descriptors = 0;
};

// B owns the immutable registry; I supplies the same interface after validating a trace.
// A lease owns its entire dependency closure and declares its CPU/GPU storage charges.
struct Lease {
    const uint64_t id;
    const Bytes charge;
    Lease(uint64_t id, Bytes charge) : id(id), charge(charge) {}
    virtual ~Lease() = default;
    virtual std::span<const std::byte> block(uint64_t id, c::BlockKind kind) const = 0;
    virtual c::CompletionTicket ticket(c::CompletionTicketId) const {
        throw std::runtime_error("missing immutable completion ticket");
    }
};
using LeasePtr = std::shared_ptr<const Lease>;

template<class T> T definition(const Lease& lease, uint64_t id, c::BlockKind kind) {
    auto bytes = lease.block(id, kind);
    if (!id || bytes.size() < sizeof(T)) throw std::runtime_error("missing/short M6 definition");
    T value;
    std::memcpy(&value, bytes.data(), sizeof(value));
    if (value.header.id != id || value.header.kind != kind || value.header.schema != c::block_schema ||
        value.header.fixed_bytes != sizeof(T) || value.header.byte_length != bytes.size() || value.header.reserved)
        throw std::runtime_error("invalid M6 definition header");
    return value;
}
std::span<const std::byte> blob(const Lease&, c::ByteBlobId);
c::PacketHeader header(const c::RingSlot&);

// All methods, factory calls and destruction run exclusively on M6.
// event() arms a GPU completion event; completed() must not wait or spin.
struct Backend {
    virtual ~Backend() = default;
    virtual void record(const c::RingSlot&, const Lease&) = 0;
    virtual uint64_t submit() = 0;
    virtual uint64_t completed() = 0;
    virtual HANDLE event(uint64_t observed_completed) = 0;
    virtual void readback(const c::CompletionTicket&, const Lease&) = 0;
    virtual std::vector<std::byte> readback_result(const c::CompletionTicket&) = 0;
    virtual void control(const c::CompletionTicket&, const Lease&) = 0;
    virtual void reclaim(uint64_t lease_id) = 0;
#ifdef CORE_M6_DIAGNOSTICS
    virtual std::vector<GpuTiming> gpu_timings() { return {}; }
#endif
};

struct Completion {
    c::CompletionResult result{};
    std::vector<std::byte> bytes; // Owned output; only the guest scheduler may copy it back.
};
struct Request {
    c::CompletionTicket ticket{};
    LeasePtr lease;
    c::ByteBlobId output_blob{}; // A fresh registry ID reserved by B, never a host pointer.
};
struct Reply {
    Completion wait();
private:
    friend class Executor;
    std::mutex mutex;
    std::condition_variable ready;
    bool done = false;
    Completion value;
};

#ifdef CORE_M6_DIAGNOSTICS
struct WorkerSnapshotTiming {
    uint64_t host_thread, bytes;
    double cpu_ms;
};
struct ProducerTiming {
    double game_wall_ms = 0, game_cpu_ms = 0, capture_main_ms = 0, writer_copy_main_ms = 0;
    uint64_t snapshot_bytes = 0, max_writer_copy_bytes = 0;
    std::vector<WorkerSnapshotTiming> worker_snapshots;
};
struct FrameTiming {
    uint64_t logical_frame = 0;
    double handoff_ms = 0, backpressure_ms = 0, mailbox_wait_ms = 0;
    double prepare_ms = 0, record_ms = 0, submit_ms = 0, wait_ms = 0;
    double gpu_ms = 0;
    bool gpu_measured = false;
    std::optional<ProducerTiming> producer;
    // H owns presentation; absence is unavailable, never a measured zero.
    std::optional<double> present_ms, pacing_ms;
};
struct Metrics {
    uint64_t occupancy_high = 0, mailbox_high = 0;
    Bytes bytes_high{};
    std::vector<FrameTiming> frames;
};
#endif

class Executor {
public:
    struct Limits {
        Bytes bytes{64ull << 20, 64ull << 20, 65536};
        size_t mailbox = 64;
    };
    explicit Executor(std::function<std::unique_ptr<Backend>()> factory);
    Executor(std::function<std::unique_ptr<Backend>()> factory, Limits limits);
    ~Executor();
    Executor(const Executor&) = delete;
    Executor& operator=(const Executor&) = delete;
    void publish(const c::RingSlot&, LeasePtr); // Construct and publish only on the graphics owner.
    uint64_t published_cutoff() const { return published_.load(std::memory_order_acquire); }
    std::shared_ptr<Reply> request(Request); // Independent bounded multi-caller mailbox.
    void cancel(c::AllocationId); // Free/reuse cancels in-flight old-lifetime readbacks.
    void retain_previous(bool retain); // Release the retained image/leases without replaying callbacks.
    void stop(); // Abort, wake every waiter, join; unfinished work gets a failed result.
#ifdef CORE_M6_DIAGNOSTICS
    Metrics metrics() const;
    void producer_timing(uint64_t logical_frame, ProducerTiming);
#endif
private:
    struct Charged { LeasePtr lease; uint64_t fence = 0; };
    struct Frame { uint64_t id, fence = 0; bool sealed = false; std::vector<LeasePtr> leases; };
    struct Work {
        Request request;
        std::shared_ptr<Reply> reply;
        uint64_t fence = 0;
        std::vector<std::byte> bytes;
        bool cancelled = false;
        uint64_t output_charge = 0;
#ifdef CORE_M6_DIAGNOSTICS
        std::chrono::steady_clock::time_point entered;
#endif
    };
    void run(std::function<std::unique_ptr<Backend>()>);
    void consume(Backend&);
    void collect(Backend&, uint64_t completed);
    void charge(const LeasePtr&);
    void fail_locked(std::exception_ptr);
    void check_locked() const;
    void finish(Work&, c::CompletionStatus, uint32_t error = 0);
    uint64_t submit(Backend&);
    static void notify_reply(const std::shared_ptr<Reply>&, Completion);
    const Limits limits_;
    const std::thread::id owner_;
    mutable std::mutex mutex_;
    std::mutex join_mutex_;
    std::condition_variable space_;
    HANDLE wake_ = nullptr;
    std::thread thread_;
    bool stopping_ = false, ready_ = false, retain_ = true;
    std::exception_ptr error_;
    std::array<c::RingSlot, c::ring_capacity> slots_{};
    std::array<LeasePtr, c::ring_capacity> leases_{};
    uint64_t head_ = 0, tail_ = 0, next_frame_ = 1, consumed_ = 0;
#ifdef CORE_M6_DIAGNOSTICS
    uint64_t active_frame_ = 0;
#endif
    std::atomic<uint64_t> published_{0};
    std::deque<Frame> frames_;
    std::vector<LeasePtr> previous_;
    std::vector<Charged> charged_;
    std::vector<LeasePtr> batch_;
    Bytes used_{};
    std::deque<std::shared_ptr<Work>> mailbox_;
    std::vector<std::shared_ptr<Work>> inflight_;
    size_t requests_ = 0;
#ifdef CORE_M6_DIAGNOSTICS
    Metrics metrics_;
#endif
};
}
