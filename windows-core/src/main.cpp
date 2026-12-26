#include "logic_rate.h"
#include "logic_trace.h"
#include "runtime.h"
#include "live/dpi.h"
#include "guest_device.h"
#include "guest_files.h"
#include "guest_threads.h"
#include "guest_audio.h"
#include "diagnostics.h"
#include "host_scheduler.h"
#include "input_script.h"
#include "live/photo_mode.h"
#include "photo_ring.h"
#include "achievement_ui.h"
#include "boot_overlay.h"
#include "local_profile.h"
#ifdef CORE_PATCH_VARIANT
#include "patches/game_patches.h"
#endif
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

static core::NullBackend* headless_backend = nullptr;
#if CORE_CAPTURE_MODE
static core::capture::Capture* headless_capture = nullptr;
#endif
static std::mutex stop_mutex;
namespace core { void report_imports(); }
static void report_capture_summary() {
    if(headless_backend && headless_backend->renders())return;
    static std::atomic_flag reported=ATOMIC_FLAG_INIT;
    if(reported.test_and_set())return;
#if CORE_CAPTURE_MODE
#if CORE_CAPTURE_MODE >= 2 && defined(CORE_IMPORT_METRICS)
    if(headless_capture && headless_backend) {
        const auto [first,last]=headless_backend->capture_window();
        headless_capture->probe_window(first,last);
    }
#endif
    if(headless_capture){headless_capture->report_summary();return;}
#endif
    std::fprintf(stderr,"S2_SUMMARY frames=0 draws_captured=0 packets=0 failures=0 foreign_calls=0 skipped_frames=0 mode=%u\n",CORE_CAPTURE_MODE);
}
static void end_workers(unsigned code) {
#ifdef CORE_FUNC_CENSUS
    core::census::shutdown();
#endif
    const bool photo=core::live::photo::mode.active.exchange(false);
    if(const auto window=static_cast<HWND>(core::input_window.load())) {
        DWORD_PTR result=0;SendMessageTimeoutW(window,WM_CLOSE,0,0,SMTO_ABORTIFHUNG|SMTO_BLOCK,250,&result);
    }
    if(core::live::photo::mode.mouse.captured.exchange(false) || photo)ClipCursor(nullptr);
    report_capture_summary();
    core::flush_diagnostics();
    core::shutdown_host_scheduler();
    if (core::guest_workers_created()) {
        std::fflush(stderr);
        TerminateProcess(GetCurrentProcess(),code);
        std::abort();
    }
}
static void worker_stop(const char* reason) {
    if (headless_backend) headless_backend->freeze_statistics();
    std::lock_guard lock(stop_mutex);
    report_capture_summary();
    core::report_worker_trace("worker-stop");
    core::report_guest_threads(); core::report_imports();
    core::report_audio();
    if (headless_backend) headless_backend->report();
    core::diagnostic_log("BOOT stop=worker-failure reason=%s\n",reason);
    const std::string_view stop_reason=reason;
    end_workers(stop_reason=="measurement-complete" || stop_reason=="window-closed" ? 0 : 2);
    std::abort();
}
static std::vector<uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary);
    if (!file) throw std::runtime_error("cannot open local image: " + path.string());
    return {std::istreambuf_iterator<char>(file),{}};
}
static LONG WINAPI fault(EXCEPTION_POINTERS* exception) {
    if (headless_backend) headless_backend->freeze_statistics();
    std::lock_guard lock(stop_mutex);
    report_capture_summary();
    core::report_worker_trace("fault");
    core::report_guest_threads();
    core::report_imports();
    core::report_audio();
    if (headless_backend) headless_backend->report();
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user))
        core::diagnostic_log("BOOT fault_thread tid=%lu kernel_100ns=%llu user_100ns=%llu\n",GetCurrentThreadId(),
            (uint64_t(kernel.dwHighDateTime)<<32)|kernel.dwLowDateTime,
            (uint64_t(user.dwHighDateTime)<<32)|user.dwLowDateTime);
    const auto* state = guest_thread;
    const auto rva=reinterpret_cast<uintptr_t>(exception->ExceptionRecord->ExceptionAddress)-reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    core::diagnostic_log("BOOT fault_host_rva=0x%llX\n",static_cast<unsigned long long>(rva));
    CONTEXT frame=*exception->ContextRecord;
    for (unsigned i=0;i<16 && frame.Rip;++i) {
        core::diagnostic_log("BOOT fault_stack_rva[%u]=0x%llX\n",i,
            static_cast<unsigned long long>(frame.Rip-reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))));
        DWORD64 image_base=0;
        auto* entry=RtlLookupFunctionEntry(frame.Rip,&image_base,nullptr);
        if (!entry) break;
        void* handler_data=nullptr; DWORD64 establisher=0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER,image_base,frame.Rip,entry,&frame,&handler_data,&establisher,nullptr);
    }
    core::diagnostic_log("BOOT stop=host-exception code=0x%08lX pc=0x%08X last_import=%s\n",
        exception->ExceptionRecord->ExceptionCode,state ? state->pc : 0,state ? state->last_import : "none");
    std::fflush(stderr);
    if (exception->ExceptionRecord->NumberParameters>=2) {
        core::diagnostic_log("BOOT fault_access=%llu host_address=0x%llX\n",
            static_cast<unsigned long long>(exception->ExceptionRecord->ExceptionInformation[0]),
            static_cast<unsigned long long>(exception->ExceptionRecord->ExceptionInformation[1]));
        if (state && exception->ExceptionRecord->ExceptionInformation[1]>=reinterpret_cast<uintptr_t>(state->memory->base()) &&
            exception->ExceptionRecord->ExceptionInformation[1]-reinterpret_cast<uintptr_t>(state->memory->base())<GuestMemory::size)
            core::diagnostic_log("BOOT fault_guest_address=0x%08llX\n",static_cast<unsigned long long>(
                exception->ExceptionRecord->ExceptionInformation[1]-reinterpret_cast<uintptr_t>(state->memory->base())));
        std::fflush(stderr);
    }
    core::flush_diagnostics();
    core::shutdown_host_scheduler();
    return EXCEPTION_EXECUTE_HANDLER;
}
int main(int argc, char** argv) {
    core::live::dpi::enable_process_awareness(); // B2: before any window, monitor or DXGI call
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(fault);
    try {
        const char* telemetry=std::getenv("CORE_LOGIC_TELEMETRY");
        const auto trace=core::logic_trace::parse(std::getenv("CORE_LOGIC_TRACE") ? std::getenv("CORE_LOGIC_TRACE") : "");
        core::validate_logic_rate_configuration(core::requested_logic_rate(),core::scheduler_options().completion,(telemetry && *telemetry) || !trace.path.empty());
        core::logic_trace::initialize();
        core::initialize_host_scheduler();
        core::initialize_input_script();
        const char* renderer=nullptr;
        std::vector<const char*> positional;
        for (int i=1;i<argc;++i) {
            const std::string_view argument=argv[i];
            if (argument.starts_with("--render-backend=")) renderer=argv[i]+17;
            else positional.push_back(argv[i]);
        }
        if (positional.size()>2) throw std::runtime_error("usage: core [image-directory] [game-directory] [--render-backend=null|d3d12|warp]");
        const std::filesystem::path directory = positional.empty() ? CORE_IMAGE_DIR : positional[0];
        GuestMemory memory;
        core::diagnostic_log("BOOT milestone=memory-reserved bytes=%llu\n",static_cast<unsigned long long>(GuestMemory::size));
        const auto image=read_file(directory/"image.bin");
        if (image.size()!=PPC_IMAGE_SIZE) throw std::runtime_error("unexpected image size; regenerate from pinned XEX");
        memory.commit(uint32_t(PPC_IMAGE_BASE),image.size());
        memory.write(uint32_t(PPC_IMAGE_BASE),image.data(),image.size());
#ifdef CORE_PATCH_VARIANT
        core::apply_game_patches({memory.base()+PPC_IMAGE_BASE,image.size()}, PPC_IMAGE_BASE, core::game_patches());
#endif
        const auto header=read_file(directory/"xex_header.bin");
        memory.commit(0x90000000,0x20000);
        memory.write(0x90010000,header.data(),header.size());
        core::diagnostic_log("BOOT milestone=image-loaded base=0x%08X\n",unsigned(PPC_IMAGE_BASE));
        core::initialize_functions();
        core::initialize_imports();
        // Photo mode consumes ring requests and pad input before the achievement hotkey; guest memory is read-only.
        core::add_pad_filter([](std::array<core::PadState,4>& pads) {
            namespace photo=core::live::photo;
            const auto gate=photo::entry([](uint64_t address,unsigned width)->std::optional<uint32_t> {
                if(!address || address+width>GuestMemory::size || (width==4 && (address&3)) ||
                   !guest_thread->memory->is_committed(uint32_t(address),width))return {};
                return uint32_t(core::load(uint32_t(address),width));
            });
            photo::mode.filter(pads,gate,photo::seconds());
        });
        // ACH2: achievement notification/menu overlay; must be registered before the graphics backend exists.
        std::shared_ptr<core::ach_ui::Controller> achievement_ui;
        if (core::local_profile().enabled)
            achievement_ui=core::ach_ui::install(header,[&](uint32_t address,uint8_t* out,size_t size) {
                if (address<uint32_t(PPC_IMAGE_BASE) || uint64_t(address-uint32_t(PPC_IMAGE_BASE))+size>image.size()) return false;
                std::memcpy(out,image.data()+(address-uint32_t(PPC_IMAGE_BASE)),size); return true;
            },core::ach::store_path(core::save_directory(),core::local_profile().xuid),core::local_profile().xuid,core::console_language);
        if(!achievement_ui) {
            // Photo controls also work without an achievement catalog or profile.
            core::ach_ui::Controller::Options options;options.config.notifications=false;options.config.menu=core::ach_ui::MenuMode::off;
            achievement_ui=std::make_shared<core::ach_ui::Controller>(std::make_shared<core::ach_ui::Catalog>(),std::map<uint32_t,uint64_t>{},options);
            core::live::set_overlay_source(achievement_ui);
        }
        // BOOT2: background compilation panel (top right); also registered before the graphics backend exists.
        const auto boot_panel=core::boot_ui::install();
        memory.commit(0x70000000,0x20000);
        memory.commit(0x71000000,0x100000);
        auto backend_owner=core::make_graphics_backend(renderer,positional.size()>1?std::filesystem::path(positional[1]):std::filesystem::path{});
        auto& backend=*backend_owner;
        headless_backend=&backend;
        core::GuestDevice device(memory,backend);
#if CORE_CAPTURE_MODE
        if(!device.renders())headless_capture=&device.capture();
        struct CaptureSummary {
            ~CaptureSummary(){report_capture_summary();headless_capture=nullptr;}
        } capture_summary;
#endif
        std::unique_ptr<core::GuestFiles> files;
        if (positional.size()>1) files=std::make_unique<core::GuestFiles>(positional[1]);
        try { core::photo_ring::icon_asset.start(files?files->resolve("game:/a00"):std::filesystem::path{},core::photo_ring::icon_name); }
        catch(const std::exception& error) { core::diagnostic_log("LIVE photo_mode icon preload failed reason=%s\n",error.what()); }
        GuestThread thread(memory,[&] {
            guest_thread->device=&device;
            guest_thread->files=files.get();
            PPCContext ctx{};
            core::initialize_context(ctx);
            core::initialize_image_protection(0x90010000,uint32_t(header.size()),PPC_IMAGE_BASE,PPC_IMAGE_SIZE);
#include "bootstrap.inc"
            core::initialize_guest_threads(memory,&device,files.get(),tls_raw_address,tls_raw_size,
                tls_data_size,tls_slots,default_stack,worker_stop);
            guest_thread->thread_object=0x70001000;
            guest_thread->tls_bank=0x70002000+tls_data_size;
            memory.write(0x70002000,image.data()+tls_raw_address-PPC_IMAGE_BASE,tls_raw_size);
            ctx.r1.u64=0x710FFF00;
            ctx.r13.u64=0x70000000;
            core::store(0x70000000,0x70002000,4);
            core::store(0x70000030,0x70000000,4);
            core::store(0x70000070,0x71100000,4);
            core::store(0x70000074,0x71000000,4);
            core::store(0x70000100,0x70001000,4);
            const struct { const char* name; uint32_t address,ordinal; } variables[] = {
#include "import_variables.inc"
            };
            for (unsigned i=0;i<std::size(variables);++i) {
                const uint32_t storage=0x90002000+i*0x100;
                core::store(variables[i].address,storage,4);
                if (std::string_view(variables[i].name)=="__imp__ExThreadObjectType")
                    core::store(variables[i].address,0x72300000,4);
                if (std::string_view(variables[i].name)=="__imp__XboxKrnlVersion") {
                    core::store(storage,2,2); core::store(storage+4,17559,2);
                }
            }
            core::store(0x82000778,0x90000000,4);
            core::store(0x90000000,0x90001000,4);
            core::store(0x90001058,0x90010000,4);
            core::diagnostic_log("BOOT milestone=import-variables-bound count=%zu\n",std::size(variables));
            core::diagnostic_log("BOOT milestone=guest-entry pc=0x824D22F0 movies=original gpu=%s\n",backend.renders()?"live":"none");
            _xstart(ctx,memory.base());
            core::diagnostic_log("BOOT milestone=guest-return result=0x%08X\n",ctx.r3.u32);
        });
        try { thread.join(); }
        catch (const std::exception& error) {
            backend.freeze_statistics();
            std::lock_guard lock(stop_mutex);
            report_capture_summary();
            core::report_worker_trace("guest-stop");
            core::report_guest_threads();
            core::report_imports();
            core::report_audio();
            backend.report();
            core::diagnostic_log("BOOT stop=%s pc=0x%08X last_import=%s\n",error.what(),thread.state().pc,
                thread.state().last_import);
            const std::string_view reason=error.what();
            const unsigned code=reason=="measurement-complete" || reason=="window-closed" ? 0 : 2;
            end_workers(code);
            return int(code);
        }
        std::lock_guard lock(stop_mutex);
        backend.freeze_statistics();
        report_capture_summary();
        core::report_worker_trace("exit");
        backend.report();
        core::report_guest_threads();
        core::report_imports();
        core::report_audio();
        end_workers(0);
        return 0;
    } catch (const std::exception& error) {
        report_capture_summary();
        core::diagnostic_log("BOOT stop=host-setup reason=%s\n",error.what());
        core::flush_diagnostics(); core::shutdown_host_scheduler(); return 1;
    }
}
