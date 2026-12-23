#include "native_graphics.h"
#include "native_pipeline_cache.h"
#include "plume_vulkan.h"

#ifdef _WIN32
#include "plume_d3d11.h"
#include "plume_d3d12.h"
#include "d3d12_pipeline_library.h"
#endif
#include "plume_render_interface.h"
#include "shader_set_use.h"
#include "spirv_bounded_descriptors.h"
#include "spirv_clip_distance.h"
#include "spirv_dispatch_loop.h"
#include "spirv_version.h"
#include "spirv_vertex_inputs.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#ifdef _WIN32
#include <wrl/client.h>
#else
#include <SDL.h>
#include <dlfcn.h>
#endif
#if defined(__APPLE__)
#include "apple_vulkan_loader.h"
#endif
#if !defined(_WIN32) && !defined(__ANDROID__) && !defined(__APPLE__)
#include "launcher_art.h"
#endif

namespace plume {
#if defined(_WIN32)
std::unique_ptr<RenderInterface> CreateD3D12Interface();
std::unique_ptr<RenderInterface> CreateVulkanInterface();
#elif defined(__ANDROID__) || defined(__APPLE__)
// Swap chains take an ANativeWindow (Android) or a Cocoa window and its
// CAMetalLayer (macOS, through MoltenVK).
std::unique_ptr<RenderInterface> CreateVulkanInterface();
#else
std::unique_ptr<RenderInterface> CreateVulkanInterface(RenderWindow sdlWindow);
#endif
}

namespace sfr {
namespace {
#ifdef _WIN32
[[noreturn]] void d3d_failure(const char* operation, HRESULT result, ID3D12Device* device) {
    const HRESULT removed = device ? device->GetDeviceRemovedReason() : S_OK;
    std::ostringstream message;
    message << operation << " failed with HRESULT 0x" << std::hex << static_cast<uint32_t>(result);
    if (FAILED(removed))
        message << "; device removal HRESULT 0x" << static_cast<uint32_t>(removed);
    throw std::runtime_error(message.str());
}

std::string hex(HRESULT value) {
    std::ostringstream text;
    text << "0x" << std::hex << static_cast<uint32_t>(value);
    return text.str();
}

// Whether Plume can draw with D3D12 here, by its own tests: the first
// hardware adapter that makes an ID3D12Device8 at feature level 11_0,
// answers the shader model query and records into the command list Plume
// uses. Each adapter's answer is logged, so a machine that fails says which
// adapter failed and how.
bool d3d12_usable() {
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    if (const HRESULT result = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)); FAILED(result)) {
        std::cerr << "NATIVE_GRAPHICS_D3D12_PROBE factory=" << hex(result) << '\n';
        return false;
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    for (UINT index = 0; factory->EnumAdapters1(index, &adapter) != DXGI_ERROR_NOT_FOUND; ++index) {
        DXGI_ADAPTER_DESC1 description{};
        adapter->GetDesc1(&description);
        char name[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, description.Description, -1, name, sizeof name - 1, nullptr, nullptr);
        std::cerr << "NATIVE_GRAPHICS_D3D12_PROBE adapter=" << index << " name=\"" << name << '"';
        if (description.Flags & (DXGI_ADAPTER_FLAG_REMOTE | DXGI_ADAPTER_FLAG_SOFTWARE)) {
            std::cerr << " skipped=remote-or-software\n";
            continue;
        }
        Microsoft::WRL::ComPtr<ID3D12Device8> device;
        if (const HRESULT result = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
            FAILED(result)) {
            std::cerr << " create=" << hex(result) << '\n';
            continue;
        }
        D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_0};
        const HRESULT result = device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof model);
        if (FAILED(result) && result != E_INVALIDARG) {
            std::cerr << " shader_model=" << hex(result) << '\n';
            continue;
        }
        // Plume records into ID3D12GraphicsCommandList7, which only a recent
        // runtime has (Windows 11 24H2's own, or the Agility SDK's beside
        // the program); Windows 10's own makes the device but not the list.
        Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList7> list;
        if (const HRESULT made = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
            FAILED(made)) {
            std::cerr << " command_allocator=" << hex(made) << '\n';
            continue;
        }
        if (const HRESULT made = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                                           IID_PPV_ARGS(&list));
            FAILED(made)) {
            std::cerr << " command_list7=" << hex(made) << " (no D3D12 Agility SDK runtime in D3D12\\?)\n";
            continue;
        }
        std::cerr << " usable=1\n";
        return true;
    }
    return false;
}
#endif
}

GraphicsBackend selected_graphics_backend() {
    static const GraphicsBackend backend = [] {
#ifdef _WIN32
        const char* text = std::getenv("SFR_GRAPHICS");
        if (text && std::strcmp(text, "vulkan") == 0) return GraphicsBackend::vulkan;
        if (text && std::strcmp(text, "d3d11") == 0) return GraphicsBackend::d3d11;
        // Chosen before anything is drawn, so the shader cache prepares
        // Vulkan's bytecode from the start when D3D12 cannot run.
        if (!d3d12_usable()) {
            std::cerr << "NATIVE_GRAPHICS_FALLBACK from=D3D12 to=Vulkan reason=no-usable-d3d12-adapter\n";
            return GraphicsBackend::vulkan;
        }
        return GraphicsBackend::d3d12;
#else
        return GraphicsBackend::vulkan;
#endif
    }();
    return backend;
}

const char* graphics_backend_name(GraphicsBackend backend) {
    return backend == GraphicsBackend::vulkan ? "Vulkan" : backend == GraphicsBackend::d3d11 ? "D3D11" : "D3D12";
}

std::string graphics_driver_version(GraphicsBackend backend, uint32_t vendor_id, uint64_t packed) {
    if (!packed) return "unknown";
    std::ostringstream text;
    if (backend == GraphicsBackend::d3d12 || backend == GraphicsBackend::d3d11)
        text << ((packed >> 48) & 0xFFFF) << '.' << ((packed >> 32) & 0xFFFF) << '.' << ((packed >> 16) & 0xFFFF)
             << '.' << (packed & 0xFFFF);
    else if (vendor_id == 0x10DE)
        text << ((packed >> 22) & 0x3FF) << '.' << ((packed >> 14) & 0xFF) << '.' << ((packed >> 6) & 0xFF);
    else
        text << ((packed >> 22) & 0x3FF) << '.' << ((packed >> 12) & 0x3FF) << '.' << (packed & 0xFFF);
    return text.str();
}

// The driver's name and version (Vulkan 1.2's driver properties) and the
// library Vulkan's entry points came from: the driver itself (the app's
// MoltenVK on macOS and iOS) or a Vulkan loader.
static std::string vulkan_driver_description(VkPhysicalDevice physical, uint32_t api_version) {
    std::ostringstream text;
    if (api_version >= VK_API_VERSION_1_2 && vkGetPhysicalDeviceProperties2) {
        VkPhysicalDeviceDriverProperties driver{};
        driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
        VkPhysicalDeviceProperties2 properties{};
        properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties.pNext = &driver;
        vkGetPhysicalDeviceProperties2(physical, &properties);
        text << "name=\"" << driver.driverName << "\" info=\"" << driver.driverInfo << "\" ";
    }
    std::string library = "unknown";
#ifdef _WIN32
    HMODULE module = nullptr;
    char path[MAX_PATH];
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(vkGetInstanceProcAddr), &module) &&
        GetModuleFileNameA(module, path, MAX_PATH))
        library = path;
#else
    Dl_info info{};
    if (vkGetInstanceProcAddr && dladdr(reinterpret_cast<void*>(vkGetInstanceProcAddr), &info) && info.dli_fname)
        library = info.dli_fname;
#endif
    text << "library=" << library;
    return text.str();
}

struct NativeGraphics::Impl {
    GraphicsBackend backend = GraphicsBackend::d3d12;
    std::unique_ptr<plume::RenderInterface> render_interface;
    std::unique_ptr<plume::RenderDevice> device;
    std::unique_ptr<plume::RenderCommandQueue> queue;
    // D3D12: a native fence polled with a timeout. Vulkan: an empty
    // submission signalling a Plume fence.
#ifdef _WIN32
    Microsoft::WRL::ComPtr<ID3D12Fence> idle_fence;
    UINT64 idle_value = 0;
#else
    SDL_Window* window = nullptr;
    ~Impl() {
        loop_fallbacks.clear();
        pipeline_cache.reset();
        idle_signal.reset();
        idle_list.reset();
        queue.reset();
        device.reset();
        render_interface.reset();
        if (window) SDL_DestroyWindow(window);
    }
#endif
    std::unique_ptr<plume::RenderCommandList> idle_list;
    std::unique_ptr<plume::RenderCommandFence> idle_signal;
    std::unique_ptr<NativePipelineCache> pipeline_cache;
#ifdef _WIN32
    // D3D12: the pipeline library Plume makes every graphics pipeline
    // through (d3d12_pipeline_library.h). Written and taken off the device
    // before the device goes.
    struct LibraryHook {
        plume::D3D12Device* device = nullptr;
        std::unique_ptr<D3D12PipelineLibrary> library;
        ~LibraryHook() {
            if (device) device->createGraphicsPipelineState = nullptr;
        }
    } library_hook;
#endif
    bool bounded_descriptors = false;
    BoundedLengths bounded_lengths;
    bool bounded_constant_indices = false;
    plume::RenderFormat depth_format = plume::RenderFormat::D32_FLOAT_S8_UINT;
    bool clips_depth = false;
    bool without_clip_distance = false;
    bool spirv_1_3 = false;
    bool without_dispatch_loop = false;
    // The device's vertex attributes when fewer than vertex_input_locations.
    uint32_t vertex_attributes = 0;
    // Shaders made without their dispatch loop: the code they came from,
    // and the same shader with the loop kept once a pipeline needed it
    // (NativeGraphics::with_dispatch_loop). Released before the device.
    struct LoopFallback {
        std::span<const uint8_t> code;
        std::unique_ptr<plume::RenderShader> kept;
        bool tried = false;
    };
    std::mutex loop_fallback_mutex;
    std::unordered_map<const plume::RenderShader*, LoopFallback> loop_fallbacks;
};

NativeGraphics::NativeGraphics() = default;
NativeGraphics::~NativeGraphics() = default;

void NativeGraphics::initialize() {
    if (impl_) return;
    const GraphicsBackend backend = selected_graphics_backend();
    const char* name = graphics_backend_name(backend);
    std::cerr << "NATIVE_GRAPHICS_INITIALIZE backend=" << name << '\n';

    // SFR_TEST_VULKAN_1_1=1 makes the Vulkan instance ask for 1.1, so that
    // the validation layer holds the device to that version's rules (the
    // shaders as SPIR-V 1.3, no 1.2 features without their extensions), as
    // on a Vulkan 1.1 driver such as a Mali-G76's (Issue #169).
    const auto test_switch = [&](const char* variable) {
        const char* value = std::getenv(variable);
        return backend == GraphicsBackend::vulkan && value && std::strcmp(value, "1") == 0;
    };
    plume::VulkanInterface::testApiVersion = test_switch("SFR_TEST_VULKAN_1_1") ? VK_API_VERSION_1_1 : 0;
#if defined(__APPLE__)
    // The app's own MoltenVK, not a Vulkan SDK's loader and driver that
    // volk would find first (Issue #207; apple_vulkan_loader.h).
    plume::VulkanInterface::getInstanceProcAddr =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(bundled_vulkan_get_instance_proc_addr());
#endif
#ifdef _WIN32
    // SFR_D3D12_DEBUG=1: the D3D12 debug layer (Windows' Graphics Tools),
    // its messages on the log as D3D12_DEBUG lines.
    const bool d3d12_debug = backend == GraphicsBackend::d3d12 && [] {
        const char* value = std::getenv("SFR_D3D12_DEBUG");
        return value && std::strcmp(value, "1") == 0;
    }();
    if (d3d12_debug) {
        Microsoft::WRL::ComPtr<ID3D12Debug> debug;
        const bool enabled = SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(debug.GetAddressOf())));
        if (enabled) debug->EnableDebugLayer();
        std::cerr << "NATIVE_D3D12_DEBUG layer=" << enabled << '\n';
    }
    auto render_interface = backend == GraphicsBackend::vulkan ? plume::CreateVulkanInterface()
                            : backend == GraphicsBackend::d3d11 ? plume::CreateD3D11Interface()
                                                                : plume::CreateD3D12Interface();
#else
#if defined(__ANDROID__) || defined(SFR_IOS)
    // Landscape only, as the launcher asks (launcher_main.cpp). Without the
    // hint SDL gives a resizable window every orientation on Android
    // (SCREEN_ORIENTATION_FULL_USER, over the manifest's sensorLandscape):
    // the game turned with the phone and could start in portrait (Issue #177).
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
    // SDL2 gives the Vulkan instance extensions for a window only.
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0)
        throw std::runtime_error(std::string("failed to start SDL video: ") + SDL_GetError());
    SDL_Window* window = SDL_CreateWindow("Sonic Free Riders", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720,
#ifdef SFR_IOS
                                          // High DPI: SDL's Metal layer then has the screen's scale,
                                          // and its size in pixels is the swap chain's. Without it the
                                          // layer said 852x393 while the swap chain was 2556x1179, and
                                          // MoltenVK refused every present as suboptimal (Issue #185).
                                          SDL_WINDOW_METAL | SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
#elif defined(__APPLE__)
                                          // High DPI here too: on a Retina or scaled display the
                                          // layer was 1280x720 at scale 1 while the swap chain took
                                          // the window's backing scale (2560x1440), and MoltenVK
                                          // refused every present as suboptimal (Issue #191).
                                          SDL_WINDOW_METAL | SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
#else
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
#endif
    if (!window) throw std::runtime_error(std::string("failed to create the SDL window: ") + SDL_GetError());
    // The screen stays on while the game runs: a player on a Kinect, a webcam
    // or a pad touches no keyboard or mouse (Issue #97 on Windows,
    // native_presentation.cpp). SDL's video already does so unless
    // SDL_HINT_VIDEO_ALLOW_SCREENSAVER says otherwise; said here so a hint
    // cannot undo it. On Android it is FLAG_KEEP_SCREEN_ON on the activity's
    // window (SDLActivity), elsewhere the desktop's screensaver inhibit.
    SDL_DisableScreenSaver();
#if !defined(__ANDROID__) && !defined(__APPLE__)
    {
        // The launcher's icon on the game window too. Without it X11
        // desktops showed their default icon for the game (Issue #365).
        // SDL 2's Wayland driver has no window icons (a Wayland desktop
        // takes it from the .desktop file of the window's app ID).
        auto pixels = sfr::render_icon(64);
        if (SDL_Surface* icon = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), 64, 64, 32, 64 * 4, SDL_PIXELFORMAT_ARGB8888)) {
            SDL_SetWindowIcon(window, icon);
            SDL_FreeSurface(icon);
        }
    }
    {
        // Which window system the game draws into (video_driver.h): the
        // surface extensions are the ones SDL names for this window, which
        // its Vulkan surface (made by SDL for Plume) is created with.
        std::string extensions;
        unsigned count = 0;
        if (SDL_Vulkan_GetInstanceExtensions(window, &count, nullptr) && count) {
            std::vector<const char*> names(count);
            if (SDL_Vulkan_GetInstanceExtensions(window, &count, names.data()))
                for (unsigned i = 0; i < count; ++i) extensions += (i ? "," : "") + std::string(names[i]);
        }
        const char* driver = SDL_GetCurrentVideoDriver();
        std::cerr << "NATIVE_WINDOW video_driver=" << (driver ? driver : "?")
                  << " surface_extensions=" << (extensions.empty() ? "?" : extensions) << '\n';
    }
#endif
#if defined(__ANDROID__) || defined(__APPLE__)
    auto render_interface = plume::CreateVulkanInterface();
#else
    auto render_interface = plume::CreateVulkanInterface(window);
#endif
    if (!render_interface) SDL_DestroyWindow(window);
#endif
    plume::VulkanInterface::testApiVersion = 0;
    plume::VulkanInterface::getInstanceProcAddr = nullptr;
    if (!render_interface)
        throw std::runtime_error(std::string("failed to create the ") + name + " render interface");

    // SFR_TEST_NO_SCALAR_LAYOUT=1 and SFR_TEST_NO_DEVICE_ADDRESS=1 make the
    // device without scalar block layout and buffer device addresses, which
    // a Vulkan 1.1 Mali-G76 lacks (Issue #169); nothing the renderer does
    // needs them.
    const bool test_no_indexing = test_switch("SFR_TEST_NO_DESCRIPTOR_INDEXING");
    plume::VulkanDevice::disableDescriptorIndexing = test_no_indexing;
    plume::VulkanDevice::disableScalarBlockLayout = test_switch("SFR_TEST_NO_SCALAR_LAYOUT");
    plume::VulkanDevice::disableBufferDeviceAddress = test_switch("SFR_TEST_NO_DEVICE_ADDRESS");
    auto render_device = render_interface->createDevice();
    plume::VulkanDevice::disableDescriptorIndexing = false;
    plume::VulkanDevice::disableScalarBlockLayout = false;
    plume::VulkanDevice::disableBufferDeviceAddress = false;
    if (!render_device)
        throw std::runtime_error(std::string("failed to create a ") + name + " render device");
#ifdef _WIN32
    if (d3d12_debug) {
        Microsoft::WRL::ComPtr<ID3D12InfoQueue1> queue;
        DWORD cookie = 0;
        const bool callback = SUCCEEDED(static_cast<plume::D3D12Device*>(render_device.get())->d3d->QueryInterface(
                                  IID_PPV_ARGS(queue.GetAddressOf()))) &&
            SUCCEEDED(queue->RegisterMessageCallback(
                [](D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id, LPCSTR text, void*) {
                    // The first few of each kind, then every 1000th with its count.
                    static std::mutex lock;
                    static std::unordered_map<int, uint64_t> counts;
                    uint64_t count;
                    {
                        std::lock_guard guard(lock);
                        count = ++counts[int(id)];
                    }
                    if (count <= 5 || count % 1000 == 0)
                        std::cerr << "D3D12_DEBUG severity=" << int(severity) << " id=" << int(id) << " count=" << count
                                  << ' ' << text << '\n';
                }, D3D12_MESSAGE_CALLBACK_FLAG_NONE, nullptr, &cookie));
        std::cerr << "NATIVE_D3D12_DEBUG messages=" << callback << '\n';
    }
#endif
    // Which adapter the game runs on, for a performance report (scripts/
    // benchmark_summary.py reads this line): a laptop with two GPUs, or an
    // external one, can land on the wrong one. The type is Vulkan's; D3D12
    // does not say. The memory is the adapter's own, so an integrated GPU's
    // is small, and it shares the system's.
    {
        const auto& description = render_device->getDescription();
        const char* type = description.type == plume::RenderDeviceType::INTEGRATED ? "integrated" :
                           description.type == plume::RenderDeviceType::DISCRETE ? "discrete" :
                           description.type == plume::RenderDeviceType::VIRTUAL ? "virtual" :
                           description.type == plume::RenderDeviceType::CPU ? "cpu" : "unknown";
        std::cerr << "NATIVE_GRAPHICS backend=" << name << " adapter=" << description.name
                  << " vendor=0x" << std::hex << uint32_t(description.vendor) << std::dec << " type=" << type
                  << " vram_mb=" << description.dedicatedVideoMemory / (1024 * 1024)
                  << " driver=" << graphics_driver_version(backend, uint32_t(description.vendor), description.driverVersion)
                  << '\n';
    }

    // The shaders are SPIR-V 1.5, which needs Vulkan 1.2. A Vulkan 1.1 device
    // (the Mali-G76 of Issue #169) takes them as SPIR-V 1.3 (spirv_version.h).
    // The version is the lower of the instance's and the device's.
    bool spirv_1_3 = false;
    if (backend == GraphicsBackend::vulkan) {
        const auto* vulkan_device = static_cast<plume::VulkanDevice*>(render_device.get());
        const uint32_t version = (std::min)(static_cast<plume::VulkanInterface*>(render_interface.get())->appInfo.apiVersion,
                                          vulkan_device->physicalDeviceProperties.apiVersion);
        spirv_1_3 = version < VK_API_VERSION_1_2;
        const auto& capabilities = render_device->getCapabilities();
        std::cerr << "NATIVE_SPIRV api=" << VK_API_VERSION_MAJOR(version) << '.' << VK_API_VERSION_MINOR(version)
                  << " version=" << (spirv_1_3 ? "1.3" : "1.5") << " scalar_block_layout="
                  << capabilities.scalarBlockLayout << " device_address=" << capabilities.bufferDeviceAddress << '\n';
        // Which driver, and which library, runs the game: a Mac with the
        // Vulkan SDK installed ran the SDK's MoltenVK, not the app's (Issue #207).
        std::cerr << "NATIVE_VULKAN_DRIVER " << vulkan_driver_description(vulkan_device->physicalDevice, version) << '\n';
    }

    // The renderer binds every texture through one array of 4096 that is
    // only partly filled (native_renderer.cpp), which Vulkan allows only with
    // descriptor indexing. A driver without it (Mesa's hasvk on a Broadwell
    // HD 5500, issue #134: 128 textures a stage) crashed while compiling the
    // first pipeline. There each draw binds small sets of its own instead,
    // which need only Vulkan 1.0's dynamic indexing and a few dozen textures
    // a stage; a driver short even of that stops with the reason. Old Mali
    // drivers (a Mali-G72's: 16 textures a stage) get its compact form.
    // SFR_TEST_BOUNDED_TEXTURES=<n> takes n as the textures a stage.
    bool bounded_descriptors = false;
    BoundedLengths bounded_lengths;
    bool bounded_constant_indices = false;
    if (backend == GraphicsBackend::vulkan && !render_device->getCapabilities().descriptorIndexing) {
        const VkPhysicalDevice physical = static_cast<plume::VulkanDevice*>(render_device.get())->physicalDevice;
        VkPhysicalDeviceFeatures features{};
        vkGetPhysicalDeviceFeatures(physical, &features);
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        auto& limits = properties.limits;
        if (const char* forced = std::getenv("SFR_TEST_BOUNDED_TEXTURES"); forced && std::atoi(forced) > 0)
            limits.maxPerStageDescriptorSampledImages = uint32_t(std::atoi(forced));
        const auto lengths = sfr::bounded_lengths(
            (std::min)(limits.maxPerStageDescriptorSampledImages, limits.maxDescriptorSetSampledImages));
        if (lengths) bounded_lengths = *lengths;
        const uint32_t textures = bounded_lengths.textures(), samplers = bounded_descriptor_count;
        // Set 2: vertex, pixel and shared constants, palette, loop constants.
        constexpr uint32_t uniform_buffers = 5;
        std::string missing;
        const auto need = [&](bool met, const std::string& what) {
            if (!met) missing += (missing.empty() ? "" : ", ") + what;
        };
        need(features.shaderSampledImageArrayDynamicIndexing, "shaderSampledImageArrayDynamicIndexing");
        need(limits.maxBoundDescriptorSets >= 3, "3 descriptor sets (has " + std::to_string(limits.maxBoundDescriptorSets) + ")");
        need(limits.maxPerStageDescriptorSampledImages >= textures, std::to_string(textures) + " textures a stage (has " +
             std::to_string(limits.maxPerStageDescriptorSampledImages) + ")");
        need(limits.maxDescriptorSetSampledImages >= textures, std::to_string(textures) + " textures a layout (has " +
             std::to_string(limits.maxDescriptorSetSampledImages) + ")");
        need(limits.maxPerStageDescriptorSamplers >= samplers && limits.maxDescriptorSetSamplers >= samplers,
             std::to_string(samplers) + " samplers");
        need(limits.maxDescriptorSetUniformBuffersDynamic >= uniform_buffers &&
             limits.maxPerStageDescriptorUniformBuffers >= uniform_buffers,
             std::to_string(uniform_buffers) + " dynamic uniform buffers");
        need(limits.maxPerStageResources >= textures + samplers + uniform_buffers + 1,
             std::to_string(textures + samplers + uniform_buffers + 1) + " resources a stage (has " +
             std::to_string(limits.maxPerStageResources) + ")");
        if (!missing.empty())
            throw std::runtime_error("this GPU's Vulkan driver lacks descriptor indexing (runtime descriptor arrays, "
                                     "partially bound and variable-count bindings), and also what the renderer's "
                                     "fallback for that needs (" + missing + "); the GPU is not supported");
        bounded_descriptors = true;
        // The shaders index those arrays with shared constants, declaring the
        // SampledImageArrayDynamicIndexing capability. A Mali-G52's driver
        // (r49, Issue #406) failed every pipeline whose pixel shader declared
        // it, with VK_ERROR_INITIALIZATION_FAILED. In the full layout each of
        // those indices is its fetch constant's number, so on ARM's drivers
        // the shaders index with that number as a constant and go without
        // the capability (spirv_bounded_descriptors.h).
        // SFR_TEST_BOUNDED_CONSTANT_INDICES=1 does so on any device, =0 on none.
        constexpr uint32_t arm_vendor = 0x13b5;
        bounded_constant_indices = uint32_t(render_device->getDescription().vendor) == arm_vendor;
        const char* constant = std::getenv("SFR_TEST_BOUNDED_CONSTANT_INDICES");
        if (constant && (std::strcmp(constant, "1") == 0 || std::strcmp(constant, "0") == 0))
            bounded_constant_indices = constant[0] == '1';
        std::cerr << "NATIVE_DESCRIPTORS mode=bounded forced=" << test_no_indexing << " textures_per_stage="
                  << limits.maxPerStageDescriptorSampledImages << " samplers_per_stage="
                  << limits.maxPerStageDescriptorSamplers << " resources_per_stage=" << limits.maxPerStageResources
                  << " compact=" << bounded_lengths.compact()
                  << " constant_indices=" << (bounded_constant_indices && !bounded_lengths.compact()) << '\n';
    }

    // Every vertex shader writes a clip distance (spirv_clip_distance.h).
    // Mali drivers crash compiling that write (Issues #166, #169); a device
    // without shaderClipDistance may not take it at all. Either way the
    // shaders go without it. SFR_TEST_NO_CLIP_DISTANCE=1 does the same on any
    // Vulkan device, to try it, and =0 keeps it, to see the crash.
    bool without_clip_distance = false;
    if (backend == GraphicsBackend::vulkan) {
        const VkPhysicalDevice physical = static_cast<plume::VulkanDevice*>(render_device.get())->physicalDevice;
        VkPhysicalDeviceFeatures features{};
        vkGetPhysicalDeviceFeatures(physical, &features);
        const char* no_clip = std::getenv("SFR_TEST_NO_CLIP_DISTANCE");
        const bool forced = no_clip && (std::strcmp(no_clip, "1") == 0 || std::strcmp(no_clip, "0") == 0);
        without_clip_distance = forced ? no_clip[0] == '1' : !features.shaderClipDistance;
        std::cerr << "NATIVE_CLIP_DISTANCE supported=" << features.shaderClipDistance << " forced=" << forced
                  << " removed=" << without_clip_distance << '\n';
    }

    // Depth targets are D32_SFLOAT_S8_UINT, drawn into and sampled (resolved
    // depth). An old Mali driver (a Mali-G72's, r19) has only
    // D24_UNORM_S8_UINT; Plume made a texture object without an image there,
    // and the driver crashed making the presentation's framebuffer view.
    // Such a driver gets D24S8; one with neither stops with the reason.
    plume::RenderFormat depth_format = plume::RenderFormat::D32_FLOAT_S8_UINT;
    if (backend == GraphicsBackend::vulkan) {
        const VkPhysicalDevice physical = static_cast<plume::VulkanDevice*>(render_device.get())->physicalDevice;
        const auto usable = [&](VkFormat format) {
            constexpr VkFormatFeatureFlags needed =
                VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            VkFormatProperties properties{};
            vkGetPhysicalDeviceFormatProperties(physical, format, &properties);
            return (properties.optimalTilingFeatures & needed) == needed;
        };
        const bool d32s8 = usable(VK_FORMAT_D32_SFLOAT_S8_UINT), d24s8 = usable(VK_FORMAT_D24_UNORM_S8_UINT);
        const bool forced = test_switch("SFR_TEST_DEPTH_D24S8");
        if ((forced || !d32s8) && d24s8) depth_format = plume::RenderFormat::D24_UNORM_S8_UINT;
        else if (!d32s8)
            throw std::runtime_error("this GPU's Vulkan driver has neither the D32_SFLOAT_S8_UINT nor the "
                                     "D24_UNORM_S8_UINT depth format the renderer needs; the GPU is not supported");
        std::cerr << "NATIVE_DEPTH format=" << (depth_format == plume::RenderFormat::D32_FLOAT_S8_UINT ? "D32S8" : "D24S8")
                  << " d32s8=" << d32s8 << " d24s8=" << d24s8 << " forced=" << forced << '\n';
    }

    // SFR_CLEAR_LOAD_OPS (on unless 0, Issue #176): a clear of a whole target
    // recorded before its render pass begins (a race frame's first
    // framebuffer pass, the shadow map's depth, a new surface's depth, the
    // present's black border) becomes the pass's LOAD_OP_CLEAR, so a tiling
    // GPU starts the pass with cleared tiles instead of reading the target
    // from memory first. On an Adreno 740 (AYN Thor, a race at 1080 lines)
    // it changed nothing (13.60 ms a frame either way); on a Mali-G1-Ultra
    // (Tab S12 Ultra, a race at 6566x3694) the frame's first pass, which
    // only clears, went from about 10 ms to 4 (2026-11-11).
    if (backend == GraphicsBackend::vulkan) {
        const char* setting = std::getenv("SFR_CLEAR_LOAD_OPS");
        const bool fold = !setting || *setting != '0';
        static_cast<plume::VulkanDevice*>(render_device.get())->foldClearsIntoLoadOps = fold;
        std::cerr << "NATIVE_CLEAR_LOAD_OPS enabled=" << fold << '\n';
    }

    // Every draw declares an attribute at each of the twenty locations a
    // vertex shader may read (native_vertex_layout.cpp). Vulkan guarantees
    // 16, an old Mali (G72, G76) has no more, and twenty hung its GPU at the
    // first draw (Issue #169): there each vertex shader takes its inputs at
    // compacted locations and its pipelines declare only those
    // (spirv_vertex_inputs.h). SFR_TEST_VERTEX_ATTRIBUTES=<n> takes n as the
    // device's attributes.
    uint32_t vertex_attributes = 0;
    if (backend == GraphicsBackend::vulkan) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(static_cast<plume::VulkanDevice*>(render_device.get())->physicalDevice, &properties);
        uint32_t attributes = properties.limits.maxVertexInputAttributes;
        const char* forced = std::getenv("SFR_TEST_VERTEX_ATTRIBUTES");
        if (forced && std::atoi(forced) > 0) attributes = uint32_t(std::atoi(forced));
        if (attributes < vertex_input_locations) vertex_attributes = attributes;
        std::cerr << "NATIVE_VERTEX_ATTRIBUTES limit=" << properties.limits.maxVertexInputAttributes
                  << " forced=" << (forced && std::atoi(forced) > 0) << " compacted=" << (vertex_attributes != 0) << '\n';
    }

    // Apple's Metal compiler (MoltenVK, on macOS and iOS) spills kilobytes a
    // thread on XenosRecomp's dispatch loops, most on the skinned vertex
    // shaders: there the cases run in order behind tests of their own
    // instead (spirv_dispatch_loop.h). Samsung's Xclipse driver (vendor
    // 0x144d, AMD RDNA based, Exynos phones) spends minutes and hundreds of
    // MB on the first pipeline with such a loop, then asserts in its
    // assembler (SCGenerateLongBranch); the game sat at "0 of 455" until
    // Android killed it for memory (Issue #224, Galaxy A55, driver 24.0.5xx).
    // Without the loops it prepared all 455 in 14 s. Intel's GPUs (vendor
    // 0x8086) spent 115-185 ms of GPU time on a race frame with the loops,
    // whatever the resolution (Issue #134, HD 5500), and 20-36 ms without them
    // (Issue #239, UHD 620, Mesa 26.2: a race at full speed instead of ~7 fps).
    // SFR_TEST_DISPATCH_LOOP=0 keeps the loops on these, =1 takes them out on
    // any Vulkan device.
    bool without_dispatch_loop = false;
    if (backend == GraphicsBackend::vulkan) {
#if defined(__APPLE__)
        without_dispatch_loop = true;
#endif
        constexpr uint32_t samsung_vendor = 0x144d;
        constexpr uint32_t intel_vendor = 0x8086;
        const uint32_t vendor = uint32_t(render_device->getDescription().vendor);
        if (vendor == samsung_vendor || vendor == intel_vendor) without_dispatch_loop = true;
        const char* forced = std::getenv("SFR_TEST_DISPATCH_LOOP");
        if (forced && (std::strcmp(forced, "1") == 0 || std::strcmp(forced, "0") == 0))
            without_dispatch_loop = forced[0] == '1';
        std::cerr << "NATIVE_DISPATCH_LOOP removed=" << without_dispatch_loop << '\n';
    }

    // NativeGraphics::clips_depth (Issue #344).
    bool clips_depth = false;
    if (backend == GraphicsBackend::vulkan) {
        constexpr uint32_t qualcomm_vendor = 0x5143;
        clips_depth = uint32_t(render_device->getDescription().vendor) == qualcomm_vendor;
        const char* forced = std::getenv("SFR_TEST_DEPTH_CLIP");
        if (forced && (std::strcmp(forced, "1") == 0 || std::strcmp(forced, "0") == 0))
            clips_depth = forced[0] == '1';
        std::cerr << "NATIVE_DEPTH_CLIP enabled=" << clips_depth << '\n';
    }

    auto render_queue = render_device->createCommandQueue(plume::RenderCommandListType::DIRECT);
    if (!render_queue)
        throw std::runtime_error(std::string("failed to create a ") + name + " direct command queue");

    auto implementation = std::make_unique<Impl>();
    implementation->backend = backend;
    implementation->bounded_descriptors = bounded_descriptors;
    implementation->bounded_lengths = bounded_lengths;
    implementation->bounded_constant_indices = bounded_constant_indices;
    implementation->depth_format = depth_format;
    implementation->clips_depth = clips_depth;
    implementation->without_clip_distance = without_clip_distance;
    implementation->spirv_1_3 = spirv_1_3;
    implementation->without_dispatch_loop = without_dispatch_loop;
    implementation->vertex_attributes = vertex_attributes;
#ifndef _WIN32
    implementation->window = window;
#endif
#ifdef _WIN32
    if (backend == GraphicsBackend::d3d12) {
        const auto* const d3d12_queue = static_cast<const plume::D3D12CommandQueue*>(render_queue.get());
        if (!d3d12_queue->d3d)
            throw std::runtime_error("failed to create the native D3D12 direct command queue");
        const auto* const d3d12_device = static_cast<const plume::D3D12Device*>(render_device.get());
        if (!d3d12_device->d3d)
            throw std::runtime_error("failed to create the native D3D12 render device");
        const HRESULT fence_result = d3d12_device->d3d->CreateFence(
            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&implementation->idle_fence));
        if (FAILED(fence_result))
            d3d_failure("D3D12 idle fence creation", fence_result, d3d12_device->d3d);
    } else
#endif
    {
        implementation->idle_list = render_queue->createCommandList();
        implementation->idle_signal = render_device->createCommandFence();
        if (!implementation->idle_list || !implementation->idle_signal)
            throw std::runtime_error("failed to create the Vulkan idle synchronization objects");
    }
    implementation->render_interface = std::move(render_interface);
    implementation->device = std::move(render_device);
    implementation->queue = std::move(render_queue);
    const char* cache = std::getenv("SFR_PIPELINE_CACHE");
    if (backend == GraphicsBackend::vulkan && (!cache || std::strcmp(cache, "0") != 0)) {
        try {
            implementation->pipeline_cache = std::make_unique<NativePipelineCache>(
                *static_cast<plume::VulkanDevice*>(implementation->device.get()));
        } catch (const std::exception& e) {
            std::cerr << std::string("NATIVE_PIPELINE_CACHE initialization_failed=") + e.what() + '\n';
        }
    }
#ifdef _WIN32
    // SFR_D3D12_PIPELINE_LIBRARY=0 (or SFR_PIPELINE_CACHE=0) makes every
    // pipeline with the driver alone, as before.
    const char* library_setting = std::getenv("SFR_D3D12_PIPELINE_LIBRARY");
    if (backend == GraphicsBackend::d3d12 && (!cache || std::strcmp(cache, "0") != 0) &&
        (!library_setting || std::strcmp(library_setting, "0") != 0)) {
        auto* const d3d12_device = static_cast<plume::D3D12Device*>(implementation->device.get());
        auto library = std::make_unique<D3D12PipelineLibrary>(d3d12_device->d3d, d3d12_device->adapter,
                                                              d3d12_pipeline_library_path());
        if (library->active()) {
            auto* const raw = library.get();
            d3d12_device->createGraphicsPipelineState =
                [raw](const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, ID3D12PipelineState** pipeline) {
                    return raw->create(desc, pipeline);
                };
            implementation->library_hook.device = d3d12_device;
            implementation->library_hook.library = std::move(library);
        }
    }
#endif
    impl_ = std::move(implementation);
}

std::filesystem::path d3d12_pipeline_library_path() {
    const auto setting = [](const char* key) -> std::filesystem::path {
        const char* value = std::getenv(key);
        return value && *value ? std::filesystem::path(reinterpret_cast<const char8_t*>(value)) : std::filesystem::path();
    };
    if (auto path = setting("SFR_D3D12_PIPELINE_LIBRARY_PATH"); !path.empty()) return path;
    // Beside the pipeline cache: the folder SFR_PIPELINE_CACHE_PATH names, or pipeline-cache/.
    if (auto cache = setting("SFR_PIPELINE_CACHE_PATH"); !cache.empty()) return cache.parent_path() / "d3d12.psolib";
    return std::filesystem::path("pipeline-cache") / "d3d12.psolib";
}

void NativeGraphics::save_pipeline_library() {
#ifdef _WIN32
    if (impl_ && impl_->library_hook.library) impl_->library_hook.library->save();
#endif
}

std::string NativeGraphics::pipeline_library_report() const {
#ifdef _WIN32
    if (impl_ && impl_->library_hook.library) return impl_->library_hook.library->report();
#endif
    return {};
}

bool NativeGraphics::bounded_descriptors() const noexcept {
    return impl_ && impl_->bounded_descriptors;
}

BoundedLengths NativeGraphics::bounded_lengths() const noexcept {
    return impl_ ? impl_->bounded_lengths : BoundedLengths{};
}

plume::RenderFormat NativeGraphics::depth_format() const noexcept {
    return impl_ ? impl_->depth_format : plume::RenderFormat::D32_FLOAT_S8_UINT;
}

bool NativeGraphics::clips_depth() const noexcept {
    return impl_ && impl_->clips_depth;
}

bool NativeGraphics::compacts_vertex_inputs() const noexcept {
    return impl_ && impl_->vertex_attributes;
}

bool NativeGraphics::rewrites_shaders() const noexcept {
    return impl_ && (impl_->bounded_descriptors || impl_->without_clip_distance || impl_->spirv_1_3 ||
                     impl_->vertex_attributes || impl_->without_dispatch_loop);
}

std::vector<uint8_t> NativeGraphics::shader_code(std::span<const uint8_t> code,
                                                 std::optional<std::vector<uint32_t>>* vertex_inputs) const {
    return rewritten_code(code, vertex_inputs, false);
}

bool NativeGraphics::removes_dispatch_loops() const noexcept {
    return impl_ && impl_->without_dispatch_loop;
}

void NativeGraphics::note_shader(const plume::RenderShader* shader, std::span<const uint8_t> code) {
    if (!shader || !removes_dispatch_loops()) return;
    std::lock_guard lock(impl_->loop_fallback_mutex);
    impl_->loop_fallbacks[shader].code = code;
}

const plume::RenderShader* NativeGraphics::with_dispatch_loop(const plume::RenderShader* shader) {
    if (!shader || !removes_dispatch_loops()) return nullptr;
    std::lock_guard lock(impl_->loop_fallback_mutex);
    const auto found = impl_->loop_fallbacks.find(shader);
    if (found == impl_->loop_fallbacks.end()) return nullptr;
    auto& fallback = found->second;
    if (!fallback.tried) {
        fallback.tried = true;
        try {
            // Only a shader that lost a loop has another form to fall back to.
            const std::vector<uint8_t> original(fallback.code.begin(), fallback.code.end());
            const auto without = without_dispatch_loop_spirv(original);
            if (without && *without != original) {
                std::optional<std::vector<uint32_t>> vertex_inputs;
                const auto code = rewritten_code(fallback.code, &vertex_inputs, true);
                auto kept = impl_->device->createShader(code.data(), code.size(), "shaderMain",
                                                        plume::RenderShaderFormat::SPIRV);
                if (kept && static_cast<const plume::VulkanShader*>(kept.get())->vk != VK_NULL_HANDLE) {
                    if (vertex_inputs) VertexInputUse::note(kept.get(), std::move(*vertex_inputs));
#ifdef __APPLE__
                    ShaderSetUse::note(kept.get(), code);
#endif
                    fallback.kept = std::move(kept);
                }
            }
        } catch (const std::exception& error) {
            std::cerr << std::string("NATIVE_DISPATCH_LOOP_FALLBACK shader_failed=") + error.what() + '\n';
        }
    }
    return fallback.kept.get();
}

std::vector<uint8_t> NativeGraphics::rewritten_code(std::span<const uint8_t> code,
                                                    std::optional<std::vector<uint32_t>>* vertex_inputs,
                                                    bool keep_dispatch_loop) const {
    std::vector<uint8_t> result(code.begin(), code.end());
    std::string why;
    if (vertex_inputs) vertex_inputs->reset();
    if (impl_ && impl_->without_dispatch_loop && !keep_dispatch_loop) {
        auto rewritten = without_dispatch_loop_spirv(result, &why);
        if (!rewritten) throw std::runtime_error("a shader cannot go without its dispatch loop: " + why);
        result = std::move(*rewritten);
    }
    if (impl_ && impl_->vertex_attributes) {
        auto compacted = compact_vertex_inputs_spirv(result, impl_->vertex_attributes, &why);
        if (!compacted) throw std::runtime_error("a vertex shader cannot take its inputs at compacted locations: " + why);
        result = std::move(compacted->code);
        if (compacted->vertex && vertex_inputs) *vertex_inputs = std::move(compacted->locations);
    }
    if (impl_ && impl_->without_clip_distance) {
        auto rewritten = without_clip_distance_spirv(result, &why);
        if (!rewritten) throw std::runtime_error("a shader cannot go without its clip distance: " + why);
        result = std::move(*rewritten);
    }
    if (bounded_descriptors()) {
        auto rewritten = bounded_descriptor_spirv(result, &why, impl_->bounded_lengths,
                                                  impl_->bounded_constant_indices);
        if (!rewritten) throw std::runtime_error("a shader cannot use the bounded descriptor layout: " + why);
        result = std::move(*rewritten);
        // A shader whose indices could not all become constants keeps the
        // capability (and fails on the Mali-G52): logged once.
        if (impl_->bounded_constant_indices && !impl_->bounded_lengths.compact()) {
            static std::atomic<bool> reported{false};
            const auto* code = reinterpret_cast<const uint32_t*>(result.data());
            for (size_t i = 5; i < result.size() / 4;) {
                const uint32_t count = code[i] >> 16, opcode = code[i] & 0xffff;
                if (!count || opcode != 17) break;  // the capabilities come first
                if (count >= 2 && code[i + 1] == 29 && !reported.exchange(true))
                    std::cerr << "NATIVE_DESCRIPTORS dynamic_indices_kept=1\n";
                i += count;
            }
        }
    }
    if (impl_ && impl_->spirv_1_3) {
        auto rewritten = spirv_1_3(result, &why);
        if (!rewritten) throw std::runtime_error("a shader cannot be SPIR-V 1.3: " + why);
        result = std::move(*rewritten);
    }
    return result;
}

bool NativeGraphics::initialized() const noexcept {
    return impl_ != nullptr;
}

void* NativeGraphics::host_window() const noexcept {
#ifdef _WIN32
    return nullptr;
#else
    return impl_ ? impl_->window : nullptr;
#endif
}

GraphicsBackend NativeGraphics::backend() const noexcept {
    return impl_ ? impl_->backend : selected_graphics_backend();
}

plume::RenderDevice& NativeGraphics::device() {
    if (!impl_) throw std::logic_error("native graphics is not initialized");
    if (!impl_->device) throw std::runtime_error("native graphics device is unavailable");
    return *impl_->device;
}

plume::RenderCommandQueue& NativeGraphics::queue() {
    if (!impl_) throw std::logic_error("native graphics is not initialized");
    if (!impl_->queue) throw std::runtime_error("native graphics queue is unavailable");
    return *impl_->queue;
}

void NativeGraphics::wait_idle(const std::function<bool()>& cancelled) {
    if (!impl_) throw std::logic_error("native graphics is not initialized");
    if (!impl_->device || !impl_->queue)
        throw std::runtime_error("native graphics synchronization objects are unavailable");
    if (cancelled && cancelled())
        throw std::runtime_error("native graphics idle wait was cancelled before queue synchronization");

    if (impl_->backend != GraphicsBackend::d3d12) {
        // Vulkan and D3D11: work is submitted in order: an empty list completing means
        // everything before it has.
        impl_->idle_list->begin();
        impl_->idle_list->end();
        const plume::RenderCommandList* lists[] = {impl_->idle_list.get()};
        impl_->queue->executeCommandLists(lists, 1, nullptr, 0, nullptr, 0, impl_->idle_signal.get());
        if (cancelled && cancelled()) {
            impl_->queue->waitForCommandFence(impl_->idle_signal.get());  // the list must not be reused in flight
            throw std::runtime_error("native graphics idle wait was cancelled");
        }
        impl_->queue->waitForCommandFence(impl_->idle_signal.get());
        return;
    }
#ifdef _WIN32

    if (!impl_->idle_fence)
        throw std::runtime_error("native graphics synchronization objects are unavailable");
    auto* const device = static_cast<plume::D3D12Device*>(impl_->device.get());
    auto* const queue = static_cast<plume::D3D12CommandQueue*>(impl_->queue.get());
    if (!device->d3d || !queue->d3d)
        throw std::runtime_error("native D3D12 synchronization objects are unavailable");
    if (impl_->idle_value >= UINT64_MAX - 1)
        throw std::runtime_error("native graphics idle fence value exhausted");

    const UINT64 completion_value = impl_->idle_value + 1;
    const HRESULT result = queue->d3d->Signal(impl_->idle_fence.Get(), completion_value);
    if (FAILED(result)) d3d_failure("D3D12 queue idle signal", result, device->d3d);
    impl_->idle_value = completion_value;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    for (;;) {
        if (cancelled && cancelled())
            throw std::runtime_error("native graphics idle wait was cancelled");
        const UINT64 completed = impl_->idle_fence->GetCompletedValue();
        if (completed == UINT64_MAX)
            d3d_failure("D3D12 queue idle completion", DXGI_ERROR_DEVICE_REMOVED, device->d3d);
        if (completed >= completion_value) return;
        if (std::chrono::steady_clock::now() >= deadline) {
            const HRESULT removed = device->d3d->GetDeviceRemovedReason();
            if (FAILED(removed)) d3d_failure("D3D12 queue idle completion", removed, device->d3d);
            throw std::runtime_error("D3D12 queue idle wait timed out after 5 seconds");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
#endif
}
}
