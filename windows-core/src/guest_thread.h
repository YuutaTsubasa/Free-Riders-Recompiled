#pragma once
#include "guest_memory.h"
#include <exception>
#include <functional>
#include <thread>
#include <utility>

namespace core { class GuestDevice; class GuestFiles; }
namespace core { void retain_guest_thread(); size_t report_guest_threads(); }
struct GuestThreadState {
    GuestMemory* memory = nullptr;
    core::GuestDevice* device = nullptr;
    core::GuestFiles* files = nullptr;
    ReservationTable::Token reservation;
    uint32_t pc = 0;
    uint32_t thread_object = 0;
    uint32_t tls_bank = 0;
    const char* last_import = "none";
};
inline thread_local GuestThreadState* guest_thread = nullptr;

class GuestThread {
public:
    template<class F> GuestThread(GuestMemory& memory, F&& entry) {
        state_.memory = &memory;
        host_ = std::thread([this, task = std::forward<F>(entry)]() mutable {
            guest_thread = &state_;
            try { core::retain_guest_thread(); task(); } catch (...) { failure_ = std::current_exception(); }
            guest_thread = nullptr;
        });
    }
    ~GuestThread() { if (host_.joinable()) host_.join(); }
    void join() { host_.join(); if (failure_) std::rethrow_exception(failure_); }
    const GuestThreadState& state() const { return state_; }
private:
    GuestThreadState state_;
    std::thread host_;
    std::exception_ptr failure_;
};
