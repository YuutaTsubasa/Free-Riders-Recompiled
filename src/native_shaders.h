#pragma once
#include "shader_cache.h"
#include "shader_constant_use.h"
#include "frame_pairing.h"
#include <memory>
#include <optional>
#include <vector>

namespace plume { struct RenderShader; }
namespace sfr {
class GuestMemory;
class NativeGraphics;
struct NativeShader {
    const ShaderCacheEntry* entry = nullptr;
    uint32_t references = 1;
    std::unique_ptr<plume::RenderShader> shader;
    // The float4 constants its translation reads (shader_constant_use.h);
    // nothing when that is unknown and a draw uploads all 256.
    std::optional<std::vector<ConstantRun>> constant_runs;
    // interp::rule_mask of its named constants (frame_pairing.h).
    uint16_t interp_rules = 0;
    // Where its model-view and projection constants are (frame_pairing.h).
    interp::MatrixRegisters interp_matrices;
    // Its named constants (SFR_INTERP_BLEND, frame_blend_live.h).
    std::shared_ptr<const std::vector<interp::Constant>> interp_constants;
    ~NativeShader();
};
class NativeShaders {
public:
    NativeShaders(GuestMemory& memory, NativeGraphics& graphics);
    ~NativeShaders();
    uint32_t create(ShaderStage stage, uint32_t container);
    const NativeShader& get(uint32_t handle) const;
    bool owns(uint32_t handle) const noexcept;
    // The original CreateVertexShader/CreatePixelShader build the real guest
    // shader object; the game holds that object, and the native shader is
    // found through it. Call attach only for a successfully created original
    // object: its heap address may have belonged to a shader in an old scene.
    // Identical immutable stages share a native handle across guest objects.
    void attach(uint32_t handle, uint32_t object);
    bool owns_object(uint32_t object) const noexcept;
    uint32_t handle_of(uint32_t object) const;
    size_t size() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
