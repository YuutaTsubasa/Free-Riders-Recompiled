// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/commands.h"
#include <future>
#include <thread>
#include <chrono>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
using namespace core::live;
using namespace std::chrono_literals;
static Command take(Queue& queue) {
    Command command;
    while (!queue.pop(command)) CHECK(WaitForSingleObject(queue.event(), 5000) == WAIT_OBJECT_0);
    return command;
}
int main() {
    {
        RecordingArena arena;auto* first=static_cast<std::byte*>(arena.allocate(RecordingArena::capacity));first[0]=std::byte{0x12};
        const auto size=3*RecordingArena::capacity;auto* burst=static_cast<std::byte*>(arena.allocate(size));
        burst[0]=std::byte{0x34};burst[size-1]=std::byte{0x56};
        arena.allocate(24);CHECK(first[0]==std::byte{0x12} && burst[0]==std::byte{0x34} && burst[size-1]==std::byte{0x56});
        CHECK(arena.spills.size()==2 && arena.used==RecordingArena::capacity);
    }
    // Wrap and full-queue blocking while preserving every command and its payload.
    {
        Queue queue(3);
        auto consumer = std::async(std::launch::async, [&] {
            for (uint64_t i = 1; i <= 20000; ++i) {
                auto command = take(queue);
                CHECK(command.type == Op::clear && command.e == i && command.a == uint32_t(i));
            }
            CHECK(take(queue).type == Op::shutdown);
        });
        for (uint64_t i = 1; i <= 20000; ++i) queue.push({Op::clear, 0, 0, uint32_t(i), 0, 0, i});
        queue.close(); consumer.get();
    }
    // Queued frames retain their own interpolation decision after a producer rate change.
    {
        Queue queue(8);
        constexpr unsigned rates[]={1,2,1,3,4,1};
        for (unsigned i=0;i<6;++i) queue.end_frame(i+1,880,720,15,0,rates[i]);
        for (unsigned i=0;i<6;++i) {
            const auto frame=take(queue);
            CHECK(frame.type==Op::end_frame && frame.e==i+1);
            CHECK((frame.flags&15)==15);
            CHECK(bool(frame.flags&16)==(rates[i]>1));
        }
    }
    // Exactly two frames may be submitted; dequeue alone cannot recycle the first arena.
    {
        Queue queue(8);
        queue.end_frame(1); CHECK(take(queue).e == 1);
        std::promise<void> entered;
        auto second = std::async(std::launch::async, [&] { entered.set_value(); return queue.end_frame(2, 880, 720); });
        entered.get_future().get();
        auto frame = take(queue);
        CHECK(frame.type == Op::end_frame && frame.e == 2 && frame.a == 880 && frame.b == 720);
        CHECK(second.wait_for(20ms) == std::future_status::timeout);
        queue.complete(1); CHECK(second.wait_for(5s) == std::future_status::ready); second.get();
        auto third = std::async(std::launch::async, [&] { queue.end_frame(3); });
        CHECK(take(queue).e == 3);
        CHECK(third.wait_for(20ms) == std::future_status::timeout);
        queue.complete(2); third.get(); queue.close();
    }
    // Undrawn race updates leave gaps in the numbers: the wait is for the frame handed over before, which will complete.
    {
        Queue queue(8);
        queue.end_frame(1, 0, 0, 0, 0); CHECK(take(queue).e == 1);
        queue.end_frame(2, 0, 0, 0, 1 - 1); CHECK(take(queue).e == 2);
        auto after_gap = std::async(std::launch::async, [&] { queue.end_frame(5, 0, 0, 2, 2); });
        auto frame = take(queue); CHECK(frame.e == 5 && frame.flags == 2);
        CHECK(after_gap.wait_for(20ms) == std::future_status::timeout);
        queue.complete(2); CHECK(after_gap.wait_for(5s) == std::future_status::ready); after_gap.get();
        auto next = std::async(std::launch::async, [&] { queue.end_frame(9, 0, 0, 0, 5); });
        CHECK(take(queue).e == 9);
        CHECK(next.wait_for(20ms) == std::future_status::timeout);
        queue.complete(5); next.get(); queue.close();
    }
    // Shutdown and failure unblock both kinds of producer wait.
    for (bool failure : {false, true}) {
        Queue queue(1); queue.push({Op::resize});
        auto producer = std::async(std::launch::async, [&] {
            try { queue.push({Op::clear}); } catch (const std::runtime_error&) { return true; }
            return false;
        });
        auto waiter = std::async(std::launch::async, [&] {
            try { queue.wait_frame(2); } catch (const std::runtime_error&) { return true; }
            return false;
        });
        CHECK(producer.wait_for(20ms) == std::future_status::timeout);
        CHECK(waiter.wait_for(20ms) == std::future_status::timeout);
        queue.close(failure ? std::make_exception_ptr(std::runtime_error("test failure")) : std::exception_ptr{});
        CHECK(producer.get()); CHECK(waiter.get());
        CHECK(take(queue).type == Op::resize); CHECK(take(queue).type == Op::shutdown);
        bool threw = false;
        try { queue.rethrow(); } catch (const std::runtime_error&) { threw = true; }
        CHECK(threw == failure);
    }
}
