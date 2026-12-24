#include "native_shaders.h"
#include "frame_pairing.h"
#include "frame_blend_live.h"
#include "photo_mode.h"
#include "guest_memory.h"
#include "native_graphics.h"
#include "runtime_shader_cache.h"
#include "shader_set_use.h"
#include "spirv_vertex_inputs.h"
#include <plume_render_interface.h>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <span>
#include <unordered_map>
#include <vector>
namespace sfr {
namespace {
// Handles fill 0x71800000..0x71FFFFFF, below the 0x72000000 file-handle namespace.
constexpr uint32_t handle_base=0x71800000, handle_stride=0x1000, maximum_shaders=2048;
[[noreturn]] void unsupported(uint32_t address,const char* detail) {
    throw RuntimeStop("native-shader",address,detail);
}
}
struct NativeShaders::Impl {
    GuestMemory& memory;
    NativeGraphics& graphics;
    std::vector<std::unique_ptr<NativeShader>> shaders;
    // Cache entries have process lifetime and are matched by full source
    // bytes and stage. Guest heap addresses do not identify shader contents.
    std::unordered_map<const ShaderCacheEntry*, uint32_t> handles_by_entry;
    std::unordered_map<uint32_t, uint32_t> handles_by_object;
    Impl(GuestMemory& m,NativeGraphics& g) : memory(m),graphics(g) { shaders.reserve(maximum_shaders); }
};
NativeShader::~NativeShader() = default;
NativeShaders::NativeShaders(GuestMemory& m, NativeGraphics& g) : impl_(std::make_unique<Impl>(m,g)) {}
NativeShaders::~NativeShaders() = default;
uint32_t NativeShaders::create(ShaderStage stage, uint32_t container) {
    if(!impl_->graphics.initialized()) unsupported(container,"native device is not initialized");
    if(stage!=ShaderStage::vertex && stage!=ShaderStage::pixel) unsupported(container,"unknown shader stage");
    auto& memory=impl_->memory;
    if(!container || (container&3)) unsupported(container,"invalid shader container pointer");
    memory.check(container,12);
    const auto flags=memory.load<uint32_t>(container);
    const auto virtual_size=memory.load<uint32_t>(uint64_t(container)+4);
    const auto physical_size=memory.load<uint32_t>(uint64_t(container)+8);
    // Bit 0 selects the stage (as in XenosRecomp); other low flag bits vary
    // between shaders and do not affect translation.
    if((flags&0xFFFFFF00u)!=0x102A1100u || bool(flags&1)!=(stage==ShaderStage::vertex))
        unsupported(container,"shader container stage mismatch");
    const uint64_t size=uint64_t(virtual_size)+physical_size;
    if(virtual_size<36 || !physical_size || size>0x100000)
        unsupported(container,"unsupported shader container extent");
    memory.check(container,size);
    // Scalar reads retain GuestMemory's import/provider protection; a checked
    // raw host pointer alone would bypass those protections.
    std::vector<uint8_t> source(size);
    for(size_t i=0;i<source.size();++i) source[i]=memory.load<uint8_t>(uint64_t(container)+i);
    // The embedded development cache is unversioned. Production must use the
    // current ABI pack/runtime on both backends, including its resolved-texture
    // metadata helpers; an older prepared DXIL stage cannot consume them.
    const bool vulkan=impl_->graphics.backend()==GraphicsBackend::vulkan;
    // D3D11 (Issue #359): shader model 5.0 HLSL where the DXIL would be,
    // every shader made once and specialized per pipeline as SPIR-V is.
    const bool per_pipeline=specializes_per_pipeline(impl_->graphics.backend());
    const auto cache=(per_pipeline || runtime_shader_translation)?std::span<const ShaderCacheEntry>():compiled_shader_cache();
    const auto prepared=std::find_if(cache.begin(),cache.end(),[&](const auto& entry) {
        return entry.stage==stage && std::ranges::equal(entry.source,source);
    });
    if(prepared==cache.end() && !runtime_shader_translation)
        unsupported(container,"original shader is absent from the prepared native cache");
    const ShaderCacheEntry* found=prepared!=cache.end()?&*prepared:&runtime_shader(stage,source);
    // An empty payload marks a runtime shader the translator rejected; draws check it.
    if(found->dxil.empty() && prepared!=cache.end()) unsupported(container,"prepared shader has no DXIL payload");
    if(const auto existing=impl_->handles_by_entry.find(found); existing!=impl_->handles_by_entry.end())
        return existing->second;
    if(impl_->shaders.size()==maximum_shaders) unsupported(container,"native shader handle capacity exhausted");
    const auto handle=handle_base+uint32_t(impl_->shaders.size())*handle_stride;
    if(!memory.available(handle,handle_stride)) unsupported(handle,"native shader handle address is occupied");
    auto next=std::make_unique<NativeShader>();
    next->entry=found;
    next->constant_runs=shader_constant_runs(source);
    if(interp::pairing_enabled() || interp::blend_enabled() || photo::enabled())
        if(auto constants=interp::shader_constants(source)) {
            next->interp_rules=interp::rule_mask(*constants);
            next->interp_matrices=interp::matrix_registers(*constants);
            next->interp_constants=std::make_shared<const std::vector<interp::Constant>>(std::move(*constants));
        }
    // SFR_CONSTANT_TIMING=1 also names what each shader uploads.
    static const bool report=[]{ const char* s=std::getenv("SFR_CONSTANT_TIMING"); return s && *s=='1'; }();
    if(report) {
        uint32_t registers=256;
        if(next->constant_runs) {
            registers=0;
            for(const auto run:*next->constant_runs) registers+=run.count;
        }
        std::cerr << "SHADER_CONSTANT_RUNS stage=" << (stage==ShaderStage::vertex?"vertex":"pixel")
                  << " container=0x" << std::hex << container << std::dec << " runs="
                  << (next->constant_runs?std::to_string(next->constant_runs->size()):std::string("all"))
                  << " registers=" << registers << '\n';
    }
    // D3D12 specialization libraries remain attached to their source entry:
    // linking requires observed guest render state, which creation does not
    // invent. SPIR-V keeps the constant and takes its value per pipeline.
    auto code=found->code(vulkan);
    // A driver without descriptor indexing takes the SPIR-V rewritten for
    // the renderer's bounded layout (NativeGraphics::bounded_descriptors),
    // and a Mali its vertex shaders without the clip distance.
    std::vector<uint8_t> bounded;
    std::optional<std::vector<uint32_t>> vertex_inputs;
    if(vulkan && !code.empty() && impl_->graphics.rewrites_shaders()) {
        bounded=impl_->graphics.shader_code(code,&vertex_inputs);
        code=bounded;
    }
    if(!code.empty() && (per_pipeline || !found->specialization_mask)) {
        next->shader=impl_->graphics.device().createShader(code.data(),code.size(),"shaderMain",
            vulkan?plume::RenderShaderFormat::SPIRV:plume::RenderShaderFormat::DXIL);
        if(!next->shader) unsupported(container,"native shader bytecode ownership failed");
        // Its pipelines declare the vertex inputs it reads at their compacted locations.
        if(vertex_inputs) VertexInputUse::note(next->shader.get(),std::move(*vertex_inputs));
        // A pipeline the driver refuses without the dispatch loop is made
        // again with it (NativeGraphics::with_dispatch_loop).
        if(vulkan) impl_->graphics.note_shader(next->shader.get(),found->code(true));
#ifdef __APPLE__
        if(vulkan) ShaderSetUse::note(next->shader.get(),code);
#endif
    }
    // Reserve, without committing, so Xbox header access faults and future
    // guest allocations cannot accidentally make this opaque ID readable.
    memory.reserve(handle,handle_stride);
    impl_->shaders.emplace_back(std::move(next));
    impl_->handles_by_entry.emplace(found,handle);
    return handle;
}
const NativeShader& NativeShaders::get(uint32_t handle) const {
    if(!owns(handle)) unsupported(handle,"unknown native shader");
    return *impl_->shaders[(handle-handle_base)/handle_stride];
}
bool NativeShaders::owns(uint32_t handle) const noexcept {
    return handle>=handle_base && (handle-handle_base)%handle_stride==0 &&
           (handle-handle_base)/handle_stride<impl_->shaders.size();
}
size_t NativeShaders::size() const noexcept { return impl_->shaders.size(); }
void NativeShaders::attach(uint32_t handle, uint32_t object) {
    if(!owns(handle)) unsupported(handle,"attaching an unknown native shader");
    if(!object || (object&3)) unsupported(object,"invalid original shader object");
    // Called only after the original constructor successfully allocated a
    // fresh guest object. A previous scene can have freed this same address.
    // Replace its association, retaining immutable native stages because
    // cached pipelines and commands in flight can still reference them.
    impl_->handles_by_object.insert_or_assign(object,handle);
}
bool NativeShaders::owns_object(uint32_t object) const noexcept {
    return impl_->handles_by_object.contains(object);
}
uint32_t NativeShaders::handle_of(uint32_t object) const {
    const auto found=impl_->handles_by_object.find(object);
    if(found==impl_->handles_by_object.end()) unsupported(object,"original shader object has no native shader");
    return found->second;
}
}
