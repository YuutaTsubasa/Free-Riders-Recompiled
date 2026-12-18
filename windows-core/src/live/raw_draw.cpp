// SPDX-License-Identifier: GPL-3.0-or-later
#include "raw_draw.h"
#include "state.h"
#include "l4.h"
#include "l4b.h"
#include "boot1.h"
#include "pso_jobs.h"
#include "../diagnostics.h"
#include "load_gate.h"
#include "l4c.h"
#include "texture_heap.h"
#include "texture_jobs.h"
#include "pso_library.h"
#include "pso_desc.h"
#include "surface.h"
#include "gfx_options.h"
#include "photo_probe.h"
#include "ui_layout.h"
#include "aspect.h"
#include "../shaders/dxc.h"
#include "../shaders/container.h"
#include "../shaders/asset_index.h"
#include "../shaders/legacy/vertex_palette.h"
#include "boot2.h"
#include <wrl/client.h>
#include <xxhash.h>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace core::live {
using Microsoft::WRL::ComPtr;
using namespace sfr::shaders;
using namespace capture::payload;
namespace {
void hr(HRESULT r) {if(FAILED(r))throw std::runtime_error("raw draw HRESULT "+std::to_string(uint32_t(r)));}
template<class T> T payload(std::span<const std::byte> bytes) {
    require(bytes.size()>=sizeof(T),"short live command");T out;std::memcpy(&out,bytes.data(),sizeof(out));return out;
}
struct KeyHash {size_t operator()(const PipelineKey& k) const {return XXH3_64bits(&k,sizeof(k));}};
struct Compiled {ShaderKey key;std::shared_ptr<const TranslatedShader> shader;std::map<uint32_t,std::pair<uint32_t,uint32_t>> elements;};
struct Program {ShaderKey key;std::array<std::shared_future<Compiled>,2> variants;std::array<const Compiled*,2> compiled{};};
class Programs : public PsoJobs {
    bool cache_fast;
    ShaderLibrary library;
    std::map<std::string,Program> registered;
public:
    explicit Programs(const L4BConfig& c):PsoJobs(c),cache_fast(c.flags!=0),
        library(std::getenv("CORE_SHADER_CACHE")?std::getenv("CORE_SHADER_CACHE"):"shader-cache/live.cache",1,ShaderFormats::dxil,boot1_config()&boot1_lazy),
        translate_jobs(c.flags&l4b_workers?c.workers:1) {}
    ~Programs() {stop();}
    const double cache_open_ms=library.stats().load_ms;
    std::shared_ptr<const TranslatedShader> cached(const ShaderKey& key) const {return library.cached(key);}
    static Compiled compiled(const std::vector<uint8_t>& raw,ShaderKey key,std::shared_ptr<const TranslatedShader> shader) {
        Compiled result{key,std::move(shader),{}};const auto c=validate_container(raw);
        if(key.type==ShaderType::vertex)for(uint32_t i=0;i<be32(raw,c.shader+28);++i){const auto v=be32(raw,c.shader+36+4*(be32(raw,c.shader+24)+i));result.elements[v&4095]={(v>>12)&15,(v>>16)&15};}
        return result;
    }
    void translate_missing(const std::filesystem::path& root,const std::vector<ShaderKey>& missing,const char* job="translate") {
        if(missing.empty() || root.empty())return;
        if(parallel_translate)return translate_parallel(root,missing,job);
        for(const auto& key:missing) {
            if(cancel_requested())break;
            if(library.cached(key))continue;
            const auto microcode=source(root,key);
            if(!microcode)continue;
            try {library.get(key,*microcode);}
            catch(const std::exception& e){core::diagnostic_log("LIVE manifest_shader_failed key=%s reason=%s\n",key_string(key).c_str(),e.what());}
        }
    }
private:
    // LOADHOOK: the guest is held until these shaders exist, so do not translate them one at a time on the
    // single shader lane. Jobs run only on that lane (submitted with pso=false), so the cached scan is lane-owned.
    const bool parallel_translate=shared_shader_lanes;
    const unsigned translate_jobs;
    std::mutex sources_mutex;
    std::unique_ptr<ShaderAssets> assets;
    std::atomic<bool> sources_failed{false};
    // BOOT2: shader microcode through the shipped asset index (direct reads of the listed containers). Without a
    // usable index this is the original single 1.7 GB scan per process, shared by every job, which then writes a
    // local index. The scan/index failure policy is unchanged: a failure is logged once and later lookups miss.
    std::optional<std::vector<uint8_t>> source(const std::filesystem::path& root,const ShaderKey& key) {
        ShaderAssets* shared=nullptr;
        {
            std::lock_guard lock(sources_mutex);
            if(sources_failed)return std::nullopt;
            if(!assets) {
                try {assets=std::make_unique<ShaderAssets>(root,TranslationOptions{9},shader_assets_config(pso_exe_directory()));}
                catch(const std::exception& e){sources_failed=true;core::diagnostic_log("LIVE manifest_shader_scan_failed reason=%s\n",e.what());return std::nullopt;}
            }
            shared=assets.get();
        }
        try {return shared->find(key);}
        catch(const std::exception& e) {
            std::lock_guard lock(sources_mutex);
            if(!sources_failed)core::diagnostic_log("LIVE manifest_shader_scan_failed reason=%s\n",e.what());
            sources_failed=true;return std::nullopt;
        }
    }
    void translate_parallel(const std::filesystem::path& root,const std::vector<ShaderKey>& missing,const char* job) {
        using Clock=std::chrono::steady_clock;const auto start=Clock::now();
        std::vector<ShaderKey> work;
        for(const auto& key:missing)if(!library.cached(key))work.push_back(key);
        // The first lookup opens the asset index (or runs the fallback scan); the reads then run in the workers.
        if(!work.empty() && !source(root,work.front()) && sources_failed)return;
        const auto scanned=Clock::now();
        std::atomic<size_t> next{0},failed{0},absent{0},translated{0};
        const int priority=GetThreadPriority(GetCurrentThread());
        const auto worker=[&] {
            for(size_t i;(i=next.fetch_add(1))<work.size();) {
                if(cancel_requested())break;
                const auto microcode=source(root,work[i]);
                if(!microcode){++absent;continue;}
                ++translated;++translated_total;
                try {library.get(work[i],*microcode);}
                catch(const std::exception& e){++failed;core::diagnostic_log("LIVE manifest_shader_failed key=%s reason=%s\n",key_string(work[i]).c_str(),e.what());}
            }
        };
        std::vector<std::thread> helpers;
        const auto count=std::min<size_t>(helper_limit(translate_jobs),work.size());
        for(size_t i=1;i<count;++i) {
            try {helpers.emplace_back([&,priority] {
                SetThreadPriority(GetCurrentThread(),priority);place_helper(GetCurrentThread());SetThreadDescription(GetCurrentThread(),L"Core shader translation");worker();
            });}catch(...){break;}
        }
        worker();for(auto& helper:helpers)helper.join();
        const auto done=Clock::now();
        core::diagnostic_log("LIVE manifest_translate job=%s missing=%zu translated=%zu absent=%zu failed=%zu threads=%zu scan_ms=%.3f translate_ms=%.3f\n",
            job,missing.size(),translated.load(),absent.load(),failed.load(),helpers.size()+1,std::chrono::duration<double,std::milli>(scanned-start).count(),
            std::chrono::duration<double,std::milli>(done-scanned).count());
    }
public:
    std::atomic<size_t> translated_total{0};
    // Every variant the title can register for the listed containers (Program add: vertex 9, pixel 9 and 13).
    std::vector<ShaderKey> asset_shader_keys(const std::filesystem::path& root) {
        std::vector<ShaderKey> out;
        if(root.empty())return out;
        (void)source(root,ShaderKey{}); // Opens the index or runs the fallback scan.
        std::lock_guard lock(sources_mutex);
        if(sources_failed || !assets)return out;
        for(const auto& [hash,type]:assets->ids()) {
            const auto shader=ShaderType(type);
            out.push_back({hash,shader,{9}});
            if(shader==ShaderType::pixel)out.push_back({hash,shader,{13}});
        }
        return out;
    }
    // PSO2 without shared lanes: translate warm-up shaders on lane 0 from the cached scan, yielding to demanded
    // shader work and course loading by requeueing the rest behind them.
    void translate_warm(const std::filesystem::path& root,std::vector<ShaderKey> missing,size_t next=0) {
        for(;next<missing.size();++next) {
            if(warm_yield()) {
                if(!cancel_requested())submit("warm-translate",false,[this,root,missing=std::move(missing),next] {translate_warm(root,missing,next);},false,true);
                return;
            }
            const auto& key=missing[next];if(library.cached(key))continue;
            const auto microcode=source(root,key);
            if(!microcode){if(sources_failed)return;continue;}
            try {library.get(key,*microcode);}
            catch(const std::exception& e){core::diagnostic_log("LIVE manifest_shader_failed key=%s reason=%s\n",key_string(key).c_str(),e.what());}
        }
    }
    // Manifest pipeline jobs translate their own missing shaders, so they need no FIFO order behind a translate job.
    std::shared_ptr<const TranslatedShader> ensure(const std::filesystem::path& root,const ShaderKey& key) {
        if(auto hit=library.cached(key))return hit;
        if(!parallel_translate || root.empty() || cancel_requested())return {};
        const auto microcode=source(root,key);
        if(!microcode)return {};
        try {return library.get(key,*microcode);}
        catch(const std::exception& e){core::diagnostic_log("LIVE manifest_shader_failed key=%s reason=%s\n",key_string(key).c_str(),e.what());return {};}
    }
    Program add(std::span<const std::byte> bytes) {
        Program p;const auto key=make_key({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},{9});p.key=key;
        const auto id=key_string(key);if(auto found=registered.find(id);found!=registered.end())return found->second;
        auto raw=std::make_shared<std::vector<uint8_t>>(bytes.size());std::memcpy(raw->data(),bytes.data(),bytes.size());
        for(unsigned i=0;i<(key.type==ShaderType::pixel?2u:1u);++i) {
            auto variant=key;variant.options.bits=i?13u:9u;
            if(auto hit=cache_fast?library.cached(variant):nullptr) {
                std::promise<Compiled> value;p.variants[i]=value.get_future().share();value.set_value(compiled(*raw,variant,std::move(hit)));
            } else p.variants[i]=submit(key_string(variant),false,[this,raw,variant] {return compiled(*raw,variant,library.get(variant,*raw));});
        }
        registered.emplace(id,p);return p;
    }
};}
struct RawDraw::Impl {
    ID3D12Device* device;
    Options options;
    uint32_t visible=0; // RawDraw::visible_width

    const L4Config& l4=l4_config();
    const L4CConfig& l4c=l4c_config();
    PhaseClock& phases;
    const uint32_t boot1=boot1_config();
    const uint32_t pso1=pso1_config();
    uint32_t pso_phase_id=0,record_phase_id=0;
    std::array<PsoPhaseCounts,26> phase_counts{};
    void publish_pso_statistics() {
        if(pso1 && options.pso_statistics){std::lock_guard lock(options.pso_statistics->mutex);options.pso_statistics->phases=phase_counts;}
    }
    L4BConfig l4b=l4b_config(options.pso_wait.value_or(options.warp || options.deterministic));
    AdapterIdentity adapter;
    const std::chrono::steady_clock::time_point boot_start=std::chrono::steady_clock::now();
    PsoBudget budget{double(l4b.wait_ms)};
    uint32_t debug=options.debug?*options.debug:debug_flags(std::getenv("CORE_LIVE_DEBUG")?std::getenv("CORE_LIVE_DEBUG"):"");
    bool diagnose=debug || (std::getenv("CORE_FRAME_DUMP") && *std::getenv("CORE_FRAME_DUMP"));
    ID3D12GraphicsCommandList* list{};
    NativeTarget native_color,native_depth;
    // CORE_MSAA: the one-sample image of a multisampled surface. Everything that reads pixels (guest resolves, EDRAM
    // reinterpretation, dumps, the screen) reads this, so copy shaders and copy PSOs never see more than one sample.
    // Colour is a fixed-function resolve; depth is sample 0 as R32_FLOAT and R8_UINT, never an average of depths.
    struct Single {
        ID3D12Resource* resource{};D3D12_RESOURCE_STATES* state{};
        ComPtr<ID3D12Resource> owned,stencil;
        ComPtr<ID3D12DescriptorHeap> attachment,stencil_attachment;
        D3D12_RESOURCE_STATES owned_state=D3D12_RESOURCE_STATE_RENDER_TARGET,stencil_state=D3D12_RESOURCE_STATE_RENDER_TARGET;
        uint32_t depth_samples{},stencil_samples{}; // The surface's Texture2DMS views, for the depth copy.
        bool stale{}; // The surface has writes this image has not seen.
    };
    struct Target {
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12DescriptorHeap> attachment;
        D3D12_RESOURCE_STATES state{};
        SurfaceKey key;
        uint32_t descriptor{},stencil_descriptor{},owned_tiles{};std::set<uint32_t> owners;
        // More than one host sample: resource is multisampled, descriptors view the one-sample image.
        uint32_t host=1;std::unique_ptr<Single> single;
    };
    std::map<std::tuple<uint32_t,uint32_t,DXGI_FORMAT,uint32_t>,std::vector<std::unique_ptr<Target>>> targets;
    std::array<Target*,edram_tiles> edram{};
    std::set<std::pair<SurfaceKey,SurfaceKey>> reinterpret_logs;
    struct TargetView {
        ID3D12Resource* resource{};D3D12_RESOURCE_STATES* state{};D3D12_CPU_DESCRIPTOR_HANDLE attachment{};
        DXGI_FORMAT format{};uint32_t width{},height{},samples=1,descriptor{};int32_t exponent{};uint32_t stencil_descriptor{};
        struct Interpretation {SurfaceKey source,view;uint32_t first,last;};
        std::optional<Interpretation> interpretation;
        uint32_t host=1;Single* single{}; // samples above stays the guest's: EDRAM addressing follows it, host samples never.
    };
    std::array<TargetView,5> bound{};
    // CORE_MSAA: the guest's main view is the native pair, which the device owns at one sample and shows. A multisampled
    // twin of each takes the guest's draws while its sample word asks for them; the device's colour is the twin's one-sample
    // image. native_newer: the device's colour has writes the twin lacks (one-sample passes, front-buffer copies).
    std::array<std::unique_ptr<Target>,2> native_multi;
    bool native_newer=false,multi_bind=false,sample_mix_logged=false;
    uint32_t draw_samples=1;
    std::map<DXGI_FORMAT,ComPtr<ID3D12PipelineState>> multi_pipelines;
    std::vector<uint8_t> multi_depth_ps,multi_seed_ps;
    uint32_t native_color_srv{},native_depth_srv{},native_stencil_srv{},null_stencil_srv{};
    struct Resolved {
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12Resource> stencil;
        ComPtr<ID3D12DescriptorHeap> attachment;
        ComPtr<ID3D12DescriptorHeap> stencil_attachment;
        D3D12_RESOURCE_STATES state{};
        D3D12_RESOURCE_STATES stencil_state{};
        TextureFetch fetch;
        TextureLayout layout;
        uint32_t descriptor{},owner{};
        uint64_t generation{};
        uint64_t sequence{},written_frame{};
        bool sampled{};
        // B4: guest width of a widened screen resolve (aspect.h wide_resolve_width), 0 for an ordinary one. The host
        // image is that wide; fetch/layout keep the title's own size for guest memory.
        uint32_t wide{};
    };
    std::map<uint32_t,Resolved> resolved;
    // B4 wide resolve (CORE_LIVE_WIDE_RESOLVE, default on) and the guest back-buffer width (Device::resize).
    bool wide_resolve=true;uint32_t buffer_width=1280,buffer_height=720;uint64_t wide_resolves{};bool wide_resolve_logged{};
    std::set<uint32_t> resolved_this_frame;
    std::map<uint64_t,TextureRange> lifetimes;
    struct RetiredResolved {uint64_t fence;Resolved image;};
    std::vector<RetiredResolved> retired_resolved;
    std::set<std::string> resolve_warnings;
    ComPtr<ID3D12RootSignature> copy_root;
    // warm: queued by PSO2 warm-up and not yet harvested; the per-frame poll skips it (warm_poll harvests it).
    // ordered: BOOT2 necessary tail, keeps its first-use queue order: the per-frame poll skips it until the tail is ready.
    struct Pipeline {std::shared_future<ComPtr<ID3D12PipelineState>> future;ComPtr<ID3D12PipelineState> pso;std::string failure;bool precompiled=false,encountered=false;uint32_t observed{};bool warm=false;bool ordered=false;};
    std::map<CopyKey,Pipeline> copy_pipelines;
    std::vector<uint8_t> copy_vs,copy_ps,copy_depth_ps;
    uint64_t texture_generation=1;
    struct Binding {FetchWords words{};uint32_t owner{},texture{},sampler{};uint64_t generation{},frame{};Resolved* resolved{};const char* fallback{};};
    std::array<Binding,26> bindings{};
    uint32_t fallback_bindings{};
    bool tables_bound=false;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12DescriptorHeap> textures,samplers;
    ComPtr<ID3D12DescriptorHeap> null_rtv;
    ComPtr<ID3D12Resource> white,white_array,arena,index;
    static constexpr uint32_t texture_capacity=65536,sampler_capacity=2048;
    struct ReadCheck {TextureRange range;uint64_t hash;};
    struct TextureEntry {
        FetchWords key{};
        ComPtr<ID3D12Resource> resource;
        TexturePlacement placement;
        std::vector<ReadCheck> sources;
        uint32_t descriptor{},format{};
        uint64_t checked_frame{},mapping_serial{};
        bool gpu{},stale{};
        std::set<uint32_t> owners;
    };
    std::unique_ptr<TextureHeaps> texture_heaps;
    std::map<FetchWords,TextureEntry> texture_cache;
    uint64_t texture_mapping_serial=0; // B10: mapping changes that only added pages; entries revalidate by hash once per change
    TextureIndex<TextureEntry> texture_index;
    std::vector<TextureEntry*> texture_candidates;
    std::map<std::array<uint32_t,7>,std::optional<TextureLayout>> layouts;
    struct RetiredTexture {uint64_t fence;ComPtr<ID3D12Resource> resource;uint32_t descriptor;TexturePlacement placement;};
    std::vector<RetiredTexture> retired_textures;
    std::vector<uint32_t> free_texture_descriptors;
    uint32_t next_texture_descriptor=1;
    std::map<std::array<uint32_t,13>,uint32_t> sampler_cache;
    std::array<uint64_t,64> format_histogram{},unknown_formats{};
    std::set<FetchWords> texture_warnings;
    std::map<std::string_view,uint64_t> white_reason_counts;
    std::vector<ReadCheck> texture_checks;
    std::map<uint32_t,std::vector<TextureRange>> texture_locks;
    D3D12_RESOURCE_STATES arena_state=D3D12_RESOURCE_STATE_COPY_DEST,index_state=D3D12_RESOURCE_STATE_COPY_DEST;
    struct Upload {ComPtr<ID3D12Resource> resource;std::byte* data{};uint32_t used{},capacity{};};
    std::vector<Upload> uploads[2];
    // Destroy/drain jobs before the mapped upload resources they write.
    TextureDecodeJobs texture_jobs{tex1_config()};
    size_t slot{};
    uint64_t completed{},next_fence{};
    std::function<void(uint64_t)> wait;
    ArenaRetirement retirement;
    std::array<std::byte,0x5E8C> shadow{};
    photo::Probe* photo=nullptr;
    photo::audit::Session* photo_audit=nullptr;
    uint32_t shadow_device{};
    std::map<uint32_t,std::vector<std::byte>> inputs;
    InputArena input_arena;
    std::map<uint32_t,std::array<std::byte,4096>> pages;
    ComPtr<ID3D12Resource> mirror;
    std::byte* mirror_data{};
    std::vector<uint8_t> mirror_valid;
    ArenaRetirement mirror_sources;
    // A same-list rewrite cannot overwrite an earlier CopyBufferRegion source.
    std::map<uint32_t,std::array<std::byte,4096>> mirror_pending;
    std::vector<Check> check_failures;
    struct MirrorCheck {ComPtr<ID3D12Resource> readback;Check expected;};
    std::vector<MirrorCheck> mirror_checks[2];
    std::vector<IndexEntry> index_valid;
    IndexRanges index_ranges;
    std::vector<FetchConstants> fetch_scratch;
    std::vector<uint32_t> order_scratch;
    Compiled debug_ps{};
    Programs compiler{l4b};
    std::map<uint32_t,Program> programs;
    std::unordered_map<PipelineKey,Pipeline,KeyHash> pipelines;
    uint64_t pipeline_count=0;
    PsoManifest loaded_manifest,manifest,observations,phase_selection,loadgate_selection;
    bool phase_preparing=false;
    // LOADHOOK released the guest with readiness work outstanding: keep compiling elevated and report the drain.
    bool loadgate_draining=false;
    std::chrono::steady_clock::time_point loadgate_released;
    bool prepared=false;
    // F4b: a course promoted from the committed race request before its archive opened (render-thread owned).
    // Never touches pso_phase_id, record_phase_id, phase_counts, phase_selection or loadgate_selection.
    struct Calib {uint32_t id=0;PsoManifest selection;bool draining=false;std::chrono::steady_clock::time_point start;} calib;
    // PSO2 warm-up (render-thread owned). Node pointers stay valid: pipeline entries are never erased.
    const bool pso_warm=pso_warm_config();
    const uint32_t fake_compile_ms=pso_fake_compile_ms();
    bool warm_active=false,warm_flush=false;
    std::vector<std::pair<const PipelineKey,Pipeline>*> warm_keys;
    std::vector<std::pair<const CopyKey,Pipeline>*> warm_copies;
    size_t warm_total{},warm_pending{},warm_failed{};
    std::chrono::steady_clock::time_point warm_start,warm_next_scan;
    // BOOT2 (render-thread owned): the necessary set from pipeline-cache/boot2-order.log. Boot waits for all of it
    // (B10; CORE_BOOT2_HEAD=<n> waits for the first n and queues the tail right after boot, ahead of the warm backlog).
    // Progress over tail + warm entries is published to core::boot2::progress() for the panel and the movie hold.
    const uint32_t boot2=boot2::config();
    std::optional<BootOrder> boot_order;
    std::vector<Pipeline*> boot2_necessary,boot2_tracked;
    std::vector<PipelineKey> boot2_warm_first;std::vector<CopyKey> boot2_warm_first_copies;
    bool boot2_active=false,boot2_necessary_logged=false;
    std::chrono::steady_clock::time_point boot2_start,boot2_next_scan,boot2_next_log{};
    std::filesystem::path manifest_path;
    std::unique_ptr<PsoRecorder> recorder,gaps;
    PsoLibrary pso_library;
    std::atomic<uint64_t> manifest_missing{};
    std::shared_future<void> auxiliary,flush;
    uint64_t root_hash{},copy_root_hash{},stall_logs{};
    std::chrono::steady_clock::time_point last_flush=std::chrono::steady_clock::now();
    std::vector<uint8_t> rect_gs,white_shader;
    std::shared_ptr<const TranslatedShader> empty_shader=std::make_shared<TranslatedShader>();
    static constexpr uint32_t query_capacity=16384;
    struct Queries {ComPtr<ID3D12QueryHeap> pipeline,occlusion;ComPtr<ID3D12Resource> readback;uint32_t count{};} queries[2];
    Timing counts{};
    bool white_uploaded=false,inverted=false,dynamic_bias=false,native_fan=false;
    uint64_t warnings{},shader_warnings{};
    uint64_t frame=1,pso_warnings{};
    uint32_t transparency_alpha_tested{},transparency_blended{},transparency_additive{},transparency_a2c{};
    uint64_t dump_resolves_frame{},resolve_sequence{},never_bound_total{};
    std::filesystem::path resolve_dump_directory;
    struct ResolveDump {
        ComPtr<ID3D12Resource> preview,readback;
        ComPtr<ID3D12DescriptorHeap> attachment;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        uint64_t size{};
        std::filesystem::path path;
    };
    std::vector<ResolveDump> resolve_dumps[2];
    std::set<std::string> shader_failures;
    std::unordered_set<PipelineKey,KeyHash> logged_states;
    struct Skipped {uint64_t first{},last{},draws{};std::string reason;};
    std::map<std::string,Skipped> skipped;
    void not_ready(const std::string& id,bool pso,bool valid=true) {
        require(valid,"live compilation was never queued");
        ++counts.targets.readiness_waits;
        auto [it,inserted]=skipped.try_emplace(id,Skipped{frame,0,0,{}});auto& s=it->second;
        if(s.last!=frame)s.reason=valid?compiler.status(id,pso):"invalid-future never-queued";
        s.last=frame;++s.draws;
        if(inserted && skipped.size()<=16)core::diagnostic_log("LIVE readiness_wait frame=%llu key=%s reason=%s\n",frame,id.c_str(),s.reason.c_str());
    }
    static std::string pipeline_id(const PipelineKey& k) {
        char value[160];std::snprintf(value,sizeof(value),"pso-%016llx vs=%016llx/%u ps=%016llx/%u",KeyHash{}(k),k.vs,k.vs_options,k.ps,k.ps_options);return value;
    }
    void load_manifests() {
        manifest_path=std::filesystem::path(pso_env("CORE_PSO_MANIFEST","pipeline-cache/live.manifest"));
        const auto shipped_setting=pso_env("CORE_PSO_MANIFEST_SHIPPED","");
        const auto shipped=shipped_setting==""?pso_exe_directory()/"pipeline-cache/shipped.manifest":std::filesystem::path(shipped_setting);
        for(const auto& path:{shipped,manifest_path})if(!path.empty()) {
            try {if(std::filesystem::exists(path))loaded_manifest.merge(read_manifest(path));}
            catch(const std::exception& e){core::diagnostic_log("LIVE manifest discarded reason=%s\n",e.what());}
        }
        // The saved manifest keeps what the files listed, so another level can use it; this run works from its own level's keys.
        manifest=loaded_manifest;loaded_manifest=pso_manifest_for_level(loaded_manifest,std::max(options.msaa_used,1u),options.transparency_aa);
        phase_selection=loaded_manifest.subset(pso_boot);
        if(boot2&boot2::necessary) {
            const auto order_setting=pso_env("CORE_BOOT2_ORDER","");
            const auto order_path=order_setting==""?pso_exe_directory()/"pipeline-cache/boot2-order.log":std::filesystem::path(order_setting);
            try {
                if(std::filesystem::exists(order_path)){boot_order=read_boot_order(order_path);
                    for(auto& e:boot_order->entries)if(!e.copy)if(const auto key=pso_key_for_level(e.key,std::max(options.msaa_used,1u),options.transparency_aa))e.key=*key;
                    core::diagnostic_log("BOOT2 order entries=%zu head=%zu first_race_frame=%llu movie_frame=%llu\n",boot_order->entries.size(),boot_order->head,
                        static_cast<unsigned long long>(boot_order->first_race_frame),static_cast<unsigned long long>(boot_order->movie_frame));}
                else core::diagnostic_log("BOOT2 order missing path=%s (boot waits for the whole boot subset)\n",order_path.string().c_str());
            }catch(const std::exception& e){boot_order.reset();core::diagnostic_log("BOOT2 order discarded reason=%s\n",e.what());}
        }
        try {recorder=std::make_unique<PsoRecorder>(std::filesystem::path(pso_env("CORE_LIVE_PSO_RECORD")),false,manifest.generation,adapter.vendor,adapter.device);}
        catch(const std::exception& e){core::diagnostic_log("LIVE recorder error=%s\n",e.what());}
        const auto gap_setting=pso_env("CORE_PSO_GAP_FILE","");
        const auto gap_path=gap_setting==""?pso_exe_directory()/"send_this_file_to_knuckles.txt":std::filesystem::path(gap_setting);
        try {gaps=std::make_unique<PsoRecorder>(gap_path,true,manifest.generation,adapter.vendor,adapter.device);}
        catch(const std::exception& e){core::diagnostic_log("LIVE gap_file error=%s\n",e.what());}
    }
    void save_manifest(const PsoManifest& snapshot) {
        if(manifest_path.empty() || (debug&(white_ps|draw_color)))return;
        const auto start=std::chrono::steady_clock::now();bool written=false;
        try {
            const auto bytes=encode_manifest(snapshot);
            if(boot1&boot1_lazy)written=write_pso_file_if_changed(manifest_path,bytes);
            else {write_pso_file(manifest_path,bytes);written=true;}
        }
        catch(const std::exception& e){core::diagnostic_log("LIVE manifest error=%s\n",e.what());}
        core::diagnostic_log("LIVE boot phases=manifest_write manifest_write_ms=%.6f written=%u\n",
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),unsigned(written));
    }
    void observe(const PipelineKey& k,const char* source) {
        if(!(l4b.flags&l4b_manifest) || (debug&(white_ps|draw_color)))return;
        const bool copy=std::string_view(source)=="blit";const CopyKey c{k.formats[0],k.depth_format};
        const auto id=copy?copy_id(c):pipeline_id(k);
        const auto tags=(pso1&pso1_phases)?pso_phase_mask(record_phase_id):pso_boot;
        const bool first=copy?!observations.copies.contains(c):!observations.keys.contains(k);
        if(copy){manifest.add(c,tags);observations.add(c,tags);}else {manifest.add(k,tags);observations.add(k,tags);}
        try {if(recorder)recorder->record(frame,k,id,source,tags);}
        catch(const std::exception& e){core::diagnostic_log("LIVE recorder error=%s\n",e.what());}
        const bool listed=copy?loaded_manifest.copies.contains(c):loaded_manifest.keys.contains(k);
        const auto loaded_tags=copy?loaded_manifest.phases(c):loaded_manifest.phases(k);
        if(listed && (!(pso1&pso1_phases) || (loaded_tags&tags)==tags))return;
        // Count each coverage gap once per process, independently of whether compilation succeeds.
        if(!listed && first){++counts.compilation.pso_unlisted;
            core::diagnostic_log("LIVE pso_unlisted frame=%llu key=%s id=%s source=%s\n",frame,pso_hex(k).c_str(),id.c_str(),source);}
        try {if(gaps)gaps->record(frame,k,id,source,tags);}
        catch(const std::exception& e){core::diagnostic_log("LIVE gap_file error=%s\n",e.what());}
    }
    void observe_entry(const PipelineKey& k,const char* source,Pipeline& entry) {
        const auto tags=(pso1&pso1_phases)?pso_phase_mask(record_phase_id):pso_boot;
        if((entry.observed&tags)!=tags){observe(k,source);entry.observed|=tags;}entry.encountered=true;
    }
    // translate=false: F4b already submitted this selection's translation; do not queue a second scan.
    void enqueue_phase(const PsoManifest& selected,bool translate=true) {
        std::vector<ShaderKey> missing;
        if(translate)for(const auto& k:selected.keys)for(auto key:{ShaderKey{k.vs,ShaderType::vertex,{k.vs_options}},ShaderKey{k.ps,ShaderType::pixel,{k.ps_options}}})
            if(!compiler.cached(key) && std::find(missing.begin(),missing.end(),key)==missing.end())missing.push_back(key);
        if(l4b.translate && !options.asset_root.empty() && !missing.empty())
            compiler.submit("phase-translate",false,[this,missing=std::move(missing)] {compiler.translate_missing(options.asset_root,missing,"phase");});
        for(const auto& k:selected.keys) {
            if(!pipelines.contains(k))pipelines.emplace(k,Pipeline{queue_manifest_pipeline(k,false),{},{},true});
            else if(!warm_active)compiler.promote(pipeline_id(k));
        }
        for(auto k:selected.copies) {
            if(!copy_pipelines.contains(k))copy_pipelines.emplace(k,Pipeline{queue_copy(k,false),{},{},true});
            else if(!warm_active)compiler.promote(copy_id(k));
        }
        if(warm_active)demand(selected);
    }
    // F4b: when an archive opens a course, report whether the promoted course was complete; true when it matches.
    bool calib_load(uint32_t loaded) {
        if(!calib.id)return false;
        const bool match=loaded==calib.id;
        const auto status=phase_status(calib.selection,false,false);
        core::diagnostic_log("PSO_CALIB phase=%s source=scene_request keys=%zu copies=%zu ready_at_load=%u pending=%zu failed=%zu loaded=%s match=%u lead_ms=%.3f\n",
            pso_phase_name(calib.id).c_str(),calib.selection.keys.size(),calib.selection.copies.size(),unsigned(match && !status.pending && !status.failed),
            status.pending,status.failed,pso_phase_name(loaded).c_str(),unsigned(match),
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-calib.start).count());
        calib={};return match;
    }
    bool warm_enabled() const {
        return pso_warm && (l4b.flags&l4b_manifest) && (pso1&pso1_load_enqueue) && !(debug&(white_ps|draw_color));
    }
    // PSO2: move every unfinished job of a selection (including LOADHOOK shader wrappers) out of the warm backlog.
    void demand(const PsoManifest& selected) {
        std::vector<std::string> ids;
        for(const auto& k:selected.keys) {
            const auto it=pipelines.find(k);if(it==pipelines.end() || it->second.pso || !it->second.failure.empty())continue;
            ids.push_back(pipeline_id(k));if(compiler.shared_shader_lanes)ids.push_back("shaders-"+ids.back());
        }
        for(auto k:selected.copies) {
            const auto it=copy_pipelines.find(k);if(it==copy_pipelines.end() || it->second.pso || !it->second.failure.empty())continue;
            ids.push_back(copy_id(k));
        }
        if(!ids.empty())compiler.promote_many(ids);
    }
    // BOOT2: the split applies only with the boot subset, a manifest and a valid order file. It leaves boot keys to
    // the warm queue, and the gates count an unqueued boot key as failed, so it also needs warm-up on and shared
    // shader lanes (LOADHOOK, the default): without them start_warm would not queue every boot key.
    bool boot2_everything() const {
        return boot_order && (boot2&boot2::necessary) && (pso1&pso1_boot_subset) && (l4b.flags&l4b_manifest) && !(debug&(white_ps|draw_color)) &&
            warm_enabled() && compiler.shared_shader_lanes && !(options.warp || options.deterministic) && boot2_wait_all();
    }
    BootSplit boot2_split() const {
        if(!boot_order || !(pso1&pso1_boot_subset) || !(l4b.flags&l4b_manifest) || (debug&(white_ps|draw_color)))return {};
        if(!warm_enabled() || !compiler.shared_shader_lanes || boot2_everything())return {};
        const auto listed=boot_order_filter(*boot_order,[&](const BootOrderEntry& e) {
            return e.copy?loaded_manifest.copies.contains(e.copy_key):loaded_manifest.keys.contains(e.key);
        });
        if(listed.entries.empty())return {};
        return boot_split(listed,boot2,boot2_head_config(listed.head));
    }
    void queue_order_entry(const BootOrderEntry& e,bool background) {
        if(e.copy){if(!copy_pipelines.contains(e.copy_key))copy_pipelines.emplace(e.copy_key,Pipeline{queue_copy(e.copy_key,background),{},{},true});}
        else if(!pipelines.contains(e.key))pipelines.emplace(e.key,Pipeline{queue_manifest_pipeline(e.key,background),{},{},true});
    }
    Pipeline* order_entry(const BootOrderEntry& e) {
        if(e.copy){auto it=copy_pipelines.find(e.copy_key);return it==copy_pipelines.end()?nullptr:&it->second;}
        auto it=pipelines.find(e.key);return it==pipelines.end()?nullptr:&it->second;
    }
    // BOOT2: right after boot, queue the necessary tail in first-use order (background lanes, ahead of warm work).
    void start_boot2_tail(const std::vector<BootOrderEntry>& tail,bool cancelled) {
        if(tail.empty() || cancelled || compiler.cancel_requested())return;
        for(const auto& e:tail)queue_order_entry(e,true);
        for(const auto& e:tail)if(auto* entry=order_entry(e)){entry->ordered=true;boot2_necessary.push_back(entry);}
    }
    // BOOT2: publish tail + warm progress (render thread, every 200 ms until everything settled). The boot wait counts
    // toward the same total, so the panel's percentage keeps rising from the boot wait into the background work.
    size_t boot2_waited=0;
    static bool settled(const Pipeline& p) {return p.pso || !p.failure.empty() || pso_readiness(p.future)!=PsoReadiness::pending;}
    void start_boot2_progress(bool cancelled) {
        auto& state=boot2::progress();
        boot2_tracked=boot2_necessary;
        for(auto* e:warm_keys)boot2_tracked.push_back(&e->second);
        for(auto* e:warm_copies)boot2_tracked.push_back(&e->second);
        state.necessary_total=uint32_t(boot2_necessary.size());state.necessary_done=0;
        state.total=uint32_t(boot2_waited+boot2_tracked.size());state.done=uint32_t(boot2_waited);
        state.armed=!cancelled && (boot2&boot2::movie_hold) && !boot2_necessary.empty();
        state.necessary_ready=boot2_necessary.empty();
        boot2_start=std::chrono::steady_clock::now();boot2_next_scan=boot2_start;boot2_next_log=boot2_start;
        if(!boot2_necessary.empty())compiler.necessary_phase(true);
        boot2_active=!boot2_tracked.empty() || compiler.shader_progress().second<compiler.shader_progress().first;
        core::diagnostic_log("BOOT2 background necessary_tail=%zu tracked=%zu movie_hold=%u\n",boot2_necessary.size(),boot2_tracked.size(),unsigned(state.armed.load()));
        boot2_poll(true);
    }
    void boot2_poll(bool force=false) {
        if(!boot2_active)return;
        const auto now=std::chrono::steady_clock::now();if(!force && now<boot2_next_scan)return;
        boot2_next_scan=now+std::chrono::milliseconds(200);
        auto& state=boot2::progress();
        size_t necessary=0,done=0;
        for(auto* p:boot2_necessary)necessary+=settled(*p);
        for(auto* p:boot2_tracked)done+=settled(*p);
        // The panel counts the shader translations too: they take most of a first launch.
        const auto [shaders_total,shaders_done]=compiler.shader_progress();
        if(shaders_total)state.compiling=true;
        state.necessary_done=uint32_t(necessary);
        state.total=uint32_t(boot2_waited+boot2_tracked.size()+shaders_total);state.done=uint32_t(boot2_waited+done+shaders_done);
        const double seconds=std::chrono::duration<double>(now-boot2_start).count();
        if(!boot2_necessary_logged && now>=boot2_next_log) {
            boot2_next_log=now+std::chrono::seconds(10);
            core::diagnostic_log("BOOT2 necessary_progress done=%zu/%zu tracked_done=%zu/%zu seconds=%.1f %s\n",necessary,boot2_necessary.size(),done,boot2_tracked.size(),seconds,compiler.debug_state().c_str());
        }
        if(necessary==boot2_necessary.size() && !boot2_necessary_logged) {
            boot2_necessary_logged=true;state.necessary_ready=true;compiler.necessary_phase(false);
            for(auto* p:boot2_necessary)p->ordered=false;
            core::diagnostic_log("BOOT2 necessary_ready entries=%zu seconds=%.3f\n",boot2_necessary.size(),seconds);
        }
        if(done<boot2_tracked.size() || shaders_done<shaders_total)return;
        boot2_active=false;
        core::diagnostic_log("BOOT2 background_done tracked=%zu seconds=%.3f\n",boot2_tracked.size(),seconds);
    }
    // PSO2: right after boot, queue every non-boot phase key and copy as warm-up work (render thread).
    void start_warm(bool cancelled) {
        if(!warm_enabled())return;
        if(cancelled || compiler.cancel_requested()){core::diagnostic_log("PSO_WARM skipped reason=cancelled\n");return;}
        const auto enqueue_start=std::chrono::steady_clock::now();
        const auto rest=loaded_manifest.subset(pso_phase_bits&~pso_boot);
        if(boot_order && (boot2&boot2::necessary)) {
            const auto boot_rest=loaded_manifest.subset(pso_boot);
            for(const auto& k:boot_rest.keys)if(!pipelines.contains(k))boot2_warm_first.push_back(k);
            for(auto k:boot_rest.copies)if(!copy_pipelines.contains(k))boot2_warm_first_copies.push_back(k);
        }
        const bool shared=compiler.shared_shader_lanes;
        std::vector<ShaderKey> missing;
        const auto cached=[&](const PipelineKey& k) {
            bool all=true;
            for(auto key:{ShaderKey{k.vs,ShaderType::vertex,{k.vs_options}},ShaderKey{k.ps,ShaderType::pixel,{k.ps_options}}})
                if(!compiler.cached(key)){all=false;if(std::find(missing.begin(),missing.end(),key)==missing.end())missing.push_back(key);}
            return all;
        };
        size_t keys=0,copies=0,deferred=0;
        std::vector<PipelineKey> warm_order(boot2_warm_first.begin(),boot2_warm_first.end());
        warm_order.insert(warm_order.end(),rest.keys.begin(),rest.keys.end());
        std::vector<CopyKey> warm_copy_order(boot2_warm_first_copies.begin(),boot2_warm_first_copies.end());
        warm_copy_order.insert(warm_copy_order.end(),rest.copies.begin(),rest.copies.end());
        boot2_warm_first.clear();boot2_warm_first_copies.clear();
        for(const auto& k:warm_order) {
            if(pipelines.contains(k))continue;
            // Without shared lanes a shader wrapper would run on lane 0 before the warm translation: leave the key to
            // the course-entry path (its shaders are then usually cached by the warm translation).
            if(!cached(k) && !shared){++deferred;continue;}
            auto it=pipelines.emplace(k,Pipeline{queue_manifest_pipeline(k,true,true),{},{},true}).first;
            it->second.warm=true;warm_keys.push_back(&*it);++keys;
        }
        for(auto k:warm_copy_order) {
            if(copy_pipelines.contains(k))continue;
            auto it=copy_pipelines.emplace(k,Pipeline{queue_copy(k,true,true),{},{},true}).first;
            it->second.warm=true;warm_copies.push_back(&*it);++copies;
        }
        if(!shared && l4b.translate && !options.asset_root.empty() && !missing.empty())
            compiler.submit("warm-translate",false,[this,missing] {compiler.translate_warm(options.asset_root,missing);},false,true);
        warm_start=std::chrono::steady_clock::now();
        core::diagnostic_log("PSO_WARM queued=%zu copies=%zu shaders=%zu deferred=%zu lanes=%s enqueue_ms=%.3f\n",keys,copies,missing.size(),deferred,
            shared?"shared":"lane0",std::chrono::duration<double,std::milli>(warm_start-enqueue_start).count());
        warm_total=keys+copies;warm_pending=warm_total;warm_failed=0;warm_next_scan=warm_start+std::chrono::milliseconds(200);
        warm_active=true;compiler.warm_menus(pso_phase_id==0);
        if(!warm_total)warm_poll(true);
    }
    // Harvests finished warm entries a few times per second; logs and flushes once when the backlog drains.
    void warm_poll(bool force=false) {
        if(!warm_active)return;
        const auto now=std::chrono::steady_clock::now();if(!force && now<warm_next_scan)return;
        warm_next_scan=now+std::chrono::milliseconds(200);
        const auto settled=[&](Pipeline& p) {
            if(p.pso || !p.failure.empty() || !p.warm){if(!p.failure.empty())++warm_failed;p.warm=false;return true;}
            return false;
        };
        std::erase_if(warm_keys,[&](auto* e) {
            auto& p=e->second;if(settled(p))return true;
            if(!ready(p.future))return false;
            finish_pipeline(e->first,p,true);p.warm=false;if(!p.failure.empty())++warm_failed;return true;
        });
        std::erase_if(warm_copies,[&](auto* e){return settled(e->second);}); // The per-frame copy poll harvests copies.
        warm_pending=warm_keys.size()+warm_copies.size();
        if(warm_pending)return;
        warm_active=false;
        core::diagnostic_log("PSO_WARM done=%zu seconds=%.3f failed=%zu\n",warm_total,std::chrono::duration<double>(now-warm_start).count(),warm_failed);
        periodic_flush(true);
    }
    void fake_compile() const {if(fake_compile_ms)Sleep(fake_compile_ms);}
    PsoGateStatus phase_status(const PsoManifest& selected,bool shaders=false,bool count_prepared=true) {
        PsoGateStatus status;
        const auto inspect=[&](Pipeline* entry) {
            ++status.total;
            if(!entry){++status.failed;return;}
            if(entry->pso)return;
            if(!entry->failure.empty()){++status.failed;return;}
            if(pso_readiness(entry->future)==PsoReadiness::pending){++status.pending;return;}
            try {
                entry->pso=entry->future.get();
                if(entry->pso){++pipeline_count;if(entry->precompiled)++counts.compilation.pso_precompiled;}
                else entry->failure="manifest shader missing";
            }catch(const std::exception& e){entry->failure=e.what();}
            if(!entry->failure.empty()){
                ++status.failed;core::diagnostic_log("LIVE pso_phase_failed phase=%s reason=%s\n",pso_phase_name(pso_phase_id).c_str(),entry->failure.c_str());
            }
        };
        for(const auto& k:selected.keys){auto i=pipelines.find(k);inspect(i==pipelines.end()?nullptr:&i->second);}
        for(auto k:selected.copies){auto i=copy_pipelines.find(k);inspect(i==copy_pipelines.end()?nullptr:&i->second);}
        if(count_prepared)phase_counts[pso_phase_id].prepared=status.total-status.pending-status.failed;
        if(shaders)for(const auto& [object,program]:programs)for(unsigned variant=0;variant<program.variants.size();++variant) {
            const auto& future=program.variants[variant];if(!future.valid())continue;
            const auto options=variant?13u:9u;
            const bool needed=std::any_of(selected.keys.begin(),selected.keys.end(),[&](const auto& k) {
                return program.key.type==ShaderType::vertex?(k.vs==program.key.hash && k.vs_options==options):(k.ps==program.key.hash && k.ps_options==options);
            });
            if(!needed)continue;
            ++status.total;
            if(!ready(future)){++status.pending;continue;}
            try {if(!future.get().shader)++status.failed;}catch(const std::exception&){++status.failed;}
        }
        return status;
    }
    // force (PSO2 drain): flush now, or as soon as the running flush finishes. The flush is a background job, which
    // always runs ahead of the warm backlog.
    void periodic_flush(bool force=false) {
        if(!l4b.flags)return;
        if(flush.valid() && !ready(flush)){warm_flush|=force;return;}
        force|=warm_flush;warm_flush=false;
        const auto now=std::chrono::steady_clock::now();
        if(!force && now-last_flush<std::chrono::seconds(l4b.flush_s))return;last_flush=now;
        flush=compiler.submit("psolib-flush",true,[this,snapshot=manifest] {
            if(auxiliary.valid())auxiliary.get();
            if(l4b.flags&l4b_library)pso_library.flush();if(l4b.flags&l4b_manifest)save_manifest(snapshot);
        },true);
    }
    void unknown(const char* what,uint32_t word) {
        ++counts.unknown_state_words;
        if(warnings++<16)core::diagnostic_log("LIVE unknown_state=%s word=0x%08X\n",what,word);
    }
    ComPtr<ID3D12Resource> buffer(uint64_t size,D3D12_HEAP_TYPE type,D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES heap{};heap.Type=type;
        D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;desc.Width=size;desc.Height=1;
        desc.DepthOrArraySize=desc.MipLevels=desc.SampleDesc.Count=1;desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> out;hr(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,IID_PPV_ARGS(&out)));return out;
    }
    void transition(ID3D12Resource* resource,D3D12_RESOURCE_STATES& before,D3D12_RESOURCE_STATES after) {
        if(before==after)return;
        if(log)log->note(resource,before,after);
        ++counts.targets.barriers;
        D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};list->ResourceBarrier(1,&b);before=after;
    }
    struct Allocation {ID3D12Resource* resource;std::byte* data;uint32_t offset;D3D12_GPU_VIRTUAL_ADDRESS gpu;};
    Allocation allocate(uint32_t bytes,uint32_t alignment=256) {
        require(bytes<=32u<<20,"single raw upload exceeds 32 MiB");
        for(auto& b:uploads[slot]) {
            const auto at=(b.used+alignment-1)&~(alignment-1);
            if(at<=b.capacity && bytes<=b.capacity-at){b.used=at+bytes;return {b.resource.Get(),b.data+at,at,b.resource->GetGPUVirtualAddress()+at};}
        }
        Upload b;b.capacity=std::max(16u<<20,(bytes+65535)&~65535u);
        b.resource=buffer(b.capacity,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        D3D12_RANGE empty{};hr(b.resource->Map(0,&empty,reinterpret_cast<void**>(&b.data)));uploads[slot].push_back(std::move(b));return allocate(bytes,alignment);
    }
    D3D12_GPU_VIRTUAL_ADDRESS upload(std::span<const std::byte> bytes) {
        auto a=allocate(uint32_t(std::max<size_t>(bytes.size(),256)));std::memset(a.data,0,std::max<size_t>(bytes.size(),256));
        if(!bytes.empty())std::memcpy(a.data,bytes.data(),bytes.size());return a.gpu;
    }
    uint32_t word(uint32_t at) const {return be_word(shadow,at);}
    float scalar(uint32_t at) const {return std::bit_cast<float>(word(at));}
    void record_input(uint32_t address,std::span<const std::byte> bytes) {
        counts.performance.input_bytes+=bytes.size();
        if(l4.flags&l4_inputs_arena)input_arena.put(address,bytes);else inputs[address]={bytes.begin(),bytes.end()};
    }
    void clear_inputs() {if(l4.flags&l4_inputs_arena)input_arena.clear();else inputs.clear();}
    std::span<const std::byte> input(uint32_t address,uint32_t length) const {
        if(l4.flags&l4_inputs_arena)return input_arena.input(address,length);
        for(auto i=inputs.rbegin();i!=inputs.rend();++i)if(address>=i->first && uint64_t(address)+length<=uint64_t(i->first)+i->second.size())return std::span(i->second).subspan(address-i->first,length);
        throw std::runtime_error("live recorded input missing");
    }
    std::vector<std::byte> physical(uint32_t address,uint32_t length) const {
        require(uint64_t(address)+length<=512u<<20,"live mirror read overflow");
        std::vector<std::byte> out(length);
        for(uint32_t at=0;at<length;) {
            const auto pos=address+at,part=std::min(length-at,4096-(pos&4095));auto page=pages.find(pos/4096);
            if(mirror_data) {
                require(mirror_valid[pos/4096],"live index bytes missing");
                const auto pending=mirror_pending.find(pos/4096);
                const auto* source=pending==mirror_pending.end()?mirror_data+pos:pending->second.data()+(pos&4095);
                std::memcpy(out.data()+at,source,part);
                if(l4c.check)require(page!=pages.end() && !std::memcmp(source,page->second.data()+(pos&4095),part),"L4C mapped mirror differs from pages");
            } else {require(page!=pages.end(),"live index bytes missing");std::memcpy(out.data()+at,page->second.data()+(pos&4095),part);}
            at+=part;
        }
        return out;
    }
    void erase_indices(uint32_t address,uint32_t length) {
        if(l4.flags&l4_index_map)index_ranges.erase(address,length);
        if(!(l4.flags&l4_index_map) || l4.check)std::erase_if(index_valid,[&](auto r){return uint64_t(address)+length>r.address && uint64_t(r.address)+r.length>address;});
    }
    bool index_hit(uint32_t address,uint32_t length,uint32_t width) {
        const auto old=[&]{return std::any_of(index_valid.begin(),index_valid.end(),[&](auto r){return IndexRanges::contains(r,address,length,width);});};
        if(!(l4.flags&l4_index_map))return old();
        const bool hit=index_ranges.hit(address,length,width);if(l4.check)require(hit==old(),"L4 index upload decision differs from vector");return hit;
    }
    void write_physical(uint32_t address,std::span<const std::byte> bytes) {
        invalidate_textures(physical_offset(address),uint32_t(bytes.size()),core::live::texture_revalidate_enabled());
        invalidate_resolves(physical_offset(address),uint32_t(bytes.size()));
        PhaseScope phase(phases,Phase::mirror);
        const auto first=physical_offset(address);require(bytes.size()<=(512u<<20)-first,"live mirror write overflow");
        const auto conflict=retirement.conflict(first,uint32_t(bytes.size()),next_fence);
        if(conflict>completed && conflict<next_fence){++counts.conflict_stalls;wait(conflict);completed=conflict;retirement.retire(completed);}
        if(!arena)arena=buffer(512u<<20,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST);
        transition(arena.Get(),arena_state,D3D12_RESOURCE_STATE_COPY_DEST);
        bool direct=mirror_data!=nullptr;
        if(mirror_data) {
            const auto source=mirror_sources.conflict(first,uint32_t(bytes.size()));
            if(source>completed && source<next_fence){++counts.conflict_stalls;wait(source);completed=source;mirror_sources.retire(completed);}
            direct=source!=next_fence;
            for(uint32_t at=0;at<bytes.size();) {
                const auto pos=first+at,page=pos/4096,part=std::min(uint32_t(bytes.size())-at,4096-(pos&4095));
                if(!mirror_valid[page]){if(part!=4096)std::memset(mirror_data+page*4096,0,4096);mirror_valid[page]=1;}
                if(!direct && !mirror_pending.contains(page))std::memcpy(mirror_pending[page].data(),mirror_data+page*4096,4096);
                if(auto pending=mirror_pending.find(page);pending!=mirror_pending.end())std::memcpy(pending->second.data()+(pos&4095),bytes.data()+at,part);
                at+=part;
            }
            if(direct){std::memcpy(mirror_data+first,bytes.data(),bytes.size());list->CopyBufferRegion(arena.Get(),first,mirror.Get(),first,bytes.size());mirror_sources.reference(first,uint32_t(bytes.size()),next_fence);}
        }
        if(!direct)for(size_t at=0;at<bytes.size();) {
            const auto length=uint32_t(std::min<size_t>(bytes.size()-at,32u<<20));auto a=allocate(length,4);
            std::memcpy(a.data,bytes.data()+at,length);list->CopyBufferRegion(arena.Get(),first+at,a.resource,a.offset,length);at+=length;
        }
        if(!mirror_data || l4c.check)for(uint32_t at=0;at<bytes.size();) {
            const auto pos=first+at,part=std::min(uint32_t(bytes.size())-at,4096-(pos&4095));
            std::memcpy(pages[pos/4096].data()+(pos&4095),bytes.data()+at,part);at+=part;
        }
        erase_indices(first,uint32_t(bytes.size()));
        if(mirror_data && l4c.check){auto check=physical(first,uint32_t(bytes.size()));require(std::ranges::equal(check,bytes),"L4C mirror write differs");}
    }
    explicit Impl(ID3D12Device* device,const Options& options,NativeTarget color,NativeTarget depth,PhaseClock& phases,AdapterIdentity identity):device(device),options(options),phases(phases),adapter(identity),native_color(color),native_depth(depth) {
        struct AwaitInit {std::shared_future<void>& task;bool asynchronous;~AwaitInit(){if(asynchronous && task.valid())task.wait();}} await_init{auxiliary,bool(boot1&boot1_parallel_load)};
        if(l4b.flags&l4b_manifest)load_manifests();
        if(l4d_config()&l4d_placed)texture_heaps=std::make_unique<TextureHeaps>(device);
        if(l4c.flags&l4c_mirror_upload) {
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_CUSTOM;heap.CPUPageProperty=D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;heap.MemoryPoolPreference=D3D12_MEMORY_POOL_L0;
            D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;desc.Width=512u<<20;desc.Height=1;
            desc.DepthOrArraySize=desc.MipLevels=desc.SampleDesc.Count=1;desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            auto result=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&mirror));
            if(SUCCEEDED(result)){D3D12_RANGE empty{};result=mirror->Map(0,&empty,reinterpret_cast<void**>(&mirror_data));}
            if(FAILED(result)){mirror.Reset();mirror_data=nullptr;core::diagnostic_log("LIVE l4c mirror_fallback hr=%08X\n",unsigned(result));}
            else mirror_valid.resize((512u<<20)/4096);
        }
        if(const char* value=std::getenv("CORE_LIVE_WIDE_RESOLVE");value && *value) {
            const std::string_view v=value;require(v=="0" || v=="1","CORE_LIVE_WIDE_RESOLVE must be 0 or 1");wide_resolve=v=="1";
        }
        buffer_width=options.guest_width;
        if(options.guest_width>1280)core::diagnostic_log("LIVE wide_resolve enabled=%u logical=%u\n",unsigned(wide_resolve),options.guest_width);
        if(const char* value=std::getenv("CORE_LIVE_DUMP_RESOLVES");value && *value) {
            const auto end=value+std::strlen(value);const auto [at,error]=std::from_chars(value,end,dump_resolves_frame);
            require(error==std::errc{} && at==end && dump_resolves_frame,"CORE_LIVE_DUMP_RESOLVES requires one positive frame number");
            const char* dump=std::getenv("CORE_FRAME_DUMP");const std::string_view selection=dump?dump:"";
            resolve_dump_directory=selection.empty()?"resolve-dumps":std::string(selection.substr(0,selection.find(',')));
        }
#if CORE_D3D12_AGILITY
        D3D12_FEATURE_DATA_D3D12_OPTIONS13 o13{};
        inverted=SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS13,&o13,sizeof(o13))) && o13.InvertedViewportDepthFlipsZSupported;
        D3D12_FEATURE_DATA_D3D12_OPTIONS15 o15{};
        native_fan=SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS15,&o15,sizeof(o15))) && o15.TriangleFanSupported;
        D3D12_FEATURE_DATA_D3D12_OPTIONS16 o16{};
        dynamic_bias=SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS16,&o16,sizeof(o16))) && o16.DynamicDepthBiasSupported;
#endif
        core::diagnostic_log("LIVE draw_config debug=0x%X gpu_stage_queries=%u inverted_depth=%s scale=%gx%g render=%ux%u resolution_scale=%u anisotropy=%u shadow_scale=%u\n",debug,unsigned((debug&stages)!=0),inverted?"native":"vs-flip",options.scale_x.factor(),options.scale_y.factor(),options.scale_x.extent(options.guest_width),options.scale_y.extent(720),options.resolution_scale,options.anisotropy,options.shadow_scale);
        if(debug&stages)for(auto& q:queries) {
            D3D12_QUERY_HEAP_DESC desc{};desc.Count=query_capacity;desc.Type=D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS;
            hr(device->CreateQueryHeap(&desc,IID_PPV_ARGS(&q.pipeline)));desc.Type=D3D12_QUERY_HEAP_TYPE_OCCLUSION;
            hr(device->CreateQueryHeap(&desc,IID_PPV_ARGS(&q.occlusion)));
            q.readback=buffer(query_capacity*(sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS)+sizeof(uint64_t)),D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
        }
        D3D12_ROOT_PARAMETER params[12]{};
        const uint32_t registers[]={0,1,2,2,4,4,5};
        for(unsigned i=0;i<7;++i){params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;params[i].Descriptor={registers[i],4};
            params[i].ShaderVisibility=(i==1 || i==3 || i==5)?D3D12_SHADER_VISIBILITY_PIXEL:D3D12_SHADER_VISIBILITY_VERTEX;}
        params[7].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;params[7].Descriptor={0,5};params[7].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        D3D12_DESCRIPTOR_RANGE ranges[4]{};
        for(unsigned i=0;i<4;++i){ranges[i]={i==3?D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER:D3D12_DESCRIPTOR_RANGE_TYPE_SRV,i==3?sampler_capacity:texture_capacity,0,i,0};
            params[8+i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;params[8+i].DescriptorTable={1,&ranges[i]};}
        D3D12_ROOT_SIGNATURE_DESC signature{};signature.NumParameters=12;signature.pParameters=params;signature.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ComPtr<ID3DBlob> blob,error;hr(D3D12SerializeRootSignature(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error));
        root_hash=XXH3_64bits(blob->GetBufferPointer(),blob->GetBufferSize());
        hr(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)));
        if(l4b.flags) {
            build_copy_root();
            const auto initialize=[this,bias_for_library=dynamic_bias] {
                build_rect();build_copy_shaders();if(debug&(white_ps|draw_color))build_white();
                if(l4b.flags&l4b_library) {
                    const auto hash=[](const auto& b){return XXH3_64bits(b.data(),b.size());};
                    const LibraryIdentity identity{dxc_version(),root_hash,copy_root_hash,hash(rect_gs),hash(copy_vs),hash(copy_ps),hash(copy_depth_ps),uint32_t(bias_for_library),adapter};
                    pso_library.open(this->device,std::filesystem::path(pso_env("CORE_PSO_LIBRARY","pipeline-cache/live.psolib")),identity,loaded_manifest.generation);
                }
                // A level's own small passes are ready before its first draw; the colour seed the native twin needs too.
                if(this->options.msaa_used)for(const auto format:{DXGI_FORMAT_UNKNOWN,DXGI_FORMAT_B8G8R8A8_UNORM})multi_pipelines.emplace(format,create_multi_pipeline(format));
            };
            if(boot1&boot1_parallel_load)auxiliary=std::async(std::launch::async,initialize).share();
            else auxiliary=compiler.submit("pso-auxiliary",false,initialize);
        }
        D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;heap.NumDescriptors=3*texture_capacity;heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hr(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&textures)));heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;heap.NumDescriptors=sampler_capacity;
        hr(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&samplers)));
        D3D12_DESCRIPTOR_HEAP_DESC empty_heap{};empty_heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;empty_heap.NumDescriptors=1;
        hr(device->CreateDescriptorHeap(&empty_heap,IID_PPV_ARGS(&null_rtv)));
        D3D12_RENDER_TARGET_VIEW_DESC empty_view{};empty_view.Format=DXGI_FORMAT_B8G8R8A8_UNORM;empty_view.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;
        device->CreateRenderTargetView(nullptr,&empty_view,null_rtv->GetCPUDescriptorHandleForHeapStart());
        D3D12_SAMPLER_DESC sampler{};sampler.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxLOD=D3D12_FLOAT32_MAX;sampler.MaxAnisotropy=1;sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;device->CreateSampler(&sampler,samplers->GetCPUDescriptorHandleForHeapStart());
        D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;desc.Width=desc.Height=1;desc.DepthOrArraySize=1;desc.MipLevels=desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        D3D12_HEAP_PROPERTIES properties{};properties.Type=D3D12_HEAP_TYPE_DEFAULT;
        hr(device->CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&white)));
        desc.DepthOrArraySize=6;hr(device->CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&white_array)));
        for(unsigned i=0;i<3;++i){D3D12_SHADER_RESOURCE_VIEW_DESC view{};view.Format=desc.Format;view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            if(i==0){view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;}
            if(i==1){view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;view.Texture2DArray.MipLevels=1;view.Texture2DArray.ArraySize=6;}
            if(i==2){view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURECUBE;view.TextureCube.MipLevels=1;}
            auto handle=textures->GetCPUDescriptorHandleForHeapStart();handle.ptr+=size_t(i)*texture_capacity*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            device->CreateShaderResourceView(i?white_array.Get():white.Get(),&view,handle);}
        if((boot1&boot1_parallel_load) && auxiliary.valid())auxiliary.get();
        compiler.start();
    }
    ~Impl() {
        if(mirror_data)mirror->Unmap(0,nullptr);
        compiler.stop();
        publish_pso_statistics();
        if(pso1 && !options.pso_statistics)for(uint32_t id=0;id<phase_counts.size();++id) {
            const auto& c=phase_counts[id];
            if(c.prepared || c.hit || c.miss || c.skip)core::diagnostic_log("LIVE_PSO1 phase=%s prepared=%llu hit=%llu miss=%llu skip=%llu\n",pso_phase_name(id).c_str(),c.prepared,c.hit,c.miss,c.skip);
        }
        if(l4b.flags&l4b_library)pso_library.flush();
        if(l4b.flags&l4b_manifest)save_manifest(manifest);
        uint64_t pending=0;for(const auto& [base,e]:resolved)if(e.sequence && !e.sampled)++pending;
        core::diagnostic_log("LIVE resolve_lifetime never_bound=%llu retired_never_bound=%llu pending_at_shutdown=%llu\n",never_bound_total+pending,never_bound_total,pending);
        if(options.guest_width>1280)core::diagnostic_log("LIVE wide_resolve total=%llu\n",wide_resolves);
        for(unsigned code=0;code<64;++code)if(format_histogram[code] || unknown_formats[code])
            core::diagnostic_log("LIVE texture_format format=%u binds=%llu unknown_texture_formats=%llu\n",code,format_histogram[code],unknown_formats[code]);
        for(auto [reason,count]:white_reason_counts)
            core::diagnostic_log("LIVE white_reason_total reason=%.*s count=%llu\n",int(reason.size()),reason.data(),count);
        std::vector<std::pair<std::string,Skipped>> worst(skipped.begin(),skipped.end());
        std::stable_sort(worst.begin(),worst.end(),[](const auto& a,const auto& b){return a.second.draws>b.second.draws;});
        for(size_t i=0;i<std::min<size_t>(16,worst.size());++i){const auto& [id,s]=worst[i];
            core::diagnostic_log("LIVE readiness_summary key=%s waits=%llu first_frame=%llu last_frame=%llu last_reason=%s\n",id.c_str(),s.draws,s.first,s.last,s.reason.c_str());}
        if(l4b.flags&l4b_manifest)return;
        if(debug&(white_ps|draw_color))return; // Diagnostic PS keys have no guest shader to prewarm.
        const auto* setting=std::getenv("CORE_PSO_MANIFEST");const std::filesystem::path path=setting?setting:"pipeline-cache/live.manifest";
        if(path.empty())return;
        try {
            if(path.has_parent_path())std::filesystem::create_directories(path.parent_path());auto temp=path;temp+=L".tmp";
            std::vector<PipelineKey> keys;for(const auto& [key,pso]:pipelines)keys.push_back(key);
            std::sort(keys.begin(),keys.end(),[](const auto& a,const auto& b){return std::memcmp(&a,&b,sizeof(a))<0;});
            std::ofstream file(temp,std::ios::binary|std::ios::trunc);file.exceptions(std::ios::badbit|std::ios::failbit);
            const uint32_t header[]={1,translator_version,sizeof(PipelineKey),uint32_t(keys.size())};const auto hash=XXH3_64bits(keys.data(),keys.size()*sizeof(PipelineKey));
            file.write("SFRL1PSO",8);file.write(reinterpret_cast<const char*>(header),sizeof(header));file.write(reinterpret_cast<const char*>(&hash),8);
            file.write(reinterpret_cast<const char*>(keys.data()),keys.size()*sizeof(PipelineKey));file.close();
            require(MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0,"cannot replace live PSO manifest");
        }catch(const std::exception& e){core::diagnostic_log("LIVE manifest error=%s\n",e.what());}
    }
    void white_texture() {
        if(white_uploaded)return;
        for(unsigned i=0;i<7;++i){auto a=allocate(256,512);std::memset(a.data,255,256);
            D3D12_TEXTURE_COPY_LOCATION from{},to{};from.pResource=a.resource;from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            from.PlacedFootprint.Offset=a.offset;from.PlacedFootprint.Footprint={DXGI_FORMAT_R8G8B8A8_UNORM,1,1,1,256};
            to.pResource=i?white_array.Get():white.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;to.SubresourceIndex=i?i-1:0;list->CopyTextureRegion(&to,0,0,0,&from,nullptr);}
        for(auto* resource:{white.Get(),white_array.Get()}){auto state=D3D12_RESOURCE_STATE_COPY_DEST;transition(resource,state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);}white_uploaded=true;
    }
    bool page_indexed() const {return (l4.flags&l4_page_index) || l4.check;}
    bool owner_indexed() const {return (l4.flags&l4_owner_index) || l4.check;}
    void add_texture(const FetchWords& key,TextureEntry entry) {
        entry.key=key;auto [i,inserted]=texture_cache.emplace(key,std::move(entry));
        require(inserted,"duplicate live texture cache entry");texture_index.insert(i->second,page_indexed(),owner_indexed());
    }
    void add_owner(TextureEntry& e,uint32_t owner) {
        if(e.owners.insert(owner).second && owner_indexed())texture_index.add_owner(e,owner);
    }
    void retire_texture(TextureEntry& entry) {
        if(l4.flags&l4_generation)++texture_generation;
        retired_textures.push_back({next_fence,std::move(entry.resource),entry.descriptor,entry.placement});++counts.textures.invalidations;
    }
    auto erase_texture(std::map<FetchWords,TextureEntry>::iterator i) {
        texture_index.erase(i->second,page_indexed(),owner_indexed());retire_texture(i->second);return texture_cache.erase(i);
    }
    // Bindings remember descriptors by generation; this one has to reach the hash check on its next bind.
    void mark_stale(TextureEntry& entry) {entry.stale=true;if(l4.flags&l4_generation)++texture_generation;}
    std::vector<TextureEntry*> scanned_textures(uint32_t address,uint32_t length) {
        std::vector<TextureEntry*> out;
        for(auto& [key,e]:texture_cache)if(std::any_of(e.sources.begin(),e.sources.end(),[&](auto c){return c.range.overlaps(address,length);}))out.push_back(&e);
        return out;
    }
    void invalidate_fallback_bindings() {
        // Failed reads can become available within this frame; preserve the old retry points.
        for(auto bits=std::exchange(fallback_bindings,0u);bits;bits&=bits-1)bindings[std::countr_zero(bits)].generation=0;
    }
    // keep: guest entries stay and compare a hash on their next bind instead of being decoded again.
    void invalidate_textures(uint32_t address,uint32_t length,bool keep=false) {
        PhaseScope phase(phases,Phase::invalidate);++counts.performance.invalidate_calls;
        if(!(l4.flags&l4_generation))++texture_generation;else invalidate_fallback_bindings();
        if((l4.flags&l4_page_index) || l4.check) {
            texture_index.candidates(address,length,texture_candidates);
            counts.performance.invalidate_candidates+=texture_candidates.size();
            if(texture_candidates.empty())++counts.performance.invalidate_skips;
            std::erase_if(texture_candidates,[&](auto* e){return std::none_of(e->sources.begin(),e->sources.end(),[&](auto c){return c.range.overlaps(address,length);});});
            if(l4.check)require(texture_candidates==scanned_textures(address,length),"L4 page invalidation differs from full scan");
        }
        if(l4.flags&l4_page_index) {
            for(auto* e:texture_candidates){if(keep && !e->gpu)mark_stale(*e);else erase_texture(texture_cache.find(e->key));}
        } else {
            for(auto i=texture_cache.begin();i!=texture_cache.end();) {
                if(!std::any_of(i->second.sources.begin(),i->second.sources.end(),[&](auto c){return c.range.overlaps(address,length);}))++i;
                else if(keep && !i->second.gpu){mark_stale(i->second);++i;}
                else i=erase_texture(i);
            }
        }
        // An ordered writer completion accounts for this change; only unannounced changes are races.
        if(!texture_checks.empty())std::erase_if(texture_checks,[&](auto& c){return c.range.overlaps(address,length);});
    }
    void release_textures(uint32_t owner) {
        PhaseScope phase(phases,Phase::invalidate);
        if(!(l4.flags&l4_generation))++texture_generation;else invalidate_fallback_bindings();
        const auto release=[&](auto i) {
            for(auto source:i->second.sources)if(!texture_checks.empty())std::erase_if(texture_checks,[&](auto& c){return c.range.overlaps(source.range.address,source.range.length);});
            return erase_texture(i);
        };
        if((l4.flags&l4_owner_index) || l4.check) {
            texture_index.owned(owner,texture_candidates);
            if(l4.check) {
                std::vector<TextureEntry*> old;
                for(auto& [key,e]:texture_cache)if(e.owners.contains(owner))old.push_back(&e);
                require(old==texture_candidates,"L4 owner release differs from full scan");
            }
        }
        if(l4.flags&l4_owner_index) {
            for(auto* e:texture_candidates)release(texture_cache.find(e->key));
        } else {
            for(auto i=texture_cache.begin();i!=texture_cache.end();)if(i->second.owners.contains(owner))i=release(i);else ++i;
        }
        if(texture_locks.erase(owner) && (l4.flags&l4_generation))++texture_generation;
        for(auto i=resolved.begin();i!=resolved.end();) {
            ++counts.performance.release_resolved_visits;
            if(i->second.owner==owner) {
                if(!i->second.generation){invalidate_textures(i->first,i->second.layout.guest_bytes);finish_resolve(i->second);retired_resolved.push_back({next_fence,std::move(i->second)});if(l4.flags&l4_generation)++texture_generation;i=resolved.erase(i);continue;}
                i->second.owner=0; // Physical aliases retain GPU bytes until the allocation or a writer invalidates them.
            }
            ++i;
        }
        for(auto& [key,pool]:targets)for(auto& target:pool){++counts.performance.release_target_visits;target->owners.erase(owner);} // EDRAM ownership outlives headers.
    }
    void invalidate_resolves(uint32_t address,uint32_t length) {
        PhaseScope phase(phases,Phase::invalidate);
        for(auto i=resolved.begin();i!=resolved.end();) {
            if(TextureRange{i->first,i->second.layout.guest_bytes}.overlaps(address,length)) {
                invalidate_textures(i->first,i->second.layout.guest_bytes);finish_resolve(i->second);
                retired_resolved.push_back({next_fence,std::move(i->second)});if(l4.flags&l4_generation)++texture_generation;i=resolved.erase(i);
            } else ++i;
        }
    }
    void finish_resolve(Resolved& e) {
        if(e.sequence && !e.sampled){++counts.targets.resolve_never_bound;++never_bound_total;
            if(e.written_frame==dump_resolves_frame)core::diagnostic_log("LIVE resolve_never_bound frame=%llu resolve=%llu base=%08X format=%u size=%ux%u\n",
                e.written_frame,e.sequence,e.fetch.base,e.fetch.format,e.fetch.width,e.fetch.height);}
    }
    uint64_t lifetime(uint32_t address,uint32_t length) const {
        for(const auto& [generation,r]:lifetimes)if(address>=r.address && uint64_t(address)+length<=uint64_t(r.address)+r.length)return generation;
        return 0;
    }
    uint32_t descriptor(ID3D12Resource* resource,DXGI_FORMAT format,uint32_t mapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,bool multisampled=false) {
        uint32_t index;
        if(free_texture_descriptors.empty()){require(next_texture_descriptor<texture_capacity,"live texture descriptor heap exhausted");index=next_texture_descriptor++;}
        else {index=free_texture_descriptors.back();free_texture_descriptors.pop_back();}
        D3D12_SHADER_RESOURCE_VIEW_DESC v{};v.Format=format;v.ViewDimension=multisampled?D3D12_SRV_DIMENSION_TEXTURE2DMS:D3D12_SRV_DIMENSION_TEXTURE2D;
        v.Shader4ComponentMapping=mapping;
        if(!multisampled){v.Texture2D.MipLevels=1;if(format==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT)v.Texture2D.PlaneSlice=1;}
        auto cpu=textures->GetCPUDescriptorHandleForHeapStart();cpu.ptr+=size_t(index)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        device->CreateShaderResourceView(resource,&v,cpu);++counts.targets.srv_writes;return index;
    }
    ComPtr<ID3D12DescriptorHeap> attachment(ID3D12Resource* resource,DXGI_FORMAT format,bool depth,uint32_t samples=1) {
        D3D12_DESCRIPTOR_HEAP_DESC d{};d.NumDescriptors=1;d.Type=depth?D3D12_DESCRIPTOR_HEAP_TYPE_DSV:D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        ComPtr<ID3D12DescriptorHeap> out;hr(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&out)));
        if(depth){D3D12_DEPTH_STENCIL_VIEW_DESC v{};v.Format=format;v.ViewDimension=samples>1?D3D12_DSV_DIMENSION_TEXTURE2DMS:D3D12_DSV_DIMENSION_TEXTURE2D;device->CreateDepthStencilView(resource,&v,out->GetCPUDescriptorHandleForHeapStart());}
        else device->CreateRenderTargetView(resource,nullptr,out->GetCPUDescriptorHandleForHeapStart());return out;
    }
    ComPtr<ID3D12Resource> image(uint32_t width,uint32_t height,DXGI_FORMAT format,bool depth,uint32_t samples=1) {
        require(width && height && width<=16384 && height<=16384,"scaled surface extent exceeds D3D12");
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width;d.Height=height;
        d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=samples;d.Format=depth?DXGI_FORMAT_R32G8X24_TYPELESS:format;
        d.Flags=depth?D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL:D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;ComPtr<ID3D12Resource> out;
        hr(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,depth?D3D12_RESOURCE_STATE_DEPTH_WRITE:D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&out)));return out;
    }
    // shown: a colour image that already exists to be this target's one-sample image (the device's native colour).
    std::unique_ptr<Target> make_target(uint32_t width,uint32_t height,DXGI_FORMAT format,bool is_depth,uint32_t host,const TargetView* shown=nullptr) {
        auto t=std::make_unique<Target>();t->host=host;t->resource=image(width,height,format,is_depth,host);
        t->state=is_depth?D3D12_RESOURCE_STATE_DEPTH_WRITE:D3D12_RESOURCE_STATE_RENDER_TARGET;
        t->attachment=attachment(t->resource.Get(),format,is_depth,host);
        if(host==1) {
            t->descriptor=descriptor(t->resource.Get(),is_depth?DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:format);
            if(is_depth)t->stencil_descriptor=descriptor(t->resource.Get(),DXGI_FORMAT_X32_TYPELESS_G8X24_UINT);
            return t;
        }
        auto& s=*(t->single=std::make_unique<Single>());
        if(shown){s.resource=shown->resource;s.state=shown->state;t->descriptor=shown->descriptor;return t;}
        s.owned=image(width,height,is_depth?DXGI_FORMAT_R32_FLOAT:format,false);s.resource=s.owned.Get();s.state=&s.owned_state;
        t->descriptor=descriptor(s.resource,is_depth?DXGI_FORMAT_R32_FLOAT:format);s.stale=true;
        if(is_depth) {
            s.attachment=attachment(s.resource,DXGI_FORMAT_R32_FLOAT,false);
            s.stencil=image(width,height,DXGI_FORMAT_R8_UINT,false);s.stencil_attachment=attachment(s.stencil.Get(),DXGI_FORMAT_R8_UINT,false);
            // The copy shader reads stencil from .g, where the depth resource's stencil plane view has it.
            t->stencil_descriptor=descriptor(s.stencil.Get(),DXGI_FORMAT_R8_UINT,D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0,0,0,0));
            s.depth_samples=descriptor(t->resource.Get(),DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS,D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,true);
            s.stencil_samples=descriptor(t->resource.Get(),DXGI_FORMAT_X32_TYPELESS_G8X24_UINT,D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,true);
        }
        return t;
    }
    // One full-target pass of the MSAA helper shaders; the next draw or blit sets its own state again.
    void multi_pass(ID3D12PipelineState* pso,uint32_t source,uint32_t stencil,std::span<const D3D12_CPU_DESCRIPTOR_HANDLE> rtvs,const D3D12_RESOURCE_DESC& extent) {
        const D3D12_VIEWPORT viewport{0,0,float(extent.Width),float(extent.Height),0,1};const D3D12_RECT scissor{0,0,LONG(extent.Width),LONG(extent.Height)};
        list->SetGraphicsRootSignature(copy_root.Get());list->SetPipelineState(pso);ID3D12DescriptorHeap* heaps[]={textures.Get()};list->SetDescriptorHeaps(1,heaps);tables_bound=false;
        const auto stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);auto gpu=textures->GetGPUDescriptorHandleForHeapStart();
        list->SetGraphicsRootDescriptorTable(0,{gpu.ptr+size_t(source)*stride});list->SetGraphicsRootDescriptorTable(2,{gpu.ptr+size_t(stencil)*stride});counts.targets.table_binds+=2;
        list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&scissor);list->OMSetRenderTargets(UINT(rtvs.size()),rtvs.data(),FALSE,nullptr);list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);list->DrawInstanced(3,1,0,0);
    }
    // Brings the one-sample image up to date and returns the view that reads it; the surface itself keeps its contents.
    TargetView single_view(TargetView v) {
        auto& s=*v.single;
        if(s.stale) {
            if(s.stencil) {
                auto* pso=multi_pipeline(DXGI_FORMAT_UNKNOWN);
                transition(v.resource,*v.state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);transition(s.resource,*s.state,D3D12_RESOURCE_STATE_RENDER_TARGET);transition(s.stencil.Get(),s.stencil_state,D3D12_RESOURCE_STATE_RENDER_TARGET);
                const D3D12_CPU_DESCRIPTOR_HANDLE rtvs[]={s.attachment->GetCPUDescriptorHandleForHeapStart(),s.stencil_attachment->GetCPUDescriptorHandleForHeapStart()};
                multi_pass(pso,s.depth_samples,s.stencil_samples,rtvs,s.owned->GetDesc());
            } else {
                transition(v.resource,*v.state,D3D12_RESOURCE_STATE_RESOLVE_SOURCE);transition(s.resource,*s.state,D3D12_RESOURCE_STATE_RESOLVE_DEST);
                list->ResolveSubresource(s.resource,0,v.resource,0,v.format);
            }
            s.stale=false;
        }
        v.resource=s.resource;v.state=s.state;v.single=nullptr;v.host=1;
        return v;
    }
    // Starts a multisampled surface from a one-sample image of the same extent.
    void multi_seed(ID3D12Resource* source,D3D12_RESOURCE_STATES& source_state,uint32_t source_view,Target& target,DXGI_FORMAT format) {
        auto* pso=multi_pipeline(format);if(!null_stencil_srv)null_stencil_srv=descriptor(nullptr,DXGI_FORMAT_R8_UINT);
        transition(source,source_state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);transition(target.resource.Get(),target.state,D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE rtvs[]={target.attachment->GetCPUDescriptorHandleForHeapStart()};
        multi_pass(pso,source_view,null_stencil_srv,rtvs,target.resource->GetDesc());
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC describe_multi(DXGI_FORMAT format) const {
        if(format==DXGI_FORMAT_UNKNOWN) {
            auto d=describe_copy({uint32_t(DXGI_FORMAT_R32_FLOAT),0});d.PS={multi_depth_ps.data(),multi_depth_ps.size()};
            d.NumRenderTargets=2;d.RTVFormats[1]=DXGI_FORMAT_R8_UINT;d.BlendState.IndependentBlendEnable=TRUE;d.BlendState.RenderTarget[1].RenderTargetWriteMask=15;return d;
        }
        auto d=describe_copy({uint32_t(format),0});d.PS={multi_seed_ps.data(),multi_seed_ps.size()};d.SampleDesc.Count=options.msaa_used;return d;
    }
    ComPtr<ID3D12PipelineState> create_multi_pipeline(DXGI_FORMAT format) {
        if(multi_depth_ps.empty()) {
            multi_depth_ps=builtin(R"(
Texture2DMS<float4> depth : register(t0);
Texture2DMS<uint4> stencil : register(t1);
struct Result { float z:SV_Target0;uint s:SV_Target1; };
Result ps(float4 position:SV_Position) {
    Result r;int2 at=int2(position.xy);r.z=depth.Load(at,0).r;r.s=stencil.Load(at,0).g;return r;
})",L"ps_6_0",L"ps");
            multi_seed_ps=builtin(R"(
Texture2D<float4> source : register(t0);
float4 ps(float4 position:SV_Position):SV_Target0 { return source.Load(int3(position.xy,0)); }
)",L"ps_6_0",L"ps");
        }
        const auto d=describe_multi(format);ComPtr<ID3D12PipelineState> pso;
        if(l4b.flags)return pso_library.create(device,format==DXGI_FORMAT_UNKNOWN?std::string("msaa-depth"):"msaa-seed-"+std::to_string(format)+"-"+std::to_string(options.msaa_used),d,l4b.log,l4b.test_delay_ms);
        hr(device->CreateGraphicsPipelineState(&d,IID_PPV_ARGS(&pso)));return pso;
    }
    ID3D12PipelineState* multi_pipeline(DXGI_FORMAT format) {
        if(auxiliary.valid()){await_compile(auxiliary,"pso-auxiliary",false,true);auxiliary.get();}
        else {build_copy_root();if(copy_vs.empty())build_copy_shaders();}
        auto i=multi_pipelines.find(format);
        if(i==multi_pipelines.end())i=multi_pipelines.emplace(format,create_multi_pipeline(format)).first;
        return i->second.Get();
    }
    TargetView native_twin(const TargetView& native,bool is_depth) {
        auto& t=native_multi[is_depth];
        if(!t) {
            const auto extent=native.resource->GetDesc();
            t=make_target(uint32_t(extent.Width),extent.Height,native.format,is_depth,options.msaa_used,is_depth?nullptr:&native);
        }
        if(!is_depth && native_newer){multi_seed(native.resource,*native.state,native.descriptor,*t,native.format);native_newer=false;}
        auto out=native;out.resource=t->resource.Get();out.state=&t->state;out.attachment=t->attachment->GetCPUDescriptorHandleForHeapStart();
        out.descriptor=t->descriptor;out.stencil_descriptor=t->stencil_descriptor;out.host=t->host;out.single=t->single.get();return out;
    }
    // The device's native colour catches up with its multisampled twin, which is a part of the frame's recorded work.
    void flush_native() {
        if(!native_multi[0] || !native_multi[0]->single->stale)return;
        TargetView twin{native_multi[0]->resource.Get(),&native_multi[0]->state};twin.format=DXGI_FORMAT_B8G8R8A8_UNORM;twin.single=native_multi[0]->single.get();single_view(twin);
    }
    uint32_t guest_samples(uint32_t handle,bool is_depth) {
        if(!handle)return 1;
        if(handle==(is_depth?0x71701000u:0x71700000u)){const auto mode=word(0x35CC);return mode<=2?1u<<mode:1;}
        const auto key=target_key(handle,is_depth,"draw",is_depth?4:0);return key?key->samples:1;
    }
    std::set<std::array<uint32_t,14>> surface_logs;
    std::set<std::pair<uint32_t,uint32_t>> scale_logs;
    bool shadow_mix_logged=false;
    std::pair<Scale,Scale> scaling(uint32_t width,uint32_t height) {
        if(options.shadow_scale && shadow_surface(width,height))return {Scale(options.shadow_scale),Scale(options.shadow_scale)};
        const auto sx=options.scale_x.fitted(width),sy=options.scale_y.fitted(height);
        if((sx!=options.scale_x || sy!=options.scale_y) && scale_logs.emplace(width,height).second)
            core::diagnostic_log("LIVE scale_clamped guest=%ux%u scale=%gx%g render=%ux%u limit=16384\n",width,height,sx.factor(),sy.factor(),sx.extent(width),sy.extent(height));
        return {sx,sy};
    }
    void log_surface(uint32_t handle,bool depth,const char* operation,unsigned slot,std::span<const std::byte> h,const char* reason) {
        std::array<uint32_t,14> id{};id[0]=handle;id[1]=uint32_t(depth);
        for(uint32_t at=0;at<h.size();at+=4)id[2+at/4]=be_word(h,at);
        id[3]=0; // Refcount changes do not change the surface configuration.
        if(!surface_logs.insert(id).second)return;
        const auto p=id[8],f=id[9],extent=id[11],length=id[13],base=f&4095,mode=(p>>16)&3;
        int exponent=int((f>>20)&63);if(exponent&32)exponent-=64;
        core::diagnostic_log("LIVE surface frame=%llu op=%s slot=%u handle=%08X depth=%u status=\"%s\" header_bytes=%zu type=%08X refcount=%u pitch_word=%08X pitch=%u format_word=%08X render_format=%u exponent=%d hierarchy=%08X extent=%08X size=%ux%u mode=%u samples=%u guest_format=%08X base=%u length=%u span=[%llu,%llu) raw=",
            frame,operation,slot,handle,unsigned(depth),reason,h.size(),id[2],h.empty()?0:be_word(h,4),p,p&16383,f,(f>>16)&15,exponent,id[10],extent,
            ((extent>>18)&16383)+1,((extent>>3)&32767)+1,mode,mode<3?1u<<mode:0,id[12],base,length,uint64_t(base)*5120,uint64_t(base)*5120+length);
        for(uint32_t at=0;at<h.size();at+=4)core::diagnostic_log("%08X,",be_word(h,at));
        core::diagnostic_log("\n");
    }
    std::optional<SurfaceKey> target_key(uint32_t handle,bool is_depth,const char* operation,unsigned slot) {
        std::span<const std::byte> header;
        try {
            header=input(handle,48);auto k=surface_key(header,is_depth);
            scaling(k.width,k.height);
            log_surface(handle,is_depth,operation,slot,header,"accepted");return k;
        } catch(const std::runtime_error& e) {
            ++counts.targets.unsupported_surfaces;log_surface(handle,is_depth,operation,slot,header,e.what());return {};
        }
    }
    TargetView target_view(Target& t,const SurfaceKey& k) {
        TargetView out{t.resource.Get(),&t.state,t.attachment->GetCPUDescriptorHandleForHeapStart(),surface_format(k),k.width,k.height,k.samples,t.descriptor,k.exponent};
        out.stencil_descriptor=t.stencil_descriptor;out.host=t.host;out.single=t.single.get();return out;
    }
    TargetView target(uint32_t handle,bool is_depth,const char* operation,unsigned slot) {
        if(!handle)return {};
        TargetView out;
        if(handle==(is_depth?0x71701000u:0x71700000u)) {
            auto& n=is_depth?native_depth:native_color;auto& srv=is_depth?native_depth_srv:native_color_srv;
            if(!srv)srv=descriptor(n.resource,is_depth?DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:DXGI_FORMAT_B8G8R8A8_UNORM);
            if(is_depth && !native_stencil_srv)native_stencil_srv=descriptor(n.resource,DXGI_FORMAT_X32_TYPELESS_G8X24_UINT);
            out={n.resource,n.state,n.attachment,is_depth?DXGI_FORMAT_D32_FLOAT_S8X24_UINT:DXGI_FORMAT_B8G8R8A8_UNORM,
                options.guest_width,720,1,srv,0};
            if(is_depth)out.stencil_descriptor=native_stencil_srv;
            const auto mode=word(0x35CC);out.samples=mode<=2?1u<<mode:0;
            if(options.msaa_used) {
                if(out.samples>=2)out=native_twin(out,is_depth);
                else if(!is_depth){flush_native();if(std::string_view(operation)!="resolve")native_newer=true;}
            }
        } else {
            const auto key=target_key(handle,is_depth,operation,slot);if(!key)return {};const auto& k=*key;
            const auto end=k.base+k.length/5120;auto* current=edram[k.base];
            // Depth always follows the guest's samples; colour when depth goes with it, so a depth-less pass stays at one
            // sample even though the guest marks its surface 2x. A multisampled surface stays so until its tiles change hands.
            const uint32_t host=options.msaa_used && k.samples>=2 && (is_depth || multi_bind)?options.msaa_used:1;
            const bool same=current && same_surface_storage(current->key,k) && current->owned_tiles==end-k.base;
            if(same && current->host>=host) {
                ++counts.targets.cache_hits;if(current->owners.insert(handle).second)++counts.targets.alias_binds;
            } else {
                auto* promoted=same?current:nullptr;
                // A write binding takes these tiles; an inactive resource is only pooled storage.
                for(auto i=k.base;i<end;++i)if(edram[i]){--edram[i]->owned_tiles;edram[i]=nullptr;}
                const auto format=surface_format(k);auto& pool=targets[{k.width,k.height,format,host}];current=nullptr;
                for(auto& t:pool)if(!t->owned_tiles){current=t.get();++counts.targets.cache_hits;break;}
                if(!current) {
                    const auto [sx,sy]=scaling(k.width,k.height);
                    auto t=make_target(sx.extent(k.width),sy.extent(k.height),format,is_depth,host);
                    current=t.get();pool.push_back(std::move(t));++counts.targets.created;
                }
                current->key=k;current->owners={handle};current->owned_tiles=end-k.base;
                std::fill(edram.begin()+k.base,edram.begin()+end,current);
                transition(current->resource.Get(),current->state,is_depth?D3D12_RESOURCE_STATE_DEPTH_WRITE:D3D12_RESOURCE_STATE_RENDER_TARGET);
                if(is_depth)list->ClearDepthStencilView(current->attachment->GetCPUDescriptorHandleForHeapStart(),D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL,1,0,0,nullptr);
                else {const float zero[4]{};list->ClearRenderTargetView(current->attachment->GetCPUDescriptorHandleForHeapStart(),zero,0,nullptr);}
                if(current->single)current->single->stale=true;
                if(promoted)multi_seed(promoted->resource.Get(),promoted->state,promoted->descriptor,*current,format); // Colour written before depth took part.
                // shortcut: gamma/fixed16/7e3 use host precision, implement exact packing when the logged formats occur.
                if(!is_depth && (k.format==1 || k.format==3 || k.format==4 || k.format==5 || k.format==12))unknown("EDRAM gamma/fixed16/7e3 precision",k.format);
            }
            out=target_view(*current,k);
        }
        if(out.samples==1)++counts.targets.requested_samples_1;
        else if(out.samples==2)++counts.targets.requested_samples_2;
        else if(out.samples==4)++counts.targets.requested_samples_4;
        else ++counts.targets.unknown_sample_words;
        return out;
    }
    std::vector<TargetView> read_targets(uint32_t handle,bool depth,unsigned slot) {
        if(!handle || handle==(depth?0x71701000u:0x71700000u))return {target(handle,depth,"resolve",slot)};
        const auto key=target_key(handle,depth,"resolve",slot);if(!key)return {};
        const auto& k=*key;const auto end=k.base+k.length/5120;std::vector<TargetView> out;
        for(auto first=k.base;first<end;) {
            auto* t=edram[first];auto last=first+1;while(last<end && edram[last]==t)++last;
            if(t) {
                auto view=target_view(*t,k);
                if(first!=k.base || last!=end || !same_surface_storage(t->key,k)) {
                    view.interpretation=TargetView::Interpretation{t->key,k,first,last};
                    if(reinterpret_logs.emplace(t->key,k).second)core::diagnostic_log("LIVE edram_reinterpret base=%u pitch=%u format=%u size=%ux%u source_base=%u source_pitch=%u source_format=%u source_size=%ux%u\n",
                        k.base,k.pitch,k.format,k.width,k.height,t->key.base,t->key.pitch,t->key.format,t->key.width,t->key.height);
                    if(!t->key.depth && (t->key.format==1 || t->key.format==3 || t->key.format==4 || t->key.format==5 || t->key.format==12)) {
                        ++counts.targets.unknown_resolve_recipes;unknown("EDRAM reinterpret source precision",t->key.format);
                    }
                }
                else {++counts.targets.cache_hits;if(t->owners.insert(handle).second)++counts.targets.alias_binds;}
                out.push_back(view);
            }
            first=last;
        }
        if(out.empty())out.push_back(target(handle,depth,"resolve",slot));
        return out;
    }
    void bind_targets(const char* operation,uint32_t mask) {
        multi_bind=options.msaa_used && (mask&16) && guest_samples(word(12632),true)>=2;
        for(unsigned i=0;i<5;++i)bound[i]=(mask&(1u<<i))?target(word(12616+i*4),i==4,operation,i):TargetView{};
        multi_bind=false;
    }
    // A pass's attachments have one sample count. The guest's mode is one per pass, so another mix is a guest pass this
    // renderer cannot express: the first colour decides, the rest stay out of the draw.
    void match_samples() {
        draw_samples=1;const TargetView* first=nullptr;
        for(const auto& t:bound)if(t.resource){first=&t;break;}
        if(!first)return;
        draw_samples=first->host;
        for(auto& t:bound)if(t.resource && t.host!=draw_samples) {
            if(!sample_mix_logged){sample_mix_logged=true;core::diagnostic_log("LIVE msaa_mixed_samples frame=%llu draw=%llu pass=%u attachment=%u\n",frame,counts.stages.attempted,draw_samples,t.host);}
            t={};
        }
    }
    Rect clear_clip() {
        const auto coordinate=[&](uint32_t at){const auto f=scalar(at);require(std::isfinite(f) && double(f)>=INT32_MIN && double(f)<=INT32_MAX,"invalid clear viewport");return int64_t(f);};
        const auto x=coordinate(12824),y=coordinate(12828);
        Rect r{int32_t(x),int32_t(y),int32_t(std::clamp<int64_t>(x+coordinate(12832),INT32_MIN,INT32_MAX)),int32_t(std::clamp<int64_t>(y+coordinate(12836),INT32_MIN,INT32_MAX))};
        if(word(0x2F00))r=intersect(r,{int32_t(word(12852)),int32_t(word(12856)),int32_t(word(12860)),int32_t(word(12864))});return r;
    }
    void clear(const capture::payload::Clear& c,uint64_t layout=0) {
        PhaseScope phase(phases,Phase::clear);
        require(!(c.flags&~63u) && !(uint8_t(shadow[0x2ABC])&0x30),"unsupported live clear flags/mode");
        if(!c.flags)return;
        if(c.rectangles && !c.count)return;
        require(c.count<=4096,"clear rectangle count");bind_targets("clear",(c.flags&15)|((c.flags&48)?16:0));
        bool color=false;for(unsigned i=0;i<4;++i)color|=(c.flags&(1u<<i)) && bound[i].resource;
        if((c.flags&15) && !color)return;
        // W3 wide_clear: a menu clear covers the whole wide native target (backdrop sides, their depth).
        const auto clip=(layout&ui::wide_clear)?Rect{0,0,INT32_MAX,INT32_MAX}:clear_clip();const float z=float(std::bit_cast<double>(c.depth));
        require(!(c.flags&16) || (std::isfinite(z) && z>=0 && z<=1),"invalid live clear depth");
        const float rgba[]={float((c.color>>16)&255)/255,float((c.color>>8)&255)/255,float(c.color&255)/255,float(c.color>>24)/255};
        TargetView extent;
        if(!c.rectangles) {
            const bool depth=!word(12616);const auto handle=word(depth?12632:12616);if(!handle)return;
            if(handle==(depth?0x71701000u:0x71700000u)) {
                extent.width=word(0x35BC)?word(0x35BC):1280;extent.height=word(0x35C0)?word(0x35C0):720;
            } else {
                const auto k=target_key(handle,depth,"clear-extent",depth?4:0);if(!k)return;
                extent.width=k->width;extent.height=k->height;
            }
        }
        for(unsigned i=0;i<5;++i) {
            auto& t=bound[i];if(!t.resource || !(c.flags&(i==4?48:1u<<i)))continue;
            std::vector<D3D12_RECT> rects;
            const auto [sx,sy]=scaling(t.width,t.height);
            const auto add=[&](Rect r){r=intersect(intersect(r,clip),{0,0,int32_t(t.width),int32_t(t.height)});
                if(r.left>=r.right || r.top>=r.bottom)return;
                const D3D12_RECT mapped{LONG(sx.edge(r.left)),LONG(sy.edge(r.top)),LONG(sx.edge(r.right)),LONG(sy.edge(r.bottom))};
                if(mapped.left<mapped.right && mapped.top<mapped.bottom)rects.push_back(mapped);};
            if(!c.rectangles)add({0,0,int32_t(extent.width),int32_t(extent.height)});
            else {auto bytes=input(c.rectangles,c.count*16);for(unsigned j=0;j<c.count;++j)add({int32_t(be_word(bytes,j*16)),int32_t(be_word(bytes,j*16+4)),int32_t(be_word(bytes,j*16+8)),int32_t(be_word(bytes,j*16+12))});}
            if(rects.empty())continue;
            transition(t.resource,*t.state,i==4?D3D12_RESOURCE_STATE_DEPTH_WRITE:D3D12_RESOURCE_STATE_RENDER_TARGET);
            if(i==4)list->ClearDepthStencilView(t.attachment,D3D12_CLEAR_FLAGS(((c.flags&16)?D3D12_CLEAR_FLAG_DEPTH:0)|((c.flags&32)?D3D12_CLEAR_FLAG_STENCIL:0)),z,uint8_t(c.stencil),UINT(rects.size()),rects.data());
            else list->ClearRenderTargetView(t.attachment,rgba,UINT(rects.size()),rects.data());++counts.targets.clears;
            if(t.single)t.single->stale=true;
        }
    }
    std::vector<uint8_t> builtin(const std::string& source,const wchar_t* profile,const wchar_t* entry=L"shaderMain") {
        if(!l4b.flags)return compile_hlsl(source,profile,false,entry);
        std::string identity=source;
        for(const auto* argument:{profile,entry}){identity+='\0';for(auto* c=argument;*c;++c)identity+=char(*c);}
        const auto hash=XXH3_64bits(identity.data(),identity.size());
        auto cache=std::filesystem::path(pso_env("CORE_SHADER_CACHE","shader-cache/live.cache"));
        if(!cache.empty()) {
            char name[64];std::snprintf(name,sizeof(name),"%016llx.dxil",hash);cache+=L".builtins";cache/=name;
            try {
                if(std::filesystem::exists(cache)) {
                    const auto bytes=read_pso_file(cache,16u<<20);pso_wire::Reader r{bytes};
                    require(!std::memcmp(r.take(8).data(),"SFRL4AUX",8) && r.word()==1 && r.word()==translator_version && r.wide()==dxc_version() && r.wide()==hash,"builtin identity");
                    const auto size=r.word();const auto checksum=r.wide();const auto code=r.take(size);
                    require(r.at==bytes.size() && code.size()>=32 && !std::memcmp(code.data(),"DXBC",4) && checksum==XXH3_64bits(code.data(),code.size()),"builtin checksum");
                    return {code.begin(),code.end()};
                }
            }catch(const std::exception& e){core::diagnostic_log("LIVE builtin_cache discarded reason=%s\n",e.what());}
        }
        auto code=compile_hlsl(source,profile,false,entry);
        if(!cache.empty())try {
            PsoBytes bytes{'S','F','R','L','4','A','U','X'};pso_wire::word(bytes,1);pso_wire::word(bytes,translator_version);
            pso_wire::wide(bytes,dxc_version());pso_wire::wide(bytes,hash);pso_wire::word(bytes,uint32_t(code.size()));pso_wire::wide(bytes,XXH3_64bits(code.data(),code.size()));
            bytes.insert(bytes.end(),code.begin(),code.end());write_pso_file(cache,bytes);
        }catch(const std::exception& e){core::diagnostic_log("LIVE builtin_cache error=%s\n",e.what());}
        return code;
    }
    void build_copy_root() {
        if(copy_root)return;
            D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},stencil_range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,1,0,0};D3D12_ROOT_PARAMETER p[3]{};
            p[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;p[0].DescriptorTable={1,&range};
            p[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;p[1].Constants={0,0,24};
            p[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;p[2].DescriptorTable={1,&stencil_range};
            D3D12_ROOT_SIGNATURE_DESC d{};d.NumParameters=3;d.pParameters=p;ComPtr<ID3DBlob> blob,error;
            hr(D3D12SerializeRootSignature(&d,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error));copy_root_hash=XXH3_64bits(blob->GetBufferPointer(),blob->GetBufferSize());hr(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&copy_root)));
    }
    void build_copy_shaders() {
            const std::string shader=R"(
Texture2D<float4> source : register(t0);
Texture2D<uint4> sourceStencil : register(t1);
#ifdef COPY_DEPTH
struct Result { float4 color:SV_Target0;float stencil:SV_Target1; };
#define COPY_RESULT Result
#define COPY_SEMANTIC
#else
#define COPY_RESULT float4
#define COPY_SEMANTIC : SV_Target0
#endif
cbuffer Copy : register(b0) {
    int2 delta; uint format; int exponent; uint sourceDepth; float2 sourceFactor; uint swapRB;
    uint4 fromSurface; uint4 toSurface; uint4 bounds; uint2 scale; uint reinterpretEDRAM; uint padding;
};
uint wordsPerSample(uint encoding) { return encoding==5 || encoding==7 || encoding==15?2:1; }
uint packDepth(float z,uint encoding) {
    if(encoding==0)return uint(round(saturate(z)*16777215.0));
    uint n=asuint(max(0.0,min(z,asfloat(0x3FFFFFF8u))));
    uint d=n<0x38800000u?((n&0x7FFFFFu)|0x800000u)>>min(113u-(n>>23),24u):n-0x38000000u;
    return (d+3u+((d>>3)&1u))>>3;
}
float unpackDepth(uint d,uint encoding) {
    if(encoding==0)return float(d)/16777215.0;
    return (d>>20)!=0?asfloat(((d>>20)+112u)<<23 | ((d&0xFFFFFu)<<3)):float(d)*exp2(-34.0);
}
uint2 packSurface(float4 v,uint encoding,uint stencil) {
    if((encoding&16)!=0)return uint2((packDepth(v.r,encoding&15)<<8)|stencil,0);
    if(encoding==14 || encoding==15)return asuint(v.rg);
    if(encoding==6 || encoding==7) {uint4 h=f32tof16(v);return h.rb|(h.ga<<16);}
    if(encoding==4 || encoding==5) {uint4 h=uint4(int4(round(clamp(v,-32.0,31.9990234375)*1024.0)))&65535;return h.rb|(h.ga<<16);}
    // shortcut: gamma/7e3 retain the counted host-format approximation until exact source packing is added.
    if(encoding==2 || encoding==3 || encoding==10 || encoding==12) {
        uint4 n=uint4(round(saturate(v)*float4(1023,1023,1023,3)));return uint2(n.r|(n.g<<10)|(n.b<<20)|(n.a<<30),0);
    }
    uint4 n=uint4(round(saturate(v)*255.0));return uint2(n.r|(n.g<<8)|(n.b<<16)|(n.a<<24),0);
}
float4 unpackSurface(uint2 w,uint encoding,out uint stencil) {
    stencil=0;
    if((encoding&16)!=0){stencil=w.x&255;return unpackDepth(w.x>>8,encoding&15).xxxx;}
    if(encoding==14)return float4(asfloat(w.x),0,0,1);
    if(encoding==15)return float4(asfloat(w),0,1);
    if(encoding==6 || encoding==7 || encoding==4 || encoding==5) {
        uint4 h=uint4(w.x&65535,w.x>>16,w.y&65535,w.y>>16);
        float4 v=(encoding==4 || encoding==5)?float4(int4(h<<16)>>16)/1024.0:f16tof32(h);
        return (encoding==6 || encoding==4)?float4(v.rg,0,1):v;
    }
    if(encoding==2 || encoding==3 || encoding==10 || encoding==12)return float4(w.x&1023,(w.x>>10)&1023,(w.x>>20)&1023,w.x>>30)/float4(1023,1023,1023,3);
    return float4(w.x&255,(w.x>>8)&255,(w.x>>16)&255,w.x>>24)/255.0;
}
uint loadEdramWord(uint address,uint2 subpixel) {
    uint tile=address/1280;
    if(tile<bounds.z || tile>=bounds.w)discard;
    uint local=tile-fromSurface.x,lane=address%80,row=(address%1280)/80,bpp=wordsPerSample(fromSurface.z);
    if((fromSurface.z&16)!=0)lane=(lane+40)%80;
    uint2 p=uint2((local%fromSurface.y)*(80/bpp)+lane/bpp,(local/fromSurface.y)*16+row);
    p/=uint2(fromSurface.w==4?2:1,fromSurface.w>=2?2:1);
    if(any(p>=bounds.xy))return 0;
    uint2 at;
    if(padding!=0) {
        uint2 den=uint2(reinterpretEDRAM,padding),first=p*scale/den,last=(p+1)*scale/den;
        at=min(first+uint2(float2(last-first)*float2(subpixel)/65536.0),max(last,first+1)-1);
        at=min(at,max(bounds.xy*scale/den,1)-1);
    } else at=p*scale+subpixel;
    float4 v=source.Load(int3(at,0));
    uint stencil=(fromSurface.z&16)!=0?sourceStencil.Load(int3(at,0)).g:0;
    uint2 packed=packSurface(v,fromSurface.z,stencil);return (lane%bpp)!=0?packed.y:packed.x;
}
float4 readEdram(float2 position,out uint stencil) {
    // shortcut: 64bpp uses adjacent word pairs like the pinned host-transfer path, verify against hardware alias captures when available.
    uint2 host=uint2(position),p,subpixel;
    if(padding!=0) {
        uint2 packed=asuint(sourceFactor),num=packed>>16,den=packed&65535;
        uint2 guest=((host+1)*den+num-1)/num-1,first=guest*num/den,last=(guest+1)*num/den;
        subpixel=uint2((float2(host-first)+0.5)/float2(max(last-first,1))*65536.0);
        p=uint2(int2(guest)+delta);
    } else {p=host/scale;subpixel=host%scale;}
    uint bpp=wordsPerSample(toSurface.z),x=p.x*(toSurface.w==4?2:1)*bpp,y=p.y*(toSurface.w>=2?2:1);
    uint tile=toSurface.x+(y/16)*toSurface.y+x/80,lane=x%80;
    if((toSurface.z&16)!=0)lane=(lane+40)%80;
    uint address=tile*1280+(y%16)*80+lane;
    uint2 w=uint2(loadEdramWord(address,subpixel),0);
    if(bpp==2)w.y=loadEdramWord(address+1,subpixel);
    return unpackSurface(w,toSurface.z,stencil);
}
float4 vs(uint id:SV_VertexID):SV_Position { return float4(float2((id<<1)&2,id&2)*float2(2,-2)+float2(-1,1),0,1); }
COPY_RESULT ps(float4 position:SV_Position) COPY_SEMANTIC {
    uint stencil=0;
    float4 value;
    if(reinterpretEDRAM!=0)value=readEdram(padding!=0?position.xy:position.xy+delta,stencil);
    else {float2 at;
        if(padding!=0) {
            uint2 num=fromSurface.zw>>16,den=fromSurface.zw&65535,host=uint2(position.xy);
            uint2 guest=((host+1)*den+num-1)/num-1,first=guest*num/den,last=(guest+1)*num/den;
            uint2 p=uint2(int2(guest)+delta);
            if(padding==2)at=float2(p); // Unscaled guest upload: use the same inverse as stencil inheritance.
            else {
                uint2 sourceNum=bounds.xy>>16,sourceDen=bounds.xy&65535;
                uint2 sourceFirst=p*sourceNum/sourceDen,sourceLast=(p+1)*sourceNum/sourceDen;
                float2 phase=(position.xy-float2(first))/float2(max(last-first,1));
                at=(float2(sourceFirst)+phase*float2(max(sourceLast-sourceFirst,1)))*sourceFactor;
            }
            at=clamp(at,0.0,float2(fromSurface.xy)-0.5);
        } else at=(position.xy+delta)*sourceFactor;
        value=source.Load(int3(int2(at),0));
#ifdef COPY_DEPTH
        stencil=sourceStencil.Load(int3(int2(at),0)).g;
#endif
    }
    value*=exp2(float(exponent));
    // The host 565 view has high-bit red, opposite to Xenos's low-bit red.
    if((swapRB!=0)!=(format==4))value.rb=value.br;
    if(format==4) { value.rgb=floor(saturate(value.rgb)*float3(31,63,31)+0.5)/float3(31,63,31);value.a=value.r; }
    if(sourceDepth!=0) {
        float z=value.r;
        if(format==22 || format==23){uint encoding=uint(format==23);z=unpackDepth(packDepth(z,encoding),encoding);}
        value=z.xxxx;
    }
#ifdef COPY_DEPTH
    Result result;result.color=value;result.stencil=float(stencil)/255.0;return result;
#else
    return value;
#endif
})";
            copy_vs=builtin(shader,L"vs_6_0",L"vs");copy_ps=builtin(shader,L"ps_6_0",L"ps");
            copy_depth_ps=builtin("#define COPY_DEPTH\n"+shader,L"ps_6_0",L"ps");
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC describe_copy(CopyKey k) const {
        const auto format=DXGI_FORMAT(k.format);const bool depth=k.depth!=0;
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};std::memset(&d,0,sizeof(d));d.pRootSignature=copy_root.Get();d.VS={copy_vs.data(),copy_vs.size()};d.PS={copy_ps.data(),copy_ps.size()};
            if(depth)d.PS={copy_depth_ps.data(),copy_depth_ps.size()};
            d.SampleMask=UINT_MAX;d.SampleDesc.Count=1;d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            d.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;d.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;d.RasterizerState.DepthClipEnable=TRUE;
            d.BlendState.RenderTarget[0].RenderTargetWriteMask=15;d.NumRenderTargets=1;d.RTVFormats[0]=format;
            if(depth){d.NumRenderTargets=2;d.RTVFormats[1]=DXGI_FORMAT_R8_UNORM;d.BlendState.IndependentBlendEnable=TRUE;d.BlendState.RenderTarget[1].RenderTargetWriteMask=15;}
            for(auto& b:d.BlendState.RenderTarget){b.SrcBlend=b.SrcBlendAlpha=D3D12_BLEND_ONE;b.DestBlend=b.DestBlendAlpha=D3D12_BLEND_ZERO;b.BlendOp=b.BlendOpAlpha=D3D12_BLEND_OP_ADD;b.LogicOp=D3D12_LOGIC_OP_NOOP;}
            d.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
            d.DepthStencilState.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
            d.DepthStencilState.BackFace=d.DepthStencilState.FrontFace;
        return d;
    }
    bool blit(TargetView source,ID3D12Resource* destination,D3D12_RESOURCE_STATES& state,
        D3D12_CPU_DESCRIPTOR_HANDLE rtv,DXGI_FORMAT format,Rect rect,int32_t x,int32_t y,uint32_t guest_format,int32_t exponent,Resolved* depth_destination,bool swap_rb,uint32_t destination_width,uint32_t destination_height) {
        if(!null_stencil_srv)null_stencil_srv=descriptor(nullptr,DXGI_FORMAT_R8_UINT);
        const CopyKey copy_key{uint32_t(format),uint32_t(depth_destination!=nullptr)};
        auto* pso=copy_pipeline(copy_key);
        if(!pso){++counts.compilation.blits_skipped_not_ready;++counts.compilation.pso_budget_skips;++phase_counts[record_phase_id].skip;return false;}
        if(source.single)source=single_view(source);
        transition(source.resource,*source.state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);transition(destination,state,D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto [sx,sy]=scaling(source.width,source.height);
        const auto [dx,dy]=scaling(destination_width,destination_height);
        const auto left=dx.edge(x),top=dy.edge(y),right=dx.edge(int64_t(x)+rect.right-rect.left),bottom=dy.edge(int64_t(y)+rect.bottom-rect.top);
        if(left>=right || top>=bottom)return true;
        const auto source_desc=source.resource->GetDesc();
        std::array<uint32_t,24> constants{uint32_t(sx.edge(rect.left)-left),uint32_t(sy.edge(rect.top)-top),guest_format,uint32_t(exponent),uint32_t(source.format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT),
            std::bit_cast<uint32_t>(float(source_desc.Width)/sx.extent(source.width)),std::bit_cast<uint32_t>(float(source_desc.Height)/sy.extent(source.height)),uint32_t(swap_rb)};
        const bool fractional=sx.denominator!=1 || sy.denominator!=1 || dx!=sx || dy!=sy;
        if(fractional && !source.interpretation) {
            constants[0]=uint32_t(rect.left-x);constants[1]=uint32_t(rect.top-y);
            constants[8]=uint32_t(source_desc.Width);constants[9]=source_desc.Height;
            constants[10]=(dx.numerator<<16)|dx.denominator;constants[11]=(dy.numerator<<16)|dy.denominator;
            constants[16]=(sx.numerator<<16)|sx.denominator;constants[17]=(sy.numerator<<16)|sy.denominator;
            constants[23]=source_desc.Width==source.width && source_desc.Height==source.height?2:1;
        }
        if(source.interpretation) {
            const auto& i=*source.interpretation;
            const auto [from_x,from_y]=scaling(i.source.width,i.source.height);
            const uint32_t geometry[]={i.source.base,surface_pitch_tiles(i.source),i.source.format|(i.source.depth<<4),i.source.samples,
                i.view.base,surface_pitch_tiles(i.view),i.view.format|(i.view.depth<<4),i.view.samples,
                i.source.width,i.source.height,i.first,i.last,from_x.numerator,from_y.numerator,1,0};
            std::copy(std::begin(geometry),std::end(geometry),constants.begin()+8);++counts.targets.reinterpret_copies;
            if(fractional || from_x!=sx || from_y!=sy) {
                constants[0]=uint32_t(rect.left-x);constants[1]=uint32_t(rect.top-y);
                constants[5]=(dx.numerator<<16)|dx.denominator;constants[6]=(dy.numerator<<16)|dy.denominator;
                constants[22]=from_x.denominator;constants[23]=from_y.denominator;
            }
        }
        const D3D12_VIEWPORT viewport{float(left),float(top),float(right-left),float(bottom-top),0,1};
        const D3D12_RECT scissor{LONG(left),LONG(top),LONG(right),LONG(bottom)};
        list->SetGraphicsRootSignature(copy_root.Get());list->SetPipelineState(pso);ID3D12DescriptorHeap* heaps[]={textures.Get()};list->SetDescriptorHeaps(1,heaps);tables_bound=false;
        auto gpu=textures->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=size_t(source.descriptor)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        list->SetGraphicsRootDescriptorTable(0,gpu);list->SetGraphicsRoot32BitConstants(1,UINT(constants.size()),constants.data(),0);
        counts.targets.table_binds+=2;
        D3D12_CPU_DESCRIPTOR_HANDLE rtvs[]={rtv,{}};
        if(depth_destination){transition(depth_destination->stencil.Get(),depth_destination->stencil_state,D3D12_RESOURCE_STATE_RENDER_TARGET);
            rtvs[1]=depth_destination->stencil_attachment->GetCPUDescriptorHandleForHeapStart();}
        gpu=textures->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=size_t(source.stencil_descriptor?source.stencil_descriptor:null_stencil_srv)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);list->SetGraphicsRootDescriptorTable(2,gpu);
        list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&scissor);list->OMSetRenderTargets(depth_destination?2:1,rtvs,FALSE,nullptr);list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);list->DrawInstanced(3,1,0,0);
        ++counts.targets.resolve_blits;return true;
    }
    void dump_resolve(TargetView source,uint64_t sequence,const char* role,uint32_t address,uint32_t guest_format,uint32_t pitch,bool tiled) {
        if(frame!=dump_resolves_frame)return;
        ResolveDump dump;
        // Snapshot the actual resource now; its EDRAM owner may change later in this list.
        const auto desc=source.resource->GetDesc();
        if(source.interpretation){const auto& k=source.interpretation->source;source.format=surface_format(k);source.samples=k.samples;source.width=k.width;source.height=k.height;}
        source.interpretation.reset();
        const auto previous=*source.state;
        // shortcut: PNG clamps float channels to [0,1], add HDR exports when numeric exposure inspection needs them.
        dump.preview=image(uint32_t(desc.Width),desc.Height,DXGI_FORMAT_B8G8R8A8_UNORM,false);
        dump.attachment=attachment(dump.preview.Get(),DXGI_FORMAT_B8G8R8A8_UNORM,false);
        auto state=D3D12_RESOURCE_STATE_RENDER_TARGET;
        if(!blit(source,dump.preview.Get(),state,dump.attachment->GetCPUDescriptorHandleForHeapStart(),DXGI_FORMAT_B8G8R8A8_UNORM,
            {0,0,int32_t(source.width),int32_t(source.height)},0,0,6,0,nullptr,false,source.width,source.height))return;
        --counts.targets.resolve_blits; // Diagnostic previews are not guest resolves.
        transition(source.resource,*source.state,previous);
        transition(dump.preview.Get(),state,D3D12_RESOURCE_STATE_COPY_SOURCE);
        const auto preview=dump.preview->GetDesc();device->GetCopyableFootprints(&preview,0,1,0,&dump.footprint,nullptr,nullptr,&dump.size);
        dump.readback=buffer(dump.size,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION from{},to{};from.pResource=dump.preview.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.pResource=dump.readback.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;to.PlacedFootprint=dump.footprint;
        list->CopyTextureRegion(&to,0,0,0,&from,nullptr);
        char name[256];std::snprintf(name,sizeof(name),"frame-%llu-resolve-%06llu-%s-addr-%08X-fmt-%u-dxgi-%u-%ux%u-host-%llux%u-pitch-%u-tiled-%u-samples-%u.png",
            frame,sequence,role,address,guest_format,uint32_t(source.format),source.width,source.height,desc.Width,desc.Height,pitch,unsigned(tiled),source.samples);
        dump.path=resolve_dump_directory/name;resolve_dumps[slot].push_back(std::move(dump));
    }
    void resolve(const capture::payload::Resolve& r) {
        PhaseScope phase(phases,Phase::resolve);
        const auto sequence=++resolve_sequence;
        const auto flags=r.args[1],slot=flags&7,destination=r.args[3];
        const int32_t copy_exponent=slot==4?0:int32_t(flags)>>26;
        const auto unsupported=[&](const char* reason,const TextureFetch& f=TextureFetch{}) {
            ++counts.targets.unknown_resolve_recipes;
            const auto key=std::to_string(flags)+"/"+std::to_string(f.format)+"/"+std::to_string(f.width)+"/"+std::to_string(f.height)+"/"+reason;
            if(resolve_warnings.insert(key).second) {
                core::diagnostic_log("LIVE unknown_resolve_recipe reason=%s flags=%08X source=%08X destination=%08X base=%08X format=%u size=%ux%u pitch=%u tiled=%u endian=%u integer=%u signs=%02X exponent=%d point=%08X level=%u slice=%u s92=%08X s100=%08X\n",
                reason,flags,slot<5?word(12616+slot*4):0,destination,f.base,f.format,f.width,f.height,f.pitch,unsigned(f.tiled),f.endian,unsigned(f.integer),f.signs,f.exponent,r.args[4],r.args[5],r.args[6],r.s92,r.s100);
                core::diagnostic_log("LIVE resolve_operands depth=%016llX args=",r.depth);for(auto arg:r.args)core::diagnostic_log("%08X,",arg);
                if(r.args[2]){auto rect=input(r.args[2],16);core::diagnostic_log(" rect=%d,%d,%d,%d",int32_t(be_word(rect,0)),int32_t(be_word(rect,4)),int32_t(be_word(rect,8)),int32_t(be_word(rect,12)));}
                if(slot<5 && word(12616+slot*4)!=0x71700000 && word(12616+slot*4)!=0x71701000 && word(12616+slot*4)) {
                    try {auto h=input(word(12616+slot*4),48);core::diagnostic_log(" surface=");
                        for(uint32_t at=24;at<48;at+=4)core::diagnostic_log("%08X,",be_word(h,at));}
                    catch(const std::runtime_error&){core::diagnostic_log(" surface=unavailable");}
                }
                core::diagnostic_log("\n");
            }
        };
        if(slot>=5 || !destination || (flags&~0xFC000377u) || (slot==4 && (flags&0x100)) || r.args[5] || r.args[6] || r.s100){unsupported("flags/subresource/parameters");return;}
        auto sources=read_targets(word(12616+slot*4),slot==4,slot);
        if(sources.empty() || !sources.front().resource){unsupported("unbound source");return;}
        const auto& source=sources.front();
        if(frame==dump_resolves_frame)for(size_t i=0;i<sources.size();++i) {
            const auto& s=sources[i];uint32_t base=0,format=0,pitch=0;
            if(s.interpretation){base=s.interpretation->source.base*5120;format=s.interpretation->source.format;pitch=s.interpretation->source.pitch;}
            else if(word(12616+slot*4)!=0x71700000 && word(12616+slot*4)!=0x71701000) {
                const auto h=input(word(12616+slot*4),48);base=(be_word(h,28)&4095)*5120;format=(be_word(h,28)>>16)&15;pitch=be_word(h,24)&16383;
            }
            const auto role="source-"+std::to_string(i)+"-handle-"+std::to_string(word(12616+slot*4));
            dump_resolve(s,sequence,role.c_str(),base,format,pitch,true);
        }
        uint32_t render_format=0;
        if(slot<4 && word(12616+slot*4)!=0x71700000)render_format=(be_word(input(word(12616+slot*4),48),28)>>16)&15;
        const bool approximate=render_format==1 || render_format==3 || render_format==4 || render_format==5 || render_format==12;
        if(destination==0x71702000) {
            if(r.args[2] || r.args[4] || (flags&0x300)){unsupported("front-buffer rectangle/clear");return;}
            if(approximate)unsupported("source gamma/fixed16/7e3 precision");
            const auto native_width=options.guest_width;
            // The twin's writes go first; a copy from elsewhere is then the newest thing in the device's colour.
            flush_native();
            for(auto s:sources)if(s.resource!=native_color.resource && !(native_multi[0] && s.resource==native_multi[0]->resource.Get())) {
                blit(s,native_color.resource,*native_color.state,native_color.attachment,DXGI_FORMAT_B8G8R8A8_UNORM,
                    {0,0,int32_t(std::min(s.width,native_width)),int32_t(std::min(s.height,720u))},0,0,6,copy_exponent,nullptr,false,native_width,720);
                native_newer=options.msaa_used!=0;
            }
            if(frame==dump_resolves_frame && !native_color_srv)native_color_srv=descriptor(native_color.resource,DXGI_FORMAT_B8G8R8A8_UNORM);
            dump_resolve({native_color.resource,native_color.state,native_color.attachment,DXGI_FORMAT_B8G8R8A8_UNORM,native_width,720,1,native_color_srv},
                sequence,"destination-present",destination,6,native_width,false);
            return;
        }
        const auto header=input(destination+28,24);FetchWords words;for(unsigned i=0;i<6;++i)words[i]=be_word(header,i*4);
        auto f=resolve_fetch(words);
        const bool swap_rb=(words[3]&14)!=0;
        auto layout_fetch=f;layout_fetch.integer=false;layout_fetch.signs=0;layout_fetch.exponent=0;
        const auto& layout=this->layout(layout_fetch);const auto format=resolve_format(f.format);
        if(!layout || format==DXGI_FORMAT_UNKNOWN || (slot==4)!=(f.format==22 || f.format==23)){unsupported("format/aspect/layout",f);return;}
        for(const auto& [base,image]:resolved)if(base!=f.base && TextureRange{base,image.layout.guest_bytes}.overlaps(f.base,layout->guest_bytes)) {
            const auto reason="overlapping destination base="+std::to_string(base);unsupported(reason.c_str(),f);return;
        }
        if(approximate)unsupported("source gamma/fixed16/7e3 precision",f);
        for(const auto& [owner,locks]:texture_locks)for(auto lock:locks)if(lock.overlaps(f.base,layout->guest_bytes)){unsupported("active CPU Lock",f);return;}
        if(!f.base){unsupported("null physical destination",f);return;}
        // API rectangles are pixels; MSAA expands only EDRAM addressing, never these 1x host extents.
        Rect rect{0,0,int32_t(f.width),int32_t(f.height)};
        if(r.args[2]){auto b=input(r.args[2],16);rect={int32_t(be_word(b,0)),int32_t(be_word(b,4)),int32_t(be_word(b,8)),int32_t(be_word(b,12))};}
        int32_t x=0,y=0;if(r.args[4]){auto point=input(r.args[4],8);x=int32_t(be_word(point,0));y=int32_t(be_word(point,4));}
        if(rect.left<0 || rect.top<0 || rect.right>int32_t(source.width) || rect.bottom>int32_t(source.height) || x<0 || y<0 ||
            int64_t(x)+rect.right-rect.left>f.width || int64_t(y)+rect.bottom-rect.top>f.height){unsupported("rectangle bounds",f);return;}
        if(rect.left>=rect.right || rect.top>=rect.bottom)return;
        const bool full=x==0 && y==0 && rect.right-rect.left==int32_t(f.width) && rect.bottom-rect.top==int32_t(f.height);
        // B4: a whole-screen resolve of the widened native back buffer covers the whole buffer (aspect.h).
        const auto handle=word(12616+slot*4);
        const uint32_t wide=wide_resolve && sources.size()==1 && !source.interpretation && handle==(slot==4?0x71701000u:0x71700000u) && rect.left==0 && rect.top==0
            ?wide_resolve_width(options.guest_width,buffer_width,f.width,f.height,full):0;
        if(wide) {
            if(wide>source.width){unsupported("wide resolve beyond the native target",f);return;}
            rect={0,0,int32_t(wide),int32_t(f.height)};++wide_resolves;
            if(!wide_resolve_logged){wide_resolve_logged=true;core::diagnostic_log("LIVE wide_resolve first frame=%llu base=%08X format=%u size=%ux%u wide=%u buffer=%ux%u\n",frame,f.base,f.format,f.width,f.height,wide,buffer_width,buffer_height);}
        }
        const uint32_t image_width=wide?wide:f.width;
        const auto [sx,sy]=scaling(source.width,source.height);
        const auto [dx,dy]=scaling(image_width,f.height);
        const Rect source_rect{int32_t(sx.edge(rect.left)),int32_t(sy.edge(rect.top)),int32_t(sx.edge(rect.right)),int32_t(sy.edge(rect.bottom))};
        const Rect destination_rect{int32_t(dx.edge(x)),int32_t(dy.edge(y)),int32_t(dx.edge(int64_t(x)+rect.right-rect.left)),int32_t(dy.edge(int64_t(y)+rect.bottom-rect.top))};
        auto found=resolved.find(f.base);
        const bool changed=found!=resolved.end() && (!resolve_texture_matches(found->second.fetch,f) || found->second.wide!=wide);
        const bool stale=found!=resolved.end() && found->second.generation && !lifetimes.contains(found->second.generation);
        if(changed && !stale && !full){unsupported("partial destination reinterpretation",f);return;}
        if(changed || stale) {
            invalidate_textures(f.base,found->second.layout.guest_bytes);finish_resolve(found->second);
            retired_resolved.push_back({next_fence,std::move(found->second)});if(l4.flags&l4_generation)++texture_generation;resolved.erase(found);found=resolved.end();
        }
        if(found==resolved.end()) {
            invalidate_textures(f.base,layout->guest_bytes);
            Resolved e;e.fetch=f;e.layout=*layout;e.owner=destination;e.generation=lifetime(f.base,layout->guest_bytes);e.state=D3D12_RESOURCE_STATE_RENDER_TARGET;e.wide=wide;
            e.resource=image(dx.extent(image_width),dy.extent(f.height),format,false);e.attachment=attachment(e.resource.Get(),format,false);e.descriptor=descriptor(e.resource.Get(),format);
            const float zero[4]{};list->ClearRenderTargetView(e.attachment->GetCPUDescriptorHandleForHeapStart(),zero,0,nullptr);
            if(slot==4){e.stencil=image(dx.extent(image_width),dy.extent(f.height),DXGI_FORMAT_R8_UNORM,false);e.stencil_state=D3D12_RESOURCE_STATE_RENDER_TARGET;
                e.stencil_attachment=attachment(e.stencil.Get(),DXGI_FORMAT_R8_UNORM,false);list->ClearRenderTargetView(e.stencil_attachment->GetCPUDescriptorHandleForHeapStart(),zero,0,nullptr);}
            // A partial first update inherits the guest image, including pixels outside its rectangle.
            if(!full) {
                auto inherited=words;inherited[1]=(inherited[1]&4095)|f.base;
                const auto old=texture(inherited,destination);const auto cached=texture_cache.find(inherited);
                require(old && cached!=texture_cache.end(),"partial resolve cannot inherit destination");
                auto previous_state=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                blit({cached->second.resource.Get(),&previous_state,{},layout->format,f.width,f.height,1,old,0},e.resource.Get(),e.state,
                    e.attachment->GetCPUDescriptorHandleForHeapStart(),format,{0,0,int32_t(f.width),int32_t(f.height)},0,0,f.format,0,nullptr,swap_rb,f.width,f.height);
                invalidate_textures(f.base,layout->guest_bytes);
                if(slot==4) {
                    auto previous=read_texture({f.base,layout->guest_bytes});texture_endian(previous,f.endian);
                    transition(e.stencil.Get(),e.stencil_state,D3D12_RESOURCE_STATE_COPY_DEST);
                    const auto width=dx.extent(f.width),height=dy.extent(f.height),pitch=(width+255)&~255u;
                    for(uint32_t first=0;first<height;) {
                        const auto rows=std::min(height-first,(32u<<20)/pitch);auto a=allocate(rows*pitch,512);std::memset(a.data,0,rows*pitch);
                        for(uint32_t row=0;row<rows;++row)for(uint32_t column=0;column<width;++column) {
                            const auto gx=std::min(dx.guest(column),f.width-1)+layout->origin_x,gy=std::min(dy.guest(first+row),f.height-1)+layout->origin_y;
                            const auto at=layout->tiled?tiled_offset(gx,gy,layout->pitch_blocks,4):(gy*layout->pitch_blocks+gx)*4;
                            a.data[size_t(row)*pitch+column]=previous[at];
                        }
                        D3D12_TEXTURE_COPY_LOCATION from{},to{};from.pResource=a.resource;from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                        from.PlacedFootprint.Offset=a.offset;from.PlacedFootprint.Footprint={DXGI_FORMAT_R8_UNORM,width,rows,1,pitch};
                        to.pResource=e.stencil.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;list->CopyTextureRegion(&to,0,first,0,&from,nullptr);first+=rows;
                    }
                }
            }
            found=resolved.emplace(f.base,std::move(e)).first;++texture_generation;
        }
        auto& e=found->second;
        // Retire every prior view before writing, including unchanged slot bindings and CPU uploads.
        invalidate_textures(f.base,layout->guest_bytes);finish_resolve(e);
        e.sequence=sequence;e.written_frame=frame;e.sampled=false;
        e.fetch=f;e.layout=*layout;e.owner=destination;
        const bool matching_extent=source_rect.right-source_rect.left==destination_rect.right-destination_rect.left && source_rect.bottom-source_rect.top==destination_rect.bottom-destination_rect.top;
        if(sources.size()==1 && !source.interpretation && source.format==format && slot!=4 && !copy_exponent && !swap_rb && matching_extent && source_rect.left<source_rect.right && source_rect.top<source_rect.bottom) {
            const auto plain=source.single?single_view(source):source;
            transition(plain.resource,*plain.state,D3D12_RESOURCE_STATE_COPY_SOURCE);transition(e.resource.Get(),e.state,D3D12_RESOURCE_STATE_COPY_DEST);
            D3D12_TEXTURE_COPY_LOCATION from{},to{};from.pResource=plain.resource;to.pResource=e.resource.Get();from.Type=to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_BOX box{uint32_t(source_rect.left),uint32_t(source_rect.top),0,uint32_t(source_rect.right),uint32_t(source_rect.bottom),1};
            list->CopyTextureRegion(&to,uint32_t(destination_rect.left),uint32_t(destination_rect.top),0,&from,&box);++counts.targets.resolve_copies;
        } else for(auto s:sources)blit(s,e.resource.Get(),e.state,e.attachment->GetCPUDescriptorHandleForHeapStart(),format,rect,x,y,f.format,copy_exponent,slot==4?&e:nullptr,swap_rb,image_width,f.height);
        transition(e.resource.Get(),e.state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        resolved_this_frame.insert(f.base);
        dump_resolve({e.resource.Get(),&e.state,e.attachment->GetCPUDescriptorHandleForHeapStart(),format,image_width,f.height,1,e.descriptor},
            sequence,"destination",f.base,f.format,f.pitch,f.tiled);
        if(frame==dump_resolves_frame)core::diagnostic_log("LIVE resolve_chain frame=%llu resolve=%llu draw=%llu source_handle=%08X samples=%u destination_handle=%08X base=%08X format=%u size=%ux%u host=%ux%u pitch=%u tiled=%u endian=%u rect=%d,%d,%d,%d point=%d,%d flags=%08X fetch=%08X,%08X,%08X,%08X,%08X,%08X\n",
            frame,sequence,counts.stages.attempted,word(12616+slot*4),source.samples,destination,f.base,f.format,f.width,f.height,dx.extent(image_width),dy.extent(f.height),
            f.pitch,unsigned(f.tiled),f.endian,rect.left,rect.top,rect.right,rect.bottom,x,y,flags,words[0],words[1],words[2],words[3],words[4],words[5]);
        if(flags&0x100) {
            auto cleared=source;
            if(source.interpretation || sources.size()!=1)cleared=target(word(12616+slot*4),false,"resolve-clear",slot);
            transition(cleared.resource,*cleared.state,D3D12_RESOURCE_STATE_RENDER_TARGET);float color[4]{};
            if(r.args[7]){auto b=input(r.args[7]&~15u,16);for(unsigned i=0;i<4;++i)color[i]=std::bit_cast<float>(be_word(b,i*4));}
            const D3D12_RECT clear_rect{source_rect.left,source_rect.top,source_rect.right,source_rect.bottom};
            if(clear_rect.left<clear_rect.right && clear_rect.top<clear_rect.bottom)list->ClearRenderTargetView(cleared.attachment,color,1,&clear_rect);
            if(cleared.single)cleared.single->stale=true;
        }
        if(flags&0x200) {
            auto d=target(word(12632),true,"resolve-clear",4);if(d.resource){transition(d.resource,*d.state,D3D12_RESOURCE_STATE_DEPTH_WRITE);
                const auto z=float(std::bit_cast<double>(r.depth));require(std::isfinite(z) && z>=0 && z<=1,"resolve clear depth");
                const auto clip=intersect(rect,{0,0,int32_t(d.width),int32_t(d.height)});
                const auto [depth_x,depth_y]=scaling(d.width,d.height);
                const D3D12_RECT clear_rect{LONG(depth_x.edge(clip.left)),LONG(depth_y.edge(clip.top)),LONG(depth_x.edge(clip.right)),LONG(depth_y.edge(clip.bottom))};
                if(clear_rect.left<clear_rect.right && clear_rect.top<clear_rect.bottom)list->ClearDepthStencilView(d.attachment,D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL,z,uint8_t(r.s92),1,&clear_rect);
                if(d.single)d.single->stale=true;}
        }
    }
    std::vector<std::byte> read_texture(TextureRange range) {
        require(bool(options.texture_reader),"live texture reader unavailable");
        auto bytes=options.texture_reader(range.address,range.length);require(bytes.size()==range.length,"short guest texture read");
        counts.textures.read_bytes+=bytes.size();return bytes;
    }
    const std::optional<TextureLayout>& layout(TextureFetch f) {
        const std::array<uint32_t,7> key{f.base,f.width,f.height,f.pitch,f.format|(f.signs<<8)|(uint32_t(f.integer)<<16),
            f.dimension|(uint32_t(f.tiled)<<2)|(uint32_t(f.packed)<<3)|(uint32_t(f.stacked)<<4)|(f.depth<<5),f.swizzle};
        if(auto found=layouts.find(key);found!=layouts.end())return found->second;
        return layouts.emplace(key,texture_layout(f)).first->second;
    }
    void texture_fallback(const char* reason,const FetchWords& words,int32_t fetch_slot=-1,std::string_view kind="white") {
        if(kind=="white")++counts.textures.white_substitutions;
        if(kind=="base_mip")++counts.textures.base_mip_binds;
        const auto count=++white_reason_counts[reason];
        if(count>((debug&white_reasons)?32u:1u))return;
        const auto f=texture_fetch(words);auto storage=f;storage.signs=0;storage.integer=false;storage.swizzle=0x688;
        const auto& l=layout(storage);
        core::diagnostic_log("LIVE white_reason reason=%s kind=%.*s count=%llu frame=%llu draw=%llu slot=%d format=%u address=%08X size=%ux%u depth=%u dimension=%u bytes=%u pitch=%u stride=%u tiled=%u packed=%u endian=%u swizzle=%03X mip=%08X mip_range=%u..%u signs=%02X num_format=%u exp_adjust=%d fetch=%08X,%08X,%08X,%08X,%08X,%08X\n",
            reason,int(kind.size()),kind.data(),count,frame,counts.stages.attempted,fetch_slot,f.format,f.base,f.width,f.height,f.depth,f.dimension,l?l->guest_bytes:0,
            f.pitch,l?l->pitch_blocks*l->block_bytes:0,unsigned(f.tiled),unsigned(f.packed),f.endian,f.swizzle,f.mip,f.min_mip,f.max_mip,f.signs,unsigned(f.integer),f.exponent,
            words[0],words[1],words[2],words[3],words[4],words[5]);
    }
    uint32_t texture(const FetchWords& words,uint32_t owner,Resolved** resolved_source=nullptr,const char** fallback_reason=nullptr) {
        if(resolved_source)*resolved_source=nullptr;
        const auto f=texture_fetch(words);
        if(fallback_reason)*fallback_reason=nullptr;
        const auto rejected=[&](const char* reason){if(fallback_reason)*fallback_reason=reason;else texture_fallback(reason,words);return 0u;};
        if(debug&white_tex)return rejected("debug_white_tex");
        // SFR uses invalid-texture type 0 for ordinary HUD/menu atlases as well as resolves.
        if(f.type!=0 && f.type!=2)return rejected("fetch_type");
        if(!f.base)return rejected("missing_base");
        if(f.base==f.mip && f.min_mip && !(f.packed && std::min(f.width,f.height)<=16)) {
            ++counts.textures.mip_fallbacks;return rejected("mip_only");
        }
        ++format_histogram[f.format];
        if(f.dimension!=1 || f.stacked || f.depth!=1){++counts.textures.unsupported_dimensions;
            return rejected("dimension");}
        for(unsigned i=0;i<4;++i)if(((f.swizzle>>(3*i))&7)>5)return rejected("swizzle");
        auto resolved_image=resolved.find(f.base);
        if(resolved_image!=resolved.end() && resolved_image->second.generation && !lifetimes.contains(resolved_image->second.generation)) {
            invalidate_resolves(f.base,resolved_image->second.layout.guest_bytes);resolved_image=resolved.end();
        }
        // GPU versions take precedence over guest uploads, regardless of sampler/view cache keys.
        if(resolved_image!=resolved.end()) {
            auto& r=resolved_image->second;
            if(!resolve_texture_matches(r.fetch,f)){unknown("resolved texture interpretation",words[3]);return rejected("resolve_interpretation");}
            // shortcut: GPU resolves contain one level, add mip production if a resolved chain is observed.
            if((f.mip || (f.packed && std::min(f.width,f.height)<=16)) && (f.min_mip || f.max_mip) && std::max(f.width,f.height)>1){++counts.textures.mip_fallbacks;
                if(fallback_reason)*fallback_reason="base_mip";else texture_fallback("base_mip",words,-1,"base_mip");}
            transition(r.resource.Get(),r.state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            if(auto cached=texture_cache.find(words);cached!=texture_cache.end() && !cached->second.gpu) {
                erase_texture(cached);
            }
            if(resolved_source)*resolved_source=&r;
            if(auto cached=texture_cache.find(words);cached!=texture_cache.end()) {
                add_owner(cached->second,owner);++counts.textures.cache_hits;return cached->second.descriptor;
            }
            TextureEntry e;e.gpu=true;e.resource=r.resource;e.sources.push_back({{f.base,r.layout.guest_bytes},0});e.format=f.format;e.owners.insert(owner);
            e.descriptor=descriptor(e.resource.Get(),resolve_format(f.format),format_mapping(f.format,f.swizzle));
            const auto result=e.descriptor;add_texture(words,std::move(e));++counts.textures.cache_hits;return result;
        }
        if(auto i=texture_cache.find(words);i!=texture_cache.end()) {
            auto& e=i->second;add_owner(e,owner);
            const bool movie=!e.gpu && (f.format==2 || f.format==12) && e.checked_frame!=frame;
            const bool remapped=!e.gpu && e.mapping_serial!=texture_mapping_serial;
            const bool stale=e.stale;
            if(!movie && !remapped && !stale){++counts.textures.cache_hits;return e.descriptor;}
            e.checked_frame=frame;e.mapping_serial=texture_mapping_serial;
            try {bool unchanged=true;for(auto source:e.sources){auto bytes=read_texture(source.range);unchanged&=XXH3_64bits(bytes.data(),bytes.size())==source.hash;}
                if(stale)++(unchanged?counts.texture_work.tex_stale_kept:counts.texture_work.tex_stale_changed);
                if(unchanged){e.stale=false;++counts.textures.cache_hits;return e.descriptor;}}
            catch(const TextureReadUnavailable& error){++counts.textures.read_failures;
                if(texture_warnings.insert(words).second)core::diagnostic_log("LIVE texture_read_failed base=%08X error=%s\n",f.base,error.what());
                if(remapped || stale)erase_texture(i); // As a full invalidation would: the next bind reads it again.
                return rejected("refresh_read_unavailable");}
            // Movie planes are rewritten without Lock; validate R8 content once per guest frame.
            erase_texture(i);if(movie)++counts.textures.movie_refreshes;
        }
        const char* reason=nullptr;std::optional<std::vector<TextureMip>> levels;
        {TextureWorkScope timer(counts.texture_work.ph_tex_layout_ms);levels=texture_mips(f,&reason);}
        if(!levels){++counts.textures.unknown_formats;++unknown_formats[f.format];return rejected(reason);}
        for(const auto& mip:*levels) {
            for(const auto& [base,image]:resolved)if(mip.range.overlaps(base,image.layout.guest_bytes)) {
                unknown("resolved texture offset alias",f.base);return rejected("resolve_offset_alias");
            }
            for(const auto& [header,locks]:texture_locks)for(auto r:locks)if(r.overlaps(mip.range.address,mip.range.length)){++counts.textures.locked_reads;return rejected("active_lock");}
        }
        std::vector<std::vector<std::byte>> sources;
        try {for(const auto& mip:*levels)sources.push_back(read_texture(mip.range));}
        catch(const TextureReadUnavailable& error){++counts.textures.read_failures;
            if(texture_warnings.insert(words).second)core::diagnostic_log("LIVE texture_read_failed base=%08X error=%s\n",f.base,error.what());return rejected("upload_read_unavailable");}
        TextureEntry entry;entry.checked_frame=frame;entry.mapping_serial=texture_mapping_serial;entry.format=f.format;entry.owners.insert(owner);
        for(size_t level=0;level<levels->size();++level)entry.sources.push_back({(*levels)[level].range,XXH3_64bits(sources[level].data(),sources[level].size())});
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=f.width;d.Height=f.height;
        d.DepthOrArraySize=d.SampleDesc.Count=1;d.MipLevels=UINT16(levels->size());d.Format=levels->front().layout.format;
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        {
            TextureWorkScope timer(counts.texture_work.ph_tex_create_ms);
            if(texture_heaps && texture_heaps->create(d,entry.resource,entry.placement)) {
                ++counts.texture_work.tex_placed;
                D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_ALIASING;barrier.Aliasing.pResourceAfter=entry.resource.Get();
                list->ResourceBarrier(1,&barrier);++counts.targets.barriers;
            } else {
                if(texture_heaps)++counts.texture_work.tex_committed_fallback;
                hr(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&entry.resource)));
            }
        }
        struct DecodeRegion {uint32_t level,pitch,first,rows;std::span<std::byte> bytes;};
        std::vector<DecodeRegion> regions;
        const bool asynchronous=texture_jobs.enabled(),direct=(l4d_config()&l4d_decode)!=0;
        for(uint32_t level=0;level<levels->size();++level) {
            const auto& layout=(*levels)[level].layout;std::vector<std::byte> pixels;
            if(!direct && !asynchronous){TextureWorkScope timer(counts.texture_work.ph_tex_decode_ms);pixels=texture_pixels(sources[level],layout,f.endian);}
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT rows{};UINT64 row_bytes{};
            device->GetCopyableFootprints(&d,level,1,0,&footprint,&rows,&row_bytes,nullptr);
            require(row_bytes==texture_row_bytes(layout) && rows==(layout.decode_bc?layout.height:layout.rows) &&
                (direct || asynchronous || row_bytes*rows==pixels.size()) && footprint.Footprint.RowPitch && footprint.Footprint.RowPitch<=32u<<20,"texture upload footprint mismatch");
            const auto edge=layout.block_edge==4 && !layout.decode_bc?4u:1u;
            for(uint32_t first=0;first<rows;) {
                const auto count=std::min(rows-first,(32u<<20)/footprint.Footprint.RowPitch),size=count*footprint.Footprint.RowPitch;
                Allocation a{};
                {TextureWorkScope timer(counts.texture_work.ph_tex_copy_ms);a=allocate(size,D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);}
                // Upload bytes are consumed at ExecuteCommandLists, after finish_textures drains every job.
                if(asynchronous)regions.push_back({level,footprint.Footprint.RowPitch,first,count,{a.data,size}});
                else if(direct) {
                    TextureWorkScope timer(counts.texture_work.ph_tex_decode_ms);
                    texture_decode(sources[level],layout,f.endian,{a.data,size},footprint.Footprint.RowPitch,first,count);
                } else {
                    TextureWorkScope timer(counts.texture_work.ph_tex_copy_ms);std::memset(a.data,0,size);
                    for(unsigned y=0;y<count;++y)std::memcpy(a.data+size_t(y)*footprint.Footprint.RowPitch,pixels.data()+(first+y)*size_t(row_bytes),size_t(row_bytes));
                }
                TextureWorkScope timer(counts.texture_work.ph_tex_copy_ms);
                D3D12_TEXTURE_COPY_LOCATION from{},to{};from.pResource=a.resource;from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;from.PlacedFootprint=footprint;from.PlacedFootprint.Offset=a.offset;
                from.PlacedFootprint.Footprint.Height=count*edge;
                to.pResource=entry.resource.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;to.SubresourceIndex=level;list->CopyTextureRegion(&to,0,first*edge,0,&from,nullptr);first+=count;
            }
        }
        auto state=D3D12_RESOURCE_STATE_COPY_DEST;transition(entry.resource.Get(),state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if(free_texture_descriptors.empty()){require(next_texture_descriptor<texture_capacity,"live texture descriptor heap exhausted");entry.descriptor=next_texture_descriptor++;}
        else {entry.descriptor=free_texture_descriptors.back();free_texture_descriptors.pop_back();}
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};view.Format=d.Format;view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=d.MipLevels;view.Shader4ComponentMapping=format_mapping(f.format,f.swizzle);
        auto handle=textures->GetCPUDescriptorHandleForHeapStart();handle.ptr+=size_t(entry.descriptor)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        device->CreateShaderResourceView(entry.resource.Get(),&view,handle);
        ++counts.targets.srv_writes;
        if(options.texture_diagnostics)texture_checks.insert(texture_checks.end(),entry.sources.begin(),entry.sources.end());
        ++counts.textures.uploads;++counts.texture_work.tex_new;
        for(const auto& source:sources)counts.texture_work.tex_new_bytes+=source.size();
        if(asynchronous)texture_jobs.enqueue([sources=std::move(sources),levels=std::move(*levels),regions=std::move(regions),endian=f.endian,direct] {
            uint32_t decoded_level=UINT32_MAX;std::vector<std::byte> pixels;
            for(const auto& r:regions) {
                const auto& layout=levels[r.level].layout;
                if(direct)texture_decode(sources[r.level],layout,endian,r.bytes,r.pitch,r.first,r.rows);
                else {
                    if(decoded_level!=r.level){pixels=texture_pixels(sources[r.level],layout,endian);decoded_level=r.level;}
                    const auto row_bytes=texture_row_bytes(layout);
                    require(pixels.size()==size_t(row_bytes)*(layout.decode_bc?layout.height:layout.rows),"texture upload decode extent");
                    std::memset(r.bytes.data(),0,r.bytes.size());
                    for(uint32_t y=0;y<r.rows;++y)std::memcpy(r.bytes.data()+size_t(y)*r.pitch,pixels.data()+size_t(r.first+y)*row_bytes,row_bytes);
                }
            }
        });
        const auto descriptor=entry.descriptor;add_texture(words,std::move(entry));return descriptor;
    }
    uint32_t sampler(const FetchWords& words,uint32_t anisotropy=0) {
        auto d=texture_sampler(words,anisotropy);std::array<uint32_t,13> key{};static_assert(sizeof(key)==sizeof(d));std::memcpy(key.data(),&d,sizeof(d));
        if((words[5]&3)>1 || ((words[3]>>25)&7)>5 || ((words[3]>>19)&3)>1 || ((words[3]>>21)&3)>1 || ((words[3]>>23)&3)>2){++counts.textures.sampler_fallbacks;
            texture_fallback("sampler_approximation",words,-1,"sampler");}
        if(auto i=sampler_cache.find(key);i!=sampler_cache.end())return i->second;
        if(sampler_cache.size()+1>=sampler_capacity){++counts.textures.sampler_fallbacks;texture_fallback("sampler_capacity",words,-1,"sampler");return 0;}
        const uint32_t index=uint32_t(sampler_cache.size()+1);auto handle=samplers->GetCPUDescriptorHandleForHeapStart();handle.ptr+=index*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        device->CreateSampler(&d,handle);++counts.targets.sampler_writes;sampler_cache.emplace(key,index);return index;
    }
    D3D12_BLEND factor(uint32_t f,bool alpha) {
        if((f==14 || f==15) && !alpha)unknown("RGB constant alpha",f);
        else if(f==16 && alpha)unknown("alpha saturate",f);
        else if(f!=0 && f!=1 && (f<4 || f>16))unknown("blend factor",f);
        return pso_factor(f,alpha);
    }
    D3D12_BLEND_OP operation(uint32_t op) {
        if(op!=0 && op!=1 && op!=4)unknown("factored/reserved blend op",op);
        return pso_operation(op);
    }
    std::pair<int32_t,float> bias(uint32_t topology) const {
        if(!(word(10548)&2) || !word(12632))return {};
        auto sx=options.scale_x.factor(),sy=options.scale_y.factor();
        for(const auto& t:bound)if(t.resource){sx=std::min(sx,options.scale_x.fitted(t.width).factor());sy=std::min(sy,options.scale_y.fitted(t.height).factor());}
        // A shadow target rasterizes at its own scale, which may exceed Render Size.
        if(options.shadow_scale)for(const auto& t:bound)if(t.resource && shadow_surface(t.width,t.height))sx=sy=float(options.shadow_scale);
        // Scale the slope by the larger axis, continuously for fractional scales; constant bias stays in depth ULPs.
        return depth_bias(word(10568),topology,{scalar(10832),scalar(10836),scalar(10840),scalar(10844)},std::max(sx,sy));
    }

    PipelineKey key(const Compiled& vs,const Compiled& ps,uint32_t topology,bool restart,uint32_t width) {
        PipelineKey k{};k.vs=vs.key.hash;k.ps=ps.key.hash;k.vs_options=vs.key.options.bits;k.ps_options=ps.key.options.bits;
        k.samples=draw_samples;k.topology=topology;k.strip_cut=restart?(width==4?2:1):0;k.depth=word(10548);k.stencil_masks=word(10496)&0xFFFF00;
        k.raster=word(10568);k.depth_format=uint32_t(bound[4].format);
        if(!(k.raster&3) && (k.depth&0x81)==0x81 && (word(10492)&0xFFFFFF)!=(word(10496)&0xFFFFFF))unknown("two-sided stencil masks",word(10492));
        if((k.raster&3)==1 && (k.depth&0x80))k.stencil_masks=word(10492)&0xFFFF00;
        k.blend_flags=(word(10556)>>4)&1;
        const uint32_t offsets[]={0x2938,0x2958,0x295C,0x2960};
        for(unsigned i=0;i<4;++i){k.blend[i]=word(offsets[i]);k.formats[i]=uint32_t(bound[i].format);k.write_mask[i]=word(12036+i*4)&15;
            if(k.blend[i]!=0x10001)k.blend_flags|=16u<<i;
            if(k.blend[i]&0xE000E000u)unknown("blend padding",k.blend[i]);}
        for(unsigned i=0;i<4;++i)if(!std::isfinite(scalar(10832+4*i)))unknown("depth bias",word(10832+4*i));
        const auto [offset,slope]=bias(topology);k.bias={std::bit_cast<uint32_t>(slope),uint32_t(offset),0,0};
        if(dynamic_bias)k.bias={};
        if(topology!=3){k.raster&=~0x7FFu;k.depth&=0xFFFFFu;}
        if(topology==3 && (k.raster&3)==3){k.depth=0;k.write_mask={};} // Both faces culled: issue without attachment writes.
        if(topology==3 && ((k.raster>>3)&3)==1 && (((k.raster>>5)&7)==0 || ((k.raster>>8)&7)==0))unknown("polygon point fill",k.raster);
        if((k.raster&0x1803)==0x1800 && (word(10832)!=word(10840) || word(10836)!=word(10844)))unknown("two-sided depth bias",k.raster);
        if(debug&(white_ps|draw_color)){k.ps=0;k.ps_options=0;}
        k.debug_override(debug);k.sanitize();
        // CORE_TRANSPARENCY_AA: keep output alpha and clip; mode 2 skips RT0 blends, mode 3 only additive ones.
        if(options.transparency_aa && k.samples>1 && k.formats[0] && alpha_function(word(10556),debug)!=7) {
            ++transparency_alpha_tested;transparency_blended+=rt0_blends(k);transparency_additive+=rt0_additive(k);
            k.blend_flags=transparency_aa_coverage(k,options.transparency_aa)?k.blend_flags|1:k.blend_flags&~1u;
            transparency_a2c+=k.blend_flags&1;
        }
        return k;
    }
    void build_white() {
                if(white_shader.empty())white_shader=builtin(
                    "cbuffer Shared : register(b2, space4) { float alphaRef : packoffset(c19.y); uint alphaFunc : packoffset(c20.x); float4 drawColor : packoffset(c21.x); };"
                    "float4 shaderMain() : SV_Target0 { bool pass=alphaFunc==0?false:alphaFunc==1?1.0<alphaRef:alphaFunc==2?1.0==alphaRef:"
                    "alphaFunc==3?1.0<=alphaRef:alphaFunc==4?1.0>alphaRef:alphaFunc==5?1.0!=alphaRef:alphaFunc==6?1.0>=alphaRef:true;"
                    "clip(pass?1.0:-1.0); return drawColor; }",L"ps_6_0");
    }
    template<class T> bool await_compile(const std::shared_future<T>& future,const std::string& id,bool pso,bool force_wait=false,bool poll=false) {
        if(ready(future))return true;
        require(future.valid(),"live compilation was never queued");
        if(pso)compiler.promote(id);
        if(poll)return false;
        if(l4b.skip && !force_wait && budget.remaining_ms<=0)return false;
        not_ready(id,pso);const auto start=std::chrono::steady_clock::now();
        bool done=true;
        if(l4b.skip && !force_wait)done=future.wait_for(std::chrono::duration<double,std::milli>(budget.remaining_ms))==std::future_status::ready;
        else future.wait();
        const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        counts.targets.readiness_wait_ms+=ms;
        if(l4b.flags) {
            budget.charge(ms);counts.compile_waits.push_back({pso?(id.starts_with("copy-")?"blit":"pso"):"shader",id,ms});
            if(ms>1 && (++stall_logs<=64 || stall_logs%50==0))core::diagnostic_log("LIVE pso_stall frame=%llu key=%s wait_ms=%.6f policy=%s\n",frame,id.c_str(),ms,l4b.skip?"skip":"wait");
        }
        return done;
    }
    ID3D12PipelineState* finish_pipeline(const PipelineKey& k,Pipeline& p,bool poll=false) {
        if(!p.pso && p.failure.empty()) {
            PhaseScope phase(phases,Phase::shaders);
            if(!await_compile(p.future,pipeline_id(k),true,false,poll))return nullptr;
            try {p.pso=p.future.get();if(p.pso){++pipeline_count;if(p.precompiled)++counts.compilation.pso_precompiled;}else p.failure="manifest shader missing";}
            catch(const std::exception& e){hr(device->GetDeviceRemovedReason());p.failure=e.what();if(pso_warnings++<16)core::diagnostic_log("LIVE pso_failed key=%s reason=%s\n",pipeline_id(k).c_str(),p.failure.c_str());}
        }
        return p.pso.Get();
    }
    ComPtr<ID3D12PipelineState> create_pipeline(const PipelineKey& k,D3D12_GRAPHICS_PIPELINE_STATE_DESC d,
        const std::shared_ptr<const TranslatedShader>& vs,const std::shared_ptr<const TranslatedShader>& ps) {
        if(auxiliary.valid())auxiliary.get();
        d.VS={vs->dxil.data(),vs->dxil.size()};d.PS={ps->dxil.data(),ps->dxil.size()};
        if(debug&(white_ps|draw_color)){if(white_shader.empty())build_white();d.PS={white_shader.data(),white_shader.size()};}
        if(k.topology==4){if(rect_gs.empty())build_rect();d.GS={rect_gs.data(),rect_gs.size()};}
        if(l4b.flags)return pso_library.create(device,pso_hex(k),d,l4b.log,l4b.test_delay_ms);
        ComPtr<ID3D12PipelineState> pso;hr(device->CreateGraphicsPipelineState(&d,IID_PPV_ARGS(&pso)));return pso;
    }
    std::shared_future<ComPtr<ID3D12PipelineState>> queue_pipeline(const PipelineKey& k,
        std::shared_ptr<const TranslatedShader> vs,std::shared_ptr<const TranslatedShader> ps,bool background,bool warm=false) {
        return compiler.submit(pipeline_id(k),true,[this,k,d=describe(k,root.Get(),dynamic_bias),vs=std::move(vs),ps=std::move(ps)] {fake_compile();return create_pipeline(k,d,vs,ps);},background,warm);
    }
    std::shared_future<ComPtr<ID3D12PipelineState>> queue_manifest_pipeline(const PipelineKey& k,bool background=true,bool warm=false) {
        auto vs=compiler.cached({k.vs,ShaderType::vertex,{k.vs_options}}),ps=compiler.cached({k.ps,ShaderType::pixel,{k.ps_options}});
        if(vs && ps)return queue_pipeline(k,std::move(vs),std::move(ps),background,warm);
        auto promise=std::make_shared<std::promise<ComPtr<ID3D12PipelineState>>>();auto future=promise->get_future().share();
        // Off: a shader-lane job ordered behind the translate job. LOADHOOK: a PSO-lane job that translates what it needs.
        const bool shared=compiler.shared_shader_lanes;
        compiler.submit(shared?"shaders-"+pipeline_id(k):pipeline_id(k),shared,[this,k,d=describe(k,root.Get(),dynamic_bias),promise,background,shared,warm] {
            try {
                const ShaderKey vs_key{k.vs,ShaderType::vertex,{k.vs_options}},ps_key{k.ps,ShaderType::pixel,{k.ps_options}};
                auto vs=shared?compiler.ensure(options.asset_root,vs_key):compiler.cached(vs_key),ps=shared?compiler.ensure(options.asset_root,ps_key):compiler.cached(ps_key);
                if(!vs || !ps) {
                    ++manifest_missing;core::diagnostic_log("LIVE manifest_shader_missing key=%s\n",pso_hex(k).c_str());promise->set_value({});compiler.missing_pipeline();return;
                }
                compiler.submit(pipeline_id(k),true,[this,k,d,vs,ps,promise] {
                    try {fake_compile();promise->set_value(create_pipeline(k,d,vs,ps));}catch(...){promise->set_exception(std::current_exception());}
                },background,warm);
            }catch(...){promise->set_exception(std::current_exception());compiler.missing_pipeline();}
        },false,warm);
        return future;
    }
    ID3D12PipelineState* pipeline(const PipelineKey& k,const Compiled& vs,const Compiled& ps) {
        if(auto found=pipelines.find(k);found!=pipelines.end()) {
            ++phase_counts[record_phase_id].hit;
            auto& p=found->second;observe_entry(k,"draw",p);
            // PSO2: a drawn warm key whose LOADHOOK shader wrapper still waits in the warm backlog moves ahead too.
            if(p.warm && compiler.shared_shader_lanes && !p.pso && p.failure.empty() && !ready(p.future))compiler.promote("shaders-"+pipeline_id(k));
            auto* result=finish_pipeline(k,p);
            if(p.failure!="manifest shader missing")return result;
            ++counts.pso_misses;++phase_counts[record_phase_id].miss;p=Pipeline{queue_pipeline(k,vs.shader,ps.shader,false),{},{},false,true,p.observed};return finish_pipeline(k,p);
        }
        PhaseScope phase(phases,Phase::shaders);++counts.pso_misses;++phase_counts[record_phase_id].miss;
        observe(k,"draw");
        // Preserve round-1 diagnostics; descriptor construction itself is pure.
        if((k.raster&3)==3)unknown("cull both",k.raster);
        for(unsigned i=0;i<4;++i){const auto w=k.blend_flags&(16u<<i)?k.blend[i]:0x10001u;
            factor(w&31,false);factor((w>>8)&31,false);operation((w>>5)&7);
            factor((w>>16)&31,true);factor((w>>24)&31,true);operation((w>>21)&7);}
        auto future=queue_pipeline(k,vs.shader,ps.shader,false);
        auto [it,inserted]=pipelines.emplace(k,Pipeline{std::move(future),{},{},false,true,pso_phase_mask(record_phase_id)});return finish_pipeline(k,it->second);
    }
    static std::string copy_id(CopyKey k) {return "copy-"+std::to_string(k.format)+"-"+std::to_string(k.depth);}
    std::shared_future<ComPtr<ID3D12PipelineState>> queue_copy(CopyKey k,bool background,bool warm=false) {
        return compiler.submit(copy_id(k),true,[this,k] {
            auxiliary.get();const auto d=describe_copy(k);fake_compile();
            return pso_library.create(device,copy_id(k),d,l4b.log,l4b.test_delay_ms);
        },background,warm);
    }
    ID3D12PipelineState* copy_pipeline(CopyKey k) {
        auto it=copy_pipelines.find(k);
        if(it==copy_pipelines.end()) {
            ++phase_counts[record_phase_id].miss;
            observe(copy_log_key(k),"blit");
            if(l4b.flags&l4b_async_blit)it=copy_pipelines.emplace(k,Pipeline{queue_copy(k,false),{},{},false,true}).first;
            else {
                if(auxiliary.valid()){await_compile(auxiliary,"pso-auxiliary",false,true);auxiliary.get();}
                else {build_copy_root();if(copy_vs.empty())build_copy_shaders();}
                const auto d=describe_copy(k);ComPtr<ID3D12PipelineState> pso;
                if(l4b.flags)pso=pso_library.create(device,copy_id(k),d,l4b.log,l4b.test_delay_ms);
                else hr(device->CreateGraphicsPipelineState(&d,IID_PPV_ARGS(&pso)));
                it=copy_pipelines.emplace(k,Pipeline{{},pso,{},false,true}).first;if(l4b.flags)++pipeline_count;
            }
        } else ++phase_counts[record_phase_id].hit;
        auto& p=it->second;
        observe_entry(copy_log_key(k),"blit",p);
        if(!p.failure.empty())throw std::runtime_error(p.failure);
        if(!p.pso) {
            if(!await_compile(p.future,copy_id(k),true,!(l4b.flags&l4b_async_blit)))return nullptr;
            p.pso=p.future.get();if(l4b.flags)++pipeline_count;if(p.precompiled)++counts.compilation.pso_precompiled;
        }
        return p.pso.Get();
    }
    void build_rect() {
        // Three corners become a strip after VS, without a CPU vertex scan.
        std::string source="struct V { float4 p:SV_Position; float clip:SV_ClipDistance;";
        for(unsigned i=0;i<18;++i)source+="float4 a"+std::to_string(i)+":"+(i<16?"TEXCOORD":"COLOR")+std::to_string(i<16?i:i-16)+";";
        source+="}; [maxvertexcount(4)] void shaderMain(triangle V v[3], inout TriangleStream<V> outStream) { V d=v[2];d.p=v[1].p+v[2].p-v[0].p;d.clip=v[1].clip+v[2].clip-v[0].clip;";
        for(unsigned i=0;i<18;++i){auto a="a"+std::to_string(i);source+="d."+a+"=v[1]."+a+"+v[2]."+a+"-v[0]."+a+";";}
        source+="outStream.Append(v[0]);outStream.Append(v[1]);outStream.Append(v[2]);outStream.Append(d);}";
        rect_gs=builtin(source,L"gs_6_0");
    }
    StateLog* log=nullptr;                          // S5B-P2
    bool capture=false;std::vector<DrawConstants> draw_constants;std::byte* last_constants=nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS constants(const Reflection& reflection,bool pixel) {
        auto allocation=allocate(4096);const auto base=pixel?6016:1920;last_constants=allocation.data;
        for(auto r:reflection.floats){require(r.first<=256 && r.count<=256-r.first,"live reflected float range");
            for(uint32_t i=r.first*4;i<(r.first+r.count)*4;++i){auto n=word(base+4*i);std::memcpy(allocation.data+4*i,&n,4);}}
        return allocation.gpu;
    }
    D3D12_GPU_VIRTUAL_ADDRESS loops(const Reflection& reflection,bool pixel) {
        std::array<std::array<int32_t,4>,16> values{};
        for(auto r:reflection.integers)for(uint32_t i=r.first;i<r.first+r.count;++i){const auto local=pixel?i-16:i;require(local<16,"live reflected loop range");const auto packed=word((pixel?10208:10144)+local*4);values[local]=unpack_loop(packed);}
        return upload(std::as_bytes(std::span(values)));
    }
    D3D12_GPU_VIRTUAL_ADDRESS shared(const Reflection& reflection,bool pixel,bool flip,float width,float height) {
        std::array<std::byte,768> bytes{};
        auto put=[&](size_t at,auto value){std::memcpy(bytes.data()+at,&value,sizeof(value));};
        const auto bind_start=phases.enabled?std::chrono::steady_clock::time_point{}:std::chrono::steady_clock::now();
        for(auto slot:reflection.textures) {
            require(slot<32 && (pixel?slot<16:slot>=16),"live texture reflection stage/slot");
            const auto local=pixel?slot:slot-16;
            FetchWords fetch{};for(unsigned i=0;i<6;++i)fetch[i]=word(0x480+24*slot+4*i);
            if(slot>=26){++counts.textures.unsupported_dimensions;texture_fallback("fetch_slot",fetch,int32_t(slot));continue;}
            auto& b=bindings[slot];const auto owner=word(12720+4*slot);const auto f=texture_fetch(fetch);
            if(!binding_current(b,fetch,owner,texture_generation,frame,f.format)) {
                ++counts.performance.binding_misses;
                b.texture=texture(fetch,owner,&b.resolved,&b.fallback);b.sampler=sampler(fetch,b.texture && !b.resolved?options.anisotropy:0);b.words=fetch;b.owner=owner;b.generation=texture_generation;b.frame=frame;
                if(l4.flags&l4_generation){if(b.texture)fallback_bindings&=~(1u<<slot);else fallback_bindings|=1u<<slot;}
            } else {
                if(l4.check) {
                    const auto cached=texture_cache.find(b.words);
                    const bool matches=cached!=texture_cache.end() && cached->second.descriptor==b.texture;
                    if(b.texture)require(matches,"L4 binding descriptor no longer cached");
                    else if(!matches)++counts.performance.binding_fallback_mismatches;
                    if(b.resolved){auto i=resolved.find(f.base);require(i!=resolved.end() && &i->second==b.resolved,"L4 stale resolved binding");}
                }
                ++counts.textures.cache_hits;++format_histogram[f.format];++counts.targets.binding_hits;
            }
            if(b.fallback)texture_fallback(b.fallback,fetch,int32_t(slot),b.texture?"base_mip":"white");
            if(b.texture) {
                if(b.resolved){++counts.targets.resolve_texture_binds;b.resolved->sampled=true;}
                else {++counts.targets.guest_texture_binds;
                    if(resolved.contains(f.base) || resolved_this_frame.contains(f.base)) {
                        if(++counts.targets.resolve_guest_binds<=16)core::diagnostic_log("LIVE resolve_guest_bind frame=%llu draw=%llu slot=%u base=%08X\n",frame,counts.stages.attempted,slot,f.base);
                    }}
            }
            if(frame==dump_resolves_frame)core::diagnostic_log("LIVE resolve_bind frame=%llu draw=%llu slot=%u base=%08X format=%u size=%ux%u pitch=%u tiled=%u descriptor=%u origin=%s resolve=%llu fetch=%08X,%08X,%08X,%08X,%08X,%08X\n",
                frame,counts.stages.attempted,slot,f.base,f.format,f.width,f.height,f.pitch,unsigned(f.tiled),b.texture,
                b.texture?(b.resolved?"resolve":"guest"):"fallback",b.resolved?b.resolved->sequence:0,fetch[0],fetch[1],fetch[2],fetch[3],fetch[4],fetch[5]);
            put(local*4,b.texture);put(192+local*4,b.sampler);
            put(352+local*16,float(f.width));put(356+local*16,float(f.height));put(360+local*16,std::ldexp(1.0f,f.exponent));put(364+local*16,float(f.swizzle));
        }
        for(auto slot:reflection.samplers) {
            require(slot<32 && (pixel?slot<16:slot>=16),"live sampler reflection stage/slot");
            FetchWords fetch{};for(unsigned i=0;i<6;++i)fetch[i]=word(0x480+24*slot+4*i);
            if(slot>=26){++counts.textures.sampler_fallbacks;texture_fallback("sampler_fetch_slot",fetch,int32_t(slot),"sampler");continue;}
            if(std::find(reflection.textures.begin(),reflection.textures.end(),slot)==reflection.textures.end())put(192+(pixel?slot:slot-16)*4,sampler(fetch));
        }
        if(!phases.enabled)counts.targets.texture_bind_ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-bind_start).count();
        uint32_t booleans=0;
        for(auto r:reflection.booleans)for(uint32_t i=r.first;i<r.first+r.count;++i){require(i<16,"live bool range");booleans|=word(pixel?10128:10112)&(1u<<i);}
        put(256,shader_booleans(booleans,pixel));put(280,1.0f/width);put(284,-1.0f/height);put(308,scalar(10500));
        if(pixel) {
            put(320,alpha_function(word(10556),debug));
            for(unsigned i=0;i<4;++i)put(608+i*4,std::ldexp(1.0f,bound[i].exponent));
            if(debug&(white_ps|draw_color)) {
                const auto hash=XXH3_64bits(&counts.stages.attempted,sizeof(counts.stages.attempted));
                for(unsigned i=0;i<3;++i)put(336+4*i,debug&draw_color?float(64+((hash>>(8*i))&127))/255.0f:1.0f);
                put(348,1.0f);
            }
        } else {
            put(320,(word(10572)&63)==0?2.0f/width:0.0f);put(324,(word(10572)&63)==0?-2.0f/height:0.0f);put(328,uint32_t(flip));
            put(332,word(10572));put(336,-1.0f-2.0f*scalar(12824)/width);put(340,1.0f+2.0f*scalar(12828)/height);
        }
        return upload(bytes);
    }
    void fetches(const Compiled& vs,const Draw& draw,D3D12_GPU_VIRTUAL_ADDRESS& heap,std::vector<FetchConstants>& out) {
        const auto& reflection=vs.shader->reflection;
        out.clear();out.reserve(reflection.vertex_fetches.size());
        uint32_t up_base=0,up_cursor=0;Allocation up_allocation{};
        if(draw.up_draw){auto raw=input(draw.up,draw.count*draw.stride);uint64_t size=(raw.size()+3)&~size_t(3);
            for(auto f:reflection.vertex_fetches)if(f.slot!=95)size+=word(1156+8*f.slot)&0x03FFFFFCu;
            require(size<=32u<<20,"UP and palette upload exceeds bound");up_allocation=allocate(uint32_t(size),4);
            std::memset(up_allocation.data,0,(raw.size()+3)&~size_t(3));std::memcpy(up_allocation.data,raw.data(),raw.size());heap=up_allocation.resource->GetGPUVirtualAddress();up_base=up_allocation.offset;up_cursor=uint32_t((raw.size()+3)&~size_t(3));}
        else if(reflection.vertex_fetches.empty()){heap=upload({});}
        else {require(arena.Get()!=nullptr,"live draw has no physical mirror");transition(arena.Get(),arena_state,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);heap=arena->GetGPUVirtualAddress();}
        const auto declaration=word(11992);auto elements=declaration?input(declaration+52,be_word(input(declaration,28),24)*12):std::span<const std::byte>{};

        for(auto f:reflection.vertex_fetches) {
            require(f.slot<96,"live vfetch slot");FetchConstants d{};const auto w0=word(1152+8*f.slot),w1=word(1156+8*f.slot);
            d.base=physical_offset(w0&0x1FFFFFFCu);d.bytes=w1&0x03FFFFFCu;d.stride=f.stride_words*4;d.offset=uint32_t(f.offset_words*4);
            d.format=f.format;d.signed_format=f.signed_format;d.integer=f.integer;d.endian=w1&3;d.exponent_adjust=f.exponent_adjust;
            if(!d.format){auto semantic=vs.elements.find(f.instruction);require(semantic!=vs.elements.end(),"live placeholder lacks container semantic");
                size_t at=0;
                for(;at<elements.size();at+=12)if(uint8_t(elements[at+9])==semantic->second.first && uint8_t(elements[at+10])==semantic->second.second)break;
                require(at<elements.size(),"live declaration missing shader semantic");
                const auto stream=(uint32_t(elements[at])<<8)|uint32_t(elements[at+1]);require(stream<16,"live declaration stream");
                d.offset=(uint32_t(elements[at+2])<<8)|uint32_t(elements[at+3]);declaration_format(d,be_word(elements,at+4));d.stride=uint8_t(shadow[12704+stream])*4;
                const auto usage=semantic->second.first;
                if((d.format==25 || d.format==26 || d.format==31 || d.format==32) && (usage==1 || usage==3 || usage==5 || usage==6 || usage==7))d.endian^=3;
            }
            if(draw.up_draw && f.slot==95){d.base=up_base;d.bytes=draw.count*draw.stride;d.stride=draw.stride;}
            else {retirement.reference(d.base,d.bytes,next_fence);
                if(draw.up_draw && d.bytes){auto raw=physical(d.base,d.bytes);std::memcpy(up_allocation.data+up_cursor,raw.data(),raw.size());d.base=up_base+up_cursor;up_cursor+=d.bytes;}}
            out.push_back(d);
        }
    }
    void declaration_format(FetchConstants& d,uint32_t type) {
        if(!sfr::shaders::declaration_format(d,type))unknown("declaration format",type);
    }
    // W3: a recorded draw/clear value is a layout word only in a wide frame (16:9 and older taps never use it).
    uint64_t layout_word(uint64_t value) {
        if(!value)return 0;
        if(options.guest_width<=1280 || ui::logical_of(value)!=float(options.guest_width) || (value&~ui::layout_bits)) {
            if(!layout_warned){layout_warned=true;core::diagnostic_log("LIVE layout_ignored value=0x%016llX guest_width=%u\n",(unsigned long long)value,options.guest_width);}
            return 0;
        }
        return value;
    }
    bool layout_warned=false;
    photo::audit::Fullscreen audit_vertices(const Draw& draw,const Compiled* vs,const photo::Shader& shader,const float* bank,photo::audit::Sample* sample=nullptr) {
        using photo::audit::Fullscreen;
        if(!vs || draw.indexed || !draw.count){if(sample)sample->vertex_status="unavailable: indexed/empty/uncompiled";return Fullscreen::unknown;}
        if(!(word(10572)&63) && (!(scalar(12832)>0) || !(scalar(12836)>0))) {
            if(sample)sample->vertex_status="unavailable: invalid pixel viewport";return Fullscreen::unknown;
        }
        // shortcut: decode declared float positions only; shader deformations need VS output capture, not guessed bounds.
        for(const auto& f:vs->shader->reflection.vertex_fetches) {
            const auto semantic=vs->elements.find(f.instruction);
            if(semantic==vs->elements.end() || semantic->second.second!=0 || (semantic->second.first!=0 && semantic->second.first!=9))continue;
            if(f.slot>=96 || f.offset_words<0)continue;
            FetchConstants d{};d.offset=uint32_t(f.offset_words)*4;d.format=f.format;d.stride=f.stride_words*4;
            d.endian=word(1156+8*f.slot)&3;
            if(!d.format) {
                const auto declaration=word(11992);if(!declaration)continue;
                const auto count=be_word(input(declaration,28),24);if(count>64)continue;
                const auto elements=input(declaration+52,count*12);bool found=false;
                for(size_t at=0;at<elements.size();at+=12)if(uint8_t(elements[at+9])==semantic->second.first && uint8_t(elements[at+10])==0) {
                    const auto stream=(uint32_t(elements[at])<<8)|uint32_t(elements[at+1]);if(stream>=16)break;
                    d.offset=(uint32_t(elements[at+2])<<8)|uint32_t(elements[at+3]);
                    if(!sfr::shaders::declaration_format(d,be_word(elements,at+4)))break;
                    d.stride=uint8_t(shadow[12704+stream])*4;found=true;break;
                }
                if(!found)continue;
            }
            const unsigned components=d.format==38?4:d.format==57?3:d.format==37?2:d.format==36?1:0;
            if(!components || f.exponent_adjust)continue;
            const bool up=draw.up_draw && f.slot==95;if(up)d.stride=draw.stride;
            if(!d.stride || d.stride%4 || d.offset%4)continue;
            const uint64_t length=uint64_t(draw.start+uint64_t(draw.count)-1)*d.stride+d.offset+4*components;
            if(length>(up?uint64_t(draw.count)*draw.stride:word(1156+8*f.slot)&0x03FFFFFCu) || length>0x100000)continue;
            std::vector<std::byte> owned;
            if(!up)owned=physical(physical_offset(word(1152+8*f.slot)&0x1FFFFFFCu),uint32_t(length));
            const std::span<const std::byte> bytes=up?input(draw.up,uint32_t(length)):std::span<const std::byte>(owned);
            std::array<double,4> low{},high{};low.fill(INFINITY);high.fill(-INFINITY);
            std::array<double,3> nlow{},nhigh{};nlow.fill(INFINITY);nhigh.fill(-INFINITY);bool ndc=true;
            const bool transform=shader.mvp.count==4 && !shader.bones.count && !shader.fetched_bones;
            const auto m=transform?interp::load(bank,shader.mvp.reg,4):interp::ident();
            for(uint32_t i=0;i<draw.count;++i) {
                const auto v=photo::audit::position(bytes,size_t(draw.start+i)*d.stride+d.offset,components,d.endian);
                std::array<double,4> clip{};
                for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)clip[r]+=m[r][c]*v[c];
                if(!(word(10572)&63) && scalar(12832)>0 && scalar(12836)>0) {
                    clip[0]=2*(clip[0]-scalar(12824))/scalar(12832)-clip[3];
                    clip[1]=clip[3]-2*(clip[1]-scalar(12828))/scalar(12836);
                }
                for(unsigned c=0;c<4;++c){if(!std::isfinite(clip[c])){if(sample)sample->vertex_status="unavailable: nonfinite position";return Fullscreen::unknown;}
                    low[c]=std::min(low[c],clip[c]);high[c]=std::max(high[c],clip[c]);}
                if(clip[3]<1e-8)ndc=false;
                else for(unsigned c=0;c<3;++c){nlow[c]=std::min(nlow[c],clip[c]/clip[3]);nhigh[c]=std::max(nhigh[c],clip[c]/clip[3]);}
            }
            if(sample) {
                sample->clip_bbox=photo::audit::numbers(low)+" / "+photo::audit::numbers(high);
                sample->w_range=photo::audit::numbers(std::array{low[3],high[3]});
                if(ndc)sample->ndc_bbox=photo::audit::numbers(nlow)+" / "+photo::audit::numbers(nhigh);
                sample->vertex_space=!(word(10572)&63)?"pixel-space candidate":transform?"MVP-projected candidate":"input-space only; clip transform unknown";
                sample->vertex_status="estimated from "+std::to_string(draw.count)+" declared POSITION vertices; no VS execution";
                if(!transform && (word(10572)&63)){sample->clip_bbox.clear();sample->ndc_bbox.clear();}
            }
            return ndc && (transform || !(word(10572)&63))?photo::audit::fullscreen(nlow,nhigh):Fullscreen::unknown;
        }
        if(sample)sample->vertex_status="unavailable: no supported declared float POSITION fetch";
        return Fullscreen::unknown;
    }
    __declspec(noinline) void audit_draw(const Draw& draw,uint64_t layout) {
        using namespace photo::audit;
        const bool on=photo->enabled && (photo->manual || photo->index);
        const auto offset=photo->manual?photo->current:on?photo->offsets[photo->index-1]:photo::Offset{};
        if(!photo->manual && (!on || offset.unchanged())){submit_draw(draw,layout);return;}
        const auto scene=photo->projection;const auto before=counts.stages;
        const auto submitted=counts.draws_submitted;const auto moved=photo->moved,hidden=photo->hidden;
        float bank[1024],ps_bank[1024];
        for(uint32_t i=0;i<1024;++i){bank[i]=scalar(interp::vs_base+4*i);ps_bank[i]=scalar(interp::ps_base+4*i);}
        submit_draw(draw,layout);
        if(offset.unchanged() && photo->hidden==hidden)return; // At reset only hidden draws are evidence; the world should not move.
        const auto vi=photo->shaders.find(word(12872)),pi=photo->shaders.find(word(12868));
        const photo::Shader empty{};const auto& v=vi==photo->shaders.end()?empty:vi->second;const auto& p=pi==photo->shaders.end()?empty:pi->second;
        const auto compiled=[&](uint32_t object,unsigned variant)->const Compiled* {
            const auto it=programs.find(object);if(it==programs.end())return nullptr;
            const auto& future=it->second.variants[variant];
            if(!future.valid() || future.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return nullptr;
            try{return &future.get();}catch(...){return nullptr;}
        };
        const auto* vs=compiled(word(12872),0);const auto* ps=compiled(word(12868),alpha_function(word(10556),debug)!=7?1:0);
        const std::span<const sfr::shaders::ConstantRange> none;
        auto sample=photo::audit_sample(v,bank,scene,vs?std::span(vs->shader->reflection.floats):none);
        sample.ps_suspects=photo::audit_sample(p,ps_bank,scene,ps?std::span(ps->shader->reflection.floats):none,true).vs_suspects;
        sample.offset=matrix(offset.forward);sample.vte=hex(word(10572));sample.layout=hex(layout);
        sample.site=hex(draw.site.pc)+":"+hex(draw.site.lr);
        std::array<uint32_t,5> handles{};for(unsigned i=0;i<5;++i)handles[i]=word(12616+i*4);sample.target_handles=numbers(handles);
        uint32_t width=0,height=0;bool shadow_target=false,all_shadow=true;
        if(draw.count)for(const auto& t:bound)if(t.resource) {
            if(!width){width=t.width;height=t.height;}else{width=std::min(width,t.width);height=std::min(height,t.height);}
            shadow_target|=shadow_surface(t.width,t.height);
            all_shadow&=shadow_surface(t.width,t.height);
        }
        sample.target_extent=numbers(std::array{width,height});
        Evidence e;e.submitted=counts.draws_submitted!=submitted;e.moved=photo->moved!=moved;e.hidden=photo->hidden!=hidden;
        Key key;key.vs=v.hash;key.ps=p.hash;key.primitive=draw.primitive;key.depth=word(10548);
        key.geometry=draw.up_draw?(draw.indexed?"indexed-UP":"UP"):draw.indexed?"indexed":"nonindexed";
        key.blend_flags=(word(10556)>>4)&1;
        const uint32_t blend_offsets[]={0x2938,0x2958,0x295C,0x2960};
        for(unsigned i=0;i<4;++i){key.blend[i]=word(blend_offsets[i]);key.blend_factor[i]=word(10464+4*i);key.write_mask[i]=word(12036+i*4)&15;if(key.blend[i]!=0x10001)key.blend_flags|=16u<<i;}
        const bool triangles=draw.primitive!=1 && draw.primitive!=2 && draw.primitive!=3 && draw.primitive!=8;
        e.depth_test=bound[4].resource && !(debug&no_depth) && (key.depth&2) && !(triangles && (word(10568)&3)==3);
        e.depth_write=e.depth_test && (key.depth&4);
        using AuditTarget=photo::audit::Target;
        e.target=!draw.count?AuditTarget::unknown:shadow_target && all_shadow?AuditTarget::shadow_map:handles[0]==0x71700000u?(e.depth_test?AuditTarget::scene_colour:AuditTarget::swap_ui):
            width==buffer_width && height==buffer_height && bound[0].resource && e.depth_test?AuditTarget::scene_colour:
            width?AuditTarget::other_offscreen:AuditTarget::unknown;
        e.reflection_known=vs && ps && v.reflected && p.reflected;
        e.vs_suspect=!sample.vs_suspects.empty();e.ps_suspect=!sample.ps_suspects.empty();
        e.partial_palette=sample.palette_nonaffine!=0;
        key.palette_partial=e.moved && e.partial_palette;
        key.target=target_name(e.target);
        key.stage=record_phase_id>=2 && record_phase_id<18?pso_phase_name(record_phase_id):"unknown (host phase="+pso_phase_name(record_phase_id)+")";
        const auto excluded=shadow_target?photo::Reason::light_camera:layout?photo::Reason::ui_layout:
            !(word(10572)&63)?photo::Reason::screen_space:height!=buffer_height?photo::Reason::offscreen:photo::Reason::none;
        auto projection=scene;
        const auto reason=e.moved?photo::Reason::none:excluded!=photo::Reason::none?excluded:
            vi==photo->shaders.end()?photo::Reason::no_shader:photo::patch(v,offset,bank,false,projection);
        key.reason=e.hidden?photo::reason_name(photo::Reason::hidden_2d):e.submitted?photo::reason_name(reason):"not_submitted";
        sample.submission=e.hidden?"hidden_2d":e.submitted?"submitted":!draw.count?"empty draw":counts.stages.shader_pending!=before.shader_pending?"shader pending":
            counts.stages.pso_pending!=before.pso_pending?"pipeline pending":counts.stages.pso_failed!=before.pso_failed?"pipeline failed":
            counts.stages.shaders_ready==before.shaders_ready?"missing/failed shader":"target/viewport/scissor rejection";
        sample.decision+="; excluded="+std::string(photo::reason_name(excluded))+"; effective_depth_test="+std::to_string(e.depth_test)+" effective_depth_write="+std::to_string(e.depth_write);
        sample.decision+="; VS_object="+hex(word(12872))+" PS_object="+hex(word(12868))+" reflection_known="+std::to_string(e.reflection_known);
        if(v.bones.count)sample.palette_action=e.moved?(sample.palette_nonaffine?"moved-partly":"moved-affine-slots; zero slots ignored"):
            reason==photo::Reason::invalid_palette?"rejected":"not moved: "+key.reason;
        try{key.fullscreen=e.fullscreen=audit_vertices(draw,vs,v,bank,&sample);}catch(const std::exception& ex){sample.vertex_status=std::string("unavailable: ")+ex.what();}
        e.ui_identity=reason==photo::Reason::ui_layout || (reason==photo::Reason::screen_space && e.fullscreen==Fullscreen::no);
        key.classification=classify(e);
        if(ps && (e.submitted || e.hidden))for(auto slot:ps->shader->reflection.textures)if(slot<bindings.size()) {
            const auto& binding=bindings[slot];const auto cached=texture_cache.find(binding.words);
            sample.texture_hashes+="slot"+std::to_string(slot)+":";
            if(binding.resolved)sample.texture_hashes+="resolved-target;";
            else if(cached!=texture_cache.end())for(const auto& source:cached->second.sources)sample.texture_hashes+=hex(source.hash)+";";
            else sample.texture_hashes+="unavailable;";
        }
        photo_audit->record(std::move(key),frame,std::move(sample));
    }
    void draw(const Draw& draw,uint64_t layout=0) {
        if(photo_audit && photo_audit->sampler.enabled)audit_draw(draw,layout);else submit_draw(draw,layout);
    }
    void submit_draw(const Draw& draw,uint64_t layout) {
        PhaseScope phase(phases,Phase::draw_key);
        ++counts.stages.attempted;
        if(!draw.count)return;
        require(draw.count<=0x100000,"live draw count exceeds bound");
        if(draw.up_draw)require(uint64_t(draw.count)*draw.stride<=0x100000,"live UP range exceeds bound");
        uint32_t attachments=0;
        for(unsigned i=0;i<4;++i)if(word(12036+i*4)&15)attachments|=1u<<i;
        if(!(debug&no_depth) && (word(10548)&3))attachments|=16;
        bind_targets("draw",attachments);
        if(options.msaa_used)match_samples();
        ++counts.stages.native;
        const auto vs_object=word(12872),ps_object=word(12868);auto vs_it=programs.find(vs_object),ps_it=programs.find(ps_object);
        if(vs_it==programs.end() || ps_it==programs.end()){++counts.shader_misses;if(shader_warnings++<8)core::diagnostic_log("LIVE unregistered shader vs=0x%08X ps=0x%08X\n",vs_object,ps_object);return;}
        require(vs_it->second.key.type==ShaderType::vertex && ps_it->second.key.type==ShaderType::pixel,"live bound shader stages");
        const Compiled* vs;const Compiled* ps;
        std::optional<Compiled> old_vs,old_ps;
        auto ps_key=ps_it->second.key;ps_key.options.bits=alpha_function(word(10556),debug)!=7?13:9;
        const auto await_shader=[&](const auto& future,const ShaderKey& key) {return await_compile(future,key_string(key),false);};
        const auto skip_shader=[&] {++counts.draws_skipped_not_ready;++counts.compilation.pso_budget_skips;++counts.stages.shader_pending;++phase_counts[record_phase_id].skip;};
        const auto compiled=[&](Program& program,unsigned variant,const ShaderKey& key) {
            auto*& cached=program.compiled[variant];
            if(!cached){PhaseScope phase(phases,Phase::shaders);const auto& future=program.variants[variant];if(!await_shader(future,key))return static_cast<const Compiled*>(nullptr);cached=&future.get();}
            return cached;
        };
        try {
            if(l4.flags&l4_compiled_ref) {
                vs=compiled(vs_it->second,0,vs_it->second.key);
                if(debug&(white_ps|draw_color)) {
                    if(!debug_ps.shader || debug_ps.key!=ps_key)debug_ps=Compiled{ps_key,empty_shader,{}};
                    ps=&debug_ps;
                } else ps=compiled(ps_it->second,ps_key.options.bits==13?1:0,ps_key);
            } else {
                PhaseScope shader_phase(phases,Phase::shaders);
                const auto& vs_future=vs_it->second.variants[0];const auto& ps_future=ps_it->second.variants[ps_key.options.bits==13?1:0];
                if(!await_shader(vs_future,vs_it->second.key) || (!(debug&(white_ps|draw_color)) && !await_shader(ps_future,ps_key))){skip_shader();return;}
                old_vs.emplace(vs_future.get());old_ps.emplace(debug&(white_ps|draw_color)?Compiled{ps_key,empty_shader,{}}:ps_future.get());
                vs=&*old_vs;ps=&*old_ps;
            }
        } catch(const std::exception& e){++counts.shader_misses;const auto id=key_string(vs_it->second.key)+" "+key_string(ps_key);
            if(shader_failures.size()<16 && shader_failures.insert(id).second)core::diagnostic_log("LIVE shader_failed keys=%s reason=%s\n",id.c_str(),e.what());return;}
        if(!vs || !ps){skip_shader();return;}
        ++counts.stages.shaders_ready;
        D3D_PRIMITIVE_TOPOLOGY topology;uint32_t type;
        switch(draw.primitive){case 1:topology=D3D_PRIMITIVE_TOPOLOGY_POINTLIST;type=1;break;case 2:topology=D3D_PRIMITIVE_TOPOLOGY_LINELIST;type=2;break;case 3:topology=D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;type=2;break;
        case 4:case 5:case 8:case 13:topology=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;type=draw.primitive==8?4:3;break;
        case 6:topology=D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;type=3;break;default:unknown("primitive",draw.primitive);topology=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;type=3;break;}
        bool convert=draw.primitive==5 || draw.primitive==13;
#if CORE_D3D12_AGILITY
        if(draw.primitive==5 && native_fan){topology=D3D_PRIMITIVE_TOPOLOGY_TRIANGLEFAN;convert=false;}
#endif
        uint32_t target_width=0,target_height=0;
        for(const auto& t:bound)if(t.resource){if(!target_width){target_width=t.width;target_height=t.height;}
            else {target_width=std::min(target_width,t.width);target_height=std::min(target_height,t.height);}}
        if(!target_width)return;
        // sub_8244A7F0 binds a shadow pass's color and depth together; another mix has no one scale to rasterize at.
        if(options.shadow_scale && !shadow_mix_logged)for(const auto& t:bound)if(t.resource && shadow_surface(t.width,t.height)!=shadow_surface(target_width,target_height)) {
            shadow_mix_logged=true;core::diagnostic_log("LIVE shadow_scale_mixed frame=%llu draw=%llu target=%ux%u bound=%ux%u\n",frame,counts.stages.attempted,target_width,target_height,t.width,t.height);break;
        }
        const auto [sx,sy]=scaling(target_width,target_height);
        auto viewport=D3D12_VIEWPORT{sx.position(scalar(12824)),sy.position(scalar(12828)),sx.span(scalar(12824),scalar(12832)),sy.span(scalar(12828),scalar(12836)),scalar(12840),scalar(12844)};
        // W3 widescreen UI: the draw's layout word moves its guest viewport (and scissor) horizontally; the projection,
        // the vertices and the shaders are untouched. Never set at 16:9.
        D3D12_VIEWPORT second_viewport{};D3D12_RECT second_scissor{},remapped_scissor{};bool second=false;
        const auto remap=[&](int pass,D3D12_VIEWPORT& v,D3D12_RECT& r) {
            const auto t=ui::transform(layout,double(target_width),pass,double(visible));
            const auto mapped=ui::apply(t,{double(scalar(12824)),double(scalar(12832))});
            v.TopLeftX=sx.position(float(mapped.x));v.Width=sx.span(float(mapped.x),float(mapped.width));
            r={0,0,LONG(sx.extent(target_width)),LONG(sy.extent(target_height))};
            if(word(0x2F00)) {
                const auto edge=[&](uint32_t at){return std::clamp<int64_t>(sx.edge(int64_t(std::floor(t(double(int32_t(word(at))))+0.5))),0,r.right);};
                r={LONG(edge(12852)),LONG(std::clamp<int64_t>(sy.edge(int32_t(word(12856))),0,r.bottom)),LONG(edge(12860)),LONG(std::clamp<int64_t>(sy.edge(int32_t(word(12864))),0,r.bottom))};
            }
        };
        // Pixel-space (VTE off) and half-pixel constants stay in the guest's own viewport space: the remapped D3D
        // viewport then moves the result as a whole.
        const float guest_width=std::min(viewport.Width,std::max(0.0f,float(sx.extent(target_width))-viewport.TopLeftX))/sx.factor();
        if(layout) {
            if(layout&ui::wrap){second_viewport=viewport;remap(1,second_viewport,second_scissor);second=second_scissor.right>second_scissor.left && second_scissor.bottom>second_scissor.top;}
            remap(0,viewport,remapped_scissor);
        }
        require(std::isfinite(scalar(12832)) && std::isfinite(scalar(12836)) && scalar(12832)>=0 && scalar(12836)>=0 && std::isfinite(viewport.TopLeftX) && std::isfinite(viewport.TopLeftY) && std::isfinite(viewport.Width) && std::isfinite(viewport.Height) && viewport.Width>=0 && viewport.Height>=0,"invalid live draw viewport");
        require(viewport.TopLeftX>=-32768 && viewport.TopLeftX<=32767 && viewport.TopLeftY>=-32768 && viewport.TopLeftY<=32767,"live viewport outside D3D bounds");
        // A remapped viewport may extend past the target (its projection must not change); the scissor bounds it.
        if(!layout)viewport.Width=std::min(viewport.Width,std::max(0.0f,float(sx.extent(target_width))-viewport.TopLeftX));
        viewport.Height=std::min(viewport.Height,std::max(0.0f,float(sy.extent(target_height))-viewport.TopLeftY));
        if(!viewport.Width || !viewport.Height)return;
        ++counts.stages.viewport;
        const bool flip=flip_viewport(viewport.MinDepth,viewport.MaxDepth,inverted);
        second_viewport.TopLeftY=viewport.TopLeftY;second_viewport.Height=viewport.Height;second_viewport.MinDepth=viewport.MinDepth;second_viewport.MaxDepth=viewport.MaxDepth;
        D3D12_RECT scissor{0,0,LONG(sx.extent(target_width)),LONG(sy.extent(target_height))};
        if(layout)scissor=remapped_scissor;
        else if(word(0x2F00)){const auto right=scissor.right,bottom=scissor.bottom;
            scissor={LONG(std::clamp<int64_t>(sx.edge(int32_t(word(12852))),0,right)),LONG(std::clamp<int64_t>(sy.edge(int32_t(word(12856))),0,bottom)),LONG(std::clamp<int64_t>(sx.edge(int32_t(word(12860))),0,right)),LONG(std::clamp<int64_t>(sy.edge(int32_t(word(12864))),0,bottom))};}
        if(scissor.right<=scissor.left || scissor.bottom<=scissor.top){if(!second)return;scissor={0,0,0,0};}
        ++counts.stages.scissor;
        uint32_t index_width=2,index_address=0,index_count=draw.count;std::vector<uint32_t> local_order;
        auto& order=(l4.flags&l4_scratch)?order_scratch:local_order;order.clear();
        if(draw.indexed){auto header=input(word(12612),32);index_width=(be_word(header,0)&0x80000000u)?4:2;const auto base=physical_offset(be_word(header,24));
            require((uint64_t(draw.start)+draw.count)*index_width<=be_word(header,28) && uint64_t(base)+(uint64_t(draw.start)+draw.count)*index_width<=512u<<20,"live index draw exceeds recorded header");index_address=base+draw.start*index_width;}
        const bool restart=(word(10568)&(1u<<21)) && (draw.primitive==3 || draw.primitive==6);
        if(convert){if(draw.indexed){auto raw=physical(index_address,draw.count*index_width);order.resize(draw.count);for(uint32_t i=0;i<draw.count;++i)order[i]=index_width==4?be_word(raw,i*4):(uint32_t(raw[i*2])<<8)|uint32_t(raw[i*2+1]);}
            else {order.resize(draw.count);std::iota(order.begin(),order.end(),draw.start);}if(l4.flags&l4_scratch)convert_topology_in_place(draw.primitive,order);else order=convert_topology(draw.primitive,order);index_count=uint32_t(order.size());}
        auto k=key(*vs,*ps,type,restart,index_width);auto* pso=pipeline(k,*vs,*ps);
        if(!pso){if(pipelines.at(k).failure.empty()){++counts.draws_skipped_not_ready;++counts.compilation.pso_budget_skips;++counts.stages.pso_pending;++phase_counts[record_phase_id].skip;}else ++counts.stages.pso_failed;return;}
        ++counts.stages.pso_ready;
        if(k.formats[0] && k.write_mask[0])++counts.stages.color_write;
        if(k.depth&2)++counts.stages.depth_enabled;
        if(k.blend_flags&16)++counts.stages.blend_enabled;
        if(alpha_function(word(10556),debug)!=7)++counts.stages.alpha_enabled;
        if((dump_resolves_frame && frame==dump_resolves_frame) || (diagnose && logged_states.size()<16 && logged_states.emplace(k).second))core::diagnostic_log(
            "LIVE draw_state frame=%llu draw=%llu key=%s vs=%016llX ps=%016llX target=0x%08X rtv=%zu viewport=%g,%g,%g,%g scissor=%ld,%ld,%ld,%ld depth_range=%g,%g flip=%u vte=0x%08X half_pixel=%g,%g depth=0x%08X alpha=0x%08X alpha_func=%u alpha_ref=%g blend=0x%08X blend_flags=0x%X write_mask=0x%X ps_bool=0x%08X\n",
            frame,counts.stages.attempted,pipeline_id(k).c_str(),k.vs,k.ps,word(12616),bound[0].attachment.ptr,viewport.TopLeftX,viewport.TopLeftY,viewport.Width,viewport.Height,scissor.left,scissor.top,scissor.right,scissor.bottom,viewport.MinDepth,viewport.MaxDepth,unsigned(flip),word(10572),sx.factor()/viewport.Width,-sy.factor()/viewport.Height,k.depth,word(10556),alpha_function(word(10556),debug),scalar(10500),word(0x2938),k.blend_flags,k.write_mask[0],shader_booleans(word(10128),true));
        phase.set(Phase::submit);
        list->SetPipelineState(pso);list->SetGraphicsRootSignature(root.Get());
#if CORE_D3D12_AGILITY
        if(dynamic_bias){ComPtr<ID3D12GraphicsCommandList9> dynamic;hr(list->QueryInterface(IID_PPV_ARGS(&dynamic)));auto [offset,slope]=debug&no_depth?std::pair<int32_t,float>{}:bias(type);dynamic->RSSetDepthBias(float(offset),0,slope);}
#endif
        white_texture();
        if(!tables_bound){ID3D12DescriptorHeap* heaps[]={textures.Get(),samplers.Get()};list->SetDescriptorHeaps(2,heaps);
            auto handle=textures->GetGPUDescriptorHandleForHeapStart();for(unsigned i=0;i<3;++i){list->SetGraphicsRootDescriptorTable(8+i,handle);handle.ptr+=size_t(texture_capacity)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);}list->SetGraphicsRootDescriptorTable(11,samplers->GetGPUDescriptorHandleForHeapStart());tables_bound=true;counts.targets.table_binds+=4;}
        phase.set(Phase::constants);
        list->SetGraphicsRootConstantBufferView(0,constants(vs->shader->reflection,false));
        std::byte* const vs_constants=last_constants;
        list->SetGraphicsRootConstantBufferView(1,constants(ps->shader->reflection,true));
        std::byte* const ps_constants=last_constants;
        if(capture && !draw_constants.empty())draw_constants.back()={vs_constants,ps_constants};
        // The half-pixel correction remains half a guest pixel, including after viewport clipping.
        const float width=layout?guest_width:viewport.Width/sx.factor(),height=viewport.Height/sy.factor();
        phase.set(Phase::bind);
        list->SetGraphicsRootConstantBufferView(2,shared(vs->shader->reflection,false,flip,width,height));list->SetGraphicsRootConstantBufferView(3,shared(ps->shader->reflection,true,flip,width,height));
        if(photo && photo->enabled) {
            // shortcut: guest culling already chose these draws; wider FOV can expose holes until guest visibility is rebuilt.
            // Read the host shadow, never the write-combined upload heap. Each draw owns its two uploads.
            float bank[1024],ps_bank[1024];
            for(uint32_t i=0;i<1024;++i) {
                const auto v=word(interp::vs_base+4*i),p=word(interp::ps_base+4*i);
                std::memcpy(bank+i,&v,4);std::memcpy(ps_bank+i,&p,4);
            }
            const bool shadow=std::any_of(bound.begin(),bound.end(),[](const auto& t){return t.resource && shadow_surface(t.width,t.height);});
            const auto excluded=shadow?photo::Reason::light_camera:layout?photo::Reason::ui_layout:
                !(word(10572)&63)?photo::Reason::screen_space:target_height!=buffer_height?photo::Reason::offscreen:photo::Reason::none;
            const bool guest_ps=!(debug&(white_ps|draw_color));
            auto fullscreen=photo::audit::Fullscreen::unknown;bool resolved_input=false;
            if(photo->manual && (excluded==photo::Reason::ui_layout || excluded==photo::Reason::screen_space)) { // Frame-boundary copy of photo::mode; F9 never hides guest draws.
                for(const auto* shader:{vs,ps})for(auto slot:shader->shader->reflection.textures)
                    if(slot<bindings.size() && bindings[slot].resolved)resolved_input=true;
                const auto v=photo->shaders.find(vs_object);
                if(!resolved_input && v!=photo->shaders.end()) {
                    v->second.use(vs->shader->reflection.floats);
                    try{fullscreen=audit_vertices(draw,vs,v->second,bank);}catch(const std::exception&){/* Unreadable bounds keep drawing. */}
                }
            }
            if(photo->manual)for(auto slot:ps->shader->reflection.textures)if(slot<bindings.size() && !bindings[slot].resolved) {
                // The Kinect player figure: its bounds are not always readable, so the 2D rule below can miss it.
                const auto cached=texture_cache.find(bindings[slot].words);
                if(cached!=texture_cache.end())for(const auto& source:cached->second.sources)
                    if(source.hash==0x3A732BB564887265ull){++photo->hidden;return;}
            }
            const auto hidden=photo->hidden;
            if(photo->draw(vs_object,ps_object,bank,excluded,draw.up_draw,k.depth&2,&vs->shader->reflection.floats,
                guest_ps?ps_bank:nullptr,&ps->shader->reflection.floats,fullscreen,resolved_input)) {
                std::memcpy(vs_constants,bank,sizeof(bank));
                if(guest_ps)std::memcpy(ps_constants,ps_bank,sizeof(ps_bank));
            }
            if(photo->hidden!=hidden)return; // PSO recorded, bindings current; no query or draw has begun.
        }
        phase.set(Phase::constants);
        list->SetGraphicsRootConstantBufferView(4,loops(vs->shader->reflection,false));list->SetGraphicsRootConstantBufferView(5,loops(ps->shader->reflection,true));
        phase.set(Phase::fetches);
        std::vector<FetchConstants> local_fetches;auto& descriptors=(l4.flags&l4_scratch)?fetch_scratch:local_fetches;
        D3D12_GPU_VIRTUAL_ADDRESS heap{};fetches(*vs,draw,heap,descriptors);list->SetGraphicsRootShaderResourceView(7,heap);list->SetGraphicsRootConstantBufferView(6,upload(std::as_bytes(std::span(descriptors))));
        phase.set(Phase::submit);
        const float blend[]={scalar(10464),scalar(10468),scalar(10472),scalar(10476)};list->OMSetBlendFactor(blend);
        list->OMSetStencilRef(uint8_t(word(((word(10568)&3)==1 && (word(10548)&0x80))?10492:10496)));
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE,4> rtvs;rtvs.fill(null_rtv->GetCPUDescriptorHandleForHeapStart());unsigned rt_count=0;
        for(unsigned i=0;i<4;++i)if(k.formats[i]){auto& t=bound[i];transition(t.resource,*t.state,D3D12_RESOURCE_STATE_RENDER_TARGET);rtvs[i]=t.attachment;rt_count=i+1;if(t.single)t.single->stale=true;}
        if(k.depth_format){transition(bound[4].resource,*bound[4].state,D3D12_RESOURCE_STATE_DEPTH_WRITE);if(bound[4].single)bound[4].single->stale=true;}
        list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&scissor);list->OMSetRenderTargets(rt_count,rtvs.data(),FALSE,k.depth_format?&bound[4].attachment:nullptr);list->IASetPrimitiveTopology(topology);
        auto& q=queries[slot];const bool measured=(debug&stages) && q.count<query_capacity;
        if(measured){list->BeginQuery(q.pipeline.Get(),D3D12_QUERY_TYPE_PIPELINE_STATISTICS,q.count);list->BeginQuery(q.occlusion.Get(),D3D12_QUERY_TYPE_BINARY_OCCLUSION,q.count);}
        else ++counts.stages.gpu_unmeasured; // shortcut: query at most 16384 draws/frame, grow the heaps if this counter is nonzero in diagnostics.
        phase.set(Phase::index);
        if(convert){++counts.performance.index_uploads;auto gpu=upload(std::as_bytes(std::span(order)));D3D12_INDEX_BUFFER_VIEW view{gpu,UINT(order.size()*4),DXGI_FORMAT_R32_UINT};list->IASetIndexBuffer(&view);phase.set(Phase::submit);list->DrawIndexedInstanced(index_count,1,0,draw.indexed?draw.base:0,0);}
        else if(draw.indexed){if(!index)index=buffer(512u<<20,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST);
            if(!index_hit(index_address,draw.count*index_width,index_width)) {
                ++counts.performance.index_uploads;
                auto raw=physical(index_address,draw.count*index_width);swap_endian(raw,index_width);auto a=allocate(uint32_t(raw.size()),4);std::memcpy(a.data,raw.data(),raw.size());transition(index.Get(),index_state,D3D12_RESOURCE_STATE_COPY_DEST);list->CopyBufferRegion(index.Get(),index_address,a.resource,a.offset,raw.size());
                erase_indices(index_address,uint32_t(raw.size()));
                if(l4.flags&l4_index_map)index_ranges.insert({index_address,uint32_t(raw.size()),index_width});
                if(!(l4.flags&l4_index_map) || l4.check)index_valid.push_back({index_address,uint32_t(raw.size()),index_width});}
            transition(index.Get(),index_state,D3D12_RESOURCE_STATE_INDEX_BUFFER);retirement.reference(index_address,draw.count*index_width,next_fence);
            D3D12_INDEX_BUFFER_VIEW view{index->GetGPUVirtualAddress()+index_address,draw.count*index_width,index_width==4?DXGI_FORMAT_R32_UINT:DXGI_FORMAT_R16_UINT};list->IASetIndexBuffer(&view);phase.set(Phase::submit);list->DrawIndexedInstanced(draw.count,1,0,draw.base,0);}
        else {phase.set(Phase::submit);list->DrawInstanced(draw.count,1,draw.start,0);}
        if(second) {
            // W3 menu backdrop: the same draw again for the left part of the wide backdrop (ui::transform pass 1).
            list->RSSetViewports(1,&second_viewport);list->RSSetScissorRects(1,&second_scissor);
            if(convert)list->DrawIndexedInstanced(index_count,1,0,draw.indexed?draw.base:0,0);
            else if(draw.indexed)list->DrawIndexedInstanced(draw.count,1,0,draw.base,0);
            else list->DrawInstanced(draw.count,1,draw.start,0);
        }
        if(measured){list->EndQuery(q.occlusion.Get(),D3D12_QUERY_TYPE_BINARY_OCCLUSION,q.count);list->EndQuery(q.pipeline.Get(),D3D12_QUERY_TYPE_PIPELINE_STATISTICS,q.count);++q.count;}
        ++counts.draws_submitted;
    }
};
RawDraw::RawDraw(ID3D12Device* d,const Options& o,NativeTarget color,NativeTarget depth,PhaseClock& phases,AdapterIdentity identity,photo::Probe* probe):impl_(std::make_unique<Impl>(d,o,color,depth,phases,identity)) {impl_->photo=probe;impl_->photo_audit=probe?probe->audit.get():nullptr;}
RawDraw::~RawDraw()=default;
void RawDraw::prepare(const std::function<bool(size_t,size_t,double)>& progress) {
    auto& p=*impl_;if(!(p.l4b.flags&l4b_boot) || p.prepared)return;p.prepared=true;
    using Clock=std::chrono::steady_clock;const auto loop_start=Clock::now();
    p.compiler.boot_phase(true);const auto initial=p.compiler.finished();
    const auto split=p.boot2_split();const bool boot2_split=!split.wait.empty() || !split.tail.empty();
    PsoManifest boot2_wait;boot2_wait.generation=p.loaded_manifest.generation;
    for(const auto& e:split.wait){if(e.copy)boot2_wait.add(e.copy_key,pso_boot);else boot2_wait.add(e.key,pso_boot);}
    const bool everything=p.boot2_everything();
    const auto selected=boot2_split?boot2_wait:(everything || !(p.pso1&pso1_boot_subset))?p.loaded_manifest:p.loaded_manifest.subset(pso_boot);
    if(everything)core::diagnostic_log("BOOT2 boot_wait=everything keys=%zu copies=%zu\n",selected.keys.size(),selected.copies.size());
    size_t shaders_waited=0;
    if(boot2_split)core::diagnostic_log("BOOT2 boot_wait=%zu tail=%zu boot_subset=%zu\n",split.wait.size(),split.tail.size(),
        p.loaded_manifest.subset(pso_boot).keys.size()+p.loaded_manifest.subset(pso_boot).copies.size());
    const size_t total=(p.debug&(white_ps|draw_color))?0:selected.keys.size()+selected.copies.size();
    double next_log=0;bool timed_out=false,closed=false;
    auto next_progress=Clock::time_point::min();
    const auto pump=[&](bool force=false) {
        const auto now=Clock::now();if(!force && now<next_progress)return;
        next_progress=now+std::chrono::milliseconds(16);
        const auto completed=std::min(total,p.compiler.finished()-initial);
        const double seconds=std::chrono::duration<double>(now-p.boot_start).count();
        if(everything && total) { // the panel over the boot wait: the PSOs and the shader translations
            auto& state=boot2::progress();
            state.total=uint32_t(total+shaders_waited);state.done=uint32_t(completed+(std::min)(p.compiler.translated_total.load(),shaders_waited));
            if(shaders_waited)state.compiling=true;
            p.boot2_waited=total+shaders_waited;
        } else if(boot2_split && total) { // the panel over the boot wait; the whole catalog stands in for what will follow
            auto& state=boot2::progress();
            state.total=uint32_t((std::max)(total,p.loaded_manifest.keys.size()+p.loaded_manifest.copies.size()));state.done=uint32_t(completed);
            p.boot2_waited=total;
        }
        if(progress && !progress(completed,total,seconds) && !closed){closed=true;p.compiler.cancel_pending();}
        if(seconds>=next_log) {
            if(!p.options.warp && !p.options.deterministic)core::diagnostic_log("LIVE pso_boot progress=%zu/%zu seconds=%.3f\n",completed,total,seconds);
            next_log=seconds+1;
        }
    };
    const auto wait=[&] {
        HANDLE event=p.compiler.event();const auto now=Clock::now();
        const auto ms=std::clamp<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(next_progress-now).count()+1,1,16);
        const auto result=MsgWaitForMultipleObjectsEx(1,&event,DWORD(ms),QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        require(result!=WAIT_FAILED,"PSO boot wait failed");if(result==WAIT_OBJECT_0+1)pump(true);
    };
    try {
        pump(true);
        std::vector<ShaderKey> missing;
        for(const auto& k:selected.keys) {
            pump();if(closed)break;
            for(auto key:{ShaderKey{k.vs,ShaderType::vertex,{k.vs_options}},ShaderKey{k.ps,ShaderType::pixel,{k.ps_options}}})
                if(!p.compiler.cached(key) && std::find(missing.begin(),missing.end(),key)==missing.end())missing.push_back(key);
        }
        if(everything && !closed && p.l4b.translate)for(const auto& key:p.compiler.asset_shader_keys(p.options.asset_root))
            if(!p.compiler.cached(key) && std::find(missing.begin(),missing.end(),key)==missing.end())missing.push_back(key);
        shaders_waited=missing.size();
        std::shared_future<void> translating;
        if(!closed && p.l4b.translate && !p.options.asset_root.empty() && !missing.empty())
            translating=p.compiler.submit("manifest-translate",false,[&p,missing=std::move(missing)] {p.compiler.translate_missing(p.options.asset_root,missing,"boot");});
        if(boot2_split) {
            for(const auto& e:split.wait){pump();if(closed)break;p.queue_order_entry(e,true);}  // first-use order
        } else if(!(p.debug&(white_ps|draw_color))) {
            for(const auto& k:selected.keys){pump();if(closed)break;p.pipelines.emplace(k,Impl::Pipeline{p.queue_manifest_pipeline(k),{},{},true});}
            for(auto k:selected.copies){pump();if(closed)break;p.copy_pipelines.emplace(k,Impl::Pipeline{p.queue_copy(k,true),{},{},true});}
        }
        for(;;) {
            pump();
            if(closed){if(p.compiler.idle())break;}
            else {
                if(p.compiler.finished()-initial==total && ready(p.auxiliary) && (!everything || !translating.valid() || ready(translating))){p.auxiliary.get();pump(true);break;}
                if(std::chrono::duration<double>(Clock::now()-p.boot_start).count()>=p.l4b.timeout_s){timed_out=true;break;}
            }
            wait();
        }
        if(!closed) {
            p.flush=p.compiler.submit("psolib-boot-flush",true,[&p,snapshot=p.manifest] {
                if(p.auxiliary.valid())p.auxiliary.get();
                p.pso_library.flush();if(p.l4b.flags&l4b_manifest)p.save_manifest(snapshot);
            },true);
            if(!(p.boot1&boot1_lazy) && !timed_out) {
                while(!ready(p.flush)){pump();if(closed)break;wait();}
                if(!closed)p.flush.get();
            }
        }
        if(closed)while(!p.compiler.idle()){pump();wait();}
    }catch(...){p.compiler.cancel_pending();p.compiler.stop();throw;}
    p.compiler.boot_phase(false);p.last_flush=Clock::now();
    if(p.pso1)p.phase_status(selected);p.publish_pso_statistics();
    p.start_boot2_tail(split.tail,closed);
    p.start_warm(closed);
    p.start_boot2_progress(closed);
    p.counts.compilation.boot_ms=std::chrono::duration<double,std::milli>(p.last_flush-p.boot_start).count();
    p.counts.compilation.pso_boot_parallelism=p.pso_library.parallelism.load();
    core::diagnostic_log("LIVE boot phases=prepare cache_open_ms=%.6f library_open_ms=%.6f pso_loop_ms=%.6f pso_library_load_ms=%.6f pso_boot_parallelism=%llu\n",
        p.compiler.cache_open_ms,p.pso_library.open_ms.load(),std::chrono::duration<double,std::milli>(p.last_flush-loop_start).count(),
        double(p.pso_library.load_ns.load())/1e6,p.counts.compilation.pso_boot_parallelism);
    if(!p.options.warp && !p.options.deterministic)core::diagnostic_log(
        "LIVE pso_boot keys=%zu loaded=%llu compiled=%llu missing_shaders=%llu seconds=%.3f timeout=%u closed=%u rebuild=%u delta=%u\n",
        total,p.pso_library.hits.load(),p.pso_library.misses.load(),p.manifest_missing.load(),p.counts.compilation.boot_ms/1000,unsigned(timed_out),unsigned(closed),unsigned(p.pso_library.rebuild.load()),unsigned(p.pso_library.delta.load()));
}

void RawDraw::pso_phase(uint32_t id) {
    auto& p=*impl_;pso_phase_mask(id);p.pso_phase_id=id;p.loadgate_draining=false;
    const bool calibrated=id && p.calib_load(id);
    if(p.warm_active)p.compiler.warm_menus(id==0);
    p.phase_selection=p.loaded_manifest.subset(pso_phase_mask(id));p.phase_preparing=true;
    if(loadhook_config())p.loadgate_selection=p.loaded_manifest.subset(pso_phase_mask(id)|pso_boot);
    if(!(p.pso1&pso1_load_enqueue) || !(p.l4b.flags&l4b_manifest) || (p.debug&(white_ps|draw_color)))return;
    p.compiler.loading_phase(id!=0 || p.calib.draining); // A menus phase keeps an earlier F4b promotion elevated.
    if(id)p.enqueue_phase(p.phase_selection,!calibrated); // Promoted keys exist already: this only re-promotes them.
    if(id && p.warm_active)p.demand(p.loaded_manifest.subset(pso_boot)); // The gates also wait on boot keys.
}
void RawDraw::pso_record_phase(uint32_t id) {pso_phase_mask(id);impl_->record_phase_id=id;}
// F4b: the committed race request names the course before its archive opens. Do what the archive's enqueue does
// (urgent queue, warm backlog promotion, all lanes at loading priority) until the selection drains.
void RawDraw::pso_calib(uint32_t id) {
    auto& p=*impl_;pso_phase_mask(id);
    if(!(p.pso1&pso1_load_enqueue) || !(p.l4b.flags&l4b_manifest) || (p.debug&(white_ps|draw_color)))return;
    if(id<2 || id>=18 || id==p.pso_phase_id || id==p.calib.id)return;
    if(p.calib.id)core::diagnostic_log("PSO_CALIB phase=%s source=scene_request ready_at_load=none reason=superseded next=%s\n",
        pso_phase_name(p.calib.id).c_str(),pso_phase_name(id).c_str());
    p.calib={id,p.loaded_manifest.subset(pso_phase_mask(id)),false,std::chrono::steady_clock::now()};
    PsoGateStatus status;
    if(!p.calib.selection.keys.empty() || !p.calib.selection.copies.empty()) {
        p.enqueue_phase(p.calib.selection);
        status=p.phase_status(p.calib.selection,false,false);
        if(status.pending){p.calib.draining=true;p.compiler.loading_phase(true);}
    }
    core::diagnostic_log("PSO_CALIB phase=%s source=scene_request keys=%zu copies=%zu event=promote pending=%zu current=%s warm=%u\n",
        pso_phase_name(id).c_str(),p.calib.selection.keys.size(),p.calib.selection.copies.size(),status.pending,
        pso_phase_name(p.pso_phase_id).c_str(),unsigned(p.warm_active));
}
// B7 GP-NEXT: the Grand Prix race just ended; the next course's warm jobs go to the front of the warm backlog.
// Warm priority only: no urgent queue, no loading priority, no phase/epoch/PSO1 statistics change.
void RawDraw::pso_gpnext(uint32_t id) {
    auto& p=*impl_;pso_phase_mask(id);
    if(!p.warm_active || id<2 || id>=18 || !(p.l4b.flags&l4b_manifest) || (p.debug&(white_ps|draw_color))) {
        core::diagnostic_log("PSO_GPNEXT phase=%s event=skipped reason=%s\n",pso_phase_name(id).c_str(),p.warm_active?"disabled":"warm_done");
        return;
    }
    const auto selection=p.loaded_manifest.subset(pso_phase_mask(id));
    std::vector<std::string> ids;
    for(const auto& k:selection.keys) {
        const auto it=p.pipelines.find(k);if(it==p.pipelines.end() || it->second.pso || !it->second.failure.empty())continue;
        ids.push_back(p.pipeline_id(k));if(p.compiler.shared_shader_lanes)ids.push_back("shaders-"+ids.back());
    }
    for(auto k:selection.copies) {
        const auto it=p.copy_pipelines.find(k);if(it==p.copy_pipelines.end() || it->second.pso || !it->second.failure.empty())continue;
        ids.push_back(p.copy_id(k));
    }
    const auto moved=ids.empty()?size_t(0):p.compiler.warm_front(ids);
    core::diagnostic_log("PSO_GPNEXT phase=%s event=front keys=%zu copies=%zu unfinished=%zu moved=%zu warm_pending=%zu\n",pso_phase_name(id).c_str(),
        selection.keys.size(),selection.copies.size(),ids.size(),moved,p.warm_pending);
}
std::optional<PsoGateStatus> RawDraw::pso_status() {
    auto& p=*impl_;
    if(!(p.pso1&pso1_gate) || !(p.l4b.flags&l4b_manifest) || (p.debug&(white_ps|draw_color)))return {};
    return p.phase_status(p.loadgate_selection,true,false);
}
void RawDraw::pso_loadgate_end(double ms) {
    auto& p=*impl_;p.counts.pso_gate_ms+=ms;
    const auto status=p.phase_status(p.loadgate_selection,true,false);
    if(status.pending) {
        // Timeout/failure release: never drop to play priority with the course still compiling.
        p.loadgate_draining=true;p.loadgate_released=std::chrono::steady_clock::now();
        core::diagnostic_log("PSO_LOADGATE released_pending phase=%s pending=%zu failed=%zu total=%zu action=keep_compiling\n",
            pso_phase_name(p.pso_phase_id).c_str(),status.pending,status.failed,status.total);
        unsigned listed=0;
        for(const auto& k:p.loadgate_selection.keys) {
            const auto it=p.pipelines.find(k);
            if(it==p.pipelines.end() || it->second.pso || !it->second.failure.empty() || pso_readiness(it->second.future)!=PsoReadiness::pending)continue;
            core::diagnostic_log("PSO_LOADGATE pending key=%s job=%s\n",pso_hex(k).c_str(),p.compiler.status(Impl::pipeline_id(k),true).c_str());
            if(++listed==8)break;
        }
    } else p.compiler.loading_phase(false);
    p.publish_pso_statistics();
}
void RawDraw::pso_gate(const std::function<bool(PsoGateStatus,double)>& progress) {
    auto& p=*impl_;if(!(p.pso1&pso1_gate) || !(p.l4b.flags&l4b_manifest) || (p.debug&(white_ps|draw_color)))return;
    const auto selected=p.loaded_manifest.subset(pso_phase_mask(p.pso_phase_id)|pso_boot);
    if(p.warm_active)p.demand(selected); // Never wait on a key still sitting in the warm backlog.
    const auto start=std::chrono::steady_clock::now();PsoGateStatus status;double ms=0;PsoGateResult result;
    do {
        status=p.phase_status(selected,true,false);
        ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        result=pso_gate_result(status,ms);
        if(result!=PsoGateResult::waiting)break;
        if(progress && !progress(status,ms)){p.compiler.cancel_pending();break;}
        const auto event=p.compiler.event();
        require(MsgWaitForMultipleObjectsEx(1,&event,16,QS_ALLINPUT,MWMO_INPUTAVAILABLE)!=WAIT_FAILED,"PSO gate wait failed");
    }while(true);
    p.compiler.loading_phase(false);p.counts.pso_gate_ms+=ms;
    p.phase_status(p.phase_selection);
    p.publish_pso_statistics();
    core::diagnostic_log("PSO_GATE phase=%s waited_ms=%.6f pending=%zu failed=%zu result=%s\n",pso_phase_name(p.pso_phase_id).c_str(),ms,status.pending,status.failed,
        result==PsoGateResult::timeout?"TIMEOUT_CONTINUE_SKIP":result==PsoGateResult::failed?"FAILED_CONTINUE_SKIP":result==PsoGateResult::waiting?"cancelled":"ready");
}

void RawDraw::begin(ID3D12GraphicsCommandList* list,size_t slot,uint64_t completed,uint64_t next,std::function<void(uint64_t)> wait) {
    auto& p=*impl_;p.list=list;p.slot=slot;p.completed=completed;p.next_fence=next;p.wait=std::move(wait);
    p.retirement.retire(completed);for(auto& b:p.uploads[slot])b.used=0;
    p.mirror_sources.retire(completed);
    for(auto i=p.mirror_pending.begin();i!=p.mirror_pending.end();) {
        if(p.mirror_sources.conflict(i->first*4096,4096)>completed){++i;continue;}
        std::memcpy(p.mirror_data+i->first*4096,i->second.data(),4096);i=p.mirror_pending.erase(i);
    }
    std::erase_if(p.retired_textures,[&](auto& t){if(t.fence>completed)return false;
        t.resource.Reset();if(t.placement)p.texture_heaps->release(t.placement,t.fence,completed);
        p.free_texture_descriptors.push_back(t.descriptor);return true;});
    p.queries[slot].count=0;
    p.tables_bound=false;
    std::erase_if(p.retired_resolved,[&](auto& t){if(t.fence>completed)return false;p.free_texture_descriptors.push_back(t.image.descriptor);return true;});
#if CORE_D3D12_AGILITY
    if(p.dynamic_bias){ComPtr<ID3D12GraphicsCommandList9> newer;if(FAILED(list->QueryInterface(IID_PPV_ARGS(&newer))))p.dynamic_bias=false;}
#endif
}
void RawDraw::consume(const capture::Command& command,std::span<const std::byte> bytes) {
    auto& p=*impl_;
    PhaseScope phase(p.phases,Phase::decode);
    switch(command.type) {
    case capture::Op::check:{
        if(command.value==1) {
            require(bytes.size()%4==0,"L4C dirty page extent");
            for(const auto& failure:p.check_failures) {
                bool dirty=false;
                for(size_t at=0;at<bytes.size();at+=4){uint32_t page;std::memcpy(&page,bytes.data()+at,4);
                    if(uint64_t(page)*4096<uint64_t(failure.address)+failure.length && uint64_t(page+1)*4096>failure.address){dirty=true;break;}}
                if(dirty){--p.counts.recording.l4c_check_mismatches;++p.counts.recording.l4c_check_races;}
            }
            p.check_failures.clear();break;
        }
        require(bytes.size()==sizeof(Check),"L4C check extent");const auto c=payload<Check>(bytes);
        const auto first=physical_offset(c.address);require(uint64_t(first)+c.length<=512u<<20 && c.kind<=2,"L4C check range");
        if(command.value==2) {
            bool overlap=false;
            for(const auto& [key,e]:p.texture_cache)for(auto source:e.sources)overlap|=source.range.overlaps(first,c.length);
            for(const auto& [base,e]:p.resolved)overlap|=TextureRange{base,e.layout.guest_bytes}.overlaps(first,c.length);
            if(overlap)++p.counts.recording.l4c_withheld_texture_overlap;
            break;
        }
        if(command.value==3){p.invalidate_textures(first,c.length);p.invalidate_resolves(first,c.length);p.erase_indices(first,c.length);break;}
        require(command.value==0 || command.value==4,"L4C unknown check tag");
        bool equal=false;
        try{const auto actual=p.physical(first,c.length);equal=XXH3_64bits(actual.data(),actual.size())==c.hash;}catch(const std::runtime_error&){}
        if(!equal){++p.counts.recording.l4c_check_mismatches;p.check_failures.push_back(c);
            core::diagnostic_log("LIVE l4c_check_mismatch frame=%llu address=%08X length=%u kind=%s pc=%08X lr=%08X slot=%u\n",p.frame,c.address,c.length,c.kind==1?"index":"vertex",c.pc,c.lr,c.slot);}
        if(command.value==4){require(c.length && p.arena,"L4C GPU check needs mirror bytes");
            auto readback=p.buffer(c.length,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
            p.transition(p.arena.Get(),p.arena_state,D3D12_RESOURCE_STATE_COPY_SOURCE);p.list->CopyBufferRegion(readback.Get(),0,p.arena.Get(),first,c.length);
            p.mirror_checks[p.slot].push_back({std::move(readback),c});}
        break;}
    case capture::Op::device:require(command.address<=p.shadow.size() && bytes.size()<=p.shadow.size()-command.address,"live shadow patch range");
        if(p.shadow_device!=uint32_t(command.value)){p.shadow={};p.shadow_device=uint32_t(command.value);}std::memcpy(p.shadow.data()+command.address,bytes.data(),bytes.size());break;
    case capture::Op::bytes:if(command.value)p.write_physical(command.address,bytes);else p.record_input(command.address,bytes);break;
    case capture::Op::observer:{auto e=payload<Event>(bytes);if((e.site.pc==0x824ED770 || e.site.pc==0x824ED588) && e.result){require(e.shader_size==bytes.size()-sizeof(e),"live shader extent");p.programs[e.result]=p.compiler.add(bytes.subspan(sizeof(e)));
            if(p.photo) {
                const auto source=bytes.subspan(sizeof(e));p.photo->shader(e.result,p.programs[e.result].key.hash,source);
                if(const auto palette=sfr::vertex_palette({reinterpret_cast<const uint8_t*>(source.data()),source.size()})) {
                    auto& shader=p.photo->shaders.at(e.result);shader.fetched_bones=true;
                    shader.names+=",palette_stream1:"+std::to_string(palette->entry_float4s)+"rows";
                }
            }}
        if(e.site.pc==0x824F1F50 && !e.result){p.programs.erase(uint32_t(e.args[0]));if(p.photo)p.photo->shaders.erase(uint32_t(e.args[0]));p.release_textures(uint32_t(e.args[0]));}break;}
    case capture::Op::draw:if(p.capture)p.draw_constants.emplace_back();p.draw(payload<Draw>(bytes),p.layout_word(command.value));p.clear_inputs();break;
    case capture::Op::raw:{auto raw=payload<Raw>(bytes);require(raw.unit==4 || raw.unit==64,"live raw unit");size_t at=sizeof(raw);
        for(unsigned i=0;i<64;++i)if(raw.mask&(UINT64_C(1)<<(63-i))){require(at<=bytes.size() && raw.unit<=bytes.size()-at,"live raw extent");const uint64_t address=uint64_t(raw.address)+i*raw.unit;
            if(address>=p.shadow_device && address+raw.unit<=uint64_t(p.shadow_device)+p.shadow.size())std::memcpy(p.shadow.data()+address-p.shadow_device,bytes.data()+at,raw.unit);
            // shortcut: external raw sources need verified register recipes, add them if route counters are nonzero.
            else p.unknown("external raw constant source",raw.base);at+=raw.unit;}
        require(at==bytes.size(),"live raw trailing bytes");break;}
    case capture::Op::lock:{auto lock=payload<Lock>(bytes);const auto address=physical_offset(lock.address);p.invalidate_textures(address,lock.length);p.invalidate_resolves(address,lock.length);p.texture_locks[lock.header].push_back({address,lock.length});if(p.l4.flags&l4_generation)++p.texture_generation;break;}
    case capture::Op::unlock:{auto lock=payload<Lock>(bytes);if(auto i=p.texture_locks.find(lock.header);i!=p.texture_locks.end()){
        for(auto r:i->second)p.invalidate_textures(r.address,r.length);p.texture_locks.erase(i);if(p.l4.flags&l4_generation)++p.texture_generation;}break;}
    case capture::Op::mapping:
        if(command.address==1){++p.texture_mapping_serial;if(p.l4.flags&l4_generation)p.invalidate_fallback_bindings();else ++p.texture_generation;} // B10: only added pages
        else p.invalidate_textures(0,512u<<20);
        p.lifetimes.clear();if(p.l4.flags&l4_generation)++p.texture_generation;break;
    case capture::Op::clear:p.clear(payload<capture::payload::Clear>(bytes),p.layout_word(command.value));p.clear_inputs();break;
    case capture::Op::resolve:if(p.photo && p.photo->paused)++p.photo->resolves;p.resolve(payload<Resolve>(bytes));p.clear_inputs();break;
    case capture::Op::lifetime:{struct Life {uint32_t address,length;uint64_t generation;};auto life=payload<Life>(bytes);
        require(life.generation && uint64_t(physical_offset(life.address))+life.length<=512u<<20,"invalid live resource lifetime");
        p.lifetimes[life.generation]={physical_offset(life.address),life.length};break;}
    case capture::Op::ring_finish:case capture::Op::readback:case capture::Op::callback:break;
    default:throw std::runtime_error("unexpected live recorder command");
    }
}
void RawDraw::flush_native() {impl_->flush_native();}
void RawDraw::gfx_switch(const GfxValues& v) {
    auto& p=*impl_;
    const bool levels=v.msaa!=p.options.msaa_used,shadow=v.shadow_scale!=p.options.shadow_scale;
    const bool keys=levels || (v.transparency_aa!=p.options.transparency_aa && v.msaa);
    const auto release=[&](Impl::Target& t) {
        const auto free_one=[&](uint32_t d){if(d)p.free_texture_descriptors.push_back(d);};
        if(!t.single || t.single->owned)free_one(t.descriptor); // A native twin's colour descriptor is the device colour's.
        free_one(t.stencil_descriptor);if(t.single){free_one(t.single->depth_samples);free_one(t.single->stencil_samples);}
    };
    // A surface keeps its host samples until its tiles change hands, and a promotion seeds only colour: every surface starts over.
    if(levels){p.edram.fill(nullptr);for(auto& [key,pool]:p.targets)for(auto& t:pool)t->owned_tiles=0;}
    else if(shadow)for(auto& owner:p.edram)if(owner && shadow_surface(owner->key.width,owner->key.height)){--owner->owned_tiles;owner=nullptr;}
    for(auto i=p.targets.begin();i!=p.targets.end();) {
        const auto& [width,height,format,host]=i->first;
        if((levels && host>1) || (shadow && shadow_surface(width,height))){for(auto& t:i->second)release(*t);i=p.targets.erase(i);}
        else ++i;
    }
    if(shadow)for(auto i=p.resolved.begin();i!=p.resolved.end();) { // At the old scale; the game resolves it again before it reads it.
        if(shadow_surface(i->second.wide?i->second.wide:i->second.fetch.width,i->second.fetch.height)) {
            p.invalidate_textures(i->first,i->second.layout.guest_bytes);p.finish_resolve(i->second);
            p.retired_resolved.push_back({p.next_fence,std::move(i->second)});++p.texture_generation;i=p.resolved.erase(i);
        } else ++i;
    }
    if(levels) {
        if(p.auxiliary.valid())p.auxiliary.get(); // Fills multi_pipelines at boot.
        for(auto& twin:p.native_multi)if(twin){release(*twin);twin.reset();}
        p.multi_pipelines.clear(); // The colour seed has the level's sample count.
        p.native_newer=v.msaa!=0;p.draw_samples=1;p.sample_mix_logged=false;
    }
    p.bound.fill({});p.bindings.fill({}); // Each holds a sampler or a target of the old setting.
    p.options.anisotropy=v.anisotropy;p.options.shadow_scale=v.shadow_scale;p.options.msaa=p.options.msaa_used=v.msaa;p.options.transparency_aa=v.transparency_aa;
    if(!keys)return;
    // The running level's keys, for this course now and for later ones. A miss still compiles on demand and the draw waits.
    p.loaded_manifest=pso_manifest_for_level(p.manifest,std::max(v.msaa,1u),v.transparency_aa);
    p.phase_selection=p.loaded_manifest.subset(pso_phase_mask(p.pso_phase_id));
    if(!(p.pso1&pso1_load_enqueue) || !(p.l4b.flags&l4b_manifest) || (p.debug&(white_ps|draw_color)))return;
    p.phase_preparing=true;p.compiler.loading_phase(true);p.enqueue_phase(p.phase_selection);
}
void RawDraw::rescale(NativeTarget color,NativeTarget depth,Scale scale_x,Scale scale_y) {
    // Every host surface and resolved image is at the old scale: all start over, as after an MSAA level change, and the
    // game resolves again before it reads. Called like gfx_switch: between frames, the GPU idle.
    auto& p=*impl_;
    const auto free_one=[&](uint32_t& d){if(d)p.free_texture_descriptors.push_back(d);d=0;};
    const auto release=[&](Impl::Target& t) {
        if(!t.single || t.single->owned)free_one(t.descriptor);
        free_one(t.stencil_descriptor);if(t.single){free_one(t.single->depth_samples);free_one(t.single->stencil_samples);}
    };
    p.edram.fill(nullptr);
    for(auto& [key,pool]:p.targets)for(auto& t:pool)release(*t);
    p.targets.clear();
    for(auto i=p.resolved.begin();i!=p.resolved.end();) {
        p.invalidate_textures(i->first,i->second.layout.guest_bytes);p.finish_resolve(i->second);
        p.retired_resolved.push_back({p.next_fence,std::move(i->second)});++p.texture_generation;i=p.resolved.erase(i);
    }
    for(auto& twin:p.native_multi)if(twin){release(*twin);twin.reset();}
    free_one(p.native_color_srv);free_one(p.native_depth_srv);free_one(p.native_stencil_srv);
    p.native_color=color;p.native_depth=depth;p.native_newer=p.options.msaa_used!=0;p.draw_samples=1;
    p.options.scale_x=scale_x;p.options.scale_y=scale_y;
    p.bound.fill({});p.bindings.fill({});
    core::diagnostic_log("LIVE rescale scale=%gx%g render=%ux%u\n",scale_x.factor(),scale_y.factor(),scale_x.extent(p.options.guest_width),scale_y.extent(720));
}
void RawDraw::finish_textures() {
    auto& p=*impl_;const auto result=p.texture_jobs.finish();
    p.counts.texture_work.ph_tex_decode_ms+=result.decode_ms;
    p.counts.tex1_work.ph_tex_parallel_ms+=result.work.ph_tex_parallel_ms;
    p.counts.tex1_work.tex_parallel_jobs+=result.work.tex_parallel_jobs;
    p.counts.tex1_work.tex_early_jobs+=result.work.tex_early_jobs;
}
size_t RawDraw::pso_pending() {return impl_->compiler.pending_pipelines();}
FrameDraws RawDraw::frame_draws() const {
    const auto& c=impl_->counts;return {c.draws_submitted,c.draws_skipped_not_ready+c.compilation.blits_skipped_not_ready};
}
void RawDraw::timing(Timing& t) {
    auto& p=*impl_;
    for(auto i=p.resolved.begin();i!=p.resolved.end();) {
        if(i->second.generation && !p.lifetimes.contains(i->second.generation)) {
            p.invalidate_textures(i->first,i->second.layout.guest_bytes);p.finish_resolve(i->second);
            p.retired_resolved.push_back({p.next_fence,std::move(i->second)});if(p.l4.flags&l4_generation)++p.texture_generation;i=p.resolved.erase(i);
        } else ++i;
    }
    for(auto c:p.texture_checks) {
        try {auto bytes=p.read_texture(c.range);if(XXH3_64bits(bytes.data(),bytes.size())==c.hash)continue;}
        catch(const TextureReadUnavailable&){++p.counts.textures.read_failures;}
        ++p.counts.textures.read_races;
        core::diagnostic_log("LIVE texture_read_race frame=%llu physical=%08X length=%u\n",p.frame,c.range.address,c.range.length);
    }
    for(const auto& [base,e]:p.resolved)if(e.sequence && !e.sampled)++p.counts.targets.resolve_pending;
    if(p.l4b.flags) {
        for(auto& [key,entry]:p.pipelines)if(!entry.warm && !entry.ordered)p.finish_pipeline(key,entry,true); // Polling would promote the warm backlog.
        for(auto& [key,entry]:p.copy_pipelines)if(!entry.pso && entry.failure.empty() && ready(entry.future)) {
            try {entry.pso=entry.future.get();++p.pipeline_count;if(entry.precompiled)++p.counts.compilation.pso_precompiled;}
            catch(const std::exception& e){entry.failure=e.what();}
        }
        p.counts.compilation.pso_library_hits+=p.pso_library.hits.exchange(0);
        p.counts.compilation.pso_library_misses+=p.pso_library.misses.exchange(0);
        p.counts.compilation.pso_compile_ms+=double(p.pso_library.compile_ns.exchange(0))/1e6;
        p.counts.compilation.pso_library_load_ms+=double(p.pso_library.load_ns.exchange(0))/1e6;
        p.counts.compilation.manifest_shader_missing+=p.manifest_missing.exchange(0);
    }
    p.warm_poll();t.pso_warm_pending=p.warm_pending;
    p.boot2_poll();
    if(p.loadgate_draining) {
        const auto status=p.phase_status(p.loadgate_selection,true,false);
        if(!status.pending) {
            p.loadgate_draining=false;p.compiler.loading_phase(false);
            core::diagnostic_log("PSO_LOADGATE drained phase=%s failed=%zu total=%zu after_release_ms=%.3f\n",pso_phase_name(p.pso_phase_id).c_str(),
                status.failed,status.total,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-p.loadgate_released).count());
        }
    }
    if(p.calib.draining) {
        const auto status=p.phase_status(p.calib.selection,false,false);
        if(!status.pending) {
            p.calib.draining=false;
            if(!p.loadgate_draining && !p.phase_preparing)p.compiler.loading_phase(false);
            core::diagnostic_log("PSO_CALIB phase=%s source=scene_request event=drained failed=%zu total=%zu after_ms=%.3f\n",pso_phase_name(p.calib.id).c_str(),
                status.failed,status.total,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-p.calib.start).count());
        }
    }
    if(p.pso1 && p.phase_preparing){const auto status=p.phase_status(p.phase_selection);if(!status.pending){p.phase_preparing=false;if(!p.loadgate_draining && !p.calib.draining)p.compiler.loading_phase(false);}}
    t.pso_phase_id=p.record_phase_id;t.pso_gate_ms=p.counts.pso_gate_ms;
    p.publish_pso_statistics();
    p.texture_checks.clear();t.textures=p.counts.textures;t.targets=p.counts.targets;
    t.texture_work=p.counts.texture_work;
    t.tex1_work=p.counts.tex1_work;
    if(p.texture_heaps){t.texture_work.tex_heap_bytes=p.texture_heaps->bytes();t.texture_work.tex_heap_chunks=p.texture_heaps->chunks();}
    t.recording.l4c_check_mismatches=p.counts.recording.l4c_check_mismatches;t.recording.l4c_check_races=p.counts.recording.l4c_check_races;
    t.recording.l4c_withheld_texture_overlap=p.counts.recording.l4c_withheld_texture_overlap;p.check_failures.clear();
    p.resolved_this_frame.clear();
    if(p.l4.check)p.texture_index.validate(p.texture_cache,p.page_indexed(),p.owner_indexed());
    if(!p.l4b.flags)for(auto& [key,entry]:p.pipelines)p.finish_pipeline(key,entry); // Round-1 rollback keeps its original accounting order.
    t.draws_submitted=p.counts.draws_submitted;t.draws_skipped_not_ready=p.counts.draws_skipped_not_ready;t.pso_misses=p.counts.pso_misses;t.pso_count=p.pipeline_count;t.shader_misses=p.counts.shader_misses;
    if(p.options.transparency_aa && (p.frame-1)%600==0)core::diagnostic_log("LIVE transparency_aa frame=%llu mode=%u alpha_tested=%u blended=%u additive=%u a2c=%u\n",p.frame,p.options.transparency_aa,p.transparency_alpha_tested,p.transparency_blended,p.transparency_additive,p.transparency_a2c);
    p.transparency_alpha_tested=p.transparency_blended=p.transparency_additive=p.transparency_a2c=0;
    t.unknown_state_words=p.counts.unknown_state_words;t.conflict_stalls=p.counts.conflict_stalls;t.foreign_targets=p.counts.foreign_targets;t.stages=p.counts.stages;t.performance=p.counts.performance;t.compilation=p.counts.compilation;t.compile_waits=std::move(p.counts.compile_waits);t.l4b_active=p.l4b.flags!=0;p.counts={};++p.frame;p.budget.remaining_ms=p.l4b.wait_ms;p.periodic_flush();
    auto& q=p.queries[p.slot];if(q.count) {
        p.list->ResolveQueryData(q.pipeline.Get(),D3D12_QUERY_TYPE_PIPELINE_STATISTICS,0,q.count,q.readback.Get(),0);
        p.list->ResolveQueryData(q.occlusion.Get(),D3D12_QUERY_TYPE_BINARY_OCCLUSION,0,q.count,q.readback.Get(),Impl::query_capacity*sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS));
    }
}
void RawDraw::gpu_timing(size_t slot,Timing& t) {
    for(auto& check:impl_->mirror_checks[slot]) {
        void* data;D3D12_RANGE range{0,check.expected.length};hr(check.readback->Map(0,&range,&data));
        const auto hash=XXH3_64bits(data,check.expected.length);D3D12_RANGE empty{};check.readback->Unmap(0,&empty);
        require(hash==check.expected.hash,"L4C GPU arena readback differs from snapshot");
    }
    impl_->mirror_checks[slot].clear();
    for(auto& dump:impl_->resolve_dumps[slot]) {
        const auto& f=dump.footprint.Footprint;Image image{f.Width,f.Height,std::vector<uint8_t>(size_t(f.Width)*f.Height*4)};
        void* data;D3D12_RANGE range{0,SIZE_T(dump.size)};hr(dump.readback->Map(0,&range,&data));
        for(uint32_t y=0;y<f.Height;++y)std::memcpy(image.bgra.data()+size_t(y)*f.Width*4,
            static_cast<const std::byte*>(data)+dump.footprint.Offset+size_t(y)*f.RowPitch,size_t(f.Width)*4);
        D3D12_RANGE empty{};dump.readback->Unmap(0,&empty);
        std::filesystem::create_directories(dump.path.parent_path());write_png(dump.path,image);
        core::diagnostic_log("LIVE resolve_dump path=%s\n",dump.path.string().c_str());
    }
    impl_->resolve_dumps[slot].clear();
    if(!t.frame)return;
    auto& q=impl_->queries[slot];if(!q.count)return;
    const size_t offset=Impl::query_capacity*sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);
    void* data;D3D12_RANGE range{0,offset+q.count*sizeof(uint64_t)};hr(q.readback->Map(0,&range,&data));
    auto* stats=static_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS*>(data);
    auto* samples=reinterpret_cast<const uint64_t*>(static_cast<const std::byte*>(data)+offset);
    for(uint32_t i=0;i<q.count;++i){t.stages.vs_pass+=stats[i].VSInvocations!=0;t.stages.clip_pass+=stats[i].CPrimitives!=0;t.stages.raster_pass+=stats[i].PSInvocations!=0;t.stages.samples_pass+=samples[i]!=0;}
    D3D12_RANGE empty{};q.readback->Unmap(0,&empty);
}
void RawDraw::guest_size(uint32_t width,uint32_t height) {impl_->buffer_width=width;impl_->buffer_height=height;}
void RawDraw::visible_width(uint32_t width) {impl_->visible=width;}
void RawDraw::resume(uint64_t completed,uint64_t next) {impl_->completed=completed;impl_->next_fence=next;impl_->tables_bound=false;}
void RawDraw::state_log(StateLog* log) {impl_->log=log;}
void RawDraw::capture_constants(bool enabled) {impl_->capture=enabled;impl_->draw_constants.clear();}
std::vector<DrawConstants> RawDraw::take_draw_constants() {return std::exchange(impl_->draw_constants,{});}
void RawDraw::readback(uint32_t address,uint32_t length,const std::function<void()>& submit_wait) {
    auto& p=*impl_;const auto first=physical_offset(address);
    struct Copy {Impl::Resolved* image;ComPtr<ID3D12Resource> buffer,stencil_buffer;D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint,stencil_footprint;uint64_t size,row_bytes,stencil_size;uint32_t rows;std::vector<std::byte> previous;};
    std::vector<Copy> copies;
    for(auto& [base,e]:p.resolved)if((!e.generation || p.lifetimes.contains(e.generation)) && TextureRange{base,e.layout.guest_bytes}.overlaps(first,length)) {
        require(bool(p.options.texture_writer),"GPU-written texture Lock has no guest writer");
        Copy c{};c.image=&e;c.previous=p.read_texture({base,e.layout.guest_bytes});const auto desc=e.resource->GetDesc();
        p.device->GetCopyableFootprints(&desc,0,1,0,&c.footprint,&c.rows,&c.row_bytes,&c.size);
        c.buffer=p.buffer(c.size,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
        p.transition(e.resource.Get(),e.state,D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION from{},to{};from.pResource=e.resource.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.pResource=c.buffer.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;to.PlacedFootprint=c.footprint;
        p.list->CopyTextureRegion(&to,0,0,0,&from,nullptr);
        if(e.stencil) {
            const auto desc=e.stencil->GetDesc();p.device->GetCopyableFootprints(&desc,0,1,0,&c.stencil_footprint,nullptr,nullptr,&c.stencil_size);
            c.stencil_buffer=p.buffer(c.stencil_size,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
            p.transition(e.stencil.Get(),e.stencil_state,D3D12_RESOURCE_STATE_COPY_SOURCE);from.pResource=e.stencil.Get();to.pResource=c.stencil_buffer.Get();to.PlacedFootprint=c.stencil_footprint;
            p.list->CopyTextureRegion(&to,0,0,0,&from,nullptr);
        }
        copies.push_back(std::move(c));
    }
    if(copies.empty())return;
    ++p.counts.targets.readback_locks;const auto start=std::chrono::steady_clock::now();submit_wait();
    for(auto& c:copies) {
        auto& e=*c.image;void* data;D3D12_RANGE range{0,SIZE_T(c.size)};hr(c.buffer->Map(0,&range,&data));
        std::vector<std::byte> pixels(size_t(c.row_bytes)*c.rows);
        for(uint32_t y=0;y<c.rows;++y)std::memcpy(pixels.data()+size_t(y)*c.row_bytes,static_cast<std::byte*>(data)+c.footprint.Offset+size_t(y)*c.footprint.Footprint.RowPitch,size_t(c.row_bytes));
        D3D12_RANGE empty{};c.buffer->Unmap(0,&empty);
        std::vector<std::byte> stencil;
        if(c.stencil_buffer) {
            D3D12_RANGE range{0,SIZE_T(c.stencil_size)};hr(c.stencil_buffer->Map(0,&range,&data));const auto image_width=e.wide?e.wide:e.fetch.width;const auto [sx,sy]=p.scaling(image_width,e.fetch.height);const auto width=sx.extent(image_width),height=sy.extent(e.fetch.height);
            stencil.resize(size_t(width)*height);for(uint32_t y=0;y<height;++y)std::memcpy(stencil.data()+size_t(y)*width,static_cast<std::byte*>(data)+c.stencil_footprint.Offset+size_t(y)*c.stencil_footprint.Footprint.RowPitch,width);
            c.stencil_buffer->Unmap(0,&empty);
        }
        if(e.wide) {
            // B4: a widened screen resolve goes back to guest memory at the title's own size (nearest columns).
            const auto [sx,sy]=p.scaling(e.fetch.width,e.fetch.height);const auto [wx,wy]=p.scaling(e.wide,e.fetch.height);
            const uint32_t narrow=sx.extent(e.fetch.width),wide=wx.extent(e.wide),height=sy.extent(e.fetch.height);
            require(narrow && wide>=narrow && c.row_bytes%wide==0 && c.rows==height,"wide resolve readback extent");
            pixels=wide_resolve_squeeze(pixels,narrow,wide,height,size_t(c.row_bytes/wide));
            if(!stencil.empty())stencil=wide_resolve_squeeze(stencil,narrow,wide,height,1);
        }
        const auto [guest_x,guest_y]=p.scaling(e.fetch.width,e.fetch.height);
        auto guest=texture_guest(pixels,e.layout,e.fetch.endian,guest_x,guest_y,c.previous,stencil);
        p.options.texture_writer(e.fetch.base,e.generation,guest);
        p.transition(e.resource.Get(),e.state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    p.counts.targets.readback_wait_ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
}
}
