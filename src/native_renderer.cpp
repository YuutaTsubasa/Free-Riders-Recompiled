#include "native_renderer.h"
#include "native_pipeline_key.h"
#include "native_constant_upload.h"
#include "native_upload_batch.h"
#include "pipeline_manifest.h"
#include "pipeline_preparation_lanes.h"
#include "runtime_shader_cache.h"
#include "shader_set_use.h"
#include "spirv_bounded_descriptors.h"
#include "spirv_vertex_inputs.h"
#include "bounded_descriptor_cache.h"
#include "frame_keep.h"
#include "frame_blend_live.h"
#include <thread>
#include <exception>
#ifdef _WIN32
#include "plume_d3d11.h"
#include "plume_d3d12.h"
#include "d3d12_pipeline_library.h"
#include "pipeline_library_file.h"
#endif
#include "plume_vulkan.h"
#include "vulkan_shader_source.h"
#include "guest_memory.h"
#include "native_formats.h"
#include "native_graphics.h"
#include "native_presentation.h"
#include "native_raster_state.h"
#include "host_thread_stats.h"
#include <plume_render_interface.h>
#include <plume_render_interface_builders.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <bitset>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wrl/client.h>
#include <dxcapi.h>
#endif
#ifdef __ANDROID__
#include <android/log.h>
#endif
#if defined(__linux__) || defined(__ANDROID__)
#include <unistd.h>
#endif

namespace sfr {
namespace {
// A pipeline preparation line for game.log, and on Android for logcat too
// (the graphics self test on Firebase Test Lab runs several scenarios, and
// each start rewrites game.log).
void prewarm_log(const std::string& text) {
    std::cerr << text << '\n';
#ifdef __ANDROID__
    __android_log_print(ANDROID_LOG_INFO, "FreeRiders", "%s", text.c_str());
#endif
}

// The process's resident memory in MiB, or -1 where it is not read: a driver
// compiling a shader without end may also take memory without end (Issue #224
// ended with Android's low-memory reason).
long resident_mib() {
#if defined(__linux__) || defined(__ANDROID__)
    long pages = -1, resident = -1;
    if (FILE* file = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(file, "%ld %ld", &pages, &resident) != 2) resident = -1;
        std::fclose(file);
    }
    return resident < 0 ? -1 : long((int64_t(resident) * sysconf(_SC_PAGESIZE)) >> 20);
#else
    return -1;
#endif
}

std::string hex64(uint64_t value) {
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
    return text;
}
// Same binding model as Marathon Recompiled's D3D12 backend for XenosRecomp
// shaders: one bindless texture set bound as spaces 0..2 (2D, 2D array, cube),
// samplers in space 3, the survey UAV in space 4 (D3D12 only), and b0..b2 in space 4.
constexpr uint32_t texture_capacity = 4096, sampler_capacity = 256;
constexpr uint32_t null_2d = 0, null_2d_array = 1, null_cube = 2, first_texture = 3;
constexpr uint32_t zero_slot = 15;

constexpr uint64_t ring_size = 64ull << 20;
// The skinning palette constant buffer, as vertex_palette.cpp declares it.
constexpr uint64_t palette_bytes = 1024 * 16;

[[noreturn]] void unsupported(uint32_t value, const std::string& detail) {
    throw RuntimeStop("native-draw", value, detail);
}

uint64_t align(uint64_t value, uint64_t alignment) { return (value + alignment - 1) / alignment * alignment; }

// Content hash of guest texture bytes (checked range, read directly).
uint64_t content_hash(const uint8_t* data, uint64_t size) {
    uint64_t hash = 0xcbf29ce484222325ull ^ size;
    uint64_t i = 0;
    for (; i + 8 <= size; i += 8) {
        uint64_t word;
        std::memcpy(&word, data + i, 8);
        hash = (hash ^ word) * 0x100000001b3ull;
        hash ^= hash >> 29;
    }
    for (; i < size; ++i) hash = (hash ^ data[i]) * 0x100000001b3ull;
    return hash;
}

#ifdef _WIN32
// Links XenosRecomp pixel-shader libraries with their specialization constants
// using the DXC that built the shader cache (DXC links no libraries of another
// version): XenosRecomp's dxc-bin in the checkout (the working directory), a
// release's own copy in SFR_DXC_LIBRARY (the directory holding dxcompiler.dll).
class DxcLinker {
public:
    DxcLinker() {
        std::wstring directory =
            (std::filesystem::current_path() / L"tools\\XenosRecomp\\thirdparty\\dxc-bin\\bin\\x64\\").wstring();
        if (const wchar_t* chosen = _wgetenv(L"SFR_DXC_LIBRARY"); chosen && *chosen)
            directory = std::wstring(chosen) + L"\\";
        // dxcompiler loads dxil.dll by name for signing; load it first from the same directory.
        LoadLibraryW((directory + L"dxil.dll").c_str());
        module_ = LoadLibraryW((directory + L"dxcompiler.dll").c_str());
        if (!module_) unsupported(GetLastError(), "dxcompiler.dll is unavailable");
        auto create = reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(module_, "DxcCreateInstance"));
        if (!create || FAILED(create(CLSID_DxcCompiler, IID_PPV_ARGS(compiler_.GetAddressOf()))) ||
            FAILED(create(CLSID_DxcLinker, IID_PPV_ARGS(linker_.GetAddressOf()))) ||
            FAILED(create(CLSID_DxcUtils, IID_PPV_ARGS(utils_.GetAddressOf()))))
            unsupported(0, "DXC compiler, linker or utilities are unavailable");
    }
    std::vector<uint8_t> link(std::span<const uint8_t> library, uint32_t spec_constants) {
        const std::string hlsl = "export uint g_SpecConstants() { return " + std::to_string(spec_constants) + "; }";
        DxcBuffer source{hlsl.data(), hlsl.size(), DXC_CP_ACP};
        const wchar_t* arguments[] = {L"-T", L"lib_6_3"};
        Microsoft::WRL::ComPtr<IDxcResult> compiled;
        Microsoft::WRL::ComPtr<IDxcBlob> spec;
        HRESULT status = S_OK;
        if (FAILED(compiler_->Compile(&source, arguments, 2, nullptr, IID_PPV_ARGS(compiled.GetAddressOf()))) ||
            FAILED(compiled->GetStatus(&status)) || FAILED(status) ||
            FAILED(compiled->GetResult(spec.GetAddressOf())))
            unsupported(spec_constants, "specialization-constant library did not compile");
        Microsoft::WRL::ComPtr<IDxcBlobEncoding> shader;
        if (FAILED(utils_->CreateBlob(library.data(), uint32_t(library.size()), DXC_CP_ACP, shader.GetAddressOf())))
            unsupported(0, "shader library blob creation failed");
        const std::wstring spec_name = L"SpecConstants_" + std::to_wstring(spec_constants);
        const std::wstring shader_name = L"Shader_" + std::to_wstring(++libraries_);
        linker_->RegisterLibrary(spec_name.c_str(), spec.Get());
        linker_->RegisterLibrary(shader_name.c_str(), shader.Get());
        const wchar_t* names[] = {spec_name.c_str(), shader_name.c_str()};
        Microsoft::WRL::ComPtr<IDxcOperationResult> linked;
        Microsoft::WRL::ComPtr<IDxcBlob> output;
        if (FAILED(linker_->Link(L"shaderMain", L"ps_6_0", names, 2, nullptr, 0, linked.GetAddressOf())) ||
            FAILED(linked->GetStatus(&status)) || FAILED(status) || FAILED(linked->GetResult(output.GetAddressOf())) || !output) {
            Microsoft::WRL::ComPtr<IDxcBlobEncoding> errors;
            if (linked) linked->GetErrorBuffer(errors.GetAddressOf());
            std::string message = "pixel shader link failed";
            if (errors && errors->GetBufferSize())
                message += ": " + std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize());
            unsupported(spec_constants, message);
        }
        const auto* bytes = static_cast<const uint8_t*>(output->GetBufferPointer());
        return {bytes, bytes + output->GetBufferSize()};
    }
private:
    HMODULE module_ = nullptr;
    Microsoft::WRL::ComPtr<IDxcCompiler3> compiler_;
    Microsoft::WRL::ComPtr<IDxcLinker> linker_;
    Microsoft::WRL::ComPtr<IDxcUtils> utils_;
    uint32_t libraries_ = 0;
};
#endif

std::unique_ptr<plume::RenderPipeline> create_draw_pipeline(plume::RenderDevice& device,
        const plume::RenderPipelineLayout* layout, const NativeDraw& draw, GraphicsBackend backend,
        plume::RenderFormat depth_format, const plume::RenderShader* depth_flip = nullptr, bool clips_depth = false) {
    const std::array<plume::RenderInputSlot, 2> slots{plume::RenderInputSlot(0, draw.stride),
                                                       plume::RenderInputSlot(zero_slot, 0)};
        plume::RenderGraphicsPipelineDesc desc;
        desc.pipelineLayout = layout;
        desc.vertexShader = draw.vertex_shader;
        // Only under an inverted viewport the device cannot invert (native_depth_flip.h).
        desc.geometryShader = depth_flip;
        desc.pixelShader = draw.pixel_shader;
        const plume::RenderSpecConstant spec(0, draw.pixel_spec_constants);
        if (draw.pixel_spec_constants) {
            desc.specConstants = &spec;
            desc.specConstantsCount = 1;
        }
        desc.primitiveTopology = draw.topology;
        desc.cullMode = draw.cull;
        desc.depthEnabled = draw.depth_enabled;
        desc.depthWriteEnabled = draw.depth_write;
        desc.depthFunction = draw.depth_function;
        // Clipped rather than clamped where NativeGraphics::clips_depth says (Issue #344).
        desc.depthClipEnabled = clips_depth;
        desc.stencilEnabled = draw.stencil_enabled;
        if (draw.stencil_enabled) {
            desc.stencilReference = draw.stencil_reference;
            desc.stencilReadMask = draw.stencil_read_mask;
            desc.stencilWriteMask = draw.stencil_write_mask;
            desc.stencilFrontFace = draw.stencil_front;
            desc.stencilBackFace = draw.stencil_back;
        }
        desc.depthTargetFormat = depth_format;
        desc.renderTargetCount = 1;
        desc.renderTargetFormat[0] = plume::RenderFormat::B8G8R8A8_UNORM;
        desc.renderTargetBlend[0] = draw.blend.description(draw.write_mask);
        desc.inputSlots = slots.data();
        desc.inputSlotsCount = uint32_t(slots.size());
        desc.inputElements = draw.elements.data();
        desc.inputElementsCount = uint32_t(draw.elements.size());
        // A device with fewer vertex attributes than the draw declares (an
        // old Mali's 16, Issue #169): only what the shader reads, at the
        // locations its inputs were compacted to (spirv_vertex_inputs.h).
        std::vector<plume::RenderInputElement> compacted;
        if (const auto inputs = VertexInputUse::of(draw.vertex_shader)) {
            compacted = compact_vertex_elements(std::span<const plume::RenderInputElement>(draw.elements), *inputs);
            desc.inputElements = compacted.data();
            desc.inputElementsCount = uint32_t(compacted.size());
        }
        auto pipeline = device.createGraphicsPipeline(desc);
        if (!pipeline) return {};
        if (backend == GraphicsBackend::vulkan) {
            if (static_cast<plume::VulkanGraphicsPipeline*>(pipeline.get())->vk == VK_NULL_HANDLE) return {};
        }
#ifdef _WIN32
        else if (backend == GraphicsBackend::d3d11) {
            if (!static_cast<plume::D3D11GraphicsPipeline*>(pipeline.get())->valid) return {};
        }
        else if (!static_cast<plume::D3D12GraphicsPipeline*>(pipeline.get())->d3d) return {};
#endif
        return pipeline;
}

// The pipeline as above; when the driver refuses it and its shaders lost
// their dispatch loops (spirv_dispatch_loop.h), the same pipeline with the
// loops kept (NativeGraphics::with_dispatch_loop). An Adreno 740 (driver
// 512.676) failed to link 17 of the game's 455 without them ("Failed to link
// shaders.", VK_ERROR_UNKNOWN), each with one of 11 large vertex shaders, and
// the game stopped at the first such draw.
// One line in game.log names each pipeline made so. fallback_lock: held
// while the fallback makes its shaders, for callers on several threads.
std::unique_ptr<plume::RenderPipeline> create_draw_pipeline(NativeGraphics& graphics,
        const plume::RenderPipelineLayout* layout, const NativeDraw& draw, const plume::RenderShader* depth_flip,
        const std::string& what, std::mutex* fallback_lock = nullptr) {
    auto pipeline = create_draw_pipeline(graphics.device(), layout, draw, graphics.backend(), graphics.depth_format(),
                                         depth_flip, graphics.clips_depth());
    if (pipeline || !graphics.removes_dispatch_loops()) return pipeline;
    std::unique_lock<std::mutex> lock;
    if (fallback_lock) lock = std::unique_lock(*fallback_lock);
    const auto* vertex = graphics.with_dispatch_loop(draw.vertex_shader);
    const auto* pixel = graphics.with_dispatch_loop(draw.pixel_shader);
    if (!vertex && !pixel) return pipeline;
    NativeDraw kept = draw;
    if (vertex) kept.vertex_shader = vertex;
    if (pixel) kept.pixel_shader = pixel;
    pipeline = create_draw_pipeline(graphics.device(), layout, kept, graphics.backend(), graphics.depth_format(),
                                    depth_flip, graphics.clips_depth());
    std::cerr << "NATIVE_DISPATCH_LOOP_FALLBACK " << what << " vertex=" << (vertex != nullptr)
              << " pixel=" << (pixel != nullptr) << " made=" << (pipeline != nullptr) << '\n';
    return pipeline;
}

void report_vulkan_formats(NativeGraphics& graphics);

// Most phone GPUs have no BC (DXT) formats; their textures are decoded to
// RGBA8 on the CPU. SFR_DECODE_BC=1 forces that path where BC exists.
bool block_compression_supported(NativeGraphics& graphics) {
    static const bool supported = [&] {
        if (const char* forced = std::getenv("SFR_DECODE_BC"); forced && *forced == '1') return false;
        if (graphics.backend() != GraphicsBackend::vulkan) return true;
        VkPhysicalDeviceFeatures features{};
        vkGetPhysicalDeviceFeatures(static_cast<plume::VulkanDevice&>(graphics.device()).physicalDevice, &features);
        return features.textureCompressionBC == VK_TRUE;
    }();
    static const bool reported = [&] {
        std::cerr << "NATIVE_TEXTURE_BC supported=" << supported << '\n';
        report_vulkan_formats(graphics);
        return true;
    }();
    (void)reported;
    return supported;
}

// Where BC is missing, BC1 textures become ASTC 4x4 when the device samples
// it (Mali): a quarter of RGBA8's memory and memory traffic. SFR_TEXTURE_ASTC=0
// decodes them to RGBA8 as before.
bool astc_supported(NativeGraphics& graphics) {
    static const bool supported = [&] {
        if (const char* value = std::getenv("SFR_TEXTURE_ASTC"); value && *value == '0') return false;
        if (graphics.backend() != GraphicsBackend::vulkan) return false;
        const VkPhysicalDevice physical = static_cast<plume::VulkanDevice&>(graphics.device()).physicalDevice;
        VkPhysicalDeviceFeatures features{};
        vkGetPhysicalDeviceFeatures(physical, &features);
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_ASTC_4x4_UNORM_BLOCK, &properties);
        const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        return features.textureCompressionASTC_LDR == VK_TRUE && (properties.optimalTilingFeatures & needed) == needed;
    }();
    static const bool reported = [] {
        std::cerr << "NATIVE_TEXTURE_ASTC supported=" << supported << '\n';
        return true;
    }();
    (void)reported;
    return supported;
}

// The launcher's Anisotropic filtering (SFR_ANISOTROPY), within what the
// device samples: Vulkan needs the samplerAnisotropy feature and caps it at
// maxSamplerAnisotropy (Direct3D 12 and 11 always allow 16). Below 2 is off.
uint32_t device_anisotropy(NativeGraphics& graphics) {
    uint32_t level = anisotropy_level(), limit = 16;
    if (level && graphics.backend() == GraphicsBackend::vulkan) {
        const VkPhysicalDevice physical = static_cast<plume::VulkanDevice&>(graphics.device()).physicalDevice;
        VkPhysicalDeviceFeatures features{};
        vkGetPhysicalDeviceFeatures(physical, &features);
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        limit = features.samplerAnisotropy == VK_TRUE ? uint32_t(properties.limits.maxSamplerAnisotropy) : 0u;
        level = (std::min)(level, limit);
    }
    if (level < 2) level = 0;
    std::cerr << "NATIVE_ANISOTROPY level=" << level << " requested=" << anisotropy_level() << " device_max=" << limit << '\n';
    return level;
}

// What the Vulkan driver supports of the formats the game needs, logged once.
// A format a driver cannot sample or fetch shows up as wrong colours or
// missing geometry, so a report from an unfamiliar device says in one line
// whether that is the cause. (An Adreno 750 supports all of them.)
void report_vulkan_formats(NativeGraphics& graphics) {
    if (graphics.backend() != GraphicsBackend::vulkan) return;
    const VkPhysicalDevice physical = static_cast<plume::VulkanDevice&>(graphics.device()).physicalDevice;
    struct Entry { const char* name; VkFormat format; VkFormatFeatureFlags needed; };
    static const Entry entries[] = {
        {"BC1", VK_FORMAT_BC1_RGBA_UNORM_BLOCK, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT},
        {"BC2", VK_FORMAT_BC2_UNORM_BLOCK, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT},
        {"BC3", VK_FORMAT_BC3_UNORM_BLOCK, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT},
        {"RGBA8", VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT},
        {"BGRA8", VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT},
        {"BGRA8 target", VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT},
        {"R8", VK_FORMAT_R8_UNORM, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT},
        {"RGBA16F", VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT},
        {"D32S8 target", VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT},
        {"vertex SHORT4N", VK_FORMAT_R16G16B16A16_SNORM, VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT},
        {"vertex SHORT2N", VK_FORMAT_R16G16_SNORM, VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT},
        {"vertex USHORT4N", VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT},
        {"vertex USHORT2N", VK_FORMAT_R16G16_UNORM, VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT},
        {"vertex UBYTE4", VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT},
        {"vertex SHORT4", VK_FORMAT_R16G16B16A16_SINT, VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT},
        {"vertex FLOAT16_4", VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT},
        {"vertex FLOAT3", VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT},
    };
    std::string missing;
    for (const auto& entry : entries) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(physical, entry.format, &properties);
        const VkFormatFeatureFlags features = (entry.needed & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)
            ? properties.bufferFeatures : properties.optimalTilingFeatures;
        if (!(features & entry.needed)) missing += std::string(missing.empty() ? "" : ", ") + entry.name;
    }
    std::cerr << "NATIVE_FORMATS missing=" << (missing.empty() ? "none" : missing) << '\n';
    // The device's Vulkan version and where its buffer device addresses come
    // from: a Vulkan 1.1 driver has only the extension's entry point, and the
    // renderer takes an address at every draw (Issues #85 and #88, an Adreno
    // 730). The instance-level pointers say nothing here: they are the
    // loader's, never null, so the device's own entry point is what counts.
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical, &properties);
    std::cerr << "NATIVE_VULKAN api=" << VK_API_VERSION_MAJOR(properties.apiVersion) << '.'
              << VK_API_VERSION_MINOR(properties.apiVersion) << '.' << VK_API_VERSION_PATCH(properties.apiVersion)
              << " device_address=" << plume::VulkanDevice::bufferDeviceAddressEntryPoint() << '\n';
}

// A guest GPU physical address as a readable virtual address. Physical
// allocations are mapped in the 0xE0000000 view (GPU address + 4 KiB) or the
// 0xA0000000/0xC0000000 views.
std::optional<uint32_t> readable_view(GuestMemory& memory, uint32_t physical, uint64_t size) {
    for (uint64_t candidate : {uint64_t(physical) + 0xE0000000u - 0x1000u, uint64_t(physical) | 0xA0000000u,
                               uint64_t(physical) | 0xC0000000u}) {
        if (candidate > 0xFFFFFFFFu) continue;
        // Asked rather than thrown: this runs for every texture of every draw
        // and an exception costs microseconds (docs/performance.md).
        if (memory.readable(candidate, size)) return uint32_t(candidate);
    }
    return std::nullopt;
}

uint32_t guest_view(GuestMemory& memory, uint32_t physical, uint64_t size) {
    if (const auto view = readable_view(memory, physical, size)) return *view;
    unsupported(physical, "texture data is not mapped in any physical view");
}
}

struct BoundedDescriptors;

// Whether the frame metrics are on (as guest_graphics_hooks.cpp turns them
// on), so the renderer's own timers are worth their clock reads.
static bool frame_metrics_timed() {
    static const bool timed = [] {
        const char* metrics = std::getenv("SFR_FRAME_METRICS");
        const char* trace = std::getenv("SFR_TRACE_GRAPHICS");
        return metrics ? *metrics != '0' : !trace || *trace != '0';
    }();
    return timed;
}

// Guest textures are created with the mip chain the title stores (at the
// fetch's mip address, see texture_mip_levels), and samplers take the fetch's
// mip range and LOD bias. SFR_TEXTURE_MIPS=0: every texture has its base level
// only, and distant surfaces sample the full-size image.
static bool texture_mips_enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("SFR_TEXTURE_MIPS");
        const bool on = !value || *value != '0';
        std::cerr << "NATIVE_TEXTURE_MIPS enabled=" << on << '\n';
        return on;
    }();
    return enabled;
}

struct NativeRenderer::Impl {
    // What the presentation's current command list has bound (its
    // list_generation): the layout, sets and zero stream stay bound from draw
    // to draw, so only the first draw of a list binds them, and the pipeline
    // is set only when it changes. Rebinding them all for every draw cost
    // more than a millisecond a race frame on D3D12 (a root signature
    // change drops every root argument).
    uint64_t bound_generation = ~0ull;
    const plume::RenderPipeline* bound_pipeline = nullptr;
    // Shader stages (bit 0 vertex, bit 1 pixel) that ran a pipeline not
    // reading the texture and sampler sets since they were bound (Apple).
    uint8_t stale_set_stages = 0;
    NativeGraphics& graphics;
    NativePresentation& presentation;
    std::unique_ptr<plume::RenderPipelineLayout> layout;
    std::unique_ptr<plume::RenderDescriptorSet> textures, samplers, survey;
    std::unique_ptr<plume::RenderBuffer> survey_buffer, zero_buffer;
    // Descriptors first_texture and up: texture_objects[index - first_texture].
    std::vector<std::unique_ptr<plume::RenderTexture>> texture_objects;
    std::vector<std::unique_ptr<plume::RenderTextureView>> texture_views;
    // Descriptors 0..2 (null_2d, null_2d_array, null_cube), kept apart: in
    // texture_objects they sat where the first real textures go, which
    // replaced (and destroyed) them while descriptors 0..2 still used them.
    std::array<std::unique_ptr<plume::RenderTexture>, first_texture> null_objects;
    std::array<std::unique_ptr<plume::RenderTextureView>, first_texture> null_views;
    std::vector<std::unique_ptr<plume::RenderSampler>> sampler_objects;
    std::map<std::array<uint32_t, 4>, uint32_t> texture_indices;
    // Guest physical range of each cached texture, for invalidation on CPU writes.
    // dynamic: the CPU has rewritten this memory before (lock or watched
    // write); such textures are compared by content hash at their first use
    // in each frame (the planes may be write-combined, uncached memory).
    // mip_begin..mip_end: the mip levels stored outside the base's range
    // (empty without SFR_TEXTURE_MIPS). bytes: the native texture's size.
    struct TextureRange { std::array<uint32_t, 4> key; uint64_t begin, end; uint64_t hash; bool dynamic;
                          uint64_t checked_frame = 0; uint64_t seen_frame = 0; uint32_t epoch = 0;
                          uint64_t mip_begin = 0, mip_end = 0, bytes = 0;
                          // Which of the three views of the base and of the
                          // mips are readable (bits 0-2, 4-6), as of
                          // GuestMemory::layout_version views_version.
                          uint64_t views_version = 0; uint8_t view_mask = 0;
                          // The memory's watch_changes() before the walk that
                          // last found those views unwritten since epoch, and
                          // the views it walked (none: ~0). Issue #515.
                          uint64_t unwritten_changes = ~0ull, unwritten_version = 0; };
    uint64_t texture_bytes = 0;  // native bytes of the textures in texture_ranges
    uint64_t frame = 1;  // counts flushes
    // Opt-in probe only: compare CPU bytes, never read write-combined uploads.
    // Actual uploads and bindings remain unchanged while measuring reuse.
    struct ConstantReuseProbe {
        std::array<std::array<uint32_t, 1024>, 2> previous{};
        bool valid = false;
        uint64_t uploaded = 0, reusable = 0;
    };
    std::unique_ptr<ConstantReuseProbe> constant_reuse_probe;
    std::unique_ptr<std::array<NativeConstantUpload, 2>> constant_uploads;
    // Only the constants a draw's shaders read go into the ring (SFR_CONSTANT_RUNS,
    // default on); SFR_TEST_CONSTANT_POISON=1 fills the rest of each 4 KiB
    // block with NaNs first, which shows on screen if a shader reads one.
    bool constant_runs = constant_runs_enabled(), constant_poison = false;
    // SFR_CONSTANT_TIMING=1: the constant writes' time and bytes per draw.
    struct ConstantTiming { uint64_t ns = 0, bytes = 0, draws = 0; };
    std::unique_ptr<ConstantTiming> constant_timing;
    uint64_t constant_saved_bytes = 0;
    std::set<uint64_t> dynamic_ranges;  // physical starts of rewritten textures
    std::map<uint32_t, TextureRange> texture_ranges;  // by descriptor index
    // A slot index from a key hash: its high bits after one more multiply,
    // since the keys' low bits barely move (guest addresses are aligned, and
    // multiplying an aligned address leaves the product's low bits zero).
    static size_t slot_of(uint64_t hash, unsigned slot_bits) noexcept {
        hash ^= hash >> 31;
        return size_t((hash * 0x9E3779B97F4A7C15ull) >> (64 - slot_bits));
    }
    // In front of texture_indices and texture_ranges: the descriptor and
    // range each recently asked key found. Both maps hold thousands of
    // textures, and their two tree walks for the first lookup of each
    // texture in a frame were most of texture()'s 3% of an AYN Thor race's
    // main thread (Issue #176). The ranges' map nodes stay where they are
    // until erased, and texture_set_version moves whenever a texture is
    // made or dropped, which retires every slot.
    struct TextureLookup {
        std::array<uint32_t, 4> key{};
        uint32_t index = 0;
        TextureRange* range = nullptr;
        uint64_t version = 0;
    };
    static constexpr unsigned texture_lookup_bits = 12;
    std::array<TextureLookup, size_t(1) << texture_lookup_bits> texture_lookups{};
    uint64_t texture_set_version = 1;
    TextureLookup& texture_lookup_slot(const std::array<uint32_t, 4>& key) {
        uint64_t hash = 0;
        for (const uint32_t word : key) hash = (hash ^ word) * 0x100000001b3ull;
        return texture_lookups[slot_of(hash, texture_lookup_bits)];
    }
    // Destination address of a resolve to its descriptor index (the copy of
    // the framebuffer the title samples afterwards).
    std::map<uint32_t, uint32_t> resolved_targets;
    // Each destination's own copy, once it has one: the descriptor and the
    // texture's size and format (the source surface's at the resolve).
    struct OwnResolve { uint32_t index, width, height; plume::RenderFormat format; };
    std::map<uint32_t, OwnResolve> resolved_own;
    // A render surface's colour or depth texture as a sampled descriptor,
    // for the resolves aliased to it. Permanent: never released.
    std::unordered_map<const plume::RenderTexture*, uint32_t> surface_views;
    std::set<uint32_t> alias_indices;
    struct Alias {
        uint32_t physical;
        plume::RenderTexture* source;
        uint32_t width, height;
        plume::RenderFormat format;
        bool depth;
    };
    // By surface: destinations still sampling it.
    std::unordered_map<const void*, std::vector<Alias>> pending_aliases;
    uint32_t take_texture_index() {
        uint32_t index;
        if (!free_texture_indices.empty()) {
            index = free_texture_indices.back();
            free_texture_indices.pop_back();
        } else {
            index = first_texture + next_texture_index++;
        }
        if (index >= texture_capacity) throw RuntimeStop("native-texture", index, "native texture descriptor capacity exhausted");
        const size_t slot = index - first_texture;
        if (texture_objects.size() <= slot) {
            texture_objects.resize(slot + 1);
            texture_views.resize(slot + 1);
        }
        return index;
    }
    std::bitset<texture_capacity> resolved_texture_indices;
    // Own resolve copies made at an earlier render scale (a resized window,
    // Issue #365) and not resolved to since: their logical/physical ratio,
    // which the draws that sample them use instead of the current one.
    std::unordered_map<uint32_t, std::array<float, 2>> stale_resolve_scale;
    // Resolves out of a surface with a ratio of its own (a shadow map at the
    // launcher's Shadow resolution, NativePresentation::target_own_scale):
    // that ratio, before an older copy's or the current one.
    std::unordered_map<uint32_t, std::array<float, 2>> own_resolve_scale;
    void note_own_scale(uint32_t index, const std::optional<std::array<float, 2>>& ratio) {
        if (ratio) own_resolve_scale[index] = *ratio;
        else own_resolve_scale.erase(index);
    }
    // The resolved-texture ratio of a draw sampling these descriptors, and
    // which of them it marks (SharedConstants::resolved_texture_scale): the
    // current render scale's, or an older copy's where one is sampled with no
    // current one. False when no descriptor needs it (all at 1:1).
    bool resolved_scale(const SharedConstants& shared, std::array<float, 2>& scale, uint32_t& marked) const;
    // Changes whenever texture() could answer the same fetch words
    // differently: a new frame, a resolve, a texture made or dropped.
    uint64_t texture_generation = 0;
    // A resolve to where the last one went (the same destination, frame
    // after frame, at its own descriptor) changes no answer of texture(), so
    // it leaves the generation alone: two dozen resolves a frame each made
    // the next draws look every bound texture up again.
    void resolve_to(uint32_t physical, uint32_t index) {
        const auto [at, inserted] = resolved_targets.try_emplace(physical, index);
        if (!inserted && at->second == index) return;
        at->second = index;
        ++texture_generation;
    }
    std::optional<uint32_t> placeholder;  // flat white texture (investigation)
    std::vector<uint32_t> free_texture_indices;
    uint32_t next_texture_index = 0;
    std::map<std::array<uint32_t, 2>, uint32_t> sampler_indices;
    std::unordered_map<uint64_t, std::unique_ptr<plume::RenderShader>> linked;
    // Hashed: an ordered map compared ~100-byte keys byte by byte down the
    // tree for every draw (3% of a race frame's main thread).
    struct KeyHash {
        size_t operator()(const std::vector<uint8_t>& key) const noexcept {
            uint64_t hash = 0xcbf29ce484222325ull;
            size_t i = 0;
            for (; i + 8 <= key.size(); i += 8) {
                uint64_t word;
                std::memcpy(&word, key.data() + i, 8);
                hash = (hash ^ word) * 0x100000001b3ull;
                hash ^= hash >> 29;
            }
            for (; i < key.size(); ++i) hash = (hash ^ key[i]) * 0x100000001b3ull;
            return size_t(hash);
        }
    };
    std::unordered_map<std::vector<uint8_t>, std::shared_ptr<plume::RenderPipeline>, KeyHash> pipelines;
    std::unordered_map<std::vector<uint8_t>, std::shared_ptr<plume::RenderPipeline>, KeyHash> recipe_pipelines;
    // The same, with z flipped by a geometry shader: draws under an inverted
    // viewport on a device that cannot invert one (native_depth_flip.h).
    std::unordered_map<std::vector<uint8_t>, std::shared_ptr<plume::RenderPipeline>, KeyHash> flipped_pipelines;
    std::unordered_map<std::vector<uint8_t>, std::shared_ptr<plume::RenderPipeline>, KeyHash> recipe_flipped_pipelines;
    std::map<std::vector<uint8_t>, PipelineRecipe> recipes;
    // The previous draw's key and its entry in pipelines.
    std::vector<uint8_t> last_pipeline_key;
    std::shared_ptr<plume::RenderPipeline>* last_pipeline = nullptr;
    bool last_pipeline_flipped = false;
    std::unordered_map<const ShaderCacheEntry*, std::unique_ptr<plume::RenderShader>> prepared_shaders;
    std::filesystem::path learned_manifest;
    bool manifest_dirty = false, preparation_started = false;
    std::chrono::steady_clock::time_point manifest_saved_at{};
    uint64_t prewarm_hits = 0;
    void save_manifest() noexcept;
    // Texture uploads are submitted without waiting, so their command lists
    // rotate: a list is only recorded again once the submission that used it
    // has finished. Kept for the legacy upload diagnostic path.
    static constexpr uint32_t upload_lists = 4;
    struct Upload {
        std::unique_ptr<plume::RenderCommandList> list;
        std::unique_ptr<plume::RenderCommandFence> fence;
        bool in_flight = false;
        // The staging buffers of the submission this slot last made: freed
        // when the slot is waited for, which is the only moment the GPU is
        // known to have finished reading them.
        std::vector<std::unique_ptr<plume::RenderBuffer>> staging;
    };
    std::array<Upload, upload_lists> uploads;
    uint32_t upload_slot = 0;
    std::unique_ptr<NativeUploadBatch> upload_batch;
    uint64_t batch_submissions_seen = 0;
    double batch_wait_ms_seen = 0;
    std::vector<std::unique_ptr<plume::RenderBuffer>> retired;
#ifdef _WIN32
    std::unique_ptr<DxcLinker> dxc;
    // The pixel shaders DXC linked (specialized), kept beside the pipeline
    // library as d3d12-linked.bin, so a later start links none it has seen.
    // SFR_LINKED_SHADER_CACHE=0 (or SFR_PIPELINE_CACHE=0) links every one.
    struct LinkedShaderFile {
        std::filesystem::path path;
        LinkedShaders shaders;
        bool opened = false, enabled = false, dirty = false;
        size_t cached = 0, made = 0;
        static PipelineLibraryIdentity identity() {
            PipelineLibraryIdentity id;
            id.build = d3d12_build_identity() + " dxc-link-1";
            return id;
        }
        void open() {
            if (opened) return;
            opened = true;
            const char* setting = std::getenv("SFR_LINKED_SHADER_CACHE");
            const char* cache = std::getenv("SFR_PIPELINE_CACHE");
            enabled = !(setting && *setting == '0') && !(cache && *cache == '0');
            if (!enabled) return;
            path = d3d12_pipeline_library_path().parent_path() / "d3d12-linked.bin";
            std::string reason = "missing";
            const auto bytes = read_pipeline_library_file(path);
            if (!bytes.empty()) decode_linked_shaders(bytes, identity(), shaders, reason);
            std::cerr << "LINKED_SHADER_CACHE loaded=" << shaders.size() << (shaders.empty() ? " reason=" + reason : "")
                      << " path=" << path.generic_string() << '\n';
        }
        void save() {
            if (!enabled || !dirty) return;
            const auto started = std::chrono::steady_clock::now();
            const bool saved = write_pipeline_library_file(path, encode_linked_shaders(identity(), shaders));
            if (saved) dirty = false;
            std::cerr << "LINKED_SHADER_CACHE saved=" << saved << " shaders=" << shaders.size() << " save_ms="
                      << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count()
                      << '\n';
        }
    } linked_file;
#endif
    uint32_t draws = 0;
    uint32_t pipelines_created = 0;
    double pipeline_ms = 0;
    uint32_t ring_flushes = 0, textures_uploaded = 0, resolve_copies = 0, resolve_swaps = 0, texture_rewrites_same = 0;
    double texture_ms = 0;
    // Two upload rings: while the GPU renders one frame from one, the next
    // frame fills the other (NativePresentation::after_flush). Three while
    // race frames are kept to be run again (NativePresentation::keeps_frames,
    // docs/frame-interpolation.md step 6): frame N runs again while N+1 is
    // shown and the guest fills N+2. lifetime also says when released texture
    // slots may be given out again.
    static constexpr int max_rings = 3;
    std::unique_ptr<plume::RenderBuffer> rings[max_rings];
    uint8_t* rings_mapped[max_rings] = {};
    int ring_index = 0;
    sfr::interp::FrameLifetime lifetime;
    int ring_of(const plume::RenderBuffer* upload) const {
        for (int i = 1; i < max_rings; ++i)
            if (upload == rings[i].get()) return i;
        return 0;
    }
    uint64_t ring_offset = 0;
    // Vulkan: the uniform buffers each draw binds at its offsets in the ring
    // (set 2): vertex and pixel constants, shared constants, the skinning
    // palette and the loop constants. A range may reach past a draw's own
    // data (an absent palette), so the rings keep uniform_slack spare bytes.
    static constexpr std::array<uint64_t, 5> uniform_ranges{4096, 4096, 512, 16384, 256};
    static constexpr uint64_t uniform_slack = 32768;
    std::array<std::unique_ptr<plume::RenderDescriptorSet>, max_rings> uniform_sets;
    // vertex_cache's entries, by guest address (first readable view), size
    // and layout; buffers are never changed once filled, and ones dropped are
    // kept until the frames that may read them have finished.
    struct VertexKey {
        uint32_t address; uint64_t bytes, layout;
        bool operator==(const VertexKey&) const = default;
    };
    struct VertexKeyHash {
        size_t operator()(const VertexKey& k) const noexcept {
            return size_t((uint64_t(k.address) * 0x9E3779B97F4A7C15ull) ^ (k.bytes * 0xC2B2AE3D27D4EB4Full) ^ k.layout);
        }
    };
    struct VertexEntry {
        std::unique_ptr<plume::RenderBuffer> buffer;
        std::array<uint32_t, 3> views{};
        uint32_t view_count = 0;
        uint32_t epoch = 0;
        uint64_t last_frame = 0, size = 0;
        // Rewritten at consecutive lookups: with page protection recording
        // the writes (GuestMemory::direct_guest_access) each rewrite is a
        // fault, so a buffer the title fills every frame is copied without
        // being watched until dynamic_until.
        uint32_t rewrites = 0;
        uint64_t dynamic_until = 0;
        // Where it was looked up from, to forget that key with the entry.
        uint32_t physical = 0;
        // The memory's watch_changes() before the last look that found the
        // views unwritten since epoch (none: ~0): while nothing in their
        // groups has changed since, they still are (Issue #515).
        uint64_t unwritten_changes = ~0ull;
    };
    std::unordered_map<VertexKey, VertexEntry, VertexKeyHash> vertex_entries;
    // The entry's key by physical address, so a lookup finds a known buffer
    // without asking which of the three views are readable: for the views
    // that are not, readable() searched the committed regions, and every
    // cached draw asked it three times (Issue #65).
    struct PhysicalKey {
        uint32_t physical; uint64_t bytes, layout;
        bool operator==(const PhysicalKey&) const = default;
    };
    struct PhysicalKeyHash {
        size_t operator()(const PhysicalKey& k) const noexcept {
            return size_t((uint64_t(k.physical) * 0x9E3779B97F4A7C15ull) ^ (k.bytes * 0xC2B2AE3D27D4EB4Full) ^ k.layout);
        }
    };
    std::unordered_map<PhysicalKey, VertexKey, PhysicalKeyHash> keys_by_physical;
    static constexpr size_t max_physical_keys = 262144;
    // In front of both maps: the entry each recently drawn range found, by
    // its physical key. The two map lookups were 4.5% of the main thread of
    // an AYN Thor race (the key map grows to a quarter of a million ranges,
    // so most lookups missed the cache); a frame draws the same few hundred
    // ranges again. Entries stay where they are until erased (unordered_map
    // nodes). An entry's own physical key is the only one that leads to it
    // (its first view is a one-to-one function of the physical address), so
    // forgetting it clears that key's slot; clearing the key map moves
    // vertex_generation on, which retires the whole memo. Sixteen thousand
    // slots: a race keeps tens of thousands of ranges, and with 4096 a fifth
    // of its lookups found another range in the slot (an eighth with these).
    struct VertexMemo {
        PhysicalKey key{};
        VertexEntry* entry = nullptr;
        uint64_t generation = 0;
    };
    // The slot by the hash's high bits (slot_of): its low fourteen bits, as
    // the slot was taken before, came mostly from the size and layout, since
    // the physical addresses' low bits barely move (Issue #176: of a Windows
    // race's lookups, 8.8% went on to the maps; now 5.9%).
    static constexpr unsigned vertex_memo_bits = 14;
    std::array<VertexMemo, size_t(1) << vertex_memo_bits> vertex_memo{};
    VertexMemo& memo_slot(const PhysicalKey& key) { return vertex_memo[slot_of(PhysicalKeyHash{}(key), vertex_memo_bits)]; }
    uint64_t vertex_generation = 1;
    // Each entry by the frame it was last known drawn, oldest first. Ranges
    // not drawn for ten seconds or so are forgotten a few at a time, each
    // frame: a race streams vertices through a ring, so tens of thousands of
    // ranges are drawn once, and forgetting them all every 600 frames (keys
    // included) took 11 to 13 ms of a desktop frame. Their keys go with them;
    // kept, the key map filled up and was cleared whole, 25 ms on the desktop
    // and some 38 ms of one AYN Thor race frame (Issue #164).
    std::deque<std::pair<uint64_t, VertexKey>> vertex_ages;
    void forget_old_vertices() {
        while (!vertex_ages.empty() && vertex_ages.front().first + 600 < frame) {
            const VertexKey key = vertex_ages.front().second;
            vertex_ages.pop_front();
            const auto found = vertex_entries.find(key);
            if (found == vertex_entries.end()) continue;
            auto& entry = found->second;
            if (entry.last_frame + 600 >= frame) {
                vertex_ages.emplace_back(entry.last_frame, key);
                continue;
            }
            retire_vertices(entry);
            const PhysicalKey physical{entry.physical, key.bytes, key.layout};
            if (auto& memo = memo_slot(physical); memo.entry == &entry) memo = {};
            if (const auto known = keys_by_physical.find(physical);
                    known != keys_by_physical.end() && known->second == key)
                keys_by_physical.erase(known);
            vertex_entries.erase(found);
        }
    }
    std::vector<std::pair<uint64_t, std::unique_ptr<plume::RenderBuffer>>> retired_vertex_buffers;
    uint64_t cached_vertex_bytes = 0;
    void retire_vertices(VertexEntry& entry) {
        if (!entry.buffer) return;
        cached_vertex_bytes -= entry.size;
        retired_vertex_buffers.emplace_back(frame, std::move(entry.buffer));
    }
    // vertex_space's reservation: where in which ring, and its size.
    const uint8_t* reserved = nullptr;
    uint64_t reserved_offset = 0;
    int reserved_ring = 0;
    // Texture slots released during a frame stay reserved until the frame's
    // commands, which may still reference them, have completed; those of a
    // frame still in flight wait one submission more (lifetime: and one more
    // while frames are kept).
    std::vector<uint32_t> released_texture_indices;

    // Vulkan without descriptor indexing (NativeGraphics::bounded_descriptors,
    // Issue #134): set 0 and set 1 are not the arrays of 4096 textures and
    // 256 samplers but small fixed ones (spirv_bounded_descriptors.h), and
    // each draw binds a pair holding what its sixteen fetch constants name,
    // at their numbers. textures and samplers are then sets of that layout
    // that are never written or bound; descriptors go to views instead.
    std::unique_ptr<BoundedDescriptors> bounded;
    // The render thread's: the pair bound in the list of bounded_generation.
    uint64_t bounded_generation = ~0ull;
    VkDescriptorSet bound_texture_set = VK_NULL_HANDLE, bound_sampler_set = VK_NULL_HANDLE;
    // Every texture descriptor goes through here (and every sampler through
    // set_sampler), so the bounded layout learns the views it binds.
    void set_texture(uint32_t index, plume::RenderTexture* texture, plume::RenderTextureView* view);
    void set_sampler(uint32_t index, plume::RenderSampler* sampler) {
        if (!bounded) samplers->setSampler(index, sampler);
    }

    Impl(NativeGraphics& g, NativePresentation& p) : graphics(g), presentation(p) {
        // Room for as many ranges as the key map keeps: growing either map
        // rehashed all of it in one draw, 9 ms of a desktop frame at 131072
        // keys and about 25 ms of an AYN Thor's (Issue #164).
        keys_by_physical.reserve(max_physical_keys);
        vertex_entries.reserve(max_physical_keys);
    }
};

// The bounded layout's descriptor sets, chosen per draw from the texture and
// sampler indices of its shared constants. Sets come from pools of the upload
// ring they were made with, and the ring keeps them by what they hold from
// one use to the next (BoundedSetCache): a race frame's draws bind a few
// dozen distinct pairs, the same ones frame after frame, so a set is written
// once and not every frame. A ring's sets are only dropped (its pools reset)
// when the ring comes round again, after the GPU has finished with them.
// The compact layout (BoundedLengths) numbers a draw's distinct 2D textures
// instead of its fetch constants.
struct BoundedDescriptors {
    static constexpr uint32_t count = bounded_descriptor_count;
    static constexpr uint32_t sets_per_pool = 256;
    using Key = BoundedSetCache<VkDescriptorSet>::Key;
    struct Ring {
        std::vector<VkDescriptorPool> pools;
        size_t current = 0;
        BoundedSetCache<VkDescriptorSet> sets;
    };
    VkDevice device = VK_NULL_HANDLE;
    VkDescriptorSetLayout texture_layout = VK_NULL_HANDLE, sampler_layout = VK_NULL_HANDLE;
    std::array<Ring, 3> rings;  // NativeRenderer::Impl::max_rings
    // The view each texture descriptor index holds (null when none), when
    // each last changed, and views that read as zero for each of the three
    // bindings: a set without partially bound descriptors needs one of the
    // shader's type in every element.
    std::vector<VkImageView> views = std::vector<VkImageView>(texture_capacity, VK_NULL_HANDLE);
    BoundedTextureStamps stamps{texture_capacity};
    std::array<std::unique_ptr<plume::RenderTexture>, 3> null_textures;
    std::array<std::unique_ptr<plume::RenderTextureView>, 3> null_views;
    std::array<VkImageView, 3> null{};
    BoundedLengths lengths;
    uint64_t sets_made = 0, resets = 0;
    // For the frame metrics (take_pipeline_work): sets allocated and
    // descriptors written by the draws, pairs bound by the render thread,
    // and the draws' time in bind().
    uint32_t frame_sets = 0, frame_writes = 0;
    std::atomic<uint32_t> frame_binds{0};
    double frame_ms = 0;
    bool reported_type = false, reported_overflow = false;

    ~BoundedDescriptors() {
        for (auto& ring : rings)
            for (const VkDescriptorPool pool : ring.pools) vkDestroyDescriptorPool(device, pool, nullptr);
    }
    // The GPU has finished with every set made with this ring. They stay
    // for its next use, unless the sets abandoned for textures that changed,
    // or those kept, have grown too many: then the ring starts over.
    void recycle(Ring& ring) {
        if (!ring.sets.crowded()) return;
        for (const VkDescriptorPool pool : ring.pools) vkResetDescriptorPool(device, pool, 0);
        ring.current = 0;
        ring.sets.clear();
        ++resets;
    }
    VkDescriptorSet allocate(Ring& ring, VkDescriptorSetLayout layout) {
        for (;;) {
            if (ring.current == ring.pools.size()) {
                const std::array<VkDescriptorPoolSize, 2> sizes{{
                    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, sets_per_pool * lengths.textures()},
                    {VK_DESCRIPTOR_TYPE_SAMPLER, sets_per_pool * count}}};
                VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                info.maxSets = 2 * sets_per_pool;
                info.poolSizeCount = uint32_t(sizes.size());
                info.pPoolSizes = sizes.data();
                VkDescriptorPool pool = VK_NULL_HANDLE;
                if (const VkResult result = vkCreateDescriptorPool(device, &info, nullptr, &pool); result != VK_SUCCESS)
                    unsupported(uint32_t(result), "bounded descriptor pool creation failed");
                ring.pools.push_back(pool);
            }
            VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            info.descriptorPool = ring.pools[ring.current];
            info.descriptorSetCount = 1;
            info.pSetLayouts = &layout;
            VkDescriptorSet set = VK_NULL_HANDLE;
            const VkResult result = vkAllocateDescriptorSets(device, &info, &set);
            if (result == VK_SUCCESS) {
                ++sets_made;
                ++frame_sets;
                return set;
            }
            if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL)
                unsupported(uint32_t(result), "bounded descriptor set allocation failed");
            ++ring.current;
        }
    }
    // The view a texture descriptor index holds; null when none.
    VkImageView view_of(uint32_t index) const {
        return index >= first_texture && index < views.size() ? views[index] : VK_NULL_HANDLE;
    }
    // A new view at this index (even with the handle of the one before: a
    // driver may give a new view a destroyed one's).
    void set_view(uint32_t index, VkImageView view) {
        if (index >= views.size()) return;
        views[index] = view;
        stamps.touch(index);
    }
    // The pair for these shared constants, which are rewritten to point into
    // it: fetch constant s reads element s of each binding, or in the compact
    // layout, the element of its 2D texture. The top bit of a 2D index (a
    // resolved framebuffer, NativeDraw::shared) stays.
    std::pair<VkDescriptorSet, VkDescriptorSet> bind(Ring& ring, SharedConstants& shared,
                                                     const std::vector<std::unique_ptr<plume::RenderSampler>>& samplers) {
        // What the texture set holds, its key: each element's 2D texture
        // index, or null_2d for one without a view (which reads as zero all
        // the same). In the compact layout, the distinct textures that follow
        // its zero-reading element 0.
        Key textures{};
        Key sampler_key;
        uint32_t distinct_count = 0;
        for (uint32_t s = 0; s < count; ++s) {
            const uint32_t index = shared.texture_2d[s] & 0x7fffffffu;
            const bool viewed = view_of(index) != VK_NULL_HANDLE;
            // Only 2D textures exist; the 2D array and cube elements are the
            // null descriptors the guest code puts there.
            if (!reported_type && !lengths.compact() &&
                (shared.texture_2d_array[s] != null_2d_array || shared.texture_cube[s] != null_cube)) {
                reported_type = true;
                const bool array = shared.texture_2d_array[s] != null_2d_array;
                std::cerr << "NATIVE_DESCRIPTORS bounded_unsupported_view binding=" << (array ? 1 : 2) << " index="
                          << (array ? shared.texture_2d_array[s] : shared.texture_cube[s]) << " (read as zero)\n";
            }
            sampler_key[s] = shared.sampler[s];
            uint32_t element = s;
            if (lengths.compact()) {
                element = 0;
                if (viewed) {
                    const auto known = std::find(textures.begin(), textures.begin() + distinct_count, index);
                    if (known != textures.begin() + distinct_count) element = uint32_t(known - textures.begin()) + 1;
                    else if (distinct_count + 1 < lengths.texture_2d) {
                        textures[distinct_count++] = index;
                        element = distinct_count;
                    } else if (!reported_overflow) {
                        reported_overflow = true;
                        std::cerr << "NATIVE_DESCRIPTORS bounded_overflow textures=" << lengths.texture_2d - 1
                                  << " (the rest read as zero)\n";
                    }
                }
            } else {
                textures[s] = viewed ? index : null_2d;
            }
            shared.texture_2d[s] = (shared.texture_2d[s] & 0x80000000u) | element;
            shared.texture_2d_array[s] = shared.texture_cube[s] = lengths.compact() ? 0 : s;
            shared.sampler[s] = s;
        }
        const auto texture_set = ring.sets.textures(textures, stamps);
        if (texture_set.make) {
            *texture_set.set = allocate(ring, texture_layout);
            std::array<VkDescriptorImageInfo, 3 * count> images{};
            uint32_t at = 0;
            for (uint32_t binding = 0; binding < 3; ++binding)
                for (uint32_t e = 0; e < lengths.of(binding); ++e) {
                    const uint32_t index = binding ? null_2d : !lengths.compact() ? textures[e]
                                                             : e ? textures[e - 1] : null_2d;
                    const VkImageView view = view_of(index);
                    images[at++] = {VK_NULL_HANDLE, view ? view : null[binding], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                }
            std::array<VkWriteDescriptorSet, 3> writes{};
            for (uint32_t b = 0, first = 0; b < 3; first += lengths.of(b), ++b) {
                writes[b] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                writes[b].dstSet = *texture_set.set;
                writes[b].dstBinding = b;
                writes[b].descriptorCount = lengths.of(b);
                writes[b].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                writes[b].pImageInfo = images.data() + first;
            }
            vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
            frame_writes += lengths.textures();
        }
        const auto sampler_set = ring.sets.samplers(sampler_key);
        if (sampler_set.make) {
            *sampler_set.set = allocate(ring, sampler_layout);
            std::array<VkDescriptorImageInfo, count> infos{};
            for (uint32_t s = 0; s < count; ++s) {
                const uint32_t index = sampler_key[s] < samplers.size() ? sampler_key[s] : 0;
                infos[s].sampler = static_cast<const plume::VulkanSampler*>(samplers[index].get())->vk;
            }
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = *sampler_set.set;
            write.dstBinding = 0;
            write.descriptorCount = count;
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            write.pImageInfo = infos.data();
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
            frame_writes += count;
        }
        return {*texture_set.set, *sampler_set.set};
    }
};

void NativeRenderer::Impl::set_texture(uint32_t index, plume::RenderTexture* texture, plume::RenderTextureView* view) {
    if (!bounded) {
        textures->setTexture(index, texture, plume::RenderTextureLayout::SHADER_READ, view);
        return;
    }
    // As Plume's setTexture: the view, or the texture's own, or nothing.
    if (!texture) return;
    bounded->set_view(index, view ? static_cast<plume::VulkanTextureView*>(view)->vk
                                  : static_cast<plume::VulkanTexture*>(texture)->imageView);
}

void NativeRenderer::Impl::save_manifest() noexcept {
    manifest_saved_at = std::chrono::steady_clock::now();
    if (!manifest_dirty || learned_manifest.empty()) return;
    try {
        std::vector<PipelineRecipe> entries;
        entries.reserve(recipes.size());
        for (const auto& [key, recipe] : recipes) entries.push_back(recipe);
        const bool saved = save_pipeline_manifest_file(learned_manifest, entries, uint32_t(graphics.backend()));
        if (saved) manifest_dirty = false;
        std::cerr << "PIPELINE_MANIFEST saved=" << saved << " recipes=" << entries.size()
                  << " path=" << learned_manifest.generic_string() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "PIPELINE_MANIFEST save_failed=" << error.what() << '\n';
    }
}

void NativeRenderer::prepare_pipelines() {
    if (impl_->preparation_started) return;
    impl_->preparation_started = true;
    const uint32_t backend = uint32_t(impl_->graphics.backend());
    const char* name = backend == 1 ? "vulkan" : backend == 2 ? "d3d11" : "d3d12";
    const auto path_setting = [](const char* key, std::filesystem::path fallback) {
        const char* value = std::getenv(key);
        return value && *value ? std::filesystem::path(reinterpret_cast<const char8_t*>(value)) : fallback;
    };
    const auto pack = path_setting("SFR_SHADER_PACK", "out/shaders/shaders.pack");
    const auto bundled = path_setting("SFR_PIPELINE_MANIFEST", pack.parent_path() / (std::string("pipelines-") + name + ".manifest"));
    impl_->learned_manifest = path_setting("SFR_PIPELINE_MANIFEST_LOCAL",
        std::filesystem::path("pipeline-cache") / (std::string(name) + ".manifest"));
    for (const auto& path : {impl_->learned_manifest, bundled}) {
        try {
            const auto entries = load_pipeline_manifest_file(path, backend);
            size_t stale = 0;
            for (const auto& recipe : entries) {
                const auto* vs = packed_pipeline_shader(ShaderStage::vertex, recipe.vertex.hash, recipe.vertex.size);
                const auto* ps = packed_pipeline_shader(ShaderStage::pixel, recipe.pixel.hash, recipe.pixel.size);
                if (!vs || !ps || (recipe.state.pixel_spec_constants & ~ps->specialization_mask) ||
                    (recipe.pixel_link_constants & ~ps->specialization_mask)) {
                    ++stale;
                    continue;
                }
                if (impl_->recipes.size() < pipeline_manifest_max_recipes)
                    impl_->recipes.emplace(pipeline_recipe_key(recipe), recipe);
            }
            if (stale && path == impl_->learned_manifest) impl_->manifest_dirty = true;
            std::cerr << "PIPELINE_MANIFEST loaded=" << entries.size() << " stale=" << stale
                      << " path=" << path.generic_string() << '\n';
        } catch (const std::invalid_argument& error) {
            std::cerr << "PIPELINE_MANIFEST ignored=" << path.generic_string() << " reason=" << error.what() << '\n';
        }
    }
    const char* enabled = std::getenv("SFR_PIPELINE_PREWARM");
    if (enabled && *enabled == '0') {
        std::cerr << "PIPELINE_PREWARM disabled=1 recording=1\n";
        return;
    }
    if (impl_->recipes.empty()) {
        std::cerr << "PIPELINE_PREWARM total=0 recording=1\n";
        return;
    }
    const auto started = std::chrono::steady_clock::now();
    std::atomic<size_t> completed{0};
    std::atomic<bool> done{false}, cancel{false};
    size_t skipped = 0, compiled = 0;
    std::exception_ptr failure;
    const size_t total = impl_->recipes.size();
    // Without inverted viewport depth on the device, the flipped pipelines:
    // the title draws everything under an inverted viewport.
    const bool flip = !impl_->presentation.raster_state().inverted_depth_supported();
    auto& prepared = flip ? impl_->recipe_flipped_pipelines : impl_->recipe_pipelines;
    // Present once before any worker/driver activity, including creation of
    // the preparation screen's own blit resources.
    if (!impl_->presentation.preparation_progress(0, total))
        throw RuntimeStop("window-closed", 0, "pipeline preparation cancelled");
    // Which recipe each lane is on and since when, so that a driver that
    // takes long over one names it in game.log (Issue #224: an Xclipse 530
    // stayed at 0 of 455 with nothing logged). The screen's loop polls these.
    // SFR_PIPELINE_PREWARM_TRACE=1 logs every recipe's time;
    // SFR_PIPELINE_PREWARM_TIMEOUT=<s> ends the process when one recipe takes
    // longer (for the self test, so that its next scenario still runs).
    struct LaneWatch {
        std::atomic<size_t> recipe{0};
        std::atomic<int64_t> since{0};  // steady-clock ns, 0 between recipes
        std::atomic<uint64_t> vs{0}, ps{0};
        std::atomic<int> step{0};       // 1 shaders, 2 pipeline
    };
    const unsigned lanes = pipeline_preparation_lanes(backend, std::thread::hardware_concurrency(),
                                                      std::getenv("SFR_PIPELINE_PREWARM_LANES"));
    const auto watch = std::make_unique<LaneWatch[]>(lanes);
    const auto clock_ns = [] {
        return int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    };
    const char* trace_setting = std::getenv("SFR_PIPELINE_PREWARM_TRACE");
    const bool trace = trace_setting && *trace_setting == '1';
    const char* timeout_setting = std::getenv("SFR_PIPELINE_PREWARM_TIMEOUT");
    const double timeout_seconds = timeout_setting ? std::atof(timeout_setting) : 0.0;
    double slowest_ms = 0, shaders_ms = 0;
    size_t slowest_index = 0;
    std::mutex timing_mutex;
    const auto begin_recipe = [&](unsigned lane, size_t index, const PipelineRecipe& recipe, int step) {
        auto& watched = watch[lane];
        watched.vs.store(recipe.vertex.hash, std::memory_order_relaxed);
        watched.ps.store(recipe.pixel.hash, std::memory_order_relaxed);
        watched.step.store(step, std::memory_order_relaxed);
        watched.recipe.store(index, std::memory_order_relaxed);
        const int64_t now = clock_ns();
        watched.since.store(now, std::memory_order_release);
        return now;
    };
    const auto end_recipe = [&](unsigned lane, size_t index, const PipelineRecipe& recipe, int64_t recipe_started) {
        watch[lane].since.store(0, std::memory_order_release);
        const double ms = double(clock_ns() - recipe_started) / 1e6;
        {
            std::lock_guard lock(timing_mutex);
            if (ms > slowest_ms) {
                slowest_ms = ms;
                slowest_index = index;
            }
        }
        if (trace)
            prewarm_log("PIPELINE_PREWARM recipe=" + std::to_string(index) + " vs=" + hex64(recipe.vertex.hash) +
                        " ps=" + hex64(recipe.pixel.hash) + " lane=" + std::to_string(lane) +
                        " ms=" + std::to_string(ms));
        completed.fetch_add(1, std::memory_order_release);
    };
    std::jthread worker([&] {
        try {
            // First the shaders of every recipe, on this thread alone (their
            // map, the D3D12 specialization linker and the Vulkan rewrites
            // are not made for several threads); they take a small part of
            // the time.
            struct Job {
                const std::vector<uint8_t>* key;
                const PipelineRecipe* recipe;
                size_t index;
                NativeDraw state;
                const plume::RenderShader* depth_flip;
            };
            std::vector<Job> jobs;
            jobs.reserve(total);
            const auto shaders_started = std::chrono::steady_clock::now();
            size_t index = 0;
            for (const auto& [key, recipe] : impl_->recipes) {
                if (cancel.load(std::memory_order_relaxed)) break;
                const int64_t recipe_started = begin_recipe(0, index, recipe, 1);
                // Only known packaged stages: never launch a translator from
                // untrusted manifest contents. Pack corruption remains fatal.
                const auto* vs = packed_pipeline_shader(ShaderStage::vertex, recipe.vertex.hash, recipe.vertex.size);
                const auto* ps = packed_pipeline_shader(ShaderStage::pixel, recipe.pixel.hash, recipe.pixel.size);
                if (!vs || !ps || (recipe.state.pixel_spec_constants & ~ps->specialization_mask) ||
                    (recipe.pixel_link_constants & ~ps->specialization_mask)) {
                    ++skipped;
                    end_recipe(0, index, recipe, recipe_started);
                } else {
                    const auto shader = [&](const ShaderCacheEntry& entry) -> const plume::RenderShader* {
                        auto& result = impl_->prepared_shaders[&entry];
                        if (!result) {
                            auto bytes = entry.code(backend == 1);
                            std::vector<uint8_t> bounded;
                            std::optional<std::vector<uint32_t>> vertex_inputs;
                            if (backend == 1 && impl_->graphics.rewrites_shaders()) {
                                bounded = impl_->graphics.shader_code(bytes, &vertex_inputs);
                                bytes = bounded;
                            }
                            result = impl_->graphics.device().createShader(bytes.data(), bytes.size(), "shaderMain",
                                backend == 1 ? plume::RenderShaderFormat::SPIRV : plume::RenderShaderFormat::DXIL);
                            if (!result || (backend == 1 &&
                                static_cast<const plume::VulkanShader*>(result.get())->vk == VK_NULL_HANDLE))
                                throw std::runtime_error("prepared shader creation failed");
                            if (vertex_inputs) VertexInputUse::note(result.get(), std::move(*vertex_inputs));
                            if (backend == 1) impl_->graphics.note_shader(result.get(), entry.code(true));
#ifdef __APPLE__
                            if (backend == 1) ShaderSetUse::note(result.get(), bytes);
#endif
                        }
                        return result.get();
                    };
                    NativeDraw state = recipe.state;
                    state.vertex_shader = shader(*vs);
                    state.pixel_shader = backend == 0 && ps->specialization_mask ?
                        specialized(*ps, recipe.pixel_link_constants) : shader(*ps);
                    const plume::RenderShader* depth_flip = nullptr;
                    if (flip && !(depth_flip = impl_->presentation.depth_flip_shader(state.topology)))
                        throw std::runtime_error("no depth flip geometry shader for the topology");
                    watch[0].since.store(0, std::memory_order_release);
                    jobs.push_back(Job{&key, &recipe, index, std::move(state), depth_flip});
                }
                ++index;
            }
            shaders_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                                   shaders_started).count();
            // Then the pipelines, the driver's compiler and nearly all of the
            // time, on every lane (pipeline_preparation_lanes.h).
            std::vector<std::unique_ptr<plume::RenderPipeline>> made(jobs.size());
            std::mutex fallback_lock;
            run_in_lanes(lanes, jobs.size(), cancel, [&](unsigned lane, size_t at) {
                const auto& job = jobs[at];
                const int64_t recipe_started = begin_recipe(lane, job.index, *job.recipe, 2);
                made[at] = create_draw_pipeline(impl_->graphics, impl_->layout.get(), job.state, job.depth_flip,
                                                "recipe=" + std::to_string(job.index) + " vs=" +
                                                    hex64(job.recipe->vertex.hash) + " ps=" +
                                                    hex64(job.recipe->pixel.hash),
                                                &fallback_lock);
                end_recipe(lane, job.index, *job.recipe, recipe_started);
            });
            // In the recipes' order, whatever the lanes' order.
            for (size_t at = 0; at < jobs.size(); ++at) {
                if (made[at]) {
                    prepared.emplace(*jobs[at].key, std::move(made[at]));
                    ++compiled;
                } else if (!cancel.load(std::memory_order_relaxed)) {
                    ++skipped;
                    std::cerr << "PIPELINE_PREWARM failed=1 recipe=" << jobs[at].index << '\n';
                }
            }
        } catch (...) { failure = std::current_exception(); }
        for (unsigned lane = 0; lane < lanes; ++lane) watch[lane].since.store(0, std::memory_order_release);
        done.store(true, std::memory_order_release);
    });
    try {
        // A recipe that has taken 5 s is logged, and again at 10, 20, 40 s...;
        // the count every 10 s. With several lanes, the one on its recipe
        // longest.
        size_t reported_index = SIZE_MAX;
        double next_report = 5.0;
        auto next_progress = started + std::chrono::seconds(10);
        while (!done.load(std::memory_order_acquire)) {
            if (!impl_->presentation.preparation_progress(completed.load(std::memory_order_acquire), total,
                                                          cancel.load(std::memory_order_relaxed)))
                cancel.store(true, std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(33));
            const auto now = std::chrono::steady_clock::now();
            if (now >= next_progress) {
                next_progress = now + std::chrono::seconds(10);
                prewarm_log("PIPELINE_PREWARM progress=" + std::to_string(completed.load(std::memory_order_acquire)) +
                            " total=" + std::to_string(total) + " seconds=" +
                            std::to_string(int(std::chrono::duration<double>(now - started).count())) +
                            " resident_mb=" + std::to_string(resident_mib()));
            }
            int64_t since = 0;
            unsigned oldest = 0;
            for (unsigned lane = 0; lane < lanes; ++lane) {
                const int64_t lane_since = watch[lane].since.load(std::memory_order_acquire);
                if (lane_since && (!since || lane_since < since)) {
                    since = lane_since;
                    oldest = lane;
                }
            }
            if (!since) continue;
            const auto& watched = watch[oldest];
            const size_t index = watched.recipe.load(std::memory_order_relaxed);
            if (index != reported_index) {
                reported_index = index;
                next_report = 5.0;
            }
            const double seconds = double(clock_ns() - since) / 1e9;
            const bool timed_out = timeout_seconds > 0 && seconds > timeout_seconds;
            if (seconds < next_report && !timed_out) continue;
            while (next_report <= seconds) next_report *= 2;
            prewarm_log(std::string("PIPELINE_PREWARM slow recipe=") + std::to_string(index) + " of=" +
                        std::to_string(total) + " step=" +
                        (watched.step.load(std::memory_order_relaxed) == 2 ? "pipeline" : "shaders") +
                        " vs=" + hex64(watched.vs.load(std::memory_order_relaxed)) +
                        " ps=" + hex64(watched.ps.load(std::memory_order_relaxed)) +
                        " seconds=" + std::to_string(int(seconds)) + " resident_mb=" + std::to_string(resident_mib()));
            if (timed_out) {
                prewarm_log("PIPELINE_PREWARM timeout=" + std::to_string(int(timeout_seconds)) + " recipe=" +
                            std::to_string(index));
                std::cerr.flush();
                std::fflush(stderr);
                std::_Exit(4);
            }
        }
    } catch (...) {
        cancel.store(true, std::memory_order_relaxed);
        worker.join();
        throw;
    }
    worker.join();
    if (cancel.load(std::memory_order_relaxed))
        throw RuntimeStop("window-closed", 0, "pipeline preparation cancelled");
    if (failure) std::rethrow_exception(failure);
    if (!impl_->presentation.preparation_progress(total, total))
        throw RuntimeStop("window-closed", 0, "pipeline preparation cancelled");
    impl_->presentation.finish_preparation();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    prewarm_log("PIPELINE_PREWARM complete=1 total=" + std::to_string(total) + " compiled=" +
                std::to_string(compiled) + " skipped=" + std::to_string(skipped) + " depth_flip=" +
                std::to_string(flip) + " milliseconds=" + std::to_string(ms) + " slowest_ms=" +
                std::to_string(slowest_ms) + " slowest_recipe=" + std::to_string(slowest_index) +
                " resident_mb=" + std::to_string(resident_mib()) + " lanes=" + std::to_string(lanes) +
                " shaders_ms=" + std::to_string(shaders_ms) +
                [&] {
                    const auto library = impl_->graphics.pipeline_library_report();
                    return library.empty() ? std::string() : " " + library;
                }()
#ifdef _WIN32
                + (impl_->linked_file.opened ? " linked_cached=" + std::to_string(impl_->linked_file.cached) +
                                                   " linked_made=" + std::to_string(impl_->linked_file.made)
                                             : std::string())
#endif
                );
    // D3D12: what the driver made goes into the pipeline library on disk
    // now, and what DXC linked into its file.
    impl_->graphics.save_pipeline_library();
#ifdef _WIN32
    impl_->linked_file.save();
#endif
}

std::vector<NativeDraw> NativeRenderer::prepared_draws() {
    std::vector<NativeDraw> draws;
    const uint32_t backend = uint32_t(impl_->graphics.backend());
    for (const auto& [key, recipe] : impl_->recipes) {
        if (!impl_->recipe_pipelines.contains(key) && !impl_->recipe_flipped_pipelines.contains(key)) continue;
        const auto* vs = packed_pipeline_shader(ShaderStage::vertex, recipe.vertex.hash, recipe.vertex.size);
        const auto* ps = packed_pipeline_shader(ShaderStage::pixel, recipe.pixel.hash, recipe.pixel.size);
        const auto vertex = vs ? impl_->prepared_shaders.find(vs) : impl_->prepared_shaders.end();
        if (vertex == impl_->prepared_shaders.end()) continue;
        NativeDraw state = recipe.state;
        state.vertex_shader = vertex->second.get();
        if (backend == 0 && ps->specialization_mask) {
            state.pixel_shader = specialized(*ps, recipe.pixel_link_constants);
        } else {
            const auto pixel = impl_->prepared_shaders.find(ps);
            if (pixel == impl_->prepared_shaders.end()) continue;
            state.pixel_shader = pixel->second.get();
        }
        state.vertex_entry = vs;
        state.pixel_entry = ps;
        state.pixel_link_constants = recipe.pixel_link_constants;
        draws.push_back(std::move(state));
    }
    return draws;
}

NativeRenderer::NativeRenderer(NativeGraphics& graphics, NativePresentation& presentation)
    : impl_(std::make_unique<Impl>(graphics, presentation)) {
    presentation.set_before_surface_write([this](const void* surface) { materialize_aliases(surface); });
    presentation.set_before_rescale([this] { release_surface_views(); });
    if (const char* setting = std::getenv("SFR_CONSTANT_REUSE_TRACE"); setting && *setting == '1')
        impl_->constant_reuse_probe = std::make_unique<Impl::ConstantReuseProbe>();
    if (const char* setting = std::getenv("SFR_CONSTANT_UPLOAD_REUSE"); setting && *setting == '1')
        impl_->constant_uploads = std::make_unique<std::array<NativeConstantUpload, 2>>();
    if (const char* setting = std::getenv("SFR_TEST_CONSTANT_POISON"); setting && *setting == '1')
        impl_->constant_poison = true;
    if (const char* setting = std::getenv("SFR_CONSTANT_TIMING"); setting && *setting == '1')
        impl_->constant_timing = std::make_unique<Impl::ConstantTiming>();
    auto& device = graphics.device();
    plume::RenderPipelineLayoutBuilder layout;
    layout.begin(false, true);
    const bool vulkan = graphics.backend() == GraphicsBackend::vulkan;
    const bool bounded = vulkan && graphics.bounded_descriptors();
    plume::RenderDescriptorSetBuilder textures;
    textures.begin();
    if (bounded) {
        // 2D, 2D array and cube textures (spirv_bounded_descriptors.h).
        for (uint32_t binding = 0; binding < 3; ++binding)
            textures.addTexture(binding, graphics.bounded_lengths().of(binding));
        textures.end();
    } else {
        textures.addTexture(0, texture_capacity);
        textures.end(true, texture_capacity);
    }
    impl_->textures = textures.create(&device);
    // D3D12 binds the one texture heap as spaces 0..2 (2D, 2D array, cube);
    // Vulkan's shaders read all three from set 0 (vulkan_shader_source.cpp).
    for (int space = 0; space < (vulkan ? 1 : 3); ++space) layout.addDescriptorSet(textures);
    plume::RenderDescriptorSetBuilder samplers;
    samplers.begin();
    if (bounded) {
        samplers.addSampler(0, bounded_descriptor_count);
        samplers.end();
    } else {
        samplers.addSampler(0, sampler_capacity);
        samplers.end(true, sampler_capacity);
    }
    impl_->samplers = samplers.create(&device);
    layout.addDescriptorSet(samplers);
    if (vulkan) {
        // Set 2: the shader constants, palette and loop constants as uniform
        // buffers in the upload ring, one set per ring, at offsets each draw
        // gives (Impl::uniform_ranges).
        plume::RenderDescriptorSetBuilder uniforms;
        uniforms.begin();
        for (uint32_t b = 0; b < Impl::uniform_ranges.size(); ++b) uniforms.addDynamicConstantBuffer(b);
        uniforms.end();
        for (auto& set : impl_->uniform_sets) set = uniforms.create(&device);
        layout.addDescriptorSet(uniforms);
    }
    // The survey UAV (space 4) is a fifth set, and Vulkan allows as few as
    // four: Mali-G57 reports maxBoundDescriptorSets=4, and its driver crashed
    // making this layout (Issue #1). No SPIR-V in the pack uses a set past 3,
    // so Vulkan leaves it out; D3D12 has no such limit and keeps it.
    // D3D11 (Issue #359) has no use for it either: no shader the game draws
    // with writes it, and a UAV in a vertex shader needs feature level 11_1.
    const bool survey_set = graphics.backend() == GraphicsBackend::d3d12;
    if (survey_set) {
        plume::RenderDescriptorSetBuilder survey;
        survey.begin();
        survey.addReadWriteStructuredBuffer(0);
        survey.end();
        impl_->survey = survey.create(&device);
        layout.addDescriptorSet(survey);
    }
    if (vulkan) {
        // The translator's push constants (the five buffer addresses) stay
        // declared in every shader though no shader reads them now.
        layout.addPushConstant(0, 0, 5 * sizeof(uint64_t),
                               plume::RenderShaderStageFlag::VERTEX | plume::RenderShaderStageFlag::PIXEL);
    } else {
        // b0..b2 are the shader constants, b3 the skinning palette a vertex
        // shader fetches from stream 1 (vertex_palette.h) and b4 its loop
        // constants.
        for (uint32_t b = 0; b < 5; ++b) layout.addRootDescriptor(b, 4, plume::RenderRootDescriptorType::CONSTANT_BUFFER);
    }
    layout.end();
    impl_->layout = layout.create(&device);
#ifdef _WIN32
    // D3D11 without constant buffer offsets copies each draw's windows:
    // only as much as the shaders read (Impl::uniform_ranges).
    if (impl_->layout && graphics.backend() == GraphicsBackend::d3d11)
        static_cast<plume::D3D11PipelineLayout*>(impl_->layout.get())->rootDescriptorBytes.assign(
            Impl::uniform_ranges.begin(), Impl::uniform_ranges.end());
#endif
    if (!impl_->layout || !impl_->textures || !impl_->samplers || (survey_set && !impl_->survey) ||
        (vulkan && std::any_of(impl_->uniform_sets.begin(), impl_->uniform_sets.end(), [](const auto& set) { return !set; })))
        unsupported(0, "native draw pipeline layout creation failed");

    if (survey_set) {
        impl_->survey_buffer = device.createBuffer(plume::RenderBufferDesc::DefaultBuffer(
            1024 * sizeof(uint32_t), plume::RenderBufferFlag::STORAGE | plume::RenderBufferFlag::UNORDERED_ACCESS));
        const plume::RenderBufferStructuredView survey_view(sizeof(uint32_t));
        impl_->survey->setBuffer(0, impl_->survey_buffer.get(), 0, &survey_view);
    }

    // Null descriptors 0..2 read as zero, like Marathon's blank textures. Each
    // has the view type its heap is read as: null_2d_array needs two layers,
    // since Plume makes an array view only of more than one.
    for (uint32_t i = 0; i < first_texture; ++i) {
        plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(1, 1, 1, plume::RenderFormat::R8_UNORM);
        plume::RenderTextureViewDesc view = plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::R8_UNORM);
        if (i == null_2d_array) desc.arraySize = 2;
        if (i == null_cube) {
            desc.arraySize = 6;
            desc.flags = plume::RenderTextureFlag::CUBE;
            view = plume::RenderTextureViewDesc::TextureCube(plume::RenderFormat::R8_UNORM);
        }
        view.componentMapping = plume::RenderComponentMapping(plume::RenderSwizzle::ZERO, plume::RenderSwizzle::ZERO,
                                                              plume::RenderSwizzle::ZERO, plume::RenderSwizzle::ZERO);
        auto texture = device.createTexture(desc);
        auto texture_view = texture->createTextureView(view);
        impl_->set_texture(i, texture.get(), texture_view.get());
        impl_->null_objects[i] = std::move(texture);
        impl_->null_views[i] = std::move(texture_view);
    }
    impl_->sampler_objects.push_back(device.createSampler(plume::RenderSamplerDesc{}));
    impl_->set_sampler(0, impl_->sampler_objects.back().get());
    if (bounded) {
        auto& sets = *(impl_->bounded = std::make_unique<BoundedDescriptors>());
        sets.lengths = graphics.bounded_lengths();
        sets.device = static_cast<plume::VulkanDevice&>(device).vk;
        sets.texture_layout = static_cast<plume::VulkanDescriptorSet*>(impl_->textures.get())->setLayout->vk;
        sets.sampler_layout = static_cast<plume::VulkanDescriptorSet*>(impl_->samplers.get())->setLayout->vk;
        // Zero-reading textures of the bindings' own types, kept apart from
        // the descriptor slots above (whose objects later textures replace).
        for (uint32_t i = 0; i < 3; ++i) {
            plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(1, 1, 1, plume::RenderFormat::R8_UNORM);
            plume::RenderTextureViewDesc view = plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::R8_UNORM);
            if (i == null_2d_array) desc.arraySize = 2;  // a 2D view of more than one layer is an array view
            if (i == null_cube) {
                desc.arraySize = 6;
                desc.flags = plume::RenderTextureFlag::CUBE;
                view = plume::RenderTextureViewDesc::TextureCube(plume::RenderFormat::R8_UNORM);
            }
            view.componentMapping = plume::RenderComponentMapping(plume::RenderSwizzle::ZERO, plume::RenderSwizzle::ZERO,
                                                                  plume::RenderSwizzle::ZERO, plume::RenderSwizzle::ZERO);
            sets.null_textures[i] = device.createTexture(desc);
            if (!sets.null_textures[i]) unsupported(i, "bounded null texture creation failed");
            sets.null_views[i] = sets.null_textures[i]->createTextureView(view);
            if (!sets.null_views[i]) unsupported(i, "bounded null texture view creation failed");
            sets.null[i] = static_cast<plume::VulkanTextureView*>(sets.null_views[i].get())->vk;
        }
        // Laid out for sampling once (their contents are never read: the
        // views swizzle to zero).
        const auto list = graphics.queue().createCommandList();
        const auto fence = device.createCommandFence();
        if (!list || !fence) unsupported(0, "bounded null texture setup failed");
        list->begin();
        for (const auto& texture : sets.null_textures)
            list->barriers(plume::RenderBarrierStage::GRAPHICS,
                           plume::RenderTextureBarrier(texture.get(), plume::RenderTextureLayout::SHADER_READ));
        list->end();
        graphics.queue().executeCommandLists(list.get(), fence.get());
        graphics.queue().waitForCommandFence(fence.get());
        std::cerr << "NATIVE_DESCRIPTORS bounded=1 textures=" << sets.lengths.texture_2d << '+'
                  << sets.lengths.texture_2d_array << '+' << sets.lengths.texture_cube
                  << " compact=" << sets.lengths.compact() << " samplers=" << bounded_descriptor_count << '\n';
    }

    // Vertex inputs the declaration does not provide read slot 15: zeros.
    impl_->zero_buffer = device.createBuffer(plume::RenderBufferDesc::VertexBuffer(256, plume::RenderHeapType::UPLOAD));
    std::memset(impl_->zero_buffer->map(), 0, 256);
    impl_->zero_buffer->unmap();

    for (auto& upload : impl_->uploads) {
        upload.list = graphics.queue().createCommandList();
        upload.fence = device.createCommandFence();
    }

    impl_->lifetime.reset(NativePresentation::keeps_frames() ? 3 : 2);
    for (int i = 0; i < int(impl_->lifetime.rings()); ++i) {
        impl_->rings[i] = device.createBuffer(plume::RenderBufferDesc::UploadBuffer(
            ring_size + Impl::uniform_slack, plume::RenderBufferFlag::VERTEX | plume::RenderBufferFlag::CONSTANT |
                                                 plume::RenderBufferFlag::INDEX));
        if (!impl_->rings[i]) unsupported(0, "native upload ring creation failed");
        impl_->rings_mapped[i] = static_cast<uint8_t*>(impl_->rings[i]->map());
        if (auto& set = impl_->uniform_sets[i])
            for (uint32_t b = 0; b < Impl::uniform_ranges.size(); ++b)
                set->setBuffer(b, impl_->rings[i].get(), Impl::uniform_ranges[b]);
    }
    // The memory types the device offers and the one the upload ring (its
    // vertices, indices and constants) took: on a phone the GPU caches some
    // host-visible types and not others.
    if (graphics.backend() == GraphicsBackend::vulkan) {
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(static_cast<plume::VulkanDevice&>(device).physicalDevice, &memory);
        std::cerr << "NATIVE_MEMORY_TYPES";
        for (uint32_t t = 0; t < memory.memoryTypeCount; ++t)
            std::cerr << ' ' << t << ":flags=0x" << std::hex << memory.memoryTypes[t].propertyFlags << std::dec
                      << ",heap=" << memory.memoryTypes[t].heapIndex;
        std::cerr << " ring_type=" << static_cast<plume::VulkanBuffer*>(impl_->rings[0].get())->allocationInfo.memoryType
                  << '\n';
    }
    const char* batch_setting = std::getenv("SFR_TEXTURE_UPLOAD_BATCH");
    const char* wait_setting = std::getenv("SFR_TEXTURE_UPLOAD_WAIT");
    if ((!batch_setting || *batch_setting != '0') && (!wait_setting || *wait_setting != '1'))
        impl_->upload_batch = std::make_unique<NativeUploadBatch>(device, graphics.queue());
    auto* state = impl_.get();
    presentation.before_submit([state] { if (state->upload_batch) state->upload_batch->submit(); });
    presentation.after_flush([state](bool complete) {
        if (complete && state->upload_batch) state->upload_batch->finish();
        if (state->constant_reuse_probe) state->constant_reuse_probe->valid = false;
        if (state->constant_uploads)
            for (auto& upload : *state->constant_uploads) upload.reset();
        ++state->frame;
        ++state->texture_generation;
        state->ring_offset = 0;
        auto& free = state->free_texture_indices;
        if (complete) {
            state->lifetime.completed(state->released_texture_indices, free);
        } else {
            // The frame just submitted still reads its ring and textures; the
            // one before it has finished with the other ring (with three, the
            // one before that has: a kept frame is run again until the frame
            // after it is submitted).
            state->lifetime.submitted(state->released_texture_indices, free);
            state->ring_index = int(state->lifetime.ring());
        }
        // The bounded layout's sets go the way of the ring they were made
        // with: all of them when every submission has finished, otherwise
        // those of the ring the next draws fill. They are kept unless the
        // ring has to start over (BoundedDescriptors::recycle).
        if (auto* bounded = state->bounded.get()) {
            if (complete) for (auto& ring : bounded->rings) bounded->recycle(ring);
            else bounded->recycle(bounded->rings[state->ring_index]);
            // How many sets the frames made, now and then (frame counts flushes).
            if (state->frame % 600 == 0) {
                std::cerr << "NATIVE_DESCRIPTORS bounded_sets=" << bounded->sets_made << " flushes=600 pools="
                          << bounded->rings[0].pools.size() + bounded->rings[1].pools.size() + bounded->rings[2].pools.size()
                          << " kept=" << bounded->rings[0].sets.kept() + bounded->rings[1].sets.kept() + bounded->rings[2].sets.kept()
                          << " resets=" << bounded->resets << '\n';
                bounded->sets_made = bounded->resets = 0;
            }
        }
        // Dropped vertex buffers outlive the frame in flight that may read them.
        std::erase_if(state->retired_vertex_buffers, [&](const auto& retired) { return retired.first + 2 < state->frame; });
        state->forget_old_vertices();
    });
}

NativeRenderer::~NativeRenderer() {
    // Complete recorded draws while their upload ring and textures still exist.
    impl_->presentation.set_before_surface_write({});
    impl_->presentation.set_before_rescale({});
    try { impl_->presentation.flush(); } catch (...) {}
    impl_->presentation.clear_before_submit();
    impl_->presentation.clear_after_flush();
    impl_->save_manifest();
#ifdef _WIN32
    try { impl_->linked_file.save(); } catch (...) {}
#endif
}
uint32_t NativeRenderer::draws() const noexcept { return impl_->draws; }

NativeRenderer::PipelineWork NativeRenderer::take_pipeline_work() noexcept {
    if (impl_->manifest_dirty && std::chrono::steady_clock::now() - impl_->manifest_saved_at > std::chrono::seconds(30))
        impl_->save_manifest();
    PipelineWork work{impl_->pipelines_created, impl_->pipeline_ms,
                            impl_->ring_flushes, impl_->textures_uploaded, impl_->texture_ms};
    if (auto* probe = impl_->constant_reuse_probe.get()) {
        work.constant_upload_bytes = probe->uploaded;
        work.constant_reusable_bytes = probe->reusable;
        probe->uploaded = probe->reusable = 0;
    }
    if (impl_->upload_batch) {
        const auto& stats = impl_->upload_batch->stats();
        work.upload_submissions = stats.submissions - impl_->batch_submissions_seen;
        work.upload_wait_ms = stats.wait_ms - impl_->batch_wait_ms_seen;
        work.upload_peak_bytes = stats.peak_bytes;
        work.upload_budget_drains = stats.budget_drains;
        impl_->batch_submissions_seen = stats.submissions;
        impl_->batch_wait_ms_seen = stats.wait_ms;
    }
    work.constant_saved_bytes = impl_->constant_saved_bytes;
    impl_->constant_saved_bytes = 0;
    work.resolve_copies = impl_->resolve_copies;
    work.resolve_swaps = impl_->resolve_swaps;
    work.texture_rewrites_same = impl_->texture_rewrites_same;
    work.texture_bytes = impl_->texture_bytes;
    if (auto* bounded = impl_->bounded.get()) {
        work.descriptor_sets = bounded->frame_sets;
        work.descriptor_writes = bounded->frame_writes;
        work.descriptor_binds = bounded->frame_binds.exchange(0, std::memory_order_relaxed);
        work.descriptor_milliseconds = bounded->frame_ms;
        bounded->frame_sets = bounded->frame_writes = 0;
        bounded->frame_ms = 0;
    }
    impl_->resolve_copies = impl_->resolve_swaps = impl_->texture_rewrites_same = 0;
    impl_->pipelines_created = 0;
    impl_->pipeline_ms = 0;
    impl_->ring_flushes = 0;
    impl_->textures_uploaded = 0;
    impl_->texture_ms = 0;
    return work;
}

NativeRenderer::CachedVertices NativeRenderer::vertex_cache(GuestMemory& memory, uint32_t physical,
                                                            uint64_t bytes, uint64_t host_bytes, uint64_t layout,
                                                            bool index) {
    constexpr uint64_t budget = 512ull << 20;  // host-visible memory for cached vertices
    memory.enable_write_epochs();
    std::array<uint32_t, 3> views{};
    uint32_t view_count = 0;
    const Impl::PhysicalKey physical_key{physical, bytes, layout};
    Impl::VertexEntry* known = nullptr;
    auto& memo = impl_->memo_slot(physical_key);
    if (memo.generation == impl_->vertex_generation && memo.key == physical_key && memo.entry->view_count)
        known = memo.entry;
    else if (const auto key = impl_->keys_by_physical.find(physical_key); key != impl_->keys_by_physical.end())
        if (const auto found = impl_->vertex_entries.find(key->second);
                found != impl_->vertex_entries.end() && found->second.view_count)
            known = &found->second;
    if (!known) {
        for (uint64_t candidate : {uint64_t(physical) + 0xE0000000u - 0x1000u, uint64_t(physical) | 0xA0000000u,
                                   uint64_t(physical) | 0xC0000000u})
            if (candidate + bytes <= 0x100000000ull && memory.readable(candidate, bytes)) views[view_count++] = uint32_t(candidate);
        if (!view_count || !bytes) return {};
        if (impl_->keys_by_physical.size() >= Impl::max_physical_keys) {
            impl_->keys_by_physical.clear();
            ++impl_->vertex_generation;
        }
        impl_->keys_by_physical[physical_key] = Impl::VertexKey{views[0], bytes, layout};
    }
    auto& entry = known ? *known : impl_->vertex_entries[Impl::VertexKey{views[0], bytes, layout}];
    memo = {physical_key, &entry, impl_->vertex_generation};
    const uint32_t now = memory.write_epoch();
    entry.last_frame = impl_->frame;
    // A race frame looks up some seventy megabytes of kept vertices this way;
    // walking each one's pages every draw was 2-3% of an AYN Thor's main
    // thread, though only a dozen pages a frame are written (Issue #515).
    const auto written = [&] {
        if (entry.unwritten_changes != ~0ull) {
            bool changed = false;
            for (uint32_t i = 0; i < entry.view_count && !changed; ++i)
                changed = memory.watch_changed_since(entry.views[i], bytes, entry.unwritten_changes);
            if (!changed) return false;
        }
        const uint64_t changes = memory.watch_changes();
        for (uint32_t i = 0; i < entry.view_count; ++i)
            if (memory.written_since(entry.views[i], bytes, entry.epoch)) return true;
        entry.unwritten_changes = changes;
        return false;
    };
    if (!entry.view_count) {
        // New: watch every view, and see whether it stays unwritten.
        entry.physical = physical;
        impl_->vertex_ages.emplace_back(impl_->frame, Impl::VertexKey{views[0], bytes, layout});
        entry.views = views;
        entry.view_count = view_count;
        for (uint32_t i = 0; i < view_count; ++i) memory.watch_writes(views[i], bytes);
        entry.epoch = now;
        return {};
    }
    if (impl_->frame < entry.dynamic_until) return {};
    if (written()) {
        impl_->retire_vertices(entry);
        entry.epoch = now;
        entry.unwritten_changes = ~0ull;
        if (GuestMemory::direct_guest_access && ++entry.rewrites >= 3) {
            entry.rewrites = 0;
            entry.dynamic_until = impl_->frame + 300;
            return {};
        }
        // Protected again where page protection records the writes.
        for (uint32_t i = 0; i < entry.view_count; ++i) memory.watch_writes(entry.views[i], bytes);
        return {};
    }
    entry.rewrites = 0;
    if (entry.buffer) return {entry.buffer.get(), {}};
    if (entry.epoch >= now || impl_->cached_vertex_bytes + host_bytes > budget) return {};
    // Unwritten for a whole frame: keep it. Stores from here on (including
    // later in this frame) show as written at the next lookup.
    entry.buffer = impl_->graphics.device().createBuffer(
        plume::RenderBufferDesc::UploadBuffer(host_bytes, index ? plume::RenderBufferFlag::INDEX
                                                                : plume::RenderBufferFlag::VERTEX));
    if (!entry.buffer) return {};
    auto* mapped = static_cast<uint8_t*>(entry.buffer->map());
    if (!mapped) { entry.buffer.reset(); return {}; }
#ifdef _WIN32
    // D3D11 (Issue #359) copies host memory up at each submission: this one
    // is filled now, before any draw reads it, and only once.
    if (impl_->graphics.backend() == GraphicsBackend::d3d11)
        static_cast<plume::D3D11Buffer*>(entry.buffer.get())->writeOnce = true;
#endif
    impl_->cached_vertex_bytes += host_bytes;
    entry.size = host_bytes;
    entry.epoch = now;
    return {entry.buffer.get(), {mapped, size_t(host_bytes)}};
}
uint64_t NativeRenderer::texture_generation() const noexcept { return impl_->texture_generation; }
bool NativeRenderer::is_resolved_texture(uint32_t descriptor) const noexcept {
    return descriptor < texture_capacity && impl_->resolved_texture_indices.test(descriptor);
}

std::span<uint8_t> NativeRenderer::vertex_space(uint64_t bytes, uint64_t index_bytes) {
    // The most a draw can add after its vertices (see draw()).
    const uint64_t worst = align(bytes, 256) + 4096 + 4096 + 512 + palette_bytes + 512 + index_bytes;
    impl_->reserved = nullptr;
    if (!bytes || worst > ring_size) return {};
    if (impl_->ring_offset + worst > ring_size) { ++impl_->ring_flushes; impl_->presentation.flush(); }  // resets the ring
    uint8_t* const at = impl_->rings_mapped[impl_->ring_index] + impl_->ring_offset;
    impl_->reserved = at;
    impl_->reserved_offset = impl_->ring_offset;
    impl_->reserved_ring = impl_->ring_index;
    return {at, size_t(bytes)};
}

const plume::RenderShader* NativeRenderer::specialized(const ShaderCacheEntry& entry, uint32_t spec_constants) {
    spec_constants &= entry.specialization_mask;
    const uint64_t key = (uint64_t(reinterpret_cast<uintptr_t>(entry.dxil.data())) << 8) ^ spec_constants;
    auto& shader = impl_->linked[key];
    if (!shader) {
#ifdef _WIN32
        auto& file = impl_->linked_file;
        file.open();
        // The library's bytes and the constants name the linked shader.
        const uint64_t disk_key = pipeline_library_hash(entry.dxil, 0x4c494e4b00000000ull | spec_constants);
        const std::vector<uint8_t>* bytes = nullptr;
        if (file.enabled) {
            if (const auto found = file.shaders.find(disk_key); found != file.shaders.end()) {
                bytes = &found->second;
                ++file.cached;
            }
        }
        std::vector<uint8_t> made;
        if (!bytes) {
            if (!impl_->dxc) impl_->dxc = std::make_unique<DxcLinker>();
            made = impl_->dxc->link(entry.dxil, spec_constants);
            ++file.made;
            if (file.enabled) {
                bytes = &(file.shaders[disk_key] = std::move(made));
                file.dirty = true;
            } else {
                bytes = &made;
            }
        }
        shader = impl_->graphics.device().createShader(bytes->data(), bytes->size(), "shaderMain",
                                                       plume::RenderShaderFormat::DXIL);
#endif
        if (!shader) unsupported(spec_constants, "linked pixel shader creation failed");
    }
    return shader.get();
}

// One flat white texture for formats without a native layout (investigation).
uint32_t NativeRenderer::placeholder_texture() {
    if (impl_->placeholder) return *impl_->placeholder;
    auto& device = impl_->graphics.device();
    constexpr auto format = plume::RenderFormat::R8G8B8A8_UNORM;
    auto texture = device.createTexture(plume::RenderTextureDesc::Texture2D(1, 1, 1, format));
    if (!texture) unsupported(0, "native placeholder texture creation failed");
    auto staging = device.createBuffer(plume::RenderBufferDesc::UploadBuffer(256));
    auto* mapped = static_cast<uint8_t*>(staging->map());
    std::memset(mapped, 0xFF, 4);
    staging->unmap();
    auto& slot0 = impl_->uploads[0];
    auto& list = *slot0.list;
    if (slot0.in_flight) {
        impl_->graphics.queue().waitForCommandFence(slot0.fence.get());
        slot0.in_flight = false;
        slot0.staging.clear();
    }
    list.begin();
    list.barriers(plume::RenderBarrierStage::COPY,
                  plume::RenderTextureBarrier(texture.get(), plume::RenderTextureLayout::COPY_DEST));
    list.copyTextureRegion(plume::RenderTextureCopyLocation::Subresource(texture.get()),
        plume::RenderTextureCopyLocation::PlacedFootprint(staging.get(), format, 1, 1, 1, 64));
    list.barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(texture.get(), plume::RenderTextureLayout::SHADER_READ));
    list.end();
    impl_->graphics.queue().executeCommandLists(&list, slot0.fence.get());
    impl_->graphics.queue().waitForCommandFence(slot0.fence.get());
    uint32_t index;
    if (!impl_->free_texture_indices.empty()) {
        index = impl_->free_texture_indices.back();
        impl_->free_texture_indices.pop_back();
    } else {
        index = first_texture + impl_->next_texture_index++;
    }
    auto view = texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(format));
    impl_->set_texture(index, texture.get(), view.get());
    const size_t slot = index - first_texture;
    if (impl_->texture_objects.size() <= slot) {
        impl_->texture_objects.resize(slot + 1);
        impl_->texture_views.resize(slot + 1);
    }
    // A view reads its texture as it is destroyed: the old view goes first.
    impl_->texture_views[slot].reset();
    impl_->texture_objects[slot] = std::move(texture);
    impl_->texture_views[slot] = std::move(view);
    impl_->placeholder = index;
    return index;
}

namespace {
// SFR_ALIASED_RESOLVES=0 copies every resolve when it happens, as before.
bool aliased_resolves() {
    static const bool on = [] { const char* t = std::getenv("SFR_ALIASED_RESOLVES"); return !t || *t != '0'; }();
    return on;
}
struct NonWritingRecords {
    NativePresentation& presentation;
    explicit NonWritingRecords(NativePresentation& p) : presentation(p) { presentation.begin_non_writing_records(); }
    ~NonWritingRecords() { presentation.end_non_writing_records(); }
};
// Copies source (in from_layout) into target, leaving target sampled and
// the source as it was found.
struct ResolveCopy {
    plume::RenderTexture* source;
    plume::RenderTexture* target;
    plume::RenderTextureLayout from_layout;
    NativePresentation* presentation;  // for SFR_GPU_TIMING=2
    uint32_t physical = 0;
    bool depth = false;
    void operator()(plume::RenderCommandList& list, uint64_t) const {
        char name[40];
        std::snprintf(name, sizeof name, "copy-%s-%x", depth ? "depth" : "color", physical);
        presentation->mark_gpu_pass(name);
        const std::array<plume::RenderTextureBarrier, 2> before{
            plume::RenderTextureBarrier(source, plume::RenderTextureLayout::COPY_SOURCE),
            plume::RenderTextureBarrier(target, plume::RenderTextureLayout::COPY_DEST)};
        list.barriers(plume::RenderBarrierStage::COPY, before.data(), uint32_t(before.size()));
        list.copyTexture(target, source);
        const std::array<plume::RenderTextureBarrier, 2> after{
            plume::RenderTextureBarrier(target, plume::RenderTextureLayout::SHADER_READ),
            plume::RenderTextureBarrier(source, from_layout)};
        list.barriers(plume::RenderBarrierStage::GRAPHICS, after.data(), uint32_t(after.size()));
        presentation->mark_gpu_pass(nullptr);
    }
};
}

// The destination's own texture, made (or remade at another size or
// format) when missing. The old one goes the way an invalidated one does.
static uint32_t own_resolve(NativeRenderer::Impl& impl, uint32_t physical, uint32_t width, uint32_t height,
                            plume::RenderFormat format, bool depth);

uint32_t NativeRenderer::adopt_resolved_target(uint32_t physical, bool depth) {
    auto& presentation = impl_->presentation;
    if (NativePresentation::pass_trace_active())
        std::cerr << "PASS_TRACE resolve target=" << presentation.target_trace_name() << " to=" << std::hex << physical
                  << std::dec << " depth=" << depth << '\n';
    const auto [width, height] = presentation.target_size();
    const auto format = depth ? impl_->graphics.depth_format() : plume::RenderFormat::B8G8R8A8_UNORM;
    auto* source = depth ? &presentation.target_depth() : &presentation.target_color();
    NonWritingRecords records(presentation);
    if (const void* surface = presentation.target_identity(); surface && aliased_resolves()) {
        auto& view = impl_->surface_views[source];
        if (!view) {
            view = impl_->take_texture_index();
            auto texture_view = source->createTextureView(plume::RenderTextureViewDesc::Texture2D(format));
            if (!texture_view) unsupported(physical, "render surface view creation failed");
            impl_->set_texture(view, source, texture_view.get());
            impl_->texture_views[view - first_texture] = std::move(texture_view);
            impl_->alias_indices.insert(view);
            impl_->resolved_texture_indices.set(view);
        }
        // Laid out for sampling in order, after the draws that made it.
        struct Readable {
            plume::RenderTexture* texture;
            void operator()(plume::RenderCommandList& list, uint64_t) const {
                list.barriers(plume::RenderBarrierStage::GRAPHICS,
                              plume::RenderTextureBarrier(texture, plume::RenderTextureLayout::SHADER_READ));
            }
        };
        presentation.record_async(Readable{source});
        presentation.mark_target_read(!depth, depth);
        auto& aliases = impl_->pending_aliases[surface];
        std::erase_if(aliases, [&](const Impl::Alias& alias) { return alias.physical == physical; });
        aliases.push_back({physical, source, width, height, format, depth});
        impl_->note_own_scale(view, presentation.target_own_scale());
        impl_->resolve_to(physical, view);
        return view;
    }
    // Out of the framebuffer (drawn to again at once): copied now. Recorded
    // in the frame's own list, after the draws it copies and before the ones
    // that sample it: submitting and waiting here would cost a GPU round trip
    // for each of a frame's resolves.
    const uint32_t index = own_resolve(*impl_, physical, width, height, format, depth);
    impl_->note_own_scale(index, presentation.target_own_scale());
    impl_->resolve_to(physical, index);
    ++impl_->resolve_copies;
    presentation.record_async(ResolveCopy{source, impl_->texture_objects[index - first_texture].get(),
        depth ? plume::RenderTextureLayout::DEPTH_WRITE : plume::RenderTextureLayout::COLOR_WRITE, &presentation, physical, depth});
    return index;
}

static uint32_t own_resolve(NativeRenderer::Impl& impl, uint32_t physical, uint32_t width, uint32_t height,
                            plume::RenderFormat format, bool depth) {
    if (auto found = impl.resolved_own.find(physical); found != impl.resolved_own.end()) {
        const auto& own = found->second;
        // Resolved to again: its copy holds the current scale's pixels.
        impl.stale_resolve_scale.erase(own.index);
        if (own.width == width && own.height == height && own.format == format) return own.index;
        impl.resolved_texture_indices.reset(own.index);
        impl.own_resolve_scale.erase(own.index);
        impl.released_texture_indices.push_back(own.index);
        ++impl.texture_generation;
        impl.resolved_own.erase(found);
    }
    auto& device = impl.graphics.device();
    auto texture = device.createTexture(depth ? plume::RenderTextureDesc::DepthTarget(width, height, format)
                                              : plume::RenderTextureDesc::Texture2D(width, height, 1, format));
    if (!texture) throw RuntimeStop("native-resolve", physical, "native resolve target creation failed");
    const uint32_t index = impl.take_texture_index();
    auto view = texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(format));
    impl.set_texture(index, texture.get(), view.get());
    // A view reads its texture as it is destroyed: the old view goes first.
    impl.texture_views[index - first_texture].reset();
    impl.texture_objects[index - first_texture] = std::move(texture);
    impl.texture_views[index - first_texture] = std::move(view);
    impl.resolved_own[physical] = {index, width, height, format};
    impl.resolved_texture_indices.set(index);
    return index;
}

// Before the title draws to a surface again: what was resolved out of it
// and is still sampled from it gets its own copy, ahead of the draw.
void NativeRenderer::materialize_aliases(const void* surface) {
    auto found = impl_->pending_aliases.find(surface);
    if (found == impl_->pending_aliases.end()) return;
    const auto aliases = std::move(found->second);
    impl_->pending_aliases.erase(found);
    // A clear about to overwrite all of the colour or the depth: the surface
    // takes a spare texture instead, and the resolves keep sampling the one it
    // had (SFR_RESOLVE_SWAP=0 copies them out, as before).
    static const bool swap = [] { const char* t = std::getenv("SFR_RESOLVE_SWAP"); return !t || *t != '0'; }();
    const uint8_t replaces = swap ? impl_->presentation.write_replaces() : 0;
    const auto in_use = [&](const plume::RenderTexture* texture) {
        const auto view = impl_->surface_views.find(texture);
        if (view == impl_->surface_views.end()) return false;
        for (const auto& [physical, index] : impl_->resolved_targets)
            if (index == view->second) return true;
        return false;
    };
    const auto copy_out = [&](const Impl::Alias& alias, std::map<uint32_t, uint32_t>::iterator current) {
        const auto own = impl_->own_resolve_scale.find(current->second);
        const auto ratio = own != impl_->own_resolve_scale.end() ? std::optional(own->second) : std::nullopt;
        const uint32_t index = own_resolve(*impl_, alias.physical, alias.width, alias.height, alias.format, alias.depth);
        impl_->note_own_scale(index, ratio);
        current->second = index;
        ++impl_->texture_generation;
        ++impl_->resolve_copies;
        impl_->presentation.record_async(ResolveCopy{alias.source, impl_->texture_objects[index - first_texture].get(),
                                                     plume::RenderTextureLayout::SHADER_READ, &impl_->presentation,
                                                     alias.physical, alias.depth});
    };
    // Copies first, swaps after: a swap binds the surface's attachments in
    // their write layouts, the last thing done to them before the write.
    std::vector<std::pair<const Impl::Alias*, std::map<uint32_t, uint32_t>::iterator>> to_swap[2];
    for (const auto& alias : aliases) {
        const auto view = impl_->surface_views.find(alias.source);
        const auto current = impl_->resolved_targets.find(alias.physical);
        // Dropped (its memory freed) or resolved again since: nothing to keep.
        if (view == impl_->surface_views.end() || current == impl_->resolved_targets.end() ||
            current->second != view->second) continue;
        if (replaces & (alias.depth ? 2 : 1)) to_swap[alias.depth ? 1 : 0].push_back({&alias, current});
        else copy_out(alias, current);
    }
    if (NativePresentation::pass_trace_active())
        std::cerr << "PASS_TRACE materialize target=" << impl_->presentation.target_trace_name() << " aliases="
                  << aliases.size() << " swap_color=" << to_swap[0].size() << " swap_depth=" << to_swap[1].size()
                  << " replaces=" << int(replaces) << '\n';
    for (int depth = 0; depth < 2; ++depth) {
        if (to_swap[depth].empty()) continue;
        if (impl_->presentation.replace_target_attachment(depth != 0, in_use)) {
            impl_->resolve_swaps += uint32_t(to_swap[depth].size());
            continue;
        }
        for (const auto& [alias, current] : to_swap[depth]) copy_out(*alias, current);
    }
}

bool NativeRenderer::Impl::resolved_scale(const SharedConstants& shared, std::array<float, 2>& scale,
                                          uint32_t& marked) const {
    const std::array<float, 2> current{float(presentation.width()) / float(presentation.render_width()),
                                       float(presentation.height()) / float(presentation.render_height())};
    const bool current_scaled = current[0] != 1.0f || current[1] != 1.0f;
    if (!current_scaled && stale_resolve_scale.empty() && own_resolve_scale.empty()) return false;
    // Each resolved descriptor's own ratio: an older copy's, or the current one.
    std::array<std::array<float, 2>, 16> ratios{};
    uint32_t resolved = 0, fresh = 0;
    for (uint32_t s = 0; s < 16; ++s) {
        const uint32_t descriptor = shared.texture_2d[s];
        if (descriptor >= texture_capacity || !resolved_texture_indices.test(descriptor)) continue;
        resolved |= 1u << s;
        const auto own = own_resolve_scale.find(descriptor);
        const auto older = stale_resolve_scale.find(descriptor);
        ratios[s] = own != own_resolve_scale.end() ? own->second
                    : older != stale_resolve_scale.end() ? older->second : current;
        if (own != own_resolve_scale.end() || older == stale_resolve_scale.end()) fresh |= 1u << s;
    }
    if (!resolved) return false;
    // One ratio a draw (the shared constants have one), and a resolve at 1:1
    // needs none: the ratio is one that is not 1:1, the current scale's when
    // the draw samples a resolve made at it, otherwise an older copy's. Only
    // a draw sampling two resolves of two different ratios, neither 1:1 (a
    // copy from before the window was resized beside one made since, until
    // that copy is resolved to again), reads one of them at the other's.
    const auto unit = [](const std::array<float, 2>& r) { return r[0] == 1.0f && r[1] == 1.0f; };
    uint32_t scaled = 0;
    for (uint32_t s = 0; s < 16; ++s)
        if ((resolved & (1u << s)) && !unit(ratios[s])) scaled |= 1u << s;
    if (!scaled) return false;
    scale = ratios[std::countr_zero((scaled & fresh) ? (scaled & fresh) : scaled)];
    marked = 0;
    for (uint32_t s = 0; s < 16; ++s)
        if ((resolved & (1u << s)) && ratios[s] == scale) marked |= 1u << s;
    return true;
}

void NativeRenderer::release_surface_views() {
    // What the title resolved out of a surface and still samples there gets
    // its own copy first, as before the surface is drawn to again; the copies
    // run before the surfaces go (the flush waits for them).
    std::vector<const void*> aliased;
    for (const auto& [surface, aliases] : impl_->pending_aliases) aliased.push_back(surface);
    for (const void* surface : aliased) materialize_aliases(surface);
    if (!aliased.empty()) impl_->presentation.flush();
    // Every own copy is now at the scale that is about to change: the draws
    // that sample one before it is resolved to again take its own ratio.
    const std::array<float, 2> ratio{float(impl_->presentation.width()) / float(impl_->presentation.render_width()),
                                     float(impl_->presentation.height()) / float(impl_->presentation.render_height())};
    for (const auto& [physical, own] : impl_->resolved_own) impl_->stale_resolve_scale.try_emplace(own.index, ratio);
    if (impl_->surface_views.empty()) return;
    // A slot keeps a descriptor of what it last held: the placeholder's, not
    // a view about to be destroyed with its surface.
    const uint32_t placeholder = placeholder_texture();
    plume::RenderTexture* const flat = impl_->texture_objects[placeholder - first_texture].get();
    plume::RenderTextureView* const flat_view = impl_->texture_views[placeholder - first_texture].get();
    size_t dropped = 0;
    for (const auto& [texture, index] : impl_->surface_views) {
        for (auto it = impl_->resolved_targets.begin(); it != impl_->resolved_targets.end();) {
            if (it->second == index) it = impl_->resolved_targets.erase(it);
            else ++it;
        }
        impl_->set_texture(index, flat, flat_view);
        impl_->texture_views[index - first_texture].reset();
        impl_->own_resolve_scale.erase(index);
        impl_->resolved_texture_indices.reset(index);
        impl_->alias_indices.erase(index);
        impl_->free_texture_indices.push_back(index);
        ++dropped;
    }
    impl_->surface_views.clear();
    impl_->pending_aliases.clear();
    ++impl_->texture_generation;
    std::cerr << "NATIVE_RENDER_SCALE released_surface_views=" << dropped << " copied_aliases=" << aliased.size()
              << " older_copies=" << impl_->stale_resolve_scale.size() << '\n';
}

namespace {
// One level of a texture on its way to the GPU: host-ready rows of
// layout.row_bytes (untiled and decoded as the device needs).
struct TextureLevelData { std::vector<uint8_t> bytes; TextureLayout layout; };

// SFR_TEXTURE_MIP_DUMP=<directory>: the levels of the first 96 (or
// SFR_TEXTURE_MIP_DUMP_COUNT) textures with
// mip chains, as tight RGBA8 rows in <base>_L<level>_<w>x<h>_f<format>.rgba,
// to check that each level is the one before it, halved.
void dump_texture_levels(const TextureFetch& fetch, const std::vector<TextureLevelData>& levels) {
    static int dumped = 0;
    static const int limit = [] {
        const char* count = std::getenv("SFR_TEXTURE_MIP_DUMP_COUNT");
        return count ? std::atoi(count) : 96;
    }();
    if (levels.size() < 2 || dumped >= limit) return;
    const char* directory = std::getenv("SFR_TEXTURE_MIP_DUMP");
    if (!directory || !*directory) return;
    ++dumped;
    for (size_t index = 0; index < levels.size(); ++index) {
        auto bytes = levels[index].bytes;
        auto layout = levels[index].layout;
        decode_block_compression(bytes, layout);
        const auto format = layout.format;
        const uint32_t texel = format == plume::RenderFormat::R8_UNORM ? 1
            : (format == plume::RenderFormat::R8G8B8A8_UNORM || format == plume::RenderFormat::B8G8R8A8_UNORM) ? 4 : 0;
        if (!texel) return;
        std::vector<uint8_t> rgba(size_t(layout.width) * layout.height * 4);
        for (uint32_t y = 0; y < layout.height; ++y)
            for (uint32_t x = 0; x < layout.width; ++x) {
                const size_t from = size_t(y) * layout.row_bytes + size_t(x) * texel;
                if (from + texel > bytes.size()) continue;
                uint8_t* to = rgba.data() + (size_t(y) * layout.width + x) * 4;
                if (texel == 1) { to[0] = to[1] = to[2] = bytes[from]; to[3] = 255; continue; }
                std::memcpy(to, bytes.data() + from, 4);
                if (format == plume::RenderFormat::B8G8R8A8_UNORM) std::swap(to[0], to[2]);
            }
        char name[1024];
        std::snprintf(name, sizeof(name), "%s/%08x_L%zu_%ux%u_f%u.rgba", directory, fetch.base_address, index,
                      layout.width, layout.height, fetch.format);
        if (FILE* file = std::fopen(name, "wb")) {
            std::fwrite(rgba.data(), 1, rgba.size(), file);
            std::fclose(file);
        }
    }
}
}

uint32_t NativeRenderer::texture(GuestMemory& memory, const FetchWords& words) {
    // Timed as a whole: the lookup, the content hash that decides whether the
    // guest changed it, and the upload when it did. Only for the frame
    // metrics (on as guest_graphics_hooks.cpp turns them on): a race frame
    // asks hundreds of times, two clock reads each.
    static const bool timed = frame_metrics_timed();
    struct TextureTimer {
        Impl& impl; uint64_t start;
        ~TextureTimer() {
            if (timed) impl.texture_ms += double(host_counter_ns() - start) * 1e-6;
        }
    } texture_timer{*impl_, timed ? host_counter_ns() : 0};
    const auto fetch = decode_texture_fetch(words);
    if (!fetch.base_address) return null_2d;
    // What the title resolved out of the framebuffer is served from the copy
    // taken then, whatever the guest memory at that address holds.
    if (auto resolved = impl_->resolved_targets.find(fetch.base_address); resolved != impl_->resolved_targets.end()) {
        static std::set<uint32_t> sampled;
        if (sampled.insert(fetch.base_address).second)
            std::cerr << "NATIVE_RESOLVED_SAMPLED base=0x" << std::hex << fetch.base_address << std::dec
                      << " descriptor=" << resolved->second << '\n';
        return resolved->second;
    }
    // SFR_TEXTURE_SURVEY=N reports the first N distinct texture addresses a
    // draw samples, to compare them with what the title resolved.
    static const uint32_t survey = [] { const char* t = std::getenv("SFR_TEXTURE_SURVEY"); return t ? uint32_t(std::strtoul(t, nullptr, 10)) : 0u; }();
    if (survey) {
        static std::set<uint32_t> seen;
        if (seen.size() < survey && seen.insert(fetch.base_address).second)
            std::cerr << "NATIVE_TEXTURE_SURVEY base=0x" << std::hex << fetch.base_address << std::dec
                      << " size=" << fetch.width << "x" << fetch.height << " format=" << fetch.format << '\n';
    }
    // With mip chains, the number of levels is part of the texture (w4's max
    // mip, which the device's per-slot limit may lower).
    static const bool mips = texture_mips_enabled();
    const uint32_t level_key = mips ? ((words[4] >> 6) & 0xF) << 12 : 0;
    const std::array<uint32_t, 4> key{words[0] & 0x80000000u | ((words[0] >> 22) & 0x1FF) | level_key,
                                      words[1] & ~0x800u, words[2], words[5]};
    // Every mapped view of a physical range (writes may use any of them).
    const auto views = [&](uint32_t physical, uint64_t size, const auto& visit) {
        for (uint64_t candidate : {uint64_t(physical) + 0xE0000000u - 0x1000u, uint64_t(physical) | 0xA0000000u,
                                   uint64_t(physical) | 0xC0000000u}) {
            if (candidate + size > 0x100000000ull) continue;
            if (!memory.readable(candidate, size)) continue;
            visit(candidate);
        }
    };
    // The texture these words name, and its range, found through the lookup
    // memo when its slot holds them (Impl::texture_lookups).
    uint32_t known_index = 0;
    Impl::TextureRange* known_range = nullptr;
    if (auto& lookup = impl_->texture_lookup_slot(key);
        lookup.version == impl_->texture_set_version && lookup.key == key) {
        known_index = lookup.index;
        known_range = lookup.range;
    } else if (auto found = impl_->texture_indices.find(key); found != impl_->texture_indices.end()) {
        known_index = found->second;
        known_range = &impl_->texture_ranges.at(found->second);
        lookup = {key, known_index, known_range, impl_->texture_set_version};
    }
    if (known_range) {
        // The CPU may rewrite a texture in place (movie frames) without a lock:
        // watched pages report it and the texture is uploaded again.
        auto& range = *known_range;
        // Checked once a frame, not once a draw: the scan below walks the
        // watched-page bits of the whole texture in each of three views, and a
        // race frame binds the same textures across hundreds of draws
        // (docs/performance.md). A rewrite lands one frame later, which is how
        // the content check beside it already behaves.
        if (range.seen_frame == impl_->frame) return known_index;
        range.seen_frame = impl_->frame;
        // Writes since this texture's own last look (write epochs): textures
        // share pages, and a shared written bit taken by one would hide the
        // write from the others.
        const uint32_t now = memory.write_epoch();
        bool written = false;
        // The readable views of the base (mips false) or of the mips, kept
        // with the range while the memory's layout stays as it was: asking
        // readable() of the views that are not mapped takes the layout lock,
        // and this check asked it three or six times for each texture a
        // frame draws (Issue #176).
        if (range.views_version != memory.layout_version()) {
            range.views_version = memory.layout_version();
            range.view_mask = 0;
            const auto mask = [&](uint32_t physical, uint64_t size, unsigned shift) {
                const uint64_t candidates[3] = {uint64_t(physical) + 0xE0000000u - 0x1000u,
                                                uint64_t(physical) | 0xA0000000u, uint64_t(physical) | 0xC0000000u};
                for (unsigned i = 0; i < 3; ++i)
                    if (candidates[i] + size <= 0x100000000ull && memory.readable(candidates[i], size))
                        range.view_mask |= uint8_t(1u << (shift + i));
            };
            mask(uint32_t(range.begin), range.end - range.begin, 0);
            if (range.mip_end > range.mip_begin) mask(uint32_t(range.mip_begin), range.mip_end - range.mip_begin, 4);
        }
        const auto range_views = [&](bool mip_views, const auto& visit) {
            const uint32_t physical = uint32_t(mip_views ? range.mip_begin : range.begin);
            const uint64_t candidates[3] = {uint64_t(physical) + 0xE0000000u - 0x1000u,
                                            uint64_t(physical) | 0xA0000000u, uint64_t(physical) | 0xC0000000u};
            for (unsigned i = 0; i < 3; ++i)
                if (range.view_mask & (1u << ((mip_views ? 4 : 0) + i))) visit(candidates[i]);
        };
        // Walked only where something in the views' groups changed since the
        // walk last found them unwritten (GuestMemory::watch_changed_since).
        bool changed = range.unwritten_changes == ~0ull || range.unwritten_version != range.views_version;
        if (!changed) {
            range_views(false, [&](uint64_t view) {
                changed = changed || memory.watch_changed_since(view, range.end - range.begin, range.unwritten_changes);
            });
            if (range.mip_end > range.mip_begin)
                range_views(true, [&](uint64_t view) {
                    changed = changed || memory.watch_changed_since(view, range.mip_end - range.mip_begin,
                                                                    range.unwritten_changes);
                });
        }
        if (changed) {
            const uint64_t changes = memory.watch_changes();
            range_views(false, [&](uint64_t view) {
                written |= memory.written_since(view, range.end - range.begin, range.epoch);
            });
            if (range.mip_end > range.mip_begin)
                range_views(true, [&](uint64_t view) {
                    written |= memory.written_since(view, range.mip_end - range.mip_begin, range.epoch);
                });
            range.unwritten_changes = written ? ~0ull : changes;
            range.unwritten_version = range.views_version;
        }
        if (written) {
            range.epoch = now;
            // Protected again where page protection records the writes.
            range_views(false, [&](uint64_t view) { memory.watch_writes(view, range.end - range.begin); });
            if (range.mip_end > range.mip_begin)
                range_views(true, [&](uint64_t view) { memory.watch_writes(view, range.mip_end - range.mip_begin); });
        }
        // A write to the pages is not a change to the texture: the title also
        // writes data that shares a page with one (loading screens do every
        // frame), and decoding and uploading it again costs milliseconds on
        // devices without BC. Unchanged bytes keep the texture (the hash
        // covers the mips when they follow the base, the usual layout).
        static const bool same_check = [] { const char* t = std::getenv("SFR_TEXTURE_SAME_CHECK"); return !t || *t != '0'; }();
        if (written && same_check && range.mip_end == range.mip_begin) {
            const uint64_t size = range.end - range.begin;
            const uint32_t source = guest_view(memory, uint32_t(range.begin), size);
            if (content_hash(memory.base() + source, size) == range.hash) {
                written = false;
                ++impl_->texture_rewrites_same;
            }
        }
        if (!written && range.dynamic && range.checked_frame != impl_->frame) {
            range.checked_frame = impl_->frame;
            // Content check for textures the CPU rewrites (e.g. movie planes).
            const uint64_t size = range.end - range.begin;
            const uint32_t source = guest_view(memory, uint32_t(range.begin), size);
            written = content_hash(memory.base() + source, size) != range.hash;
        }
        static const bool no_cache = std::getenv("SFR_TEXTURE_NO_CACHE") != nullptr;
        if (!written && !(fetch.format == 2 && no_cache)) return known_index;
        invalidate(uint32_t(range.begin), uint32_t(range.end - range.begin));
    }
    auto layout = linear_texture_layout(fetch);
    if (!layout && depth_texture_placeholder) {
        // Investigation mode: a format without a native layout is served as a
        // flat white texture, so that a race keeps rendering with the wrong
        // content instead of stopping at the first such texture.
        static std::set<uint32_t> reported_formats;
        if (reported_formats.insert(fetch.format).second)
            std::cerr << "NATIVE_TEXTURE_PLACEHOLDER format=" << fetch.format << " tiled=" << fetch.tiled
                      << " size=" << fetch.width << 'x' << fetch.height << '\n';
        return placeholder_texture();
    }
    if (!layout)
        unsupported(fetch.format, "unsupported texture (format " + std::to_string(fetch.format) + ", tiled " +
                                  std::to_string(fetch.tiled) + ", dimension " + std::to_string(int(fetch.dimension)) + ")");
    const uint64_t guest_size = uint64_t(layout->row_bytes) * layout->guest_rows;
    const uint32_t source = guest_view(memory, fetch.base_address, guest_size);
    std::vector<uint8_t> bytes(guest_size);
    memory.check(source, guest_size);
    std::memcpy(bytes.data(), memory.base() + source, guest_size);
    const uint64_t hash = content_hash(bytes.data(), bytes.size());
    // The mip levels' places, worked out from the base layout before
    // decoding rewrites it. The placeholder formats (render targets the
    // native backend never filled) get no chain.
    std::vector<TextureMipLevel> mip_levels;
    if (mips && fetch.format != 23 && fetch.format != 32)
        mip_levels = texture_mip_levels(fetch, *layout, texture_level_count(fetch));
    const bool native_bc = block_compression_supported(impl_->graphics);
    // BC1 for ASTC is decided once every level is read: all of them or none.
    const bool try_astc = !native_bc && fetch.format == 18 && astc_supported(impl_->graphics);
    const auto prepare = [&](std::vector<uint8_t>& data, TextureLayout& shape) {
        swap_texture_bytes(data, fetch.endian);
        if (shape.tiled || shape.base_x_blocks || shape.base_y_blocks)
            data = untile_texture(data, shape);
        if (fetch.format == 15) decode_rgba4(data, shape);
        if (!native_bc && !try_astc) decode_block_compression(data, shape);
    };
    prepare(bytes, *layout);
    std::vector<TextureLevelData> levels;
    levels.reserve(1 + mip_levels.size());
    levels.push_back({std::move(bytes), *layout});
    uint64_t mip_begin = 0, mip_end = 0;
    for (const auto& level : mip_levels) {
        // A level outside mapped memory ends the chain there.
        const auto view = readable_view(memory, level.address, level.bytes);
        if (!view) break;
        TextureLevelData read{std::vector<uint8_t>(level.bytes), level.layout};
        std::memcpy(read.bytes.data(), memory.base() + *view, level.bytes);
        prepare(read.bytes, read.layout);
        levels.push_back(std::move(read));
        const uint64_t begin = level.address, end = begin + level.bytes;
        if (begin >= fetch.base_address && end <= fetch.base_address + guest_size) continue;
        mip_begin = mip_end > mip_begin ? (std::min)(mip_begin, begin) : begin;
        mip_end = (std::max)(mip_end, end);
    }
    if (try_astc) {
        std::vector<TextureLevelData> astc = levels;
        bool all = true;
        for (auto& level : astc) all = all && transcode_bc1_to_astc(level.bytes, level.layout);
        if (all) {
            levels = std::move(astc);
        } else {
            for (auto& level : levels) decode_block_compression(level.bytes, level.layout);
        }
        *layout = levels.front().layout;
        static uint32_t transcoded = 0, decoded = 0;
        ++(all ? transcoded : decoded);
        if ((transcoded + decoded) % 256 == 1)
            std::cerr << "NATIVE_TEXTURE_ASTC bc1_textures=" << transcoded + decoded << " astc=" << transcoded
                      << " rgba8=" << decoded << '\n';
    }
    static uint32_t chains_logged = 0;
    if (mips && fetch.max_mip && chains_logged < 256) {
        ++chains_logged;
        std::cerr << "NATIVE_TEXTURE_MIP_CHAIN base=0x" << std::hex << fetch.base_address << " mips=0x"
                  << fetch.mip_address << std::dec << " format=" << fetch.format << " size=" << fetch.width << 'x'
                  << fetch.height << " tiled=" << fetch.tiled << " packed=" << fetch.packed_mips << " mip_range="
                  << fetch.min_mip << ".." << fetch.max_mip << " listed=" << mip_levels.size() + 1
                  << " read=" << levels.size() << '\n';
    }
    static const bool dump_levels = std::getenv("SFR_TEXTURE_MIP_DUMP") != nullptr;
    if (dump_levels) dump_texture_levels(fetch, levels);
    static const bool stats = std::getenv("SFR_TEXTURE_STATS") != nullptr;
    if (stats && fetch.format == 2) {
        uint64_t sum = 0, nonzero = 0;
        const auto& base_bytes = levels.front().bytes;
        for (const uint8_t b : base_bytes) { sum += b; nonzero += b != 0; }
        std::cerr << "TEXTURE_STATS physical=0x" << std::hex << fetch.base_address << std::dec << " mean="
                  << double(sum) / double(base_bytes.size()) << " nonzero=" << nonzero << '\n';
    }

    auto& device = impl_->graphics.device();
    // One staging buffer for every level: rows padded to 256 bytes and each
    // level placed at a multiple of 512 (D3D12's placement alignment).
    struct Placement { uint64_t offset; uint32_t copy_row; };
    std::vector<Placement> placements;
    placements.reserve(levels.size());
    uint64_t staging_size = 0, native_bytes = 0;
    for (const auto& level : levels) {
        const auto& shape = level.layout;
        const uint32_t blocks = (shape.width + shape.block_width - 1) / shape.block_width;
        const uint32_t copy_row = uint32_t(align(uint64_t(blocks) * shape.block_bytes, 256));
        staging_size = align(staging_size, 512);
        placements.push_back({staging_size, copy_row});
        staging_size += uint64_t(copy_row) * shape.rows;
        native_bytes += uint64_t(blocks) * shape.block_bytes * shape.rows;
    }
    auto staging = device.createBuffer(plume::RenderBufferDesc::UploadBuffer(staging_size));
    auto* mapped = static_cast<uint8_t*>(staging->map());
    for (size_t i = 0; i < levels.size(); ++i) {
        const auto& shape = levels[i].layout;
        const uint32_t blocks = (shape.width + shape.block_width - 1) / shape.block_width;
        for (uint32_t row = 0; row < shape.rows; ++row)
            std::memcpy(mapped + placements[i].offset + uint64_t(row) * placements[i].copy_row,
                        levels[i].bytes.data() + uint64_t(row) * shape.row_bytes,
                        std::min<uint64_t>(shape.row_bytes, uint64_t(blocks) * shape.block_bytes));
    }
    staging->unmap();
    const uint32_t level_count = uint32_t(levels.size());
    auto texture = device.createTexture(plume::RenderTextureDesc::Texture2D(layout->width, layout->height, level_count, layout->format));
    if (!texture) unsupported(fetch.format, "native texture creation failed");
    // Released indices are recycled only after their consuming frame finishes.
    uint32_t index;
    if (!impl_->free_texture_indices.empty()) {
        index = impl_->free_texture_indices.back();
        impl_->free_texture_indices.pop_back();
    } else {
        index = first_texture + impl_->next_texture_index++;
    }
    if (index >= texture_capacity) unsupported(index, "native texture descriptor capacity exhausted");
    auto view = texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(layout->format));
    impl_->set_texture(index, texture.get(), view.get());
    const size_t slot = index - first_texture;
    if (impl_->texture_objects.size() <= slot) {
        impl_->texture_objects.resize(slot + 1);
        impl_->texture_views.resize(slot + 1);
    }
    // A view reads its texture as it is destroyed: the old view goes first.
    impl_->texture_views[slot].reset();
    impl_->texture_objects[slot] = std::move(texture);
    impl_->texture_views[slot] = std::move(view);
    // Retain the destination before recording a copy. A later descriptor or
    // metadata failure must not leave teardown submitting a dangling texture.
    auto* upload_texture = impl_->texture_objects[slot].get();
    const auto copy_levels = [&](plume::RenderCommandList& list, plume::RenderBuffer& source_buffer) {
        for (uint32_t i = 0; i < level_count; ++i) {
            const auto& shape = levels[i].layout;
            list.copyTextureRegion(plume::RenderTextureCopyLocation::Subresource(upload_texture, i),
                plume::RenderTextureCopyLocation::PlacedFootprint(&source_buffer, shape.format, shape.width, shape.height, 1,
                    placements[i].copy_row / shape.block_bytes * shape.block_width, placements[i].offset));
        }
    };
    if (impl_->upload_batch) {
        impl_->upload_batch->record(std::move(staging), staging_size,
            [&](plume::RenderCommandList& list, plume::RenderBuffer& source_buffer) {
                list.barriers(plume::RenderBarrierStage::COPY,
                    plume::RenderTextureBarrier(upload_texture, plume::RenderTextureLayout::COPY_DEST));
                copy_levels(list, source_buffer);
                list.barriers(plume::RenderBarrierStage::GRAPHICS,
                    plume::RenderTextureBarrier(upload_texture, plume::RenderTextureLayout::SHADER_READ));
            });
    } else {
        // SFR_TEXTURE_UPLOAD_WAIT=1 restores the old behaviour, waiting for each
        // upload before the draw that asked for it: a way to tell whether a hang
        // is this path's doing.
        static const bool wait_for_uploads = [] {
            const char* text = std::getenv("SFR_TEXTURE_UPLOAD_WAIT");
            return text && *text == '1';
        }();
        const uint32_t upload_slot = wait_for_uploads ? 0 : impl_->upload_slot;
        impl_->upload_slot = (upload_slot + 1) % Impl::upload_lists;
        auto& upload = impl_->uploads[upload_slot];
        if (upload.in_flight) {
            impl_->graphics.queue().waitForCommandFence(upload.fence.get());
            upload.in_flight = false;
            upload.staging.clear();  // the GPU has finished with them
        }
        auto& list = *upload.list;
        list.begin();
        list.barriers(plume::RenderBarrierStage::COPY, plume::RenderTextureBarrier(upload_texture, plume::RenderTextureLayout::COPY_DEST));
        copy_levels(list, *staging);
        list.barriers(plume::RenderBarrierStage::GRAPHICS,
                      plume::RenderTextureBarrier(upload_texture, plume::RenderTextureLayout::SHADER_READ));
        list.end();
        // Submitted without waiting: a queue runs its submissions in order, so
        // this copy is done before the frame that samples the texture, which is
        // submitted after it. Waiting here cost a GPU round trip per texture -
        // about 1.3 ms each, and nearly half of the slowest race frames. The
        // staging buffer has to outlive the copy, so it is kept as long as a
        // retired vertex buffer is.
        impl_->graphics.queue().executeCommandLists(&list, upload.fence.get());
        upload.in_flight = true;
        upload.staging.push_back(std::move(staging));
        if (wait_for_uploads) {
            impl_->graphics.queue().waitForCommandFence(upload.fence.get());
            upload.in_flight = false;
            upload.staging.clear();
        }
    }


    impl_->texture_indices.emplace(key, index);
    ++impl_->texture_set_version;
    ++impl_->texture_generation;
    const uint64_t physical = fetch.base_address;
    // The title stores a chain right after its base (within a page): one
    // range then covers both, so the once-a-frame write check walks one
    // range, not two, and the content hash covers the mips as well.
    uint64_t watched = guest_size, watched_hash = hash;
    if (mip_end > mip_begin && mip_begin > physical && mip_begin <= physical + guest_size + 4096 &&
        mip_end - physical <= 0xFFFFFFFFull) {
        if (const auto view = readable_view(memory, uint32_t(physical), mip_end - physical)) {
            watched = mip_end - physical;
            watched_hash = content_hash(memory.base() + *view, watched);
            mip_begin = mip_end = 0;
        }
    }
    auto& range = impl_->texture_ranges[index];
    range = {key, physical, physical + watched, watched_hash, impl_->dynamic_ranges.contains(physical)};
    range.mip_begin = mip_begin;
    range.mip_end = mip_end;
    range.bytes = native_bytes;
    memory.enable_write_epochs();
    range.epoch = memory.write_epoch();
    impl_->texture_bytes += native_bytes;
    views(fetch.base_address, watched, [&](uint64_t view) {
        memory.watch_writes(view, watched);
    });
    if (mip_end > mip_begin)
        views(uint32_t(mip_begin), mip_end - mip_begin, [&](uint64_t view) {
            memory.watch_writes(view, mip_end - mip_begin);
        });
    ++impl_->textures_uploaded;
    static uint64_t uploads = 0;
    if (uploads++ < 256)
    std::cerr << "NATIVE_TEXTURE_UPLOAD index=" << index << " format=" << fetch.format << " size=" << layout->width
              << 'x' << layout->height << " endian=" << fetch.endian << " source=0x" << std::hex << source
              << std::dec << " bytes=" << guest_size << " levels=" << level_count << " native_bytes=" << native_bytes
              << " texture_mb=" << impl_->texture_bytes / (1024 * 1024) << '\n';
    return index;
}

void NativeRenderer::invalidate(uint32_t physical, uint32_t size) {
    const uint64_t begin = physical, end = uint64_t(physical) + size;
    // Whole-allocation frees also retire resolves whose destination begins
    // inside that allocation. Keep their objects/descriptors alive for draws
    // already recorded or submitted, just like ordinary texture versions.
    // Only the destination base is known here, not its guest byte extent.
    for (auto it = impl_->resolved_targets.lower_bound(physical);
         it != impl_->resolved_targets.end() && uint64_t(it->first) < end;) {
        ++impl_->texture_generation;
        it = impl_->resolved_targets.erase(it);
    }
    // Own copies are released; a surface's view stays (alias_indices).
    for (auto it = impl_->resolved_own.lower_bound(physical);
         it != impl_->resolved_own.end() && uint64_t(it->first) < end;) {
        impl_->resolved_texture_indices.reset(it->second.index);
        impl_->stale_resolve_scale.erase(it->second.index);
        impl_->own_resolve_scale.erase(it->second.index);
        impl_->released_texture_indices.push_back(it->second.index);
        it = impl_->resolved_own.erase(it);
    }
    for (auto it = impl_->texture_ranges.begin(); it != impl_->texture_ranges.end();) {
        const auto& range = it->second;
        if ((range.begin < end && begin < range.end) || (range.mip_begin < end && begin < range.mip_end)) {
            impl_->texture_bytes -= range.bytes;
            impl_->dynamic_ranges.insert(it->second.begin);
            impl_->texture_indices.erase(it->second.key);
            ++impl_->texture_set_version;
            ++impl_->texture_generation;
            impl_->released_texture_indices.push_back(it->first);
            it = impl_->texture_ranges.erase(it);
        } else {
            ++it;
        }
    }
}

uint32_t NativeRenderer::guest_address(GuestMemory& memory, uint32_t physical, uint64_t size) {
    return guest_view(memory, physical, size);
}

uint32_t NativeRenderer::sampler(const FetchWords& words) {
    // With mip chains the sampler also carries w4's min mip [2:5] and LOD
    // bias [12:21] (fetch_sampler), folded into bits of the key's filter word
    // that w3 leaves clear.
    static const bool mips = texture_mips_enabled();
    const uint32_t mip_key = mips ? ((words[4] >> 2) & 0xF) | (((words[4] >> 12) & 0x3FF) << 8) : 0;
    const std::array<uint32_t, 2> key{words[0] & 0x0007FC00u, (words[3] & 0x01F80000u) | mip_key};
    if (auto found = impl_->sampler_indices.find(key); found != impl_->sampler_indices.end()) return found->second;
    const uint32_t index = uint32_t(impl_->sampler_objects.size());
    if (index >= sampler_capacity) unsupported(index, "native sampler descriptor capacity exhausted");
    static const uint32_t anisotropy = device_anisotropy(impl_->graphics);
    const auto desc = fetch_sampler(words, mips, anisotropy);
    if (mips && index < 64)
        std::cerr << "NATIVE_SAMPLER index=" << index << " mag=" << ((words[3] >> 19) & 3) << " min="
                  << ((words[3] >> 21) & 3) << " mip_filter=" << ((words[3] >> 23) & 3) << " aniso="
                  << ((words[3] >> 25) & 7) << " lod=" << desc.minLOD << ".." << desc.maxLOD << " bias="
                  << desc.mipLODBias << '\n';
    impl_->sampler_objects.push_back(impl_->graphics.device().createSampler(desc));
    impl_->set_sampler(index, impl_->sampler_objects.back().get());
    impl_->sampler_indices.emplace(key, index);
    return index;
}

void NativeRenderer::draw(const NativeDraw& draw) {
    auto& device = impl_->graphics.device();
    if (NativePresentation::pass_trace_active()) {
        // Which resolves this draw may sample (every slot's descriptor that
        // is one; a slot may be stale), what it writes and where it lands.
        std::string sampled;
        for (uint32_t s = 0; s < 16; ++s) {
            const uint32_t descriptor = draw.shared.texture_2d[s] & 0x7fffffffu;
            if (descriptor >= texture_capacity || !impl_->resolved_texture_indices.test(descriptor)) continue;
            uint32_t physical = 0;
            for (const auto& [address, index] : impl_->resolved_targets)
                if (index == descriptor) physical = address;
            char text[48];
            std::snprintf(text, sizeof text, " t%u=%x%s", s, physical, impl_->alias_indices.count(descriptor) ? "a" : "");
            sampled += text;
        }
        const auto viewport = impl_->presentation.raster_state().device_viewport();
        const auto& scissor = impl_->presentation.raster_state().scissor();
        std::cerr << "PASS_TRACE draw target=" << impl_->presentation.target_trace_name() << " mask=0x" << std::hex
                  << int(draw.write_mask) << std::dec << " depth=" << draw.depth_enabled << draw.depth_write
                  << " stencil=" << draw.stencil_enabled << " blend=" << draw.blend.blendEnabled
                  << " vertices=" << draw.vertex_count << " indices=" << (draw.index_buffer ? draw.index_count : draw.indices.size())
                  << sampled << " topology=" << int(draw.topology) << " viewport=" << viewport.x << ',' << viewport.y << ','
                  << viewport.width << ',' << viewport.height << " scissor=" << scissor.left << ',' << scissor.top << ','
                  << scissor.right << ',' << scissor.bottom << '\n';
    }
    if (draw.stencil_enabled) impl_->presentation.note_stencil_use();
    static const bool bulk_key = [] {
        const char* value = std::getenv("SFR_PIPELINE_KEY_BULK");
        return !value || *value != '0';
    }();
    static const bool verify_key = [] {
        const char* value = std::getenv("SFR_PIPELINE_KEY_VERIFY");
        const bool verify = value && *value != '0';
        std::cerr << "NATIVE_PIPELINE_KEY bulk=" << bulk_key << " verify=" << verify << '\n';
        return verify;
    }();
    static thread_local std::vector<uint8_t> key;
    if (bulk_key) native_pipeline_key_bulk(draw, key);
    else native_pipeline_key_legacy(draw, key);
    if (verify_key) {
        static thread_local std::vector<uint8_t> reference;
        if (bulk_key) native_pipeline_key_legacy(draw, reference);
        else native_pipeline_key_bulk(draw, reference);
        if (key != reference) unsupported(0, "pipeline key serializer mismatch");
        static thread_local uint64_t verified = 0;
        if (++verified == 1 || verified % 100000 == 0)
            std::cerr << "NATIVE_PIPELINE_KEY verified=" << verified << '\n';
    }
    // Two draws in three of a race have the same pipeline state as the draw
    // before them: compared with its key (some six hundred bytes), the key
    // needs no hash and no lookup. Map entries are never erased, so the
    // remembered one stays valid.
    const bool flip = impl_->presentation.raster_state().flips_depth();
    if (!impl_->last_pipeline || flip != impl_->last_pipeline_flipped || key != impl_->last_pipeline_key) {
        // copies the key only when inserting
        impl_->last_pipeline = &(flip ? impl_->flipped_pipelines : impl_->pipelines)[key];
        impl_->last_pipeline_key = key;
        impl_->last_pipeline_flipped = flip;
    }
    auto& recipe_pipelines = flip ? impl_->recipe_flipped_pipelines : impl_->recipe_pipelines;
    auto& pipeline = *impl_->last_pipeline;
    const std::array<plume::RenderInputSlot, 2> slots{plume::RenderInputSlot(0, draw.stride),
                                                       plume::RenderInputSlot(zero_slot, 0)};
    std::optional<PipelineRecipe> recipe;
    std::vector<uint8_t> recipe_key;
    if (!pipeline && !impl_->learned_manifest.empty() && draw.vertex_entry && draw.pixel_entry) {
        try {
            recipe.emplace();
            recipe->vertex = pipeline_shader_id(draw.vertex_entry->source);
            recipe->pixel = pipeline_shader_id(draw.pixel_entry->source);
            recipe->pixel_link_constants = draw.pixel_link_constants;
            recipe->state = draw;
            recipe_key = pipeline_recipe_key(*recipe);
            if (const auto found = recipe_pipelines.find(recipe_key); found != recipe_pipelines.end()) {
                pipeline = found->second;
                ++impl_->prewarm_hits;
                std::cerr << "PIPELINE_PREWARM hit=" << impl_->prewarm_hits << '\n';
            }
        } catch (const std::invalid_argument& error) {
            std::cerr << "PIPELINE_MANIFEST unrecordable=" << error.what() << '\n';
            recipe.reset();
        }
    }
    if (!pipeline) {
        const auto pipeline_start = std::chrono::steady_clock::now();
        const plume::RenderShader* depth_flip = nullptr;
        if (flip && !(depth_flip = impl_->presentation.depth_flip_shader(draw.topology)))
            unsupported(uint32_t(draw.topology), "no depth flip geometry shader for the topology");
        pipeline = create_draw_pipeline(impl_->graphics, impl_->layout.get(), draw, depth_flip,
                                        draw.vertex_entry && draw.pixel_entry
                                            ? "vs=" + hex64(pipeline_shader_id(draw.vertex_entry->source).hash) +
                                                  " ps=" + hex64(pipeline_shader_id(draw.pixel_entry->source).hash)
                                            : std::string("draw"));
        if (!pipeline) unsupported(0, "native graphics pipeline creation failed");
        ++impl_->pipelines_created;
        impl_->pipeline_ms += std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - pipeline_start).count();
        if (recipe) {
            recipe_pipelines.emplace(recipe_key, pipeline);
            if (impl_->recipes.size() < pipeline_manifest_max_recipes) {
                // Round-trip removes per-draw pointers, spans and constants;
                // only immutable owned pipeline state is retained.
                const auto encoded = encode_pipeline_manifest(std::span(&*recipe, 1), uint32_t(impl_->graphics.backend()));
                auto clean = decode_pipeline_manifest(encoded, uint32_t(impl_->graphics.backend()));
                impl_->recipes.insert_or_assign(recipe_key, std::move(clean.front()));
                impl_->manifest_dirty = true;
            }
        }
    }

    // Per-draw upload: vertices, then the three constant buffers (256-aligned).
    // Per-draw data lives in a persistent upload ring that is recycled after
    // the frame's command list completes.
    const uint64_t vertex_bytes = draw.vertex_buffer ? 0 : draw.vertices.size();  // in the ring
    // A kept index buffer is bound as it is; otherwise the indices follow
    // the draw's data in the ring.
    const plume::RenderBuffer* const index_buffer = draw.index_buffer;
    const uint64_t index_bytes = (index_buffer ? draw.index_count : draw.indices.size()) * sizeof(uint32_t);
    const uint64_t ring_index_bytes = index_buffer ? 0 : index_bytes;
    // The skinning palette's bytes: a swapped copy, or the guest's rows plus zeros.
    const size_t palette_size = draw.palette.empty() ? draw.palette_size : draw.palette.size();
    const uint64_t vs_rel = align(vertex_bytes, 256), ps_rel = vs_rel + 4096,
                   shared_rel = ps_rel + 4096, palette_rel = shared_rel + 512,
                   loop_rel = palette_rel + (palette_size ? palette_bytes : 0),
                   index_rel = align(loop_rel + 256, 256), total = index_rel + ring_index_bytes;
    if (total > ring_size) unsupported(uint32_t(total), "draw data exceeds the upload ring");
    // Vertices already written in place by the caller (vertex_space), which
    // also made room for the rest of this draw.
    const bool in_place = vertex_bytes && draw.vertices.data() == impl_->reserved &&
        impl_->reserved_ring == impl_->ring_index && impl_->reserved_offset == impl_->ring_offset;
    impl_->reserved = nullptr;
    if (!in_place && impl_->ring_offset + total > ring_size) { ++impl_->ring_flushes; impl_->presentation.flush(); }
    const uint64_t base_offset = impl_->ring_offset;
    impl_->ring_offset = align(base_offset + total, 256);
    auto* upload = impl_->rings[impl_->ring_index].get();
    uint8_t* mapped = impl_->rings_mapped[impl_->ring_index] + base_offset;
    if (!in_place) std::memcpy(mapped, draw.vertices.data(), vertex_bytes);
    // The game's constants straight from the device, unless an option below
    // compares or reuses whole arrays (then swapped into them first).
    const bool constant_sources = draw.vertex_constants_source.size() == 4096 &&
                                  draw.pixel_constants_source.size() == 4096;
    if (constant_sources && (impl_->constant_reuse_probe || impl_->constant_uploads)) {
        auto& arrays = const_cast<NativeDraw&>(draw);
        swap_words_into({reinterpret_cast<uint8_t*>(arrays.vertex_constants.data()), 4096}, draw.vertex_constants_source);
        swap_words_into({reinterpret_cast<uint8_t*>(arrays.pixel_constants.data()), 4096}, draw.pixel_constants_source);
    }
    if (auto* probe = impl_->constant_reuse_probe.get()) {
        const std::array<const std::array<uint32_t, 1024>*, 2> stages{
            &draw.vertex_constants, &draw.pixel_constants};
        for (size_t stage = 0; stage < stages.size(); ++stage) {
            const auto& current = *stages[stage];
            probe->uploaded += sizeof(current);
            if (probe->valid && std::memcmp(probe->previous[stage].data(), current.data(), sizeof(current)) == 0)
                probe->reusable += sizeof(current);
            else
                probe->previous[stage] = current;
        }
        probe->valid = true;
    }
    uint64_t vs_offset = base_offset + vs_rel, ps_offset = base_offset + ps_rel;
    if (auto* constants = impl_->constant_uploads.get()) {
        // A hit references an immutable slot from this same ring lifetime.
        // Keep the allocation layout unchanged, including the unused slots.
        const auto vs = (*constants)[0].upload(draw.vertex_constants, vs_offset, mapped + vs_rel);
        const auto ps = (*constants)[1].upload(draw.pixel_constants, ps_offset, mapped + ps_rel);
        vs_offset = vs.offset;
        ps_offset = ps.offset;
        impl_->constant_saved_bytes += (uint64_t(vs.reused) + uint64_t(ps.reused)) * 4096;
    } else if (constant_sources) {
        // Only the registers each shader reads: the rest of its 4 KiB keeps
        // whatever an earlier draw left, which the shader never reads.
        const auto timing_start = impl_->constant_timing ? std::chrono::steady_clock::now()
                                                         : std::chrono::steady_clock::time_point{};
        uint64_t bytes = 0;
        const auto upload = [&](uint8_t* to, std::span<const uint8_t> from, const std::vector<ConstantRun>* runs) {
            if (impl_->constant_poison) std::fill_n(reinterpret_cast<uint32_t*>(to), 1024, 0x7FC00000u);
            if (!impl_->constant_runs || !runs) {
                swap_words_into({to, 4096}, from);
                bytes += 4096;
                return;
            }
            for (const ConstantRun run : *runs) {
                const size_t at = size_t(run.first) * 16, size = size_t(run.count) * 16;
                swap_words_into({to + at, size}, from.subspan(at, size));
                bytes += size;
            }
        };
        upload(mapped + vs_rel, draw.vertex_constants_source, draw.vertex_constant_runs);
        upload(mapped + ps_rel, draw.pixel_constants_source, draw.pixel_constant_runs);
        if (auto* timing = impl_->constant_timing.get()) {
            timing->ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - timing_start).count());
            timing->bytes += bytes;
            if (++timing->draws == 16384) {
                std::cerr << "CONSTANT_TIMING draws=" << timing->draws << " ns_per_draw="
                          << double(timing->ns) / timing->draws << " bytes_per_draw="
                          << double(timing->bytes) / timing->draws << " runs=" << impl_->constant_runs << '\n';
                *timing = {};
            }
        }
    } else {
        std::memcpy(mapped + vs_rel, draw.vertex_constants.data(), 4096);
        std::memcpy(mapped + ps_rel, draw.pixel_constants.data(), 4096);
    }
    // SFR_INTERP_BLEND: the frame's draws as a kept list runs them again
    // (frame_blend_live.h), each with where its constants are in the ring.
    // Shared constant slots (SFR_CONSTANT_UPLOAD_REUSE) are not written.
    if (auto* live = impl_->presentation.blend_frame()) {
        static const sfr::interp::DrawKey no_key{};
        static const sfr::interp::MatrixRegisters no_matrices{};
        const bool writable = constant_sources && !impl_->constant_uploads;
        sfr::interp::add_draw(*live, draw.interp_key ? *draw.interp_key : no_key,
                              writable && draw.interp_vertex ? *draw.interp_vertex : nullptr,
                              writable && draw.interp_pixel ? *draw.interp_pixel : nullptr,
                              draw.interp_matrices ? *draw.interp_matrices : no_matrices,
                              writable ? draw.vertex_constants_source : std::span<const uint8_t>(),
                              writable ? draw.pixel_constants_source : std::span<const uint8_t>(),
                              mapped + vs_rel, mapped + ps_rel);
    }
    // The bounded layout's pair of sets for this draw (null otherwise).
    VkDescriptorSet bounded_textures = VK_NULL_HANDLE, bounded_samplers = VK_NULL_HANDLE;
    if (impl_->bounded) {
        // Same as below, then pointed into the draw's own sets; composed here
        // and written once, as the ring is write-combined.
        auto shared = draw.shared;
        std::array<float, 2> scale{};
        uint32_t marked = 0;
        if (impl_->resolved_scale(shared, scale, marked)) {
            shared.resolved_texture_scale[0] = scale[0];
            shared.resolved_texture_scale[1] = scale[1];
            for (uint32_t s = 0; s < 16; ++s)
                if (marked & (1u << s)) shared.texture_2d[s] |= 0x80000000u;
        }
        const uint64_t bind_start = frame_metrics_timed() ? host_counter_ns() : 0;
        std::tie(bounded_textures, bounded_samplers) =
            impl_->bounded->bind(impl_->bounded->rings[impl_->ring_index], shared, impl_->sampler_objects);
        if (frame_metrics_timed())
            impl_->bounded->frame_ms += double(host_counter_ns() - bind_start) * 1e-6;
        std::memcpy(mapped + shared_rel, &shared, sizeof(shared));
    } else {
        std::memcpy(mapped + shared_rel, &draw.shared, sizeof(draw.shared));
        std::array<float, 2> scale{};
        uint32_t marked = 0;
        if (impl_->resolved_scale(draw.shared, scale, marked)) {
            auto shared = draw.shared;
            shared.resolved_texture_scale[0] = scale[0];
            shared.resolved_texture_scale[1] = scale[1];
            for (uint32_t s = 0; s < 16; ++s)
                if (marked & (1u << s)) shared.texture_2d[s] |= 0x80000000u;
            std::memcpy(mapped + shared_rel, &shared, sizeof(shared));
        }
    }
    const bool vulkan = impl_->graphics.backend() == GraphicsBackend::vulkan;
    const bool d3d11 = impl_->graphics.backend() == GraphicsBackend::d3d11;
    // D3D11 (Issue #359): shader model 5.0 indexes its texture arrays only
    // with literals, so each fetch constant reads element s of 16 2D, 16 2D
    // array and 16 cube textures and 16 samplers (d3d11_shader_source.h),
    // which this draw binds from the slots its shared constants name.
    // Recorded ahead of the draw (a record's body is at most 256 bytes).
    if (d3d11) {
        std::array<uint16_t, 64> slots{};
        for (uint32_t s = 0; s < 16; ++s) {
            slots[s] = uint16_t((std::min)(draw.shared.texture_2d[s] & 0x7fffffffu, 0xFFFFu));
            slots[16 + s] = uint16_t((std::min)(draw.shared.texture_2d_array[s], 0xFFFFu));
            slots[32 + s] = uint16_t((std::min)(draw.shared.texture_cube[s], 0xFFFFu));
            slots[48 + s] = uint16_t((std::min)(draw.shared.sampler[s], 0xFFFFu));
        }
#ifdef _WIN32
        impl_->presentation.record_async([impl = impl_.get(), slots](plume::RenderCommandList& list, uint64_t) {
            std::array<uint32_t, 64> indices;
            std::copy(slots.begin(), slots.end(), indices.begin());
            static_cast<plume::D3D11CommandList&>(list).setXenosTextures(impl->textures.get(), impl->samplers.get(), indices);
        });
#endif
    }
    // Only the entries the palette holds are written. The rest of the
    // allocation keeps whatever an earlier draw left, which a clamped index
    // may read but never reaches past the ring; zeroing sixteen kilobytes for
    // every draw cost more than the draw itself.
    if (!draw.palette.empty()) {
        std::memcpy(mapped + palette_rel, draw.palette.data(),
                    (std::min)(size_t(palette_bytes), draw.palette.size()));
    } else if (palette_size) {
        const size_t rows = (std::min)(size_t(palette_bytes), draw.palette_source.size());
        const size_t total = (std::min)(size_t(palette_bytes), palette_size);
        swap_words_into({mapped + palette_rel, rows}, draw.palette_source.first(rows));
        if (total > rows) std::memset(mapped + palette_rel + rows, 0, total - rows);
    }
    std::memcpy(mapped + loop_rel, draw.loop_constants.data(), sizeof(draw.loop_constants));
    if (ring_index_bytes) std::memcpy(mapped + index_rel, draw.indices.data(), ring_index_bytes);
    const uint64_t shared_offset = base_offset + shared_rel;

    // Recorded by the render thread (NativePresentation::record_async), so
    // everything it reads is copied here, none of it drawn from `draw` or the
    // frame's locals once this call returns. impl's bound_* fields are the
    // render thread's alone.
    const bool palette_bound = palette_size != 0;
    const bool stencil_enabled = draw.stencil_enabled;
    const uint8_t stencil_reference = draw.stencil_reference;
    const uint32_t stride = draw.stride, vertex_count = draw.vertex_count;
    const uint32_t vertex_view_bytes = uint32_t(draw.vertex_buffer ? uint64_t(draw.vertex_count) * draw.stride
                                                                   : draw.vertices.size());
    const plume::RenderBuffer* const vertex_buffer = draw.vertex_buffer;
    const uint32_t index_count = uint32_t(index_bytes / sizeof(uint32_t));
    const int32_t base_vertex_location = draw.base_vertex_location;
#ifdef __APPLE__
    // Bit 0: the vertex shader reads the texture or sampler set, bit 1: the
    // pixel shader does (see the rebinding below).
    const uint8_t set_stages = uint8_t((ShaderSetUse::of(draw.vertex_shader) & 3 ? 1 : 0) |
                                       (ShaderSetUse::of(draw.pixel_shader) & 3 ? 2 : 0));
#else
    const uint8_t set_stages = 3;
#endif
    if (bounded_textures) {
        // Ahead of the draw, in the same order: each bound when it changes,
        // both when a list begins (the draw below binds the rest of the
        // layout then). A weak driver writes out every descriptor of a set
        // it binds, so the one that stayed is not bound again.
        impl_->presentation.record_async([impl = impl_.get(), bounded_textures, bounded_samplers](
                                             plume::RenderCommandList& list, uint64_t generation) {
            const bool fresh = impl->bounded_generation != generation;
            const bool textures = fresh || impl->bound_texture_set != bounded_textures;
            const bool samplers = fresh || impl->bound_sampler_set != bounded_samplers;
            if (!textures && !samplers) return;
            impl->bounded_generation = generation;
            impl->bound_texture_set = bounded_textures;
            impl->bound_sampler_set = bounded_samplers;
            impl->bounded->frame_binds.fetch_add(1, std::memory_order_relaxed);
            const VkDescriptorSet sets[2] = {bounded_textures, bounded_samplers};
            const uint32_t first = textures ? 0 : 1, count = textures && samplers ? 2 : 1;
            vkCmdBindDescriptorSets(static_cast<plume::VulkanCommandList&>(list).vk, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    static_cast<const plume::VulkanPipelineLayout*>(impl->layout.get())->vk, first,
                                    count, sets + first, 0, nullptr);
        });
    }
    impl_->presentation.record_async([impl = impl_.get(), pipeline = pipeline.get(), set_stages, palette_bound, stencil_enabled,
                                      stencil_reference, stride, vertex_count, vertex_view_bytes, vertex_buffer,
                                      index_count, base_vertex_location, index_bytes, index_buffer, vulkan,
                                      d3d11,
                                      upload, base_offset, vs_offset, ps_offset,
                                      palette_rel, loop_rel, index_rel, shared_offset](plume::RenderCommandList& list,
                                                                                   uint64_t generation) {
        const std::array<plume::RenderInputSlot, 2> slots{plume::RenderInputSlot(0, stride),
                                                           plume::RenderInputSlot(zero_slot, 0)};
        const bool fresh = impl->bound_generation != generation;
        if (fresh) {
            impl->bound_generation = generation;
            list.setGraphicsPipelineLayout(impl->layout.get());
            if (vulkan) {
                // The bounded layout's sets are bound by the record before.
                if (!impl->bounded) {
                    list.setGraphicsDescriptorSet(impl->textures.get(), 0);
                    list.setGraphicsDescriptorSet(impl->samplers.get(), 1);
                }
            } else if (!d3d11) {
                for (uint32_t space = 0; space < 3; ++space) list.setGraphicsDescriptorSet(impl->textures.get(), space);
                list.setGraphicsDescriptorSet(impl->samplers.get(), 3);
                if (impl->survey) list.setGraphicsDescriptorSet(impl->survey.get(), 4);
            }
            const plume::RenderVertexBufferView zeros(plume::RenderBufferReference(impl->zero_buffer.get(), 0), 256);
            list.setVertexBuffers(zero_slot, &zeros, 1, &slots[1]);
            impl->bound_pipeline = nullptr;
            impl->stale_set_stages = 0;
        }
        if (impl->bound_pipeline != pipeline) {
            list.setPipeline(pipeline);
            impl->bound_pipeline = pipeline;
#ifdef __APPLE__
            // MoltenVK (1.4.2) binds a set's argument buffer to its Metal
            // buffer index once per encoder and counts it as bound until the
            // set is bound again, even after a pipeline whose shader stage
            // reads no textures put other data at that index. After Start on
            // the title a Mac's textured draws found a 160-byte buffer there
            // in place of set 0's textures, and the GPU faulted. The sets are
            // bound again before a stage that reads them follows one that did
            // not. (Binding them at every pipeline change also worked, but
            // MoltenVK then checks all 4096 textures each time: a race frame
            // took 160 ms on an M1.)
            if (set_stages & impl->stale_set_stages) {
                if (impl->bounded) {
                    // This draw's pair, bound by the record before it.
                    const VkDescriptorSet sets[2] = {impl->bound_texture_set, impl->bound_sampler_set};
                    vkCmdBindDescriptorSets(static_cast<plume::VulkanCommandList&>(list).vk, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                            static_cast<const plume::VulkanPipelineLayout*>(impl->layout.get())->vk, 0, 2,
                                            sets, 0, nullptr);
                } else {
                    list.setGraphicsDescriptorSet(impl->textures.get(), 0);
                    list.setGraphicsDescriptorSet(impl->samplers.get(), 1);
                }
                impl->stale_set_stages = 0;
            }
            impl->stale_set_stages |= uint8_t(~set_stages & 3);
#endif
        }
#ifdef _WIN32
        // Plume's D3D12 backend sets the pipeline's stencil reference at each
        // draw but never stores RenderGraphicsPipelineDesc::stencilReference,
        // so it is always 0: a HUD gauge's mask wrote 0 and its fill (drawn
        // where the stencil equals 1) covered the whole gauge. Set it here.
        // (Vulkan keeps it in the pipeline.)
        // (D3D11's backend keeps it with the pipeline too.)
        if (stencil_enabled && !vulkan && !d3d11)
            static_cast<plume::D3D12CommandList&>(list).d3d->OMSetStencilRef(stencil_reference);
#endif
        if (vulkan) {
            // Set 2 at this draw's offsets in its ring (Impl::uniform_ranges).
            const uint32_t offsets[Impl::uniform_ranges.size()] = {
                uint32_t(vs_offset), uint32_t(ps_offset), uint32_t(shared_offset),
                uint32_t(base_offset + palette_rel), uint32_t(base_offset + loop_rel)};
            const auto* set = static_cast<const plume::VulkanDescriptorSet*>(
                impl->uniform_sets[impl->ring_of(upload)].get());
            vkCmdBindDescriptorSets(static_cast<plume::VulkanCommandList&>(list).vk, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    static_cast<const plume::VulkanPipelineLayout*>(impl->layout.get())->vk, 2, 1, &set->vk,
                                    uint32_t(Impl::uniform_ranges.size()), offsets);
        } else {
            list.setGraphicsRootDescriptor(plume::RenderBufferReference(upload, vs_offset), 0);
            list.setGraphicsRootDescriptor(plume::RenderBufferReference(upload, ps_offset), 1);
            list.setGraphicsRootDescriptor(plume::RenderBufferReference(upload, shared_offset), 2);
            if (palette_bound)
                list.setGraphicsRootDescriptor(plume::RenderBufferReference(upload, base_offset + palette_rel), 3);
            list.setGraphicsRootDescriptor(plume::RenderBufferReference(upload, base_offset + loop_rel), 4);
        }
        const plume::RenderVertexBufferView vertices(
            vertex_buffer ? plume::RenderBufferReference(const_cast<plume::RenderBuffer*>(vertex_buffer), 0)
                          : plume::RenderBufferReference(upload, base_offset),
            vertex_view_bytes);
        list.setVertexBuffers(0, &vertices, 1, &slots[0]);
        // An indexed draw selects its vertices from the uploaded block; the
        // base location puts that block back where the stream holds it.
        if (index_bytes) {
            const plume::RenderIndexBufferView view(
                index_buffer ? plume::RenderBufferReference(const_cast<plume::RenderBuffer*>(index_buffer), 0)
                             : plume::RenderBufferReference(upload, base_offset + index_rel),
                uint32_t(index_bytes), plume::RenderFormat::R32_UINT);
            list.setIndexBuffer(&view);
            list.drawIndexedInstanced(index_count, 1, 0, base_vertex_location, 0);
        } else {
            list.drawInstanced(vertex_count, 1, 0, 0);
        }
    });
    ++impl_->draws;
}
}
