// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/m6/d3d12_backend.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <future>
#include <iostream>
#include <map>
#include <numeric>

using namespace core::m6;
using namespace std::chrono_literals;
template<class T> concept HasMetrics = requires(T& value) { value.metrics(); };
#ifdef CORE_M6_DIAGNOSTICS
static_assert(HasMetrics<Executor>);
#else
static_assert(!HasMetrics<Executor>);
#endif
static void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
template<class F> static void rejects(F f) {
    bool rejected = false; try { f(); } catch (const std::exception&) { rejected = true; }
    require(rejected, "expected explicit rejection");
}
template<class T> static T ready(std::future<T>& f) {
    if (f.wait_for(10s) != std::future_status::ready) { std::cerr << "test timed out\n"; std::abort(); }
    return f.get();
}
struct Event {
    HANDLE handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Event() { require(handle != nullptr, "test event"); }
    ~Event() { CloseHandle(handle); }
    void set() { SetEvent(handle); }
    void wait() { require(WaitForSingleObject(handle, 10000) == WAIT_OBJECT_0, "test event timeout"); }
};
struct Fixture : Lease {
    std::map<uint64_t, std::vector<std::byte>> blocks;
    std::map<uint64_t, c::CompletionTicket> tickets;
    explicit Fixture(uint64_t id = 1, Bytes bytes = {1 << 20, 1 << 20, 4096}) : Lease(id, bytes) {}
    template<class T> void put(T value, uint64_t id, c::BlockKind kind, std::span<const std::byte> tail = {}) {
        value.header = {id, kind, c::block_schema, sizeof(T) + tail.size(), sizeof(T), 0};
        std::vector<std::byte> bytes(sizeof(T) + tail.size());
        std::memcpy(bytes.data(), &value, sizeof(T));
        if (!tail.empty()) std::memcpy(bytes.data() + sizeof(T), tail.data(), tail.size());
        require(blocks.emplace(id, std::move(bytes)).second, "fixture duplicate ID");
    }
    void bytes(uint64_t id, std::span<const std::byte> data) {
        c::ByteBlob b{};
        if (!data.empty()) b.bytes = {sizeof(b), uint32_t(data.size()), 1, uint32_t(data.size())};
        // Native blobs leave wire-only hashes zero.
        put(b, id, c::BlockKind::byte_blob, data);
    }
    std::span<const std::byte> block(uint64_t id, c::BlockKind kind) const override {
        auto it = blocks.find(id);
        if (it == blocks.end()) throw std::runtime_error("fixture missing definition");
        c::BlockHeader h; std::memcpy(&h, it->second.data(), sizeof(h));
        if (h.kind != kind) throw std::runtime_error("fixture wrong kind");
        return it->second;
    }
    c::CompletionTicket ticket(c::CompletionTicketId id) const override { return tickets.at(id.value); }
};
static c::RingSlot packet(uint64_t sequence, uint64_t frame = 1, c::PacketKind kind = c::PacketKind::upload, uint64_t lease = 1) {
    c::RingSlot p{};
    c::PacketHeader h{frame, sequence, kind, 0, 0, 0}; std::memcpy(&p, &h, sizeof(h));
    std::memcpy(reinterpret_cast<std::byte*>(&p) + (kind == c::PacketKind::draw ? 120 : 56), &lease, sizeof(lease));
    return p;
}
static Request flush(uint64_t id, uint64_t cutoff, LeasePtr lease, c::CompletionKind kind = c::CompletionKind::flush) {
    Request r{}; r.ticket.id = {id}; r.ticket.kind = kind;
    r.ticket.published_cutoff = cutoff; r.ticket.producer_dependency = cutoff; r.lease = std::move(lease);
    return r;
}
struct FakeState {
    std::mutex mutex;
    std::vector<uint64_t> sequences, submitted_at, reclaimed;
    std::atomic<uint64_t> completed{0}, submissions{0};
    std::atomic<bool> automatic{true}, fail{false};
    std::atomic<bool> complete_at_arm{false};
    Event gpu, entered, record_gate, constructed, destroyed, submitted_event;
    bool gate = false;
    std::thread::id thread;
    void advance(uint64_t value) { completed.store(value); gpu.set(); }
};
struct Fake final : Backend {
    std::shared_ptr<FakeState> s;
    uint64_t last = 0;
    explicit Fake(std::shared_ptr<FakeState> state) : s(std::move(state)) { s->thread = std::this_thread::get_id(); s->constructed.set(); }
    ~Fake() override { require(std::this_thread::get_id() == s->thread, "M6 destruction thread"); s->destroyed.set(); }
    void owner() { require(std::this_thread::get_id() == s->thread, "M6 API thread"); }
    void record(const c::RingSlot& p, const Lease&) override {
        owner(); s->entered.set(); if (s->gate) s->record_gate.wait();
        if (s->fail) throw std::runtime_error("injected consumer failure");
        last = header(p).sequence;
        std::lock_guard lock(s->mutex); s->sequences.push_back(last);
    }
    uint64_t submit() override {
        owner(); auto f = ++s->submissions;
        { std::lock_guard lock(s->mutex); s->submitted_at.push_back(last); }
        if (s->automatic) s->advance(f);
        s->submitted_event.set(); return f;
    }
    uint64_t completed() override { owner(); return s->completed; }
    HANDLE event(uint64_t observed) override {
        owner(); ResetEvent(s->gpu.handle);
        if (observed >= s->submissions) return nullptr;
        if (s->complete_at_arm.exchange(false)) s->advance(s->submissions);
        if (s->completed.load() != observed) s->gpu.set();
        return s->gpu.handle;
    }
    void readback(const c::CompletionTicket&, const Lease&) override { owner(); }
    std::vector<std::byte> readback_result(const c::CompletionTicket& t) override {
        owner(); std::vector<std::byte> bytes(size_t(t.byte_length));
        for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = std::byte((t.byte_offset + i) & 255);
        return bytes;
    }
    void control(const c::CompletionTicket&, const Lease&) override { owner(); }
    void reclaim(uint64_t id) override { owner(); std::lock_guard lock(s->mutex); s->reclaimed.push_back(id); }
};
static auto factory(const std::shared_ptr<FakeState>& s) { return [s] { return std::make_unique<Fake>(s); }; }
static void ring_order() {
    auto s = std::make_shared<FakeState>();
    auto e = std::make_unique<Executor>(factory(s)); auto lease = std::make_shared<Fixture>();
    for (uint64_t i = 1; i <= 32768; ++i) {
        // All seven A1 slot alternatives traverse the transport unchanged; Fake is a transport oracle.
        auto kind = c::PacketKind((i - 1) % 7 + 1);
        auto p = packet(i, (i - 1) / 7 + 1, kind);
        // Put EndFrame last in each synthetic transport-only group.
        if (kind == c::PacketKind::end_frame) p = packet(i, (i - 1) / 7 + 1, c::PacketKind::release);
        if (i % 7 == 0) p = packet(i, (i - 1) / 7 + 1, c::PacketKind::end_frame);
        e->publish(p, lease);
    }
    auto reply = e->request(flush(1, e->published_cutoff(), lease))->wait();
    require(reply.result.status == c::CompletionStatus::complete, "ring flush");
    e->stop();
    require(s->sequences.size() == 32768, "ring lost packet");
    for (size_t i = 0; i < s->sequences.size(); ++i) require(s->sequences[i] == i + 1, "ring reordered");
    require(s->thread != std::this_thread::get_id(), "factory must run on M6");
    rejects([&] { e->publish(packet(32769), lease); });
}
static void second_producer_and_invalid() {
    Fixture layout;
    c::SurfaceView view{}; view.header_source_address = 0x90000200; view.header_present = 1; view.header_bytes = {2};
    layout.put(view, 1, c::BlockKind::surface_view);
    require(definition<c::SurfaceView>(layout, 1, c::BlockKind::surface_view).header_bytes.value == 2, "current schema view prefix");
    for (uint32_t old : {1u, 2u, 3u}) {
        c::BlockHeader h{1, c::BlockKind::surface_view, old, sizeof(view), sizeof(view), 0};
        std::memcpy(layout.blocks.at(1).data(), &h, sizeof(h));
        rejects([&] { definition<c::SurfaceView>(layout, 1, c::BlockKind::surface_view); });
    }
    Fixture native_blobs;
    const std::byte source[]{std::byte{0x12},std::byte{0x34}};
    native_blobs.bytes(1,source); native_blobs.bytes(2,{});
    require(definition<c::ByteBlob>(native_blobs,1,c::BlockKind::byte_blob).content_hash==0,"native blob hash is zero");
    require(definition<c::ByteBlob>(native_blobs,2,c::BlockKind::byte_blob).content_hash==0,"empty native blob hash is zero");
    require(std::equal(blob(native_blobs,{1}).begin(),blob(native_blobs,{1}).end(),std::begin(source),std::end(source)),"native zero-hash blob retains owned bytes");
    require(blob(native_blobs,{2}).empty(),"empty native zero-hash blob readable");
    auto s = std::make_shared<FakeState>(); auto e = std::make_unique<Executor>(factory(s));
    auto lease = std::make_shared<Fixture>();
    auto other = std::async(std::launch::async, [&] { rejects([&] { e->publish(packet(1), lease); }); }); ready(other);
    rejects([&] { e->publish(packet(2), lease); });
    rejects([&] { e->request(flush(1, 1, lease)); });
    auto bad = packet(1); bad.upload.reserved[2] = 1; rejects([&] { e->publish(bad, lease); });
    e->publish(packet(1), lease);
    e->request(flush(1, 1, lease))->wait();
#ifdef CORE_M6_DIAGNOSTICS
    ProducerTiming timing{}; timing.game_wall_ms = 7; timing.game_cpu_ms = 6;
    timing.capture_main_ms = 1; timing.writer_copy_main_ms = .25;
    timing.worker_snapshots.push_back({42, 4096, .5});
    e->producer_timing(1, timing);
    auto recorded = e->metrics().frames.at(0).producer;
    require(recorded && recorded->game_wall_ms == 7 && recorded->worker_snapshots.at(0).host_thread == 42,
            "producer logical-frame boundary and worker source must survive handoff");
#endif
    s->automatic = false;
    auto pending = e->request(flush(2, 1, lease));
    rejects([&] { e->request(flush(2, 1, lease)); });
    s->advance(UINT64_MAX - 1); require(pending->wait().result.status == c::CompletionStatus::complete, "duplicate admission guard");
}
static void full_worker_mailbox() {
    auto s = std::make_shared<FakeState>(); s->gate = true;
    auto e = std::make_unique<Executor>(factory(s)); auto lease = std::make_shared<Fixture>();
    e->publish(packet(1), lease); s->entered.wait();
    for (uint64_t i = 2; i <= c::ring_capacity + 1; ++i) e->publish(packet(i), lease);
    auto worker = std::async(std::launch::async, [&] {
        auto r = e->request(flush(1, e->published_cutoff(), lease));
        s->record_gate.set();
        return r->wait();
    });
    // Owner now waits for worker while worker waits for M6, with no EndFrame and a full ring.
    auto result = ready(worker);
    require(result.result.status == c::CompletionStatus::complete, "full ring independent mailbox progress");
    require(s->submitted_at.back() == c::ring_capacity + 1, "completion submitted before cutoff");
#ifdef CORE_M6_DIAGNOSTICS
    require(e->metrics().occupancy_high == c::ring_capacity, "full ring exercised");
#endif
}
static void budgets() {
    for (int dimension = 0; dimension < 3; ++dimension) {
        auto s = std::make_shared<FakeState>();
        Executor::Limits limits; limits.bytes = {8, 8, 8};
        auto e = std::make_unique<Executor>(factory(s), limits);
        e->publish(packet(1), std::make_shared<Fixture>(1, Bytes{8, 8, 8}));
        Bytes charge{};
        if (dimension == 0) charge.payload = 1;
        if (dimension == 1) charge.upload = 1;
        if (dimension == 2) charge.descriptors = 1;
        rejects([&] { e->publish(packet(2, 1, c::PacketKind::upload, 2), std::make_shared<Fixture>(2, charge)); });
        rejects([&] { e->request(flush(1, 1, std::make_shared<Fixture>(3, Bytes{}))); });
    }
}
static void frame_reclamation() {
    auto s = std::make_shared<FakeState>(); s->automatic = false;
    auto e = std::make_unique<Executor>(factory(s));
    auto one = std::make_shared<Fixture>(1); std::weak_ptr<const Lease> weak = one;
    e->publish(packet(1, 1, c::PacketKind::end_frame), one); one.reset();
    s->submitted_event.wait();
    require(!weak.expired(), "slot consumption cannot free payload before fence");
    auto worker = std::async(std::launch::async, [&] {
        auto lease = std::make_shared<Fixture>(9);
        auto reply = e->request(flush(1, 1, lease));
        s->advance(UINT64_MAX - 1);
        return reply->wait();
    });
    require(ready(worker).result.status == c::CompletionStatus::complete, "advance fence");
    require(!weak.expired(), "retained frame cannot free payload after fence");
    e->retain_previous(false);
    auto reply = e->request(flush(2, 1, std::make_shared<Fixture>(10)))->wait();
    require(reply.result.status == c::CompletionStatus::complete, "release retain barrier");
    // The next mailbox round guarantees collection has observed the released reference.
    e->request(flush(3, 1, std::make_shared<Fixture>(11)))->wait();
    require(weak.expired(), "fence plus reference release must reclaim payload");
    { std::lock_guard lock(s->mutex);
      require(std::find(s->reclaimed.begin(), s->reclaimed.end(), 1) != s->reclaimed.end(), "backend reclamation"); }
}
static void two_frames() {
    auto s = std::make_shared<FakeState>(); s->automatic = false;
    Event filled, release;
    auto owner = std::async(std::launch::async, [&] {
        auto e = std::make_unique<Executor>(factory(s)); auto lease = std::make_shared<Fixture>();
        e->publish(packet(1, 1, c::PacketKind::end_frame), lease);
        e->publish(packet(2, 2, c::PacketKind::end_frame), lease); filled.set();
        e->publish(packet(3, 3, c::PacketKind::end_frame), lease);
        release.set(); e->stop();
    });
    filled.wait();
    require(WaitForSingleObject(release.handle, 30) == WAIT_TIMEOUT, "third frame must await GPU credit");
    s->advance(UINT64_MAX - 1); release.wait(); ready(owner);
}
static void completion_and_cancel() {
    auto s = std::make_shared<FakeState>(); s->automatic = false;
    auto e = std::make_unique<Executor>(factory(s)); auto lease = std::make_shared<Fixture>();
    Request r = flush(1, 0, lease, c::CompletionKind::readback);
    r.ticket.version = {10}; r.ticket.allocation = {20}; r.ticket.byte_offset = 5; r.ticket.byte_length = 17; r.output_blob = {100};
    auto reply = e->request(r); s->submitted_event.wait(); e->cancel({20}); s->advance(UINT64_MAX - 1);
    auto out = reply->wait(); require(out.result.status == c::CompletionStatus::cancelled && out.bytes.empty() && !out.result.bytes.value, "free/reuse cancellation");
    r.ticket.id = {2}; r.ticket.allocation = {21}; r.output_blob = {101};
    out = e->request(r)->wait();
    require(out.result.status == c::CompletionStatus::complete && out.bytes.size() == 17 && out.result.bytes.value == 101, "owned readback result");
    for (size_t i = 0; i < out.bytes.size(); ++i) require(out.bytes[i] == std::byte(5 + i), "readback range");
    auto callback = flush(3, 0, lease, c::CompletionKind::callback);
    callback.ticket.callback_type = 7; callback.ticket.callback_pc = 0x80001234; callback.ticket.callback_context = 42;
    require(e->request(callback)->wait().result.status == c::CompletionStatus::complete, "callback notification only");
    auto high = e->request(flush(100, 0, lease));
    auto low = e->request(flush(99, 0, lease));
    require(high->wait().result.status == c::CompletionStatus::complete && low->wait().result.status == c::CompletionStatus::complete,
            "independent worker publication need not follow ticket allocation order");
}
static void mailbox_bound_and_shutdown() {
    auto s = std::make_shared<FakeState>(); s->automatic = false;
    Executor::Limits limits; limits.mailbox = 1;
    auto e = std::make_unique<Executor>(factory(s), limits); auto lease = std::make_shared<Fixture>();
    auto first = e->request(flush(1, 0, lease)); s->submitted_event.wait();
    Event entered;
    auto waiter = std::async(std::launch::async, [&] { entered.set(); rejects([&] { e->request(flush(2, 0, lease)); }); });
    entered.wait(); require(waiter.wait_for(30ms) == std::future_status::timeout, "mailbox bound must block");
    e->stop(); ready(waiter);
    require(first->wait().result.status == c::CompletionStatus::failed, "shutdown resolves outstanding ticket");
    auto empty = std::make_unique<Executor>(factory(std::make_shared<FakeState>()));
    require(empty->request(flush(1, 0, lease, c::CompletionKind::shutdown))->wait().result.status == c::CompletionStatus::complete,
            "ordered shutdown ticket");
    rejects([&] { empty->request(flush(2, 0, lease)); });
    empty->stop();
}
static void mailbox_failure_wakeups() {
    for (bool capacity : {false, true}) {
        auto s = std::make_shared<FakeState>(); s->gate = true;
        Executor::Limits limits; limits.mailbox = 1;
        auto e = std::make_unique<Executor>(factory(s), limits); auto lease = std::make_shared<Fixture>();
        e->publish(packet(1), lease); s->entered.wait();
        auto first = e->request(flush(1, 1, lease));
        Event entered;
        auto blocked = std::async(std::launch::async, [&] {
            entered.set(); rejects([&] { e->request(flush(2, 1, lease)); });
        });
        entered.wait(); require(blocked.wait_for(30ms) == std::future_status::timeout, "full mailbox error scenario");
        if (capacity) rejects([&] { e->publish(packet(2, 1, c::PacketKind::upload, 2),
                                              std::make_shared<Fixture>(2, Bytes{UINT64_MAX, 0, 0})); });
        else s->fail = true;
        s->record_gate.set(); ready(blocked);
        require(first->wait().result.status == c::CompletionStatus::failed, "failure wakes ticket and mailbox admission");
    }
}
static void blocked_producer(bool failure, bool capacity) {
    auto s = std::make_shared<FakeState>(); s->gate = true;
    Event full, installed, rejected; std::atomic<Executor*> pointer{nullptr};
    auto owner = std::async(std::launch::async, [&] {
        auto e = std::make_unique<Executor>(factory(s)); pointer = e.get(); installed.set();
        auto lease = std::make_shared<Fixture>();
        e->publish(packet(1), lease); s->entered.wait();
        for (uint64_t i = 2; i <= c::ring_capacity + 1; ++i) e->publish(packet(i), lease);
        full.set(); rejects([&] { e->publish(packet(c::ring_capacity + 2), lease); });
        rejected.set();
        e->stop(); pointer = nullptr;
    });
    installed.wait(); full.wait();
    if (capacity) {
        auto over = std::make_shared<Fixture>(2, Bytes{UINT64_MAX, 0, 0});
        rejects([&] { pointer.load()->request(flush(1, c::ring_capacity + 1, over)); });
    } else if (failure) s->fail = true;
    else {
        auto unblocking = std::async(std::launch::async, [&] { rejected.wait(); s->record_gate.set(); });
        pointer.load()->stop(); ready(unblocking); ready(owner); return;
    }
    s->record_gate.set(); ready(owner);
}
static void failure_and_wakeups() {
    blocked_producer(true, false); blocked_producer(false, true); blocked_producer(false, false);
    rejects([] { auto e = std::make_unique<Executor>([]() -> std::unique_ptr<Backend> { throw std::runtime_error("create failed"); }); });
    {
        auto s = std::make_shared<FakeState>(); s->automatic = false; s->complete_at_arm = true;
        auto e = std::make_unique<Executor>(factory(s));
        auto result = e->request(flush(1, 0, std::make_shared<Fixture>()))->wait();
        require(result.result.status == c::CompletionStatus::complete, "GPU completion between query and event arm");
    }
    for (int i = 0; i < 100; ++i) {
        auto e = std::make_unique<Executor>(factory(std::make_shared<FakeState>())); auto lease = std::make_shared<Fixture>();
        for (uint64_t j = 1; j <= 8; ++j) {
            e->publish(packet(j), lease); require(e->request(flush(j, j, lease))->wait().result.status == c::CompletionStatus::complete, "empty/wake race");
        }
    }
}

// Legal A1 blocks for the supported synthetic raw upload and full-surface clear profile.
static std::shared_ptr<Fixture> gpu_fixture() {
    auto f = std::make_shared<Fixture>();
    c::Allocation a{}; a.generation = 1; a.byte_length = 64; a.storage = c::StorageKind::host_default;
    f->put(a, 1, c::BlockKind::allocation);
    c::Resource resource{}; resource.allocation = {1}; resource.kind = c::ResourceKind::vertex_buffer;
    f->put(resource, 2, c::BlockKind::resource);
    std::vector<std::byte> bytes(64); for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = std::byte(i * 3);
    f->bytes(3, bytes);
    c::ResourceVersion v{}; v.resource = {2}; v.version = 1; v.bytes = {3}; v.byte_length = 64; v.origin = c::ContentOrigin::cpu_snapshot;
    f->put(v, 4, c::BlockKind::resource_version);
    c::UploadRecipe u{}; u.destination = {4}; u.bytes = {3}; u.byte_length = 64;
    f->put(u, 5, c::BlockKind::upload_recipe);
    a.byte_length = 16 * 8 * 4; f->put(a, 6, c::BlockKind::allocation);
    resource.allocation = {6}; resource.kind = c::ResourceKind::color_surface; f->put(resource, 7, c::BlockKind::resource);
    v = {}; v.resource = {7}; v.version = 1; v.byte_length = a.byte_length; v.producer_sequence = 2; v.origin = c::ContentOrigin::gpu_write;
    f->put(v, 8, c::BlockKind::resource_version);
    c::SurfaceView view{}; view.storage = {6}; view.byte_length = a.byte_length;
    view.extent = {16, 8, 1, 1}; view.pitch = 64; view.aspects = 1; f->put(view, 9, c::BlockKind::surface_view);
    c::TargetBinding target{0, 1, {}, {8}, {9}};
    c::TargetSet targets{}; targets.targets = {sizeof(targets), 1, sizeof(target), sizeof(target)};
    f->put(targets, 10, c::BlockKind::target_set, std::as_bytes(std::span(&target, 1)));
    c::ClearPayload clear{}; clear.targets = {10}; clear.flags = 1; clear.color = 0xFF336699;
    clear.viewport_words[2] = std::bit_cast<uint32_t>(16.f); clear.viewport_words[3] = std::bit_cast<uint32_t>(8.f);
    clear.viewport_words[5] = std::bit_cast<uint32_t>(1.f); f->put(clear, 11, c::BlockKind::clear_payload);
    c::FrameInfo frame{}; frame.extent_epoch = 1; frame.guest = frame.internal = {16, 8, 1, 1};
    frame.window = {0, 0, 1, 1}; frame.timing_policy = 1; frame.simulation_rate_num = 30; frame.simulation_rate_den = 1;
    frame.presentation_rate_num = 60; frame.presentation_rate_den = 1; frame.color_space = 1;
    f->put(frame, 12, c::BlockKind::frame_info);
    std::vector<std::byte> control(31 * 4); f->bytes(13, control);
    c::ReadbackRecipe recipe{}; recipe.source = {4}; recipe.byte_offset = 7; recipe.byte_length = 21;
    f->put(recipe, 14, c::BlockKind::readback_recipe);
    c::CompletionTicket ticket{}; ticket.id = {2}; ticket.version = {4}; ticket.allocation = {1};
    ticket.byte_offset = 7; ticket.byte_length = 21; ticket.published_cutoff = ticket.producer_dependency = 2;
    ticket.kind = c::CompletionKind::readback; f->tickets.emplace(2, ticket);
    return f;
}
static void gpu(bool warp) {
    auto e = std::make_unique<Executor>([=] { return make_d3d12_backend(warp); }); auto f = gpu_fixture();
    auto create = flush(1, 0, f, c::CompletionKind::device_create); create.ticket.control_payload = {13};
    require(e->request(create)->wait().result.status == c::CompletionStatus::complete, "device create ticket");
    auto p = packet(1); p.upload.version_id = {4}; p.upload.recipe_id = {5}; p.upload.bytes_id = {3}; e->publish(p, f);
    p = packet(2, 1, c::PacketKind::clear); p.clear.target_set_id = {10}; p.clear.payload_id = {11}; e->publish(p, f);
    auto r = flush(2, 2, f, c::CompletionKind::readback);
    r.ticket.version = {4}; r.ticket.allocation = {1}; r.ticket.byte_offset = 7; r.ticket.byte_length = 21; r.output_blob = {20};
    auto out = e->request(r)->wait(); require(out.result.status == c::CompletionStatus::complete, "GPU buffer readback");
    require(out.bytes.size() == 21, "GPU byte count");
    for (size_t i = 0; i < out.bytes.size(); ++i) require(out.bytes[i] == std::byte((i + 7) * 3), "GPU upload/readback mismatch");
    r.ticket.id = {3}; r.ticket.version = {8}; r.ticket.allocation = {6}; r.ticket.byte_offset = 0; r.ticket.byte_length = 16 * 8 * 4; r.output_blob = {21};
    out = e->request(r)->wait(); require(out.result.status == c::CompletionStatus::complete, "GPU image readback");
    for (size_t i = 0; i < out.bytes.size(); i += 4) {
        require(out.bytes[i] == std::byte(0x33) && out.bytes[i + 1] == std::byte(0x66) &&
                out.bytes[i + 2] == std::byte(0x99) && out.bytes[i + 3] == std::byte(0xFF), "GPU clear/readback mismatch");
    }
    p = packet(3, 1, c::PacketKind::readback); p.readback.ticket_id = {2}; p.readback.recipe_id = {14}; e->publish(p, f);
    p = packet(4, 1, c::PacketKind::end_frame); p.end_frame.frame_info_id = {12}; p.end_frame.final_image = {8}; e->publish(p, f);
    create.ticket.id = {4}; create.ticket.kind = c::CompletionKind::device_reset;
    create.ticket.published_cutoff = create.ticket.producer_dependency = 4;
    require(e->request(create)->wait().result.status == c::CompletionStatus::complete, "device reset ticket");
#ifdef CORE_M6_DIAGNOSTICS
    auto measured = e->metrics().frames.at(0);
    require(measured.gpu_measured && std::isfinite(measured.gpu_ms) && measured.gpu_ms >= 0, "fenced GPU timestamps");
#endif
    e->retain_previous(false);
    auto invalid = packet(5, 2, c::PacketKind::draw); e->publish(invalid, f);
    bool failed = false;
    try { failed = e->request(flush(5, 5, f))->wait().result.status == c::CompletionStatus::failed; }
    catch (const std::runtime_error&) { failed = true; }
    require(failed, "unsupported operation cannot succeed");
    e->stop();
    auto limited = std::make_shared<Fixture>(1, Bytes{1024, 1 << 20, 65536});
    limited->blocks = f->blocks;
    auto bounded = std::make_unique<Executor>([=] { return make_d3d12_backend(warp); });
    p = packet(1); p.upload.version_id = {4}; p.upload.recipe_id = {5}; p.upload.bytes_id = {3}; bounded->publish(p, limited);
    failed = false;
    try { failed = bounded->request(flush(1, 1, limited))->wait().result.status == c::CompletionStatus::failed; }
    catch (const CapacityError&) { failed = true; }
    require(failed, "native committed allocation rounding must obey the byte budget");
}
#ifdef CORE_M6_DIAGNOSTICS
static void stats(const char* name, std::vector<double> values) {
    size_t longest = 0, run = 0;
    for (auto value : values) { run = value > 16.67 ? run + 1 : 0; longest = std::max(longest, run); }
    std::sort(values.begin(), values.end());
    auto p = [&](double fraction) { return values[size_t(std::ceil(fraction * values.size())) - 1]; };
    size_t late = 0;
    for (auto v : values) if (v > 16.67) ++late;
    std::cout << name << " mean=" << std::accumulate(values.begin(), values.end(), 0.0) / values.size()
              << " p50=" << p(.5) << " p95=" << p(.95) << " p99=" << p(.99) << " max=" << values.back()
              << " over16.67_fraction=" << double(late) / values.size() << " longest_overdue_run=" << longest << '\n';
}
static void benchmark() {
    auto s = std::make_shared<FakeState>(); auto e = std::make_unique<Executor>(factory(s)); auto lease = std::make_shared<Fixture>();
    std::vector<double> wall; uint64_t sequence = 0;
    for (uint64_t frame = 1; frame <= 2000; ++frame) {
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 360; ++i) e->publish(packet(++sequence, frame), lease);
        e->publish(packet(++sequence, frame, c::PacketKind::end_frame), lease);
        e->request(flush(frame, sequence, lease))->wait();
        wall.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    auto m = e->metrics();
    std::vector<double> handoff, pressure, mailbox, prepare, record, submit, wait;
    for (auto& f : m.frames) {
        handoff.push_back(f.handoff_ms); pressure.push_back(f.backpressure_ms); mailbox.push_back(f.mailbox_wait_ms);
        prepare.push_back(f.prepare_ms); record.push_back(f.record_ms); submit.push_back(f.submit_ms);
        wait.push_back(f.wait_ms);
    }
    // Keep the complete per-frame series so later analysis cannot discard slow frames.
    std::cout << "frame,wall_ms,handoff_ms,backpressure_ms,mailbox_ms,prepare_ms,record_ms,submit_ms,event_wait_ms\n";
    for (size_t i = 0; i < wall.size(); ++i)
        std::cout << i + 1 << ',' << wall[i] << ',' << handoff[i] << ',' << pressure[i] << ',' << mailbox[i]
                  << ',' << prepare[i] << ',' << record[i] << ',' << submit[i] << ',' << wait[i] << '\n';
    stats("synthetic_frame_wall_ms", wall); stats("handoff_ms", handoff); stats("backpressure_ms", pressure);
    stats("mailbox_wait_ms", mailbox); stats("m6_prepare_ms", prepare); stats("m6_record_ms", record); stats("m6_submit_ms", submit);
    stats("m6_event_wait_ms", wait);
    size_t longest = 0, run = 0;
    for (auto value : wall) { run = value > 16.67 ? run + 1 : 0; longest = std::max(longest, run); }
    std::cout << "longest_overdue_run=" << longest << " occupancy_high=" << m.occupancy_high << " mailbox_high=" << m.mailbox_high
              << " payload_high=" << m.bytes_high.payload << " upload_high=" << m.bytes_high.upload << " descriptors_high=" << m.bytes_high.descriptors << '\n';
    auto maximum = *std::max_element(handoff.begin(), handoff.end());
    std::cout << "handoff_1ms=" << (m.occupancy_high == c::ring_capacity ? "INVALID_SATURATED" : maximum <= 1 ? "PASS" : "FAIL") << " max_minus_0.5ms=" << maximum - .5
              << " no_saturation=" << (m.occupancy_high < c::ring_capacity) << '\n'
              << "game/capture/writer/GPU/present/pacing=unavailable; synthetic transport only; full-queue waits are correctness tests\n";
}
#endif
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--warp") gpu(true);
        else if (argc == 2 && std::string(argv[1]) == "--hardware") gpu(false);
#ifdef CORE_M6_DIAGNOSTICS
        else if (argc == 2 && std::string(argv[1]) == "--benchmark") benchmark();
#endif
        else if (argc == 1) {
            auto run = [](const char* name, auto test) {
                try { test(); std::cout << name << " passed\n"; }
                catch (const std::exception& e) { throw std::runtime_error(std::string(name) + ": " + e.what()); }
            };
            run("ring_order", ring_order); run("producer/validation", second_producer_and_invalid);
            run("full/worker/mailbox", full_worker_mailbox); run("budgets", budgets); run("reclamation", frame_reclamation);
            run("frame_credit", two_frames); run("completion/cancel", completion_and_cancel);
            run("mailbox/shutdown", mailbox_bound_and_shutdown); run("failure/wakeups", failure_and_wakeups);
            run("mailbox/failure/capacity", mailbox_failure_wakeups);
        } else throw std::runtime_error("usage: m6_test [--warp|--hardware|--benchmark (diagnostics)]");
        std::cout << "M6 checks passed\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
