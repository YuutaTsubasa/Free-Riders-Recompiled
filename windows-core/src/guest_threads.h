// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <memory>
class GuestMemory;
struct PPCContext;
namespace core {
class GuestDevice;
class GuestFiles;
void initialize_guest_threads(GuestMemory&, GuestDevice*, GuestFiles*, uint32_t raw_address,
    uint32_t raw_size, uint32_t data_size, uint32_t slots, uint32_t default_stack,
    void (*fatal)(const char*));
bool guest_workers_created();
[[noreturn]] void fail_native_worker(const char* reason);
// Borrowed access requires the guest handle to remain open for the entire operation.
void* guest_native_thread(uint32_t handle);
// Retain the record while a native wait/access is in progress; object lookups allow closed handles.
std::shared_ptr<void> retain_native_thread(uint32_t value, bool object=false);
bool close_guest_thread(PPCContext&);
void create_guest_thread(PPCContext&);
uint32_t start_guest_system_thread(PPCContext&, void (*body)(PPCContext&));
void resume_guest_thread(PPCContext&);
void suspend_guest_thread(PPCContext&);
void reference_thread(PPCContext&);
void terminate_guest_thread(PPCContext&);
void set_thread_priority(PPCContext&);
void query_thread_priority(PPCContext&);
void dereference_thread(PPCContext&);
void set_thread_affinity(PPCContext&);
bool valid_function(uint32_t address);
void retain_guest_thread_handle(void* handle);
void release_guest_thread_handle(void* handle);
void worker_event_signaled(uint32_t handle,uint32_t status);
void report_worker_trace(const char* reason);
void report_worker_timeouts(const char* boundary);
}
