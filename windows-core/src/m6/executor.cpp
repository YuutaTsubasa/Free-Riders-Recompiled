// SPDX-License-Identifier: GPL-3.0-or-later
#include "executor.h"
#include <algorithm>
#include <limits>

namespace core::m6 {
#ifdef CORE_M6_DIAGNOSTICS
using Clock = std::chrono::steady_clock;
static double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
#endif
c::PacketHeader header(const c::RingSlot& slot) {
    c::PacketHeader result;
    std::memcpy(&result, &slot, sizeof(result));
    return result;
}
std::span<const std::byte> blob(const Lease& lease, c::ByteBlobId id) {
    auto value = definition<c::ByteBlob>(lease, id.value, c::BlockKind::byte_blob);
    auto all = lease.block(id.value, c::BlockKind::byte_blob);
    auto s = value.bytes;
    if (!s.count) {
        if (s.offset || s.stride || s.byte_length || all.size() != sizeof(value))
            throw std::runtime_error("invalid empty blob");
        return {};
    }
    if (s.offset != sizeof(value) || s.stride != 1 || s.count != s.byte_length ||
        uint64_t(s.offset) + s.byte_length != all.size()) throw std::runtime_error("invalid blob range");
    return all.subspan(s.offset, s.byte_length);
}
Completion Reply::wait() {
    std::unique_lock lock(mutex);
    ready.wait(lock, [&] { return done; });
    return value;
}
void Executor::notify_reply(const std::shared_ptr<Reply>& reply, Completion value) {
    { std::lock_guard lock(reply->mutex); reply->value = std::move(value); reply->done = true; }
    reply->ready.notify_all();
}
Executor::Executor(std::function<std::unique_ptr<Backend>()> factory) : Executor(std::move(factory), Limits{}) {}
Executor::Executor(std::function<std::unique_ptr<Backend>()> factory, Limits limits)
    : limits_(limits), owner_(std::this_thread::get_id()) {
    if (!limits.mailbox) throw std::invalid_argument("zero mailbox capacity");
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!wake_) throw std::runtime_error("M6 event creation failed");
    try { thread_ = std::thread([this, factory = std::move(factory)] { run(factory); }); }
    catch (...) { CloseHandle(wake_); throw; }
    std::unique_lock lock(mutex_);
    space_.wait(lock, [&] { return ready_; });
    if (error_) {
        auto error = error_; lock.unlock(); stop(); CloseHandle(wake_); std::rethrow_exception(error);
    }
}
Executor::~Executor() { stop(); CloseHandle(wake_); }
void Executor::check_locked() const {
    if (error_) std::rethrow_exception(error_);
    if (stopping_) throw Stopped("M6 stopped");
}
void Executor::fail_locked(std::exception_ptr error) {
    if (!error_) error_ = error;
    stopping_ = true;
    space_.notify_all(); SetEvent(wake_);
}
void Executor::charge(const LeasePtr& lease) {
    if (!lease || !lease->id) throw std::invalid_argument("missing immutable lease");
    for (const auto& item : charged_) if (item.lease->id == lease->id) {
        if (item.lease != lease) throw std::runtime_error("reused lease ID");
        return;
    }
    auto fits = [](uint64_t used, uint64_t add, uint64_t limit) { return used <= limit && add <= limit - used; };
    auto n = lease->charge;
    if (!fits(used_.payload, n.payload, limits_.bytes.payload) ||
        !fits(used_.upload, n.upload, limits_.bytes.upload) ||
        !fits(used_.descriptors, n.descriptors, limits_.bytes.descriptors))
        throw CapacityError("M6 lease byte budget exhausted (including unfinished/retained frames)");
    charged_.push_back({lease, 0});
    used_.payload += n.payload; used_.upload += n.upload; used_.descriptors += n.descriptors;
#ifdef CORE_M6_DIAGNOSTICS
    metrics_.bytes_high.payload = std::max(metrics_.bytes_high.payload, used_.payload);
    metrics_.bytes_high.upload = std::max(metrics_.bytes_high.upload, used_.upload);
    metrics_.bytes_high.descriptors = std::max(metrics_.bytes_high.descriptors, used_.descriptors);
#endif
}
void Executor::publish(const c::RingSlot& slot, LeasePtr lease) {
    if (std::this_thread::get_id() != owner_) throw std::runtime_error("second graphics producer");
    auto h = header(slot);
    uint64_t batch;
    std::memcpy(&batch, reinterpret_cast<const std::byte*>(&slot) + (h.kind == c::PacketKind::draw ? 120 : 56), sizeof(batch));
    if (!lease || batch != lease->id) throw std::runtime_error("packet/lease capture batch mismatch");
    if (!h.sequence || h.sequence == UINT64_MAX || !h.logical_frame_id || h.logical_frame_id == UINT64_MAX ||
        uint32_t(h.kind) < 1 || uint32_t(h.kind) > 7 ||
        (h.kind == c::PacketKind::draw ? (h.flags & ~c::draw_flags_mask) : h.flags))
        throw std::runtime_error("invalid packet header");
    if (h.kind != c::PacketKind::draw) {
        uint64_t reserved[8]; std::memcpy(reserved, reinterpret_cast<const std::byte*>(&slot) + 64, 64);
        for (auto word : reserved) if (word) throw std::runtime_error("nonzero packet reserved bytes");
    }
#ifdef CORE_M6_DIAGNOSTICS
    auto start = Clock::now();
#endif
    std::unique_lock lock(mutex_);
    check_locked();
    if (h.sequence != published_.load(std::memory_order_relaxed) + 1 || h.logical_frame_id != next_frame_)
        throw std::runtime_error("packet sequence/frame out of order");
    auto can_publish = [&] {
        bool existing = !frames_.empty() && frames_.back().id == h.logical_frame_id;
        return tail_ - head_ < c::ring_capacity && (existing || frames_.size() < c::max_working_frames);
    };
#ifdef CORE_M6_DIAGNOSTICS
    bool blocked = !can_publish();
#endif
    space_.wait(lock, [&] { return stopping_ || can_publish(); });
    check_locked();
#ifdef CORE_M6_DIAGNOSTICS
    auto waited = blocked ? elapsed(start) : 0;
#endif
    try { charge(lease); }
    catch (...) { fail_locked(std::current_exception()); throw; }
    if (frames_.empty() || frames_.back().id != h.logical_frame_id) {
        frames_.push_back({h.logical_frame_id, 0, false, {}});
#ifdef CORE_M6_DIAGNOSTICS
        FrameTiming timing{}; timing.logical_frame = h.logical_frame_id;
        metrics_.frames.push_back(std::move(timing));
#endif
    }
    auto& frame = frames_.back();
    if (std::find(frame.leases.begin(), frame.leases.end(), lease) == frame.leases.end()) frame.leases.push_back(lease);
    if (h.kind == c::PacketKind::end_frame) { frame.sealed = true; ++next_frame_; }
    auto index = tail_ % c::ring_capacity;
    slots_[index] = slot; leases_[index] = std::move(lease); ++tail_;
    // mutex unlock/acquire protects slot/lease storage; cutoff also supports independent worker acquisition.
    published_.store(h.sequence, std::memory_order_release);
    SetEvent(wake_);
#ifdef CORE_M6_DIAGNOSTICS
    metrics_.occupancy_high = std::max(metrics_.occupancy_high, tail_ - head_);
    auto& timing = metrics_.frames.back();
    timing.backpressure_ms += waited;
    timing.handoff_ms += elapsed(start) - waited;
#endif
}
std::shared_ptr<Reply> Executor::request(Request request) {
    const auto t = request.ticket;
    if (!t.id.value || t.id.value == UINT64_MAX || t.producer_dependency > t.published_cutoff ||
        t.published_cutoff > published_cutoff() || uint32_t(t.kind) < 1 || uint32_t(t.kind) > 6)
        throw std::runtime_error("invalid completion cutoff/kind/ID");
    if (t.kind == c::CompletionKind::readback) {
        if (!t.version.value || !t.allocation.value || !t.byte_length || !request.output_blob.value ||
            t.byte_length > limits_.bytes.payload || t.byte_offset > UINT64_MAX - t.byte_length ||
            t.control_payload.value || t.callback_type || t.callback_pc || t.callback_context)
            throw std::runtime_error("invalid readback request");
    } else if (t.version.value || t.allocation.value || t.byte_offset || t.byte_length || request.output_blob.value ||
               (t.kind != c::CompletionKind::callback && (t.callback_type || t.callback_pc || t.callback_context)) ||
               ((t.kind != c::CompletionKind::device_create && t.kind != c::CompletionKind::device_reset) && t.control_payload.value))
        throw std::runtime_error("invalid completion unused fields");
    auto work = std::make_shared<Work>();
    work->request = std::move(request); work->reply = std::make_shared<Reply>();
#ifdef CORE_M6_DIAGNOSTICS
    work->entered = Clock::now();
#endif
    std::unique_lock lock(mutex_);
    space_.wait(lock, [&] { return stopping_ || requests_ < limits_.mailbox; });
    check_locked();
    // B/I owns the non-reusing ID namespace; independent workers may arrive out of allocation order.
    auto same_ticket = [&](const auto& item) { return item->request.ticket.id.value == t.id.value; };
    if (std::any_of(mailbox_.begin(), mailbox_.end(), same_ticket) || std::any_of(inflight_.begin(), inflight_.end(), same_ticket))
        throw std::runtime_error("duplicate outstanding completion ticket");
    try { charge(work->request.lease); }
    catch (...) { fail_locked(std::current_exception()); throw; }
    if (t.byte_length > limits_.bytes.payload - used_.payload) {
        auto error = std::make_exception_ptr(CapacityError("M6 owned readback byte budget exhausted"));
        fail_locked(error); std::rethrow_exception(error);
    }
    used_.payload += t.byte_length; work->output_charge = t.byte_length;
#ifdef CORE_M6_DIAGNOSTICS
    metrics_.bytes_high.payload = std::max(metrics_.bytes_high.payload, used_.payload);
#endif
    mailbox_.push_back(work); ++requests_;
#ifdef CORE_M6_DIAGNOSTICS
    metrics_.mailbox_high = std::max<uint64_t>(metrics_.mailbox_high, requests_);
#endif
    SetEvent(wake_);
    return work->reply;
}
void Executor::cancel(c::AllocationId id) {
    if (!id.value) throw std::invalid_argument("zero cancelled allocation");
    std::lock_guard lock(mutex_); check_locked();
    // B validates the live allocation before publication and calls cancel on free/reuse.
    for (auto& work : mailbox_) if (work->request.ticket.allocation.value == id.value) work->cancelled = true;
    for (auto& work : inflight_) if (work->request.ticket.allocation.value == id.value) work->cancelled = true;
    SetEvent(wake_);
}
void Executor::retain_previous(bool retain) {
    std::lock_guard lock(mutex_); check_locked(); retain_ = retain;
    if (!retain) previous_.clear();
    SetEvent(wake_);
}
void Executor::stop() {
    std::lock_guard join(join_mutex_);
    { std::lock_guard lock(mutex_); stopping_ = true; space_.notify_all(); SetEvent(wake_); }
    if (thread_.joinable()) thread_.join();
}
void Executor::finish(Work& work, c::CompletionStatus status, uint32_t error) {
    Completion out;
    out.result = {work.request.ticket.id, {}, work.fence, status, error};
    if (status == c::CompletionStatus::complete && work.request.ticket.kind == c::CompletionKind::readback) {
        out.result.bytes = work.request.output_blob; out.bytes = std::move(work.bytes);
    }
    notify_reply(work.reply, std::move(out));
    used_.payload -= work.output_charge;
    --requests_; space_.notify_all();
}
void Executor::collect(Backend& backend, uint64_t completed) {
    while (!frames_.empty() && frames_.front().sealed && frames_.front().fence && frames_.front().fence <= completed) {
        previous_.clear();
        if (retain_) previous_ = std::move(frames_.front().leases);
        frames_.pop_front(); space_.notify_all();
    }
    std::erase_if(charged_, [&](const Charged& item) {
        if (item.fence > completed || item.lease.use_count() != 1) return false;
        backend.reclaim(item.lease->id);
        used_.payload -= item.lease->charge.payload;
        used_.upload -= item.lease->charge.upload;
        used_.descriptors -= item.lease->charge.descriptors;
        return true;
    });
}
uint64_t Executor::submit(Backend& backend) {
#ifdef CORE_M6_DIAGNOSTICS
    auto start = Clock::now();
#endif
    auto fence = backend.submit();
    if (!fence) throw std::runtime_error("zero backend fence");
    std::lock_guard lock(mutex_);
    for (const auto& lease : batch_) for (auto& item : charged_) if (item.lease == lease) item.fence = fence;
    batch_.clear();
#ifdef CORE_M6_DIAGNOSTICS
    if (active_frame_) metrics_.frames.at(size_t(active_frame_ - 1)).submit_ms += elapsed(start);
#endif
    return fence;
}
void Executor::consume(Backend& backend) {
#ifdef CORE_M6_DIAGNOSTICS
    auto prepare_start = Clock::now();
#endif
    c::RingSlot slot;
    LeasePtr lease;
    {
        std::lock_guard lock(mutex_);
        if (head_ == tail_) return;
        auto i = head_ % c::ring_capacity;
        slot = slots_[i]; lease = std::move(leases_[i]); ++head_;
        // The frame reference already exists before releasing this slot to the producer.
        space_.notify_all();
        if (std::find(batch_.begin(), batch_.end(), lease) == batch_.end()) batch_.push_back(lease);
    }
#ifdef CORE_M6_DIAGNOSTICS
    auto start = Clock::now();
    double prepare_ms = elapsed(prepare_start);
    active_frame_ = header(slot).logical_frame_id;
#endif
    backend.record(slot, *lease);
    auto h = header(slot);
    consumed_ = h.sequence;
#ifdef CORE_M6_DIAGNOSTICS
    { std::lock_guard lock(mutex_);
      auto& f = metrics_.frames.at(size_t(h.logical_frame_id - 1));
      f.prepare_ms += prepare_ms; f.record_ms += elapsed(start); }
#endif
    if (h.kind == c::PacketKind::end_frame) {
        auto fence = submit(backend);
        std::lock_guard lock(mutex_);
        for (auto& frame : frames_) if (frame.id == h.logical_frame_id) { frame.fence = fence; break; }
    }
}
void Executor::run(std::function<std::unique_ptr<Backend>()> factory) {
    try {
        // Scope guarantees backend API destruction occurs on M6, including exceptions.
        auto backend = factory();
        if (!backend) throw std::runtime_error("missing M6 backend");
        { std::lock_guard lock(mutex_); ready_ = true; space_.notify_all(); }
        for (;;) {
            auto completed = backend->completed();
#ifdef CORE_M6_DIAGNOSTICS
            auto gpu_times = backend->gpu_timings();
#endif
            std::shared_ptr<Work> work;
            {
                std::lock_guard lock(mutex_);
                if (stopping_) break;
#ifdef CORE_M6_DIAGNOSTICS
                for (auto gpu : gpu_times) if (gpu.logical_frame && gpu.logical_frame <= metrics_.frames.size()) {
                    auto& frame = metrics_.frames.at(size_t(gpu.logical_frame - 1));
                    frame.gpu_ms += gpu.milliseconds; frame.gpu_measured = true;
                }
#endif
                for (auto& pending : inflight_) {
                    if (pending->fence > completed) continue;
                    bool cancelled = pending->cancelled;
                    if (!cancelled && pending->request.ticket.kind == c::CompletionKind::readback) {
                        pending->bytes = backend->readback_result(pending->request.ticket);
                        if (pending->bytes.size() != pending->request.ticket.byte_length) throw std::runtime_error("short owned readback");
                    } else if (pending->request.ticket.kind == c::CompletionKind::readback) {
                        backend->readback_result(pending->request.ticket); // Retire GPU storage even on cancellation.
                    }
                    finish(*pending, cancelled ? c::CompletionStatus::cancelled : c::CompletionStatus::complete, cancelled ? 2 : 0);
                    if (pending->request.ticket.kind == c::CompletionKind::shutdown) stopping_ = true;
                }
                std::erase_if(inflight_, [&](const auto& item) { return item->fence <= completed; });
                if (stopping_) break;
                collect(*backend, completed);
                if (!mailbox_.empty()) work = mailbox_.front();
            }
            if (work && consumed_ >= work->request.ticket.published_cutoff) {
                const auto& t = work->request.ticket;
#ifdef CORE_M6_DIAGNOSTICS
                auto start = Clock::now();
#endif
                if (t.kind == c::CompletionKind::readback) backend->readback(t, *work->request.lease);
                else backend->control(t, *work->request.lease);
#ifdef CORE_M6_DIAGNOSTICS
                double preparation_ms = elapsed(start);
#endif
                if (std::find(batch_.begin(), batch_.end(), work->request.lease) == batch_.end()) batch_.push_back(work->request.lease);
                work->fence = submit(*backend);
                {
                    std::lock_guard lock(mutex_);
#ifdef CORE_M6_DIAGNOSTICS
                    if (active_frame_) {
                        auto& f = metrics_.frames.at(size_t(active_frame_ - 1));
                        f.mailbox_wait_ms += std::chrono::duration<double, std::milli>(start - work->entered).count();
                        f.prepare_ms += preparation_ms;
                    }
#endif
                    mailbox_.pop_front(); inflight_.push_back(work);
                }
                continue;
            }
            bool has_packet;
            { std::lock_guard lock(mutex_); has_packet = head_ != tail_; }
            if (has_packet) { consume(*backend); continue; }
            // Submit an unsealed partial batch so full rings and worker completion cannot require EndFrame.
            if (!batch_.empty()) { submit(*backend); continue; }
            HANDLE events[2] = {wake_, backend->event(completed)};
            DWORD count = events[1] ? 2 : 1;
#ifdef CORE_M6_DIAGNOSTICS
            auto wait_start = Clock::now();
#endif
            auto status = WaitForMultipleObjects(count, events, FALSE, INFINITE);
#ifdef CORE_M6_DIAGNOSTICS
            { std::lock_guard lock(mutex_);
              if (active_frame_) metrics_.frames.at(size_t(active_frame_ - 1)).wait_ms += elapsed(wait_start); }
#endif
            if (status < WAIT_OBJECT_0 || status >= WAIT_OBJECT_0 + count) throw std::runtime_error("M6 event wait failed");
        }
    } catch (...) {
        std::lock_guard lock(mutex_); fail_locked(std::current_exception());
    }
    std::lock_guard lock(mutex_);
    for (auto& work : mailbox_) finish(*work, c::CompletionStatus::failed, 1);
    for (auto& work : inflight_) finish(*work, c::CompletionStatus::failed, 1);
    mailbox_.clear(); inflight_.clear(); batch_.clear(); frames_.clear(); previous_.clear();
    for (auto& lease : leases_) lease.reset();
    charged_.clear(); used_ = {}; ready_ = true; stopping_ = true; space_.notify_all();
}
#ifdef CORE_M6_DIAGNOSTICS
Metrics Executor::metrics() const { std::lock_guard lock(mutex_); return metrics_; }
void Executor::producer_timing(uint64_t frame, ProducerTiming timing) {
    std::lock_guard lock(mutex_);
    if (!frame || frame > metrics_.frames.size()) throw std::invalid_argument("unpublished timing frame");
    metrics_.frames.at(size_t(frame - 1)).producer = std::move(timing);
}
#endif
}
