#include "native_graphics.h"
#include "native_presentation.h"
#include "native_raster_state.h"
#include "avatar_transform.h"
#include "gltf_model.h"

#include "plume_render_interface.h"
#include "plume_vulkan.h"
#include <volk.h>

#ifdef _WIN32
#include "plume_d3d12.h"
#define NOMINMAX
#include <windows.h>
#else
#include <SDL.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Exception, class Operation>
bool rejects_with(Operation operation) {
    try { operation(); } catch (const Exception&) { return true; }
    return false;
}

// The native-handle checks are D3D12's; the behaviour checks run on both
// backends (SFR_GRAPHICS=vulkan).
bool d3d12() { return sfr::selected_graphics_backend() == sfr::GraphicsBackend::d3d12; }

struct ScopedEnvironment {
    std::string name;
    std::optional<std::string> previous;
    static void set(const std::string& name, const char* value) {
#ifdef _WIN32
        _putenv_s(name.c_str(), value ? value : "");
#else
        if (value) setenv(name.c_str(), value, 1);
        else unsetenv(name.c_str());
#endif
    }
    ScopedEnvironment(std::string key, const std::string& value) : name(std::move(key)) {
        if (const char* old = std::getenv(name.c_str())) previous = old;
        set(name, value.c_str());
    }
    ~ScopedEnvironment() { set(name, previous ? previous->c_str() : nullptr); }
};

// A real model upload with no external assets. Root translation changes the
// generated vertex data, so two draws detect accidental upload-buffer reuse.
struct AvatarTriangleFile {
    std::filesystem::path directory, path;
    AvatarTriangleFile() {
        directory = std::filesystem::temp_directory_path() /
            ("sfr-avatar-presentation-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(std::filesystem::create_directory(directory), "create isolated Avatar fixture directory");
        path = directory / "triangle.glb";
        const auto put32 = [](std::vector<uint8_t>& out, uint32_t value) {
            for (unsigned shift = 0; shift < 32; shift += 8) out.push_back(uint8_t(value >> shift));
        };
        std::vector<uint8_t> binary;
        for (float value : {-0.25f, 0.f, 0.f, 0.25f, 0.f, 0.f, 0.f, 0.75f, 0.f}) {
            uint32_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            put32(binary, bits);
        }
        // JOINTS_0: every vertex uses joint zero. WEIGHTS_0 assigns it full
        // influence; an actual skin is required for native pose evaluation.
        binary.insert(binary.end(), 12, 0);
        for (float value : {1.f,0.f,0.f,0.f, 1.f,0.f,0.f,0.f, 1.f,0.f,0.f,0.f,
                            1.f,0.f,0.f,0.f, 0.f,1.f,0.f,0.f, 0.f,0.f,1.f,0.f, 0.f,0.f,0.f,1.f}) {
            uint32_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            put32(binary, bits);
        }
        for (uint8_t value : {0, 0, 1, 0, 2, 0, 0, 0}) binary.push_back(value);
        std::string json = R"({"asset":{"version":"2.0"},
            "nodes":[{"mesh":0,"skin":0},{}],
            "skins":[{"joints":[1],"inverseBindMatrices":4}],
            "meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":2,"WEIGHTS_0":3},"indices":1,"material":0}]}],
            "materials":[{"doubleSided":true,"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]},
                "extensions":{"KHR_materials_unlit":{}}}],
            "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},
                {"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"},
                {"bufferView":2,"componentType":5121,"count":3,"type":"VEC4"},
                {"bufferView":3,"componentType":5126,"count":3,"type":"VEC4"},
                {"bufferView":4,"componentType":5126,"count":1,"type":"MAT4"}],
            "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},
                {"buffer":0,"byteOffset":160,"byteLength":6},
                {"buffer":0,"byteOffset":36,"byteLength":12},
                {"buffer":0,"byteOffset":48,"byteLength":48},
                {"buffer":0,"byteOffset":96,"byteLength":64}],
            "buffers":[{"byteLength":168}],
            "extensions":{"VRMC_vrm":{"humanoid":{"humanBones":{"hips":{"node":1}}}}}})";
        while (json.size() % 4) json += ' ';
        std::vector<uint8_t> glb;
        put32(glb, 0x46546C67); put32(glb, 2); put32(glb, uint32_t(28 + json.size() + binary.size()));
        put32(glb, uint32_t(json.size())); put32(glb, 0x4E4F534A);
        glb.insert(glb.end(), json.begin(), json.end());
        put32(glb, uint32_t(binary.size())); put32(glb, 0x004E4942);
        glb.insert(glb.end(), binary.begin(), binary.end());
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(glb.data()), std::streamsize(glb.size()));
        require(bool(file), "write the synthetic Avatar GLB");
    }
    ~AvatarTriangleFile() {
        std::error_code error;
        std::filesystem::remove(path, error);
        std::filesystem::remove(directory, error);
    }
};

void avatar_draws_keep_viewport_order_and_independent_poses(uint32_t percent = 100) {
    ScopedEnvironment resolution("SFR_RENDER_SCALE", std::to_string(percent));
    AvatarTriangleFile fixture;
    ScopedEnvironment model("SFR_AVATAR_MODEL", fixture.path.string());
    ScopedEnvironment scale("SFR_AVATAR_MODEL_SCALE", "1");
    ScopedEnvironment pose("SFR_AVATAR_MODEL_POSE", "game");
    ScopedEnvironment depth("SFR_AVATAR_MODEL_NO_DEPTH", "0");
    std::string model_error;
    auto fixture_model = sfr::load_binary_gltf(fixture.path, &model_error, sfr::GltfPose::rest);
    require(fixture_model && fixture_model->rig, "synthetic Avatar has a real native-pose rig");
    sfr::AvatarPose translated_pose;
    translated_pose.valid = true;
    translated_pose.bones[0].translation[0] = -0.55f;
    require(sfr::pose_gltf_model(*fixture_model, translated_pose) &&
                std::abs(fixture_model->primitives[0].positions[0] - (-0.8f)) < 0.0001f,
            "fixture root translation changes uploaded vertex positions");
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 64, 48);
    sfr::NativeClear clear{};
    clear.color = true;
    clear.depth = true;
    clear.depth_value = 1;
    clear.color_value = {0, 0, 0, 1};
    presentation.clear(clear);
    const plume::RenderViewport viewport(8, 8, 48, 32, 0, 1);
    const plume::RenderRect scissor(16, 12, 48, 36);
    presentation.set_raster_state(viewport, scissor);
    const sfr::AvatarMatrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    sfr::AvatarFrameTransform frame{identity, identity, identity};
    frame.world[13] = -0.5f;
    frame.world[14] = 0.5f;
    frame.pose.valid = true;
    frame.pose.bones[0].translation[0] = -0.55f;
    frame.present = 7;
    presentation.wait_for_player_model();
    const auto before = presentation.list_generation();
    presentation.draw_player_model(frame);
    const auto after_first = presentation.list_generation();
    require(after_first > before, "Avatar pass invalidates cached guest bindings");
    // No flush/readback between these draws: the GPU must retain both poses.
    frame.pose.bones[0].translation[0] = 0.55f;
    presentation.draw_player_model(frame);
    require(presentation.list_generation() > after_first, "each Avatar pass invalidates guest bindings");
    require(presentation.raster_state().viewport() == viewport && presentation.raster_state().scissor() == scissor,
            "Avatar pass retains the title's viewport and scissor");
    clear.color_value = {0, 1, 0, 1};
    clear.depth = false;
    const plume::RenderRect overlay(18, 28, 21, 31);
    presentation.clear(clear, std::span<const plume::RenderRect>(&overlay, 1));
    presentation.present();
    const auto pixels = presentation.readback_color();
    const uint32_t render_width = 64 * percent / 100, render_height = 48 * percent / 100;
    require(pixels.size() == render_width * render_height * 4, "Avatar GPU readback contains the scaled target");
    const auto pixel_offset = [&](uint32_t x, uint32_t y) {
        return (uint32_t((y + 0.5f) * percent / 100) * render_width + uint32_t((x + 0.5f) * percent / 100)) * 4;
    };
    const auto pixel = [&](uint32_t x, uint32_t y) {
        std::array<uint8_t, 4> value;
        std::memcpy(value.data(), pixels.data() + pixel_offset(x, y), 4);
        return value;
    };
    require(pixel(19, 25) == std::array<uint8_t, 4>{0, 0, 255, 255},
            "first draw keeps its own root-translated vertices until submission");
    require(pixel(45, 29) == std::array<uint8_t, 4>{0, 0, 255, 255},
            "second draw uses its own root-translated vertices in the partial viewport");
    require(pixel(19, 29) == std::array<uint8_t, 4>{0, 255, 0, 255},
            "later title overlay remains above the Avatar after present");
    require(pixel(14, 30) == std::array<uint8_t, 4>{0, 0, 0, 255} &&
                pixel(49, 30) == std::array<uint8_t, 4>{0, 0, 0, 255},
            "scissor clips the portions of both triangles inside the viewport but outside the scissor");
    for (uint32_t y = 0; y < 48; ++y) for (uint32_t x = 0; x < 64; ++x)
        if (x < 16 || x >= 48 || y < 12 || y >= 36)
            require(pixel(x, y) == std::array<uint8_t, 4>{0, 0, 0, 255},
                    "Avatar drawing does not spill outside the active view and scissor");

    // A scene surface nearer than the Avatar must occlude it. This catches
    // accidentally using (or clearing) a private depth buffer for the model.
    const auto require_occluded = [&] {
        const auto image = presentation.readback_color();
        require(image.size() == render_width * render_height * 4, "occlusion readback contains the scaled target");
        for (size_t at = 0; at < image.size(); at += 4)
            require(image[at] == 0 && image[at + 1] == 0 && image[at + 2] == 0 && image[at + 3] == 255,
                    "nearer scene depth occludes the Avatar without being cleared by its pass");
    };
    frame.pose.bones[0].translation[0] = 0;
    clear.color_value = {0, 0, 0, 1};
    clear.depth = true;
    clear.depth_value = 0.25f;
    presentation.clear(clear);
    ++frame.present;
    presentation.draw_player_model(frame);
    require_occluded();

    // Where the device cannot invert viewport depth the model flips z itself
    // (native_depth_flip.h): the same pixels either way.
    {
        const plume::RenderViewport reversed(8, 8, 48, 32, 1, 0);
        presentation.set_raster_state(reversed, scissor);
        clear.depth_value = 0;
        presentation.clear(clear);
        ++frame.present;
        presentation.draw_player_model(frame);
        const auto reversed_pixels = presentation.readback_color();
        const size_t sample = pixel_offset(32, 25);
        require(reversed_pixels.size() == render_width * render_height * 4 && reversed_pixels[sample] == 0 &&
                    reversed_pixels[sample + 1] == 0 && reversed_pixels[sample + 2] == 255,
                "reversed viewport draws Avatar against far depth zero using the reversed comparison");
        clear.depth_value = 0.75f;
        presentation.clear(clear);
        ++frame.present;
        presentation.draw_player_model(frame);
        require_occluded();
    }
}

// Exercise the real swap-chain path against a surface with fewer optional
// usages. A strict driver rejects unsupported flags instead of ignoring them.
struct RestrictedSurface {
    inline static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR get_capabilities;
    inline static PFN_vkCreateSwapchainKHR create_swapchain;
    inline static PFN_vkCmdCopyImage copy_image;
    inline static VkImageUsageFlags allowed_usage;
    inline static VkImageUsageFlags reported_usage;
    inline static unsigned creates, rejected, copies;
    inline static unsigned queries, fail_query;

    static VKAPI_ATTR VkResult VKAPI_CALL capabilities(
        VkPhysicalDevice device, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* caps) {
        if (++queries == fail_query) return VK_ERROR_SURFACE_LOST_KHR;
        const auto result = get_capabilities(device, surface, caps);
        if (result == VK_SUCCESS) {
            caps->supportedUsageFlags &= allowed_usage;
            reported_usage = caps->supportedUsageFlags;
        }
        return result;
    }
    static VKAPI_ATTR VkResult VKAPI_CALL create(
        VkDevice device, const VkSwapchainCreateInfoKHR* info,
        const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain) {
        ++creates;
        if (info->imageUsage & ~reported_usage) {
            ++rejected;
            return VK_ERROR_UNKNOWN;
        }
        return create_swapchain(device, info, allocator, swapchain);
    }
    static VKAPI_ATTR void VKAPI_CALL copy(
        VkCommandBuffer command, VkImage source, VkImageLayout source_layout,
        VkImage destination, VkImageLayout destination_layout, uint32_t count, const VkImageCopy* regions) {
        ++copies;
        copy_image(command, source, source_layout, destination, destination_layout, count, regions);
    }
    explicit RestrictedSurface(VkImageUsageFlags usage, unsigned fail = 0) {
        get_capabilities = vkGetPhysicalDeviceSurfaceCapabilitiesKHR;
        create_swapchain = vkCreateSwapchainKHR;
        copy_image = vkCmdCopyImage;
        allowed_usage = usage;
        reported_usage = 0;
        creates = rejected = copies = 0;
        queries = 0;
        fail_query = fail;
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR = capabilities;
        vkCreateSwapchainKHR = create;
        vkCmdCopyImage = copy;
    }
    ~RestrictedSurface() {
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR = get_capabilities;
        vkCreateSwapchainKHR = create_swapchain;
        vkCmdCopyImage = copy_image;
    }
};

void submissions_drain_uploads_before_completion_callbacks() {
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 64, 48);
    std::vector<char> events;
    presentation.before_submit([&] { events.push_back('U'); });
    presentation.after_flush([&](bool complete) { events.push_back(complete ? 'C' : 'F'); });
    presentation.flush();
    require(events == std::vector<char>{'U','C'}, "empty flush drains pending uploads before resource recycling");
    events.clear();
    sfr::NativeClear clear{};
    clear.color = true;
    presentation.clear(clear);
    presentation.flush();
    require(events == std::vector<char>{'U','C'}, "draw flush submits uploads exactly once before completion");
    events.clear();
    presentation.clear(clear);
    presentation.present();
    require(!events.empty() && events.front() == 'U', "present submits uploads before the frame");
    presentation.flush();
    presentation.clear_before_submit();
    presentation.clear_after_flush();
    events.clear();
    presentation.flush();
    require(events.empty(), "renderer callback removal prevents stale owner access");
}

void completed_frames_do_not_release_guest_execution() {
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 64, 48);
    unsigned released = 0;
    struct ResetWait { ~ResetWait() { sfr::NativePresentation::set_gpu_wait({}); } } reset;
    sfr::NativePresentation::set_gpu_wait([&](const auto& wait) { ++released; wait(); });
    sfr::NativeClear clear{};
    clear.color = true;
    // Reuse both submission fences repeatedly: the successful fast path must
    // still consume the D3D12 event / reset the Vulkan fence before reuse.
    for (unsigned frame = 0; frame < 8; ++frame) {
        clear.color_value = {frame % 2 ? 1.f : 0.f, 0, 0, 1};
        presentation.clear(clear);
        presentation.present();
        presentation.wait_for_present();
        graphics.wait_idle();
        const auto before = released;
        presentation.flush();
        const char* fast = std::getenv("SFR_GPU_WAIT_FAST");
        const bool legacy = fast && *fast == '0';
        require(released == before + unsigned(legacy),
                "completed frames release guest execution only in legacy comparison mode");
        const auto pixels = presentation.readback_color();
        require(pixels[2] == (frame % 2 ? 255 : 0), "fence reuse preserves the submitted frame");
    }
}

VKAPI_ATTR VkResult VKAPI_CALL report_pending_fence(VkDevice, VkFence) { return VK_NOT_READY; }

void pending_fence_queries_use_the_guarded_wait() {
    if (d3d12()) return;
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 64, 48);
    sfr::NativeClear clear{};
    clear.color = true;
    presentation.clear(clear);
    presentation.present();
    // Force the query outcome to make fallback deterministic, even on fast
    // GPUs. The wait itself still uses the real submission fence and reset.
    struct Reset {
        PFN_vkGetFenceStatus query = vkGetFenceStatus;
        ~Reset() { vkGetFenceStatus = query; sfr::NativePresentation::set_gpu_wait({}); }
    } reset;
    unsigned released = 0;
    vkGetFenceStatus = report_pending_fence;
    sfr::NativePresentation::set_gpu_wait([&](const auto& wait) {
        ++released;
        require(rejects_with<std::logic_error>([&] { presentation.clear(clear); }),
                "pending GPU work must reject reentrant guest rendering");
        wait();
    });
    presentation.flush();
    require(released == 1, "a pending query must invoke the guarded wait exactly once");
    vkGetFenceStatus = reset.query;
    presentation.clear(clear);
    require(presentation.readback_color().size() == 64 * 48 * 4, "rendering resumes after the guarded wait");
}

void vulkan_swapchain_respects_surface_usage() {
    if (d3d12()) return;
    sfr::NativeGraphics graphics;
    graphics.initialize();
    for (const auto usage : {VkImageUsageFlags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT),
                            VkImageUsageFlags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)}) {
        RestrictedSurface surface(usage);
        sfr::NativePresentation presentation(graphics, 320, 240);
        require(RestrictedSurface::creates == 1 && RestrictedSurface::rejected == 0,
                "swap-chain creation only requests supported usages");
        sfr::NativeClear clear{};
        clear.color = true;
        clear.color_value = {1, 0, 0, 1};
        presentation.clear(clear);
        presentation.present();
        presentation.wait_for_present();
        graphics.wait_idle();
        require(RestrictedSurface::copies == ((RestrictedSurface::reported_usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) ? 1u : 0u),
                "presentation copies only when the swap-chain images support transfer destination usage");
    }
}

void vulkan_failed_surface_query_does_not_create_swapchain() {
    if (d3d12()) return;
    sfr::NativeGraphics graphics;
    graphics.initialize();
    // The wrapper's initial query succeeds; the query immediately before
    // creating the images fails, e.g. because the surface was lost.
    RestrictedSurface surface(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, 2);
    require(rejects_with<std::runtime_error>([&] { sfr::NativePresentation p(graphics, 320, 240); }),
            "failed surface query stops presentation initialization");
    require(RestrictedSurface::creates == 0, "failed surface query never submits guessed capabilities to the driver");
}

void invalid_dimensions_are_rejected_before_a_window_exists() {
    sfr::NativeGraphics graphics;
    graphics.initialize();
#ifdef _WIN32
    const auto before = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
#endif
    require(rejects_with<std::invalid_argument>([&] { sfr::NativePresentation p(graphics, 0, 1); }), "zero width is rejected");
    require(rejects_with<std::invalid_argument>([&] { sfr::NativePresentation p(graphics, 1, 0); }), "zero height is rejected");
    require(rejects_with<std::invalid_argument>([&] { sfr::NativePresentation p(graphics, 8193, 1); }), "excessive width is rejected");
    require(rejects_with<std::invalid_argument>([&] { sfr::NativePresentation p(graphics, 1, 8193); }), "excessive height is rejected");
#ifdef _WIN32
    require(GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) == before, "invalid dimensions create no window objects");
#endif
}

void resized_windows_keep_presenting() {
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 320, 240);
    sfr::NativeClear clear{};
    clear.color = true;
    // Swap between landscape and portrait with a frame in flight and another
    // recorded. The resize must retire old image references before replacing
    // the swap chain, and keep the new blit framebuffers alive through submit.
    // More frames than refused presents in a row are put up with.
    for (unsigned frame = 0; frame < 40; ++frame) {
        const int width = frame % 2 ? 240 : 480;
        const int height = frame % 2 ? 480 : 240;
        clear.color_value = {frame % 2 ? 1.f : 0.f, 0, 0, 1};
        presentation.clear(clear);
#ifdef _WIN32
        require(SetWindowPos(static_cast<HWND>(presentation.window_handle()), nullptr,
            0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE), "resize test window");
#else
        SDL_SetWindowSize(static_cast<SDL_Window*>(presentation.window_handle()), width, height);
#endif
        presentation.pump_events();
        presentation.present();
    }
    const auto pixels = presentation.readback_color();
    require(pixels.size() == 320 * 240 * 4 && pixels[2] == 255,
        "rendering and readback survive repeated portrait/landscape resizes");
}

struct GrowingSwapchain {
    inline static VkPhysicalDevice physical_device;
    inline static PFN_vkCreateSwapchainKHR create;
    inline static PFN_vkGetSwapchainImagesKHR images;
    inline static PFN_vkCreateSemaphore semaphore;
    inline static PFN_vkAcquireNextImageKHR acquire;
    inline static unsigned semaphore_count = 0, required_count = 0, initial_images = 0;
    inline static unsigned generations = 0;
    inline static unsigned requested_images = 0;
    inline static unsigned initial_min = 0, initial_max = 0;
    inline static bool can_grow = false;
    static VKAPI_ATTR VkResult VKAPI_CALL create_chain(VkDevice device,
        const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* chain) {
        auto changed = *info;
        // Vulkan may supply more than minImageCount after a surface changes.
        // Ask the real driver for that larger chain, so all images are real.
        VkSurfaceCapabilitiesKHR caps{};
        require(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device, info->surface, &caps) == VK_SUCCESS,
            "query limits for the growing test surface");
        if (!generations) {
            requested_images = info->minImageCount;
            initial_min = caps.minImageCount; initial_max = caps.maxImageCount;
        } else if (caps.minImageCount == initial_min && caps.maxImageCount == initial_max) {
            require(info->minImageCount == requested_images,
                "driver-returned extra images must not inflate the next minimum image request");
        }
        const auto extra = (std::max)(initial_images + 2, caps.minImageCount);
        // Alternating requests also exercise returning to fewer real images.
        if (generations % 2 && (caps.maxImageCount == 0 || extra <= caps.maxImageCount))
            changed.minImageCount = extra;
        const auto result = create(device, &changed, allocator, chain);
        if (result == VK_SUCCESS) {
            uint32_t count = 0;
            require(images(device, *chain, &count, nullptr) == VK_SUCCESS, "query real swap-chain image count");
            if (!generations) {
                initial_images = count;
                can_grow = caps.maxImageCount == 0 || count + 2 <= caps.maxImageCount;
            }
            ++generations;
            required_count = 2 * (count + 1);
            semaphore_count = 0;
        }
        return result;
    }
    static VKAPI_ATTR VkResult VKAPI_CALL create_semaphore(VkDevice device,
        const VkSemaphoreCreateInfo* info, const VkAllocationCallbacks* allocator, VkSemaphore* output) {
        const auto result = semaphore(device, info, allocator, output);
        if (result == VK_SUCCESS) ++semaphore_count;
        return result;
    }
    static VKAPI_ATTR VkResult VKAPI_CALL acquire_image(VkDevice device, VkSwapchainKHR chain,
        uint64_t timeout, VkSemaphore signal, VkFence fence, uint32_t* index) {
        // Stop before an invalid index can reach the driver on the broken path.
        require(semaphore_count >= required_count,
            "resized swap chain needs fresh synchronization for every new image before acquisition");
        return acquire(device, chain, timeout, signal, fence, index);
    }
    explicit GrowingSwapchain(VkPhysicalDevice physical) {
        physical_device = physical;
        create = vkCreateSwapchainKHR; images = vkGetSwapchainImagesKHR;
        semaphore = vkCreateSemaphore; acquire = vkAcquireNextImageKHR;
        generations = semaphore_count = required_count = initial_images = 0;
        vkCreateSwapchainKHR = create_chain; vkCreateSemaphore = create_semaphore;
        vkAcquireNextImageKHR = acquire_image;
    }
    ~GrowingSwapchain() {
        vkCreateSwapchainKHR = create; vkCreateSemaphore = semaphore;
        vkAcquireNextImageKHR = acquire;
    }
};

void resized_swapchains_can_grow_image_count() {
    if (d3d12()) return;
    sfr::NativeGraphics graphics;
    graphics.initialize();
    GrowingSwapchain growing(static_cast<plume::VulkanDevice*>(&graphics.device())->physicalDevice);
    sfr::NativePresentation presentation(graphics, 320, 240);
    if (!GrowingSwapchain::can_grow) {
        std::cout << "SKIP forced image-count growth: surface maximum is too small\n";
        return;
    }
    sfr::NativeClear clear{};
    clear.color = true;
    presentation.clear(clear);
    presentation.present(); // also covers initial present-mode changes
    for (unsigned frame = 0; frame < 3; ++frame) {
#ifdef _WIN32
        require(SetWindowPos(static_cast<HWND>(presentation.window_handle()), nullptr,
            0, 0, 480 + frame * 16, 320, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE), "resize growing chain");
#else
        SDL_SetWindowSize(static_cast<SDL_Window*>(presentation.window_handle()), 480 + frame * 16, 320);
#endif
        presentation.pump_events();
        presentation.clear(clear);
        presentation.present();
    }
    require(GrowingSwapchain::generations >= 4, "the growing swap chain really was recreated repeatedly");
    presentation.flush();
}

void creates_hidden_fixed_size_window_and_native_resources() {
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 37, 23);
#ifdef _WIN32
    auto hwnd = static_cast<HWND>(presentation.window_handle());
    require(IsWindow(hwnd), "presentation owns a real HWND");
    require(!IsWindowVisible(hwnd), "presentation window starts hidden");
    RECT client{};
    require(GetClientRect(hwnd, &client), "presentation client rectangle is available");
    require(client.right == 37 && client.bottom == 23, "client rectangle has the requested dimensions");
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    // Resizable: present scales the framebuffer into whatever the window is.
    require((style & WS_THICKFRAME) != 0 && (style & WS_MAXIMIZEBOX) != 0, "presentation window can be resized");
#else
    require(presentation.window_handle() != nullptr, "presentation has a window");
#endif
    require(presentation.width() == 37 && presentation.height() == 23, "resource dimensions are retained");
#ifdef _WIN32
    if (d3d12()) {
        require(static_cast<plume::D3D12Texture*>(&presentation.color())->d3d != nullptr, "color is a native D3D12 texture");
        require(static_cast<plume::D3D12Texture*>(&presentation.depth())->d3d != nullptr, "depth is a native D3D12 texture");
    }
#endif
}

void require_pixels(const std::vector<uint8_t>& bytes, uint32_t width, std::array<uint8_t, 4> bgra) {
    require(bytes.size() % 4 == 0, "readback is tightly packed BGRA");
    for (std::size_t i = 0; i < bytes.size(); i += 4)
        require(std::memcmp(bytes.data() + i, bgra.data(), 4) == 0, "every GPU-read pixel has the requested BGRA value");
    require(bytes.size() >= static_cast<std::size_t>(width) * 4, "readback contains complete rows");
}

void full_color_clears_reach_gpu_memory() {
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 19, 11);
    sfr::NativeClear clear{};
    clear.color = true;
    clear.color_value = {1.0f, 0.0f, 0.0f, 1.0f};
    presentation.clear(clear);
    require_pixels(presentation.readback_color(), 19, {0, 0, 255, 255});
    clear.color_value = {0.0f, 1.0f, 1.0f, 1.0f};
    presentation.clear(clear);
    require_pixels(presentation.readback_color(), 19, {255, 255, 0, 255});
}

// Draws recorded on the render thread land in the list in the order they were
// asked for, between the work the caller does itself (clear, readback).
// SFR_RENDER_THREAD=1 forces the thread on whatever backend the test runs.
void async_record_policy_and_queue_lifetime() {
    sfr::NativeGraphics graphics;
    graphics.initialize();
    const auto caller = std::this_thread::get_id();
    ScopedEnvironment render_thread("SFR_RENDER_THREAD", "1");
    {
        sfr::NativePresentation presentation(graphics, 19, 11);
        std::thread::id recorder;
        presentation.record_async([result = &recorder](plume::RenderCommandList&, uint64_t) {
            *result = std::this_thread::get_id();
        });
        presentation.flush();
        require(recorder != caller, "asynchronous coverage actually runs on the render worker");
    }
    std::vector<uint32_t> order;
    order.reserve(6000);
    {
        sfr::NativePresentation presentation(graphics, 19, 11);
        // More than queue capacity, followed by destruction without explicit
        // flush: copied payloads and their owners must outlive pending work.
        for (uint32_t i = 0; i < 6000; ++i)
            presentation.record_async([result = &order, i](plume::RenderCommandList&, uint64_t) {
                result->push_back(i);
            });
    }
    require(order.size() == 6000, "destruction drains all pending records");
    for (uint32_t i = 0; i < order.size(); ++i)
        require(order[i] == i, "queue rollover preserves payloads and submission order");
    sfr::NativePresentation presentation(graphics, 19, 11);
    presentation.record_async([](plume::RenderCommandList&, uint64_t) {
        throw std::runtime_error("record failure");
    });
    require(rejects_with<std::runtime_error>([&] { presentation.flush(); }),
            "worker failures reach the caller without deadlocking teardown");
}

void async_records_keep_the_order_of_everything_asked_for() {
    ScopedEnvironment render_thread("SFR_RENDER_THREAD", "1");
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 19, 11);
    const auto paint = [&](float red, float green, float blue) {
        presentation.record_async([red, green, blue](plume::RenderCommandList& list, uint64_t) {
            list.clearColor(0, plume::RenderColor(red, green, blue, 1.0f));
        });
    };
    sfr::NativeClear clear{};
    clear.color = true;
    for (uint32_t round = 0; round < 300; ++round) {
        // red, then blue asked for by the thread, then (every other round) the
        // caller's own green: the last one asked for must be what the GPU holds.
        clear.color_value = {1.0f, 0.0f, 0.0f, 1.0f};
        presentation.clear(clear);
        paint(0.0f, 0.0f, 1.0f);
        if (round % 2) {
            clear.color_value = {0.0f, 1.0f, 0.0f, 1.0f};
            presentation.clear(clear);
        }
        if (round % 25 == 0)
            require_pixels(presentation.readback_color(), 19,
                           round % 2 ? std::array<uint8_t, 4>{0, 255, 0, 255} : std::array<uint8_t, 4>{255, 0, 0, 255});
    }
    paint(1.0f, 1.0f, 0.0f);
    require_pixels(presentation.readback_color(), 19, {0, 255, 255, 255});
}

void failed_async_record_waits_for_prior_gpu_work() {
    if (d3d12()) return; // Vulkan lets the test force a deterministic pending query.
    ScopedEnvironment render_thread("SFR_RENDER_THREAD", "1");
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 19, 11);
    sfr::NativeClear clear{};
    clear.color = true;
    presentation.clear(clear);
    presentation.present();
    struct Reset {
        PFN_vkGetFenceStatus query = vkGetFenceStatus;
        ~Reset() { vkGetFenceStatus = query; sfr::NativePresentation::set_gpu_wait({}); }
    } reset;
    unsigned waited = 0;
    vkGetFenceStatus = report_pending_fence;
    sfr::NativePresentation::set_gpu_wait([&](const auto& wait) { ++waited; wait(); });
    presentation.record_async([](plume::RenderCommandList&, uint64_t) {
        throw std::runtime_error("injected recording failure");
    });
    require(rejects_with<std::runtime_error>([&] { presentation.flush(); }), "recording failure is reported");
    require(waited == 1, "failed flush waits for the prior frame before resource owners can die");
    vkGetFenceStatus = reset.query;
}

void enqueue_reported_failure_still_discards_the_partial_list() {
    ScopedEnvironment render_thread("SFR_RENDER_THREAD", "1");
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 19, 11);
    std::promise<void> started;
    auto ready = started.get_future();
    presentation.record_async([started = &started](plume::RenderCommandList&, uint64_t) {
        started->set_value();
        throw std::runtime_error("enqueue-visible failure");
    });
    ready.wait();
    bool observed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!observed && std::chrono::steady_clock::now() < deadline) {
        observed = rejects_with<std::runtime_error>([&] {
            presentation.record_async([](plume::RenderCommandList&, uint64_t) {});
        });
        std::this_thread::yield();
    }
    require(observed, "enqueue surfaces worker failure");
    unsigned submissions = 0;
    presentation.before_submit([&] { ++submissions; });
    const bool cleanup_failed = rejects_with<std::runtime_error>([&] { presentation.flush(); });
    presentation.clear_before_submit();
    require(cleanup_failed && submissions == 0, "observing the error must not permit the partial list to submit");
}

// The render thread submits and shows a present: the caller goes on while the
// frame is still being recorded, and the frames keep their order.
void presents_are_queued_behind_the_frames_draws() {
    const char* off = std::getenv("SFR_PRESENT_THREAD");
    if (off && *off == '0') return;
    ScopedEnvironment render_thread("SFR_RENDER_THREAD", "1");
    sfr::NativeGraphics graphics;
    graphics.initialize();
    if (graphics.backend() == sfr::GraphicsBackend::d3d11) return;
    sfr::NativePresentation presentation(graphics, 19, 11);
    sfr::NativeClear clear{};
    clear.color = true;
    presentation.clear(clear);
    presentation.present();  // the first one shows the window, on this thread
    for (unsigned frame = 0; frame < 6; ++frame) {
        std::promise<void> release;
        std::shared_future<void> go(release.get_future());
        presentation.record_async([go = &go](plume::RenderCommandList&, uint64_t) {
            if (go->wait_for(std::chrono::seconds(20)) != std::future_status::ready)
                throw std::runtime_error("present waited for the frame's records");
        });
        clear.color_value = {1, 0, 0, 1};
        presentation.clear(clear);
        presentation.present();
        // The next frame, asked for before this one has been submitted.
        clear.color_value = {0, frame % 2 ? 1.f : 0.f, 1, 1};
        presentation.clear(clear);
        release.set_value();
        presentation.wait_for_present();
        require_pixels(presentation.readback_color(), 19, {255, uint8_t(frame % 2 ? 255 : 0), 0, 255});
    }
}

// A record that fails ahead of a queued present: the present is skipped, the
// error is reported, and after the flush that discards the list the next
// frames work.
void a_failed_record_skips_its_queued_present() {
    ScopedEnvironment render_thread("SFR_RENDER_THREAD", "1");
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 19, 11);
    sfr::NativeClear clear{};
    clear.color = true;
    presentation.clear(clear);
    presentation.present();
    for (unsigned round = 0; round < 3; ++round) {
        presentation.record_async([](plume::RenderCommandList&, uint64_t) { throw std::runtime_error("ahead of a present"); });
        rejects_with<std::runtime_error>([&] { presentation.present(); });  // reported here or by the flush
        require(rejects_with<std::runtime_error>([&] { presentation.flush(); }), "the failed frame is reported");
        clear.color_value = {0, 1, 0, 1};
        for (unsigned frame = 0; frame < 3; ++frame) {
            presentation.clear(clear);
            presentation.present();
        }
        presentation.clear(clear);
        require_pixels(presentation.readback_color(), 19, {0, 255, 0, 255});
    }
}

struct FenceWaitCounter {
    inline static PFN_vkWaitForFences original;
    inline static unsigned calls = 0;
    static VKAPI_ATTR VkResult VKAPI_CALL wait(VkDevice device, uint32_t count, const VkFence* fences,
                                              VkBool32 all, uint64_t timeout) {
        ++calls;
        return original(device, count, fences, all, timeout);
    }
    FenceWaitCounter() { original = vkWaitForFences; calls = 0; vkWaitForFences = wait; }
    ~FenceWaitCounter() { vkWaitForFences = original; }
};

void failed_record_waits_for_independent_upload_submissions() {
    if (d3d12()) return; // Observe a real queue fence through Vulkan's dispatch table.
    ScopedEnvironment render_thread("SFR_RENDER_THREAD", "1");
    sfr::NativeGraphics graphics;
    graphics.initialize();
    auto upload = graphics.queue().createCommandList();
    auto fence = graphics.device().createCommandFence();
    sfr::NativePresentation presentation(graphics, 19, 11);
    upload->begin();
    upload->end();
    graphics.queue().executeCommandLists(upload.get(), fence.get());
    // No presentation frame is in flight: an independent upload must still
    // finish before the owner's command lists and staging buffers can die.
    presentation.record_async([](plume::RenderCommandList&, uint64_t) {
        throw std::runtime_error("independent upload cleanup");
    });
    unsigned waits;
    {
        FenceWaitCounter counter;
        require(rejects_with<std::runtime_error>([&] { presentation.flush(); }), "failed flush reports the record error");
        waits = FenceWaitCounter::calls;
    }
    graphics.queue().waitForCommandFence(fence.get());
    require(waits != 0, "failed flush waits for queue work even without a prior presentation frame");
}

void rectangle_clear_preserves_outside_pixels() {
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 8, 6);
    sfr::NativeClear clear{};
    clear.color = true;
    clear.color_value = {0, 0, 0, 1};
    presentation.clear(clear);
    clear.color_value = {1, 1, 1, 1};
    const plume::RenderRect rect(2, 1, 6, 5);
    presentation.clear(clear, std::span<const plume::RenderRect>(&rect, 1));
    const auto pixels = presentation.readback_color();
    for (uint32_t y = 0; y < 6; ++y) for (uint32_t x = 0; x < 8; ++x) {
        const uint8_t expected = x >= 2 && x < 6 && y >= 1 && y < 5 ? 255 : 0;
        const auto offset = (static_cast<std::size_t>(y) * 8 + x) * 4;
        require(pixels[offset] == expected && pixels[offset + 1] == expected && pixels[offset + 2] == expected && pixels[offset + 3] == 255,
                "rectangle clear changes only pixels inside the rectangle");
    }
    // More rectangles than one queue slot holds: every other pixel.
    std::vector<plume::RenderRect> many;
    for (int32_t y = 0; y < 6; ++y) for (int32_t x = y % 2; x < 8; x += 2) many.emplace_back(x, y, x + 1, y + 1);
    clear.color_value = {0, 0, 0, 1};
    presentation.clear(clear);
    clear.color_value = {1, 1, 1, 1};
    presentation.clear(clear, many);
    const auto checks = presentation.readback_color();
    for (uint32_t y = 0; y < 6; ++y) for (uint32_t x = 0; x < 8; ++x)
        require(checks[(static_cast<std::size_t>(y) * 8 + x) * 4] == ((x + y) % 2 ? 0 : 255),
                "a clear of many rectangles reaches all of them and nothing else");
}

// A clear may swap a surface's texture before the render thread has reached the
// surface's first draw: that draw must still get the texture it was asked for.
void clear_swaps_a_surface_before_its_first_draw_is_recorded() {
    const auto backend = sfr::selected_graphics_backend();
    if (backend != sfr::GraphicsBackend::d3d12 && backend != sfr::GraphicsBackend::vulkan) return;
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 8, 6);
    std::atomic<bool> go{false};
    struct Hold {
        std::atomic<bool>* go;
        void operator()(plume::RenderCommandList&, uint64_t) const {
            // Bounded: with SFR_RENDER_THREAD=0 this runs on the test's own thread.
            for (int i = 0; i < 2000 && !go->load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    presentation.record_async(Hold{&go});
    presentation.set_target(1, 8, 6, 8, 6);
    auto layout = plume::RenderTextureLayout::UNKNOWN;
    struct FirstDraw {
        plume::RenderTexture* texture;
        plume::RenderTextureLayout* layout;
        bool vulkan;
        void operator()(plume::RenderCommandList&, uint64_t) const {
            if (vulkan) *layout = static_cast<plume::VulkanTexture*>(texture)->textureLayout;
#ifdef _WIN32
            else *layout = static_cast<plume::D3D12Texture*>(texture)->layout;
#endif
        }
    };
    auto* const first = &presentation.target_color();
    presentation.record_async(FirstDraw{first, &layout, backend == sfr::GraphicsBackend::vulkan});
    presentation.mark_target_read(true, false);
    bool swapped = false;
    presentation.set_before_surface_write([&](const void*) {
        swapped = presentation.replace_target_attachment(false, [](const plume::RenderTexture*) { return false; });
    });
    sfr::NativeClear clear{};
    clear.color = true;
    presentation.clear(clear);
    const bool replaced = &presentation.target_color() != first;
    go = true;
    presentation.flush();
    presentation.set_before_surface_write({});
    require(swapped && replaced, "the clear swaps the surface's texture");
    require(layout == plume::RenderTextureLayout::COLOR_WRITE, "a surface's first draw gets the texture it was asked for");
}

void scaled_clear_boundaries_and_loading_area() {
    sfr::NativeGraphics graphics;
    graphics.initialize();
    // Any whole percent, not only the launcher's old list.
    for (uint32_t percent : {25u, 33u, 50u, 75u, 100u, 125u, 150u, 167u, 200u, 250u}) {
        ScopedEnvironment setting("SFR_RENDER_SCALE", std::to_string(percent));
        sfr::NativePresentation presentation(graphics, 19, 11);
        const uint32_t width = (19 * percent + 50) / 100, height = (11 * percent + 50) / 100;
        sfr::NativeClear clear{};
        clear.color = true;
        clear.color_value = {0, 0, 0, 1};
        presentation.clear(clear);
        // Adjacent split views share one rounded edge even at fractional scales.
        const plume::RenderRect left(0,0,7,11), right(7,0,12,11);
        clear.color_value = {1,0,0,1}; presentation.clear(clear, std::span(&left,1));
        clear.color_value = {0,1,0,1}; presentation.clear(clear, std::span(&right,1));
        presentation.set_raster_state({0,0,12,11}, {0,0,12,11});
        presentation.present(12,11);
        require(presentation.presented_area() == std::pair{12u,11u}, "Loading area remains in guest coordinates");
        const auto image = presentation.readback_color();
        require(image.size() == width * height * 4, "scaled odd dimensions round to the nearest host pixel");
        const uint32_t middle = (7 * width + 19/2) / 19, edge = (12 * width + 19/2) / 19;
        for (uint32_t y=0; y<height; ++y) for (uint32_t x=0; x<width; ++x) {
            const size_t at = (y * width + x) * 4;
            require(image[at] == 0 && image[at+1] == (x>=middle && x<edge ? 255 : 0) &&
                image[at+2] == (x<middle ? 255 : 0) && image[at+3] == 255,
                "scaled clears preserve adjacent players and pixels outside the loading area");
        }
    }
}

void invalid_clear_arguments_do_not_mutate_color() {
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 4, 4);
    sfr::NativeClear clear{};
    clear.color = true;
    clear.color_value = {0.25f, 0.5f, 0.75f, 1};
    presentation.clear(clear);
    const auto before = presentation.readback_color();
    clear.color_value[0] = std::numeric_limits<float>::quiet_NaN();
    require(rejects_with<std::invalid_argument>([&] { presentation.clear(clear); }), "non-finite color is rejected");
    clear.color_value = {1, 0, 0, 1};
    const plume::RenderRect bad(3, 3, 2, 4);
    require(rejects_with<std::invalid_argument>([&] { presentation.clear(clear, std::span<const plume::RenderRect>(&bad, 1)); }), "unordered rectangle is rejected");
    require(presentation.readback_color() == before, "invalid clear leaves actual color texture unchanged");
    clear.color = false;
    clear.depth = true;
    clear.depth_value = 1.01f;
    require(rejects_with<std::invalid_argument>([&] { presentation.clear(clear); }), "out-of-range depth is rejected");
}

void depth_stencil_clear_executes_on_native_attachment() {
#ifdef _WIN32
    if (!d3d12()) return;  // reads the planes back with D3D12 copies
    sfr::NativeGraphics graphics;
    graphics.initialize();
    sfr::NativePresentation presentation(graphics, 5, 3);
    auto* native = static_cast<plume::D3D12Texture*>(&presentation.depth());
    require(native->desc.format == plume::RenderFormat::D32_FLOAT_S8_UINT, "depth texture has depth and stencil storage");
    sfr::NativeClear clear{};
    clear.depth = true;
    clear.stencil = true;
    clear.depth_value = 0.375f;
    clear.stencil_value = 0x5a;
    presentation.clear(clear);
    // Clears are recorded into the frame's command list; submit it before an
    // independent readback list reads the attachment.
    presentation.flush();
    require(native->layout == plume::RenderTextureLayout::DEPTH_WRITE, "GPU clear leaves the actual attachment in depth-write layout");

    const auto resource_desc = native->d3d->GetDesc();
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 2> footprints{};
    std::array<UINT, 2> row_counts{};
    std::array<UINT64, 2> row_bytes{};
    UINT64 total_bytes = 0;
    static_cast<plume::D3D12Device*>(&graphics.device())->d3d->GetCopyableFootprints(
        &resource_desc, 0, 2, 0, footprints.data(), row_counts.data(), row_bytes.data(), &total_bytes);
    require(footprints[0].Footprint.Format == DXGI_FORMAT_R32_TYPELESS && row_bytes[0] == 20 && row_counts[0] == 3,
            "D3D12 reports the expected depth-plane footprint");
    require(footprints[1].Footprint.Format == DXGI_FORMAT_R8_TYPELESS && row_bytes[1] == 5 && row_counts[1] == 3,
            "D3D12 reports the expected stencil-plane footprint");
    auto readback = graphics.device().createBuffer(plume::RenderBufferDesc::ReadbackBuffer(total_bytes));
    auto commands = graphics.queue().createCommandList();
    auto fence = graphics.device().createCommandFence();
    require(readback && static_cast<plume::D3D12Buffer*>(readback.get())->d3d, "depth-stencil readback owns a native D3D12 buffer");
    commands->begin();
    commands->barriers(plume::RenderBarrierStage::COPY,
        plume::RenderTextureBarrier(&presentation.depth(), plume::RenderTextureLayout::COPY_SOURCE));
    D3D12_TEXTURE_COPY_LOCATION depth_destination{};
    depth_destination.pResource = static_cast<plume::D3D12Buffer*>(readback.get())->d3d;
    depth_destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    depth_destination.PlacedFootprint = footprints[0];
    D3D12_TEXTURE_COPY_LOCATION stencil_destination{};
    stencil_destination.pResource = static_cast<plume::D3D12Buffer*>(readback.get())->d3d;
    stencil_destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    stencil_destination.PlacedFootprint = footprints[1];
    D3D12_TEXTURE_COPY_LOCATION depth_source{};
    depth_source.pResource = native->d3d;
    depth_source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    depth_source.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION stencil_source = depth_source;
    stencil_source.SubresourceIndex = 1;
    auto* native_commands = static_cast<plume::D3D12CommandList*>(commands.get())->d3d;
    native_commands->CopyTextureRegion(&depth_destination, 0, 0, 0, &depth_source, nullptr);
    native_commands->CopyTextureRegion(&stencil_destination, 0, 0, 0, &stencil_source, nullptr);
    commands->barriers(plume::RenderBarrierStage::GRAPHICS,
        plume::RenderTextureBarrier(&presentation.depth(), plume::RenderTextureLayout::DEPTH_WRITE));
    commands->end();
    graphics.queue().executeCommandLists(commands.get(), fence.get());
    graphics.queue().waitForCommandFence(fence.get());
    const auto* bytes = static_cast<const uint8_t*>(readback->map());
    require(bytes != nullptr, "depth-stencil GPU readback maps");
    for (uint32_t y = 0; y < 3; ++y) for (uint32_t x = 0; x < 5; ++x) {
        float depth_value = 0;
        std::memcpy(&depth_value, bytes + footprints[0].Offset + y * footprints[0].Footprint.RowPitch + x * 4, sizeof(depth_value));
        require(depth_value == 0.375f, "every GPU depth pixel contains the cleared value");
        require(bytes[footprints[1].Offset + y * footprints[1].Footprint.RowPitch + x] == 0x5a,
                "every GPU stencil pixel contains the cleared value");
    }
    readback->unmap();
#endif
}
}

int main() {
    try {
        ScopedEnvironment baseline_resolution("SFR_RENDER_SCALE", "100");
        // Must precede any code that caches model_wanted() or model scale.
        avatar_draws_keep_viewport_order_and_independent_poses();
        for (uint32_t percent : {50u, 75u, 150u, 200u})
            avatar_draws_keep_viewport_order_and_independent_poses(percent);
        submissions_drain_uploads_before_completion_callbacks();
        completed_frames_do_not_release_guest_execution();
        pending_fence_queries_use_the_guarded_wait();
        vulkan_swapchain_respects_surface_usage();
        vulkan_failed_surface_query_does_not_create_swapchain();
        resized_windows_keep_presenting();
        resized_swapchains_can_grow_image_count();
        invalid_dimensions_are_rejected_before_a_window_exists();
        creates_hidden_fixed_size_window_and_native_resources();
        full_color_clears_reach_gpu_memory();
        async_record_policy_and_queue_lifetime();
        async_records_keep_the_order_of_everything_asked_for();
        failed_async_record_waits_for_prior_gpu_work();
        enqueue_reported_failure_still_discards_the_partial_list();
        failed_record_waits_for_independent_upload_submissions();
        presents_are_queued_behind_the_frames_draws();
        a_failed_record_skips_its_queued_present();
        rectangle_clear_preserves_outside_pixels();
        clear_swaps_a_surface_before_its_first_draw_is_recorded();
        scaled_clear_boundaries_and_loading_area();
        invalid_clear_arguments_do_not_mutate_color();
        depth_stencil_clear_executes_on_native_attachment();
        std::cout << "Native presentation checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
