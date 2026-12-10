// SPDX-License-Identifier: GPL-3.0-or-later
// B4g/R0c reference retained only in the diagnostic equivalence test; do not use in the game.
#include "capture_reference.h"
#include "capture/writer.h"
#include "diagnostics.h"
#include "shaders/container.h"
#include "shaders/dxc.h"
#include "guest_device.h"
#include <Windows.h>
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <numeric>

namespace core::capture {
thread_local uint32_t ReferenceCapture::pc_=0;
thread_local uint32_t ReferenceCapture::lr_=0;
namespace {
void need(bool b,const char* why) { if(!b)throw std::runtime_error(why); }
uint64_t id(const BlockPtr& p) { return Registry::id(p); }
void merge_range(std::vector<std::pair<uint32_t,uint32_t>>& ranges,uint32_t first,uint32_t end) {
    if(first==end)return;
    auto at=std::lower_bound(ranges.begin(),ranges.end(),first,[](auto range,uint32_t first){return range.second<first;});
    if(at!=ranges.end() && at->first<=first && at->second>=end)return;
    auto last=at;
    while(last!=ranges.end() && last->first<=end){first=std::min(first,last->first);end=std::max(end,last->second);++last;}
    at=ranges.erase(at,last);ranges.insert(at,{first,end});
}
bool lifetime_observer(uint32_t pc) {
    return pc==0x824ED770 || pc==0x824ED588 || pc==0x824F0F18 || pc==0x824F0FF0 || pc==0x824F1F50;
}
uint32_t constant_groups(uint32_t pc) {
    switch(pc) {
    case 0x824EB758:return 1;case 0x824EB830:return 2;
    case 0x824EB908:return 16;case 0x824EB968:return 32;
    case 0x824EB9C8:return 4;case 0x824EBA20:return 8;
    case 0x824EBD08:case 0x824EBB00:case 0x82500B38:case 0x82503C78:case 0x82504318:return 63;
    default:return 0;
    }
}
#if CORE_CAPTURE_MODE >= 2
double cpu_ms() {
    FILETIME created,exited,kernel,user;
    if(!GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user))return 0;
    auto value=[](FILETIME f){return uint64_t(f.dwLowDateTime)|(uint64_t(f.dwHighDateTime)<<32);};
    return double(value(kernel)+value(user))/10000.0;
}
using Clock=std::chrono::steady_clock;
double ms(Clock::duration d) { return std::chrono::duration<double,std::milli>(d).count(); }
struct StageTimer {
    double& total;
    inline static thread_local StageTimer* active=nullptr;
    StageTimer* parent=active;
    Clock::time_point start=Clock::now();
    explicit StageTimer(double& total):total(total) {
        if(parent)parent->total+=ms(start-parent->start);
        active=this;
    }
    ~StageTimer() {
        const auto end=Clock::now();total+=ms(end-start);active=parent;
        if(parent)parent->start=end;
    }
};
struct WorkerTimer {
    std::atomic<double>& wall;
    std::atomic<double>& cpu;
    Clock::time_point start=Clock::now();
    double spent=cpu_ms();
    ~WorkerTimer() {
        wall.fetch_add(ms(Clock::now()-start),std::memory_order_relaxed);
        cpu.fetch_add(std::max(0.0,cpu_ms()-spent),std::memory_order_relaxed);
    }
};
#endif
uint32_t physical(uint32_t value) {
    if(value>=0xE0000000u)return value;
    const uint64_t address=0xDFFFF000ull+(value&0x1FFFFFFFu);
    need(address<=UINT32_MAX,"capture physical view overflows");return uint32_t(address);
}
struct TextureLayout {
    uint32_t width,height,pitch,format,tiled,row,rows,length;
    bool decoded;
};
TextureLayout texture_layout(const uint32_t* fetch) {
    TextureLayout v{};v.width=(fetch[2]&8191)+1;v.height=((fetch[2]>>13)&8191)+1;
    v.pitch=(fetch[0]>>22)&511;v.format=fetch[1]&63;v.tiled=fetch[0]>>31;
    uint32_t block=1,size=0;
    switch(v.format){case 2:size=1;break;case 6:size=4;break;case 18:block=4;size=8;break;case 19:case 20:block=4;size=16;break;}
    const uint32_t blocks=(std::max(v.pitch*32,v.width)+block-1)/block;
    const uint64_t raw_row=uint64_t(blocks)*size;
    const uint64_t row=v.tiled?uint64_t((blocks+31)&~31u)*size:(raw_row+255)&~UINT64_C(255);
    const uint32_t rows=v.tiled?(((v.height+block-1)/block+31)&~31u):(v.height+block-1)/block;
    const uint64_t length=row*rows;
    // U texture_fetch.cpp:32..63; O native_formats.cpp:811..875; Xenos linear rows align to 256.
    v.decoded=v.pitch && v.pitch*32>=v.width && (fetch[0]&3)==2 && ((fetch[5]>>9)&3)==1 && !(fetch[1]&0x400) && !(fetch[2]>>26) &&
        !(fetch[4]&0x3FC) && !(fetch[5]&0x800) && size && (!v.tiled || size>=4) && row<=UINT32_MAX && length && length<=UINT32_MAX;
    if(v.decoded){v.row=uint32_t(row);v.rows=rows;v.length=uint32_t(length);}
    return v;
}
template<class T> T fixed(const BlockPtr& p) { T v;need(p && p->bytes.size()>=sizeof(v),"short capture block");std::memcpy(&v,p->bytes.data(),sizeof(v));return v; }
std::span<const std::byte> as_bytes(const std::vector<uint8_t>& b) { return std::as_bytes(std::span(b)); }
std::vector<uint8_t> reflection_bytes(const sfr::shaders::Reflection& r) {
    std::vector<uint8_t> b;
    auto word=[&](uint32_t n){for(unsigned j=0;j<4;++j)b.push_back(uint8_t(n>>(j*8)));};
    word(1);
    for(const auto* ranges:{&r.floats,&r.booleans,&r.integers}) {
        word(uint32_t(ranges->size()));for(auto range:*ranges){word(range.first);word(range.count);}
    }
    word(uint32_t(r.vertex_fetches.size()));
    for(auto f:r.vertex_fetches)for(auto n:{f.instruction,f.slot,f.source_register,f.source_component,f.stride_words,f.format,f.signed_format,f.integer,uint32_t(f.offset_words),uint32_t(f.exponent_adjust),f.rounded_index})word(n);
    for(const auto* slots:{&r.textures,&r.samplers}) {word(uint32_t(slots->size()));for(auto n:*slots)word(n);}
    word(uint32_t(r.interpolators.size()));for(auto v:r.interpolators){word(v.index);word(v.usage);word(v.usage_index);word(v.register_index);}
    word(r.fetch_descriptor_bytes);return b;
}
}
class ReferenceCapture::Scope {
    ReferenceCapture& c;
    bool valid_=false;
#if CORE_CAPTURE_MODE >= 2
    Clock::time_point wall;double cpu=0;bool outer=false;
    std::optional<StageTimer> stage;
#endif
public:
    explicit Scope(ReferenceCapture& capture):c(capture) {
        if(!c.on_owner()){c.reject("observer");return;}
        valid_=true;
        if(c.foreign_failure_.load(std::memory_order_acquire) && c.foreign_failure_.exchange(false,std::memory_order_acq_rel))c.failure("foreign observer failure or second graphics producer");
#if CORE_CAPTURE_MODE >= 2
        outer=c.scope_depth_++==0;
        if(outer){wall=Clock::now();stage.emplace(c.observers_ms_);cpu=cpu_ms();}
#endif
        try {
            // Null has consumed prior packets; retire their table before it exhausts the bounded pool.
            if(!c.draining_ && c.registry_.collection_due())c.collect();
            c.drain();
        }catch(...) {
#if CORE_CAPTURE_MODE >= 2
            --c.scope_depth_;
#endif
            throw;
        }
    }
    explicit operator bool() const {return valid_;}
    ~Scope() {
        if(!valid_)return;
#if CORE_CAPTURE_MODE >= 2
        if(outer){
            const auto spent=cpu_ms()-cpu;stage.reset();c.capture_cpu_+=spent;c.capture_wall_+=ms(Clock::now()-wall);
        }--c.scope_depth_;
#endif
    }
};
ReferenceCapture::ReferenceCapture(GuestMemory& memory):memory_(memory) {
#if CORE_CAPTURE_MODE >= 2
    if(const auto value=std::getenv("CORE_CAPTURE_PROBE");value && std::strcmp(value,"1")==0)probe_=std::make_unique<Probe>();
#endif
#if CORE_CAPTURE_MODE == 3
    writer_=Writer::from_environment();
#endif
    try { registration_worker_=std::jthread([this](std::stop_token stop) {
        for(;;) {
            std::packaged_task<Reflections()> job;
            {
                std::unique_lock lock(registration_mutex_);
                registration_ready_.wait(lock,[&]{return stop.stop_requested() || !registration_jobs_.empty();});
                if(stop.stop_requested())return;
                job=std::move(registration_jobs_.front());registration_jobs_.pop_front();
            }
#if CORE_CAPTURE_MODE >= 2
            WorkerTimer timer{registration_worker_ms_,registration_worker_cpu_ms_};
#endif
            job();
        }
    }); } catch(...) { handle_failure(); }
}
ReferenceCapture::~ReferenceCapture() {
    registration_worker_.request_stop();registration_ready_.notify_one();
    if(registration_worker_.joinable())registration_worker_.join();
    report_summary();
}
bool ReferenceCapture::on_owner() const { return owner_.load(std::memory_order_acquire)==GetCurrentThreadId(); }
bool ReferenceCapture::producer(const char* entry) {
    auto owner=owner_.load(std::memory_order_acquire);const auto current=GetCurrentThreadId();
    if(!owner && owner_.compare_exchange_strong(owner,current,std::memory_order_acq_rel)) {
        core::diagnostic_log("S2_OWNER tid=%lu entry=%s\n",current,entry);return true;
    }
    if(owner==current)return true;
    reject(entry);return false;
}
void ReferenceCapture::reject(const char* entry) noexcept {
    foreign_calls_.fetch_add(1,std::memory_order_relaxed);
    foreign_failure_.store(true,std::memory_order_release);
    if(!rejected_calls_.fetch_add(1,std::memory_order_relaxed))
        std::fprintf(stderr,"S2_FOREIGN entry=%s tid=%lu owner=%u pc=0x%08X lr=0x%08X action=reject\n",entry,GetCurrentThreadId(),owner_.load(),pc_,lr_);
}
void ReferenceCapture::enqueue(std::function<void()> event) {
    std::lock_guard lock(observer_mutex_);
    enqueue_locked(std::move(event));
}
void ReferenceCapture::enqueue_locked(std::function<void()> event) {
    observers_.push_back(std::move(event));observers_pending_.store(true,std::memory_order_release);
    foreign_calls_.fetch_add(1,std::memory_order_relaxed);
}
void ReferenceCapture::drain() {
    if(draining_ || !observers_pending_.load(std::memory_order_acquire))return;
#if CORE_CAPTURE_MODE >= 2
    StageTimer timer{handoff_ms_};
#endif
    std::deque<std::function<void()>> events;
    {std::lock_guard lock(observer_mutex_);events.swap(observers_);observers_pending_.store(false,std::memory_order_release);}
    const auto pc=pc_,lr=lr_;draining_=true;
    try {for(auto& event:events)event();}
    catch(...) {draining_=false;site(pc,lr);throw;}
    draining_=false;site(pc,lr);
}
void ReferenceCapture::report_summary() noexcept {
    if(summary_reported_.test_and_set(std::memory_order_relaxed))return;
#if CORE_CAPTURE_MODE >= 2
    if(probe_)try {probe_->report_summary();}catch(...) {std::fprintf(stderr,"S2_PROBE error=summary-failed\n");}
#endif
    const auto foreign_frames=foreign_frames_.load();
    std::fprintf(stderr,"S2_SUMMARY frames=%llu draws_captured=%llu packets=%llu failures=%llu foreign_calls=%llu skipped_frames=%llu mode=%u\n",
        summary_frames_.load()+foreign_frames,summary_draws_.load(),summary_packets_.load(),
        failures_.load()+uint64_t(foreign_failure_.load()),foreign_calls_.load(),skipped_frames_.load()+foreign_frames,CORE_CAPTURE_MODE);
#if CORE_CAPTURE_MODE == 3
    std::fprintf(stderr,"S2_CONTRACT contract_violations=%llu\n",contract_violations_.load(std::memory_order_relaxed));
#endif
    std::fflush(stderr);
}
void ReferenceCapture::report_failure(const char* reason) noexcept {
    if(failure_reported_.test_and_set(std::memory_order_relaxed))return;
    std::fprintf(stderr,"S2_FAILURE frame=%llu sequence=%llu pc=0x%08X lr=0x%08X live_bytes=%llu reason=\"%s\"\n",frame_,sequence_,pc_,lr_,registry_.live_bytes(),reason);
}
void ReferenceCapture::failure(const char* reason) noexcept {
    if(!on_owner()){reject("failure");return;}
    if(failed_)return;
    report_failure(reason);
    failed_=true;failures_.store(failures_.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);++frame_failures_;if(!capture_failures_first_frame_)capture_failures_first_frame_=frame_;
    // Replay is refused before diagnostic allocation; reporting OOM must not escape failure().
    try {null_.unverified();}catch(...) {}
    snapshot_device_=0;
    // A failed writer/packet cannot establish contents for any later use.
    resources_.clear();resource_stamps_.clear();resource_draws_.clear();physical_cache_.clear();physical_allocations_.clear();unmapped_.clear();surfaces_.clear();surface_keys_.clear();surface_descriptions_.clear();surface_views_.clear();edram_.reset();
    // Registration outlives a failed frame; only the captured contents/writer are discarded.
    locks_.clear();ring_ranges_.clear();ring_key_.reset();
    try {std::lock_guard guard(observer_mutex_);writer_ranges_.clear();}catch(...) {}
    constants_.reset();plain_constants_.reset();raw_constants_.reset();state_.reset();declaration_.reset();bindings_.reset();vertices_.reset();index_.reset();empty_targets_.reset();targets_.reset();target_entries_.clear();active_targets_={};constant_blobs_.fill({});raw_writes_.clear();raw_write_bytes_.clear();callbacks_.clear();
    raw_cache_={};raw_constant_key_.clear();
    mirrored_device_=0;
    immediate_.reset();immediate_bytes_.reset();immediate_stamp_={};
    texture_cache_.fill({});
    binding_deps_.clear();vertex_deps_.clear();
    registry_.retire_lease();
}
void ReferenceCapture::handle_failure() {
#if CORE_CAPTURE_MODE == 3
    if(!on_owner())reject("observer-failure");
    else {try {throw;}catch(const std::exception& e){report_failure(e.what());}catch(...){report_failure("unknown exception");}}
    throw;
#else
    try {throw;}catch(const std::exception& e){failure(e.what());}catch(...){failure("unknown exception");}
#endif
}
void ReferenceCapture::unverified() {
    null_.unverified();
}
uint32_t ReferenceCapture::word(uint32_t address) {
    if(snapshot_device_ && address>=snapshot_device_ && uint64_t(address)+4<=uint64_t(snapshot_device_)+device_bytes_.size()) {
        uint32_t value;std::memcpy(&value,device_bytes_.data()+address-snapshot_device_,4);return __builtin_bswap32(value);
    }
    return guest_word(address);
}
uint32_t ReferenceCapture::guest_word(uint32_t address) {
    need(memory_.is_committed(address,4),"unmapped capture word");
    uint32_t value;memory_.read(address,&value,4);return __builtin_bswap32(value);
}
const ReferenceCapture::Program* ReferenceCapture::program(uint32_t device,bool vertex) {
    const auto object=word(device+(vertex?12872:12868));
    const uint32_t options=1u|(!vertex && (word(device+10556)&8)?4u:0u);
    const auto it=programs_.find(object);if(it==programs_.end())return nullptr;
    auto& shader=*it->second;
    if(!shader.ready) {
#if CORE_CAPTURE_MODE >= 2
        StageTimer timer{registration_ms_};
#endif
        const auto& reflected=shader.pending.get();
        shader.key=reflected.key;
        need((shader.key.type==sfr::shaders::ShaderType::vertex)==vertex,"capture shader stage mismatch");
        for(const auto& [raw,prior]:shaders_)if(prior->ready)
            need(prior->key.hash!=shader.key.hash || prior->key.type!=shader.key.type,"shader key collision has conflicting container bytes");
        for(size_t i=0;i<(vertex?1u:2u);++i) {
            c::ShaderProgram p{};p.key={shader.key.hash,c::ShaderStage(shader.key.type),i?5u:1u,sfr::shaders::translator_version,0};p.container={id(shader.container)};
            std::vector<BlockPtr> deps{shader.container};
            if(reflected.valid[i]) {
                shader.programs[i].reflection=reflected.values[i];
                auto raw=reflection_bytes(reflected.values[i]);auto b=registry_.blob(as_bytes(raw));p.reflection={id(b)};deps.push_back(b);
            }
            shader.programs[i].block=registry_.add(c::BlockKind::shader_program,p,std::move(deps));
        }
        shader.ready=true;
#if CORE_CAPTURE_MODE == 3
        core::diagnostic_log("S2_SHADER registered object=0x%08X key=%016llX stage=%u reflection=%u\n",object,shader.key.hash,uint32_t(shader.key.type),reflected.valid[0]);
#endif
        shader.pending={};
    }
    need((shader.key.type==sfr::shaders::ShaderType::vertex)==vertex,"capture shader stage mismatch");
    return &shader.programs[options==5?1:0];
}
std::vector<std::byte> ReferenceCapture::bytes(uint32_t address,uint32_t length) {
    std::vector<std::byte> result(length);read(address,result);return result;
}
std::vector<std::byte> ReferenceCapture::physical_bytes(uint32_t address,uint32_t length,uint64_t generation) {
#if CORE_CAPTURE_MODE >= 2
    const auto begin=Clock::now();
#endif
    auto result=memory_.snapshot_physical(address,length,generation);
#if CORE_CAPTURE_MODE >= 2
    snapshot_bytes_+=length;++copies_;largest_copy_=std::max<uint64_t>(largest_copy_,length);
    largest_copy_ms_=std::max(largest_copy_ms_,ms(Clock::now()-begin));
#endif
    return result;
}
void ReferenceCapture::read(uint32_t address,std::span<std::byte> result) {
#if CORE_CAPTURE_MODE >= 2
    const auto begin=Clock::now();
#endif
    if(snapshot_device_ && address>=snapshot_device_ && uint64_t(address)+result.size()<=uint64_t(snapshot_device_)+device_bytes_.size())
        std::copy_n(device_bytes_.begin()+address-snapshot_device_,result.size(),result.begin());
    else {need(memory_.is_committed(address,result.size()),"unmapped capture bytes");memory_.read(address,result.data(),result.size());}
#if CORE_CAPTURE_MODE >= 2
    snapshot_bytes_+=result.size();++copies_;largest_copy_=std::max<uint64_t>(largest_copy_,result.size());
    largest_copy_ms_=std::max(largest_copy_ms_,ms(Clock::now()-begin));
#endif
}
BlockPtr ReferenceCapture::own(uint32_t address,uint32_t length) { return registry_.blob(bytes(address,length)); }
void ReferenceCapture::ResourceStamp::clean(uint32_t first,uint32_t end) {
    if(first==end)return;
    auto at=std::lower_bound(dirty.begin(),dirty.end(),first,[](auto range,uint32_t first){return range.second<=first;});
    while(at!=dirty.end() && at->first<end) {
        const auto [begin,last]=*at;
        if(begin<first) {
            at->second=first;++at;
            if(last>end){dirty.insert(at,{end,last});return;}
        } else if(last>end){at->first=end;return;}
        else at=dirty.erase(at);
    }
}
ReferenceCapture::ResourceStamp& ReferenceCapture::watch_resource(const GuestMemory::PhysicalLifetime& life) {
    auto& stamp=resource_stamps_[life.generation];
    if(memory_.capture_changed(stamp.watch,life.address,life.size,true))for(auto page:stamp.watch.changed_pages) {
        const auto first=std::max<uint64_t>(life.address,uint64_t(page)*GuestMemory::page_size);
        const auto end=std::min<uint64_t>(uint64_t(life.address)+life.size,uint64_t(page+1)*GuestMemory::page_size);
        merge_range(stamp.dirty,uint32_t(first-life.address),uint32_t(end-life.address));
    }
    return stamp;
}
Registry::Resource& ReferenceCapture::resource(uint32_t address,uint32_t length,c::ResourceKind kind,uint32_t writer_header,uint32_t consumed_offset) {
    GuestMemory::validate(address,length);
    need(consumed_offset<=length,"capture consumed offset outside resource");
    const auto mapping=memory_.mapping_generation();const auto range=std::pair(address,length);
    auto cached=std::lower_bound(physical_cache_.begin(),physical_cache_.end(),range,[](const auto& entry,auto key){return std::pair(entry.address,entry.length)<key;});
    if(cached==physical_cache_.end() || std::pair(cached->address,cached->length)!=range)
        cached=physical_cache_.insert(cached,{address,length,UINT64_MAX,{}});
    cached->frame=frame_;
    if(cached->mapping!=mapping){memory_.try_physical_lifetime(address,length,cached->life);cached->mapping=mapping;cached->resource=nullptr;
#if CORE_CAPTURE_MODE >= 2
        physical_misses_+=!cached->life.generation;
#endif
    }
    const auto life=cached->life;
    if(!life.generation) {
        // Unknown mapped views remain inspectable; they never authorize a snapshot.
        auto key=std::tuple(address,length,kind);auto it=unmapped_.find(key);
        if(it!=unmapped_.end() && it->second.mapping_generation!=mapping){unmapped_.erase(it);it=unmapped_.end();}
        if(it==unmapped_.end())it=unmapped_.emplace(key,registry_.create(address,length,++synthetic_,kind,c::StorageKind::unclassified)).first;
        it->second.mapping_generation=mapping;it->second.observed_frame=frame_;
        null_.unverified(id(it->second.resource));return it->second;
    }
    // These ledgers enumerate all active owner writers, including aliases.
    if(!locks_.empty() || !ring_ranges_.empty()) {
        const auto first=resources_.lower_bound({life.generation,0,0,c::ResourceKind{}});
        const auto last=resources_.upper_bound({life.generation,UINT32_MAX,UINT32_MAX,c::ResourceKind(UINT32_MAX)});
        for(auto active=first;active!=last;++active)if(active->second.writers) {
            const auto& [key,r]=*active;
            const bool own_writer=writer_header && locks_.contains(writer_header) && std::any_of(locks_.at(writer_header).begin(),locks_.at(writer_header).end(),[&](const auto& w){return w.resource==key;});
            need(own_writer,"capture physical allocation has an active writer/alias");
        }
    }
    // Fetch ranges vary on every draw; only the memory owner's allocation is a lifetime.
    Registry::Resource* result_ptr=cached->kind==kind?cached->resource:nullptr;
    if(!result_ptr) {
        const auto key=std::tuple(life.generation,life.address,life.size,kind);
        auto it=resources_.find(key);
        if(it==resources_.end()) {
            if(!physical_allocations_.contains(life.generation)) {
                c::ProvenanceRange range{};range.source_guest_address=life.address;range.byte_length=life.size;
                auto p=registry_.section(c::BlockKind::provenance,c::Provenance{},&c::Provenance::ranges,std::span<const c::ProvenanceRange>(&range,1));
                c::Allocation a{};a.generation=life.generation;a.byte_length=life.size;a.storage=c::StorageKind::guest_view;a.provenance={id(p)};
                physical_allocations_[life.generation]=registry_.add(c::BlockKind::allocation,a,{p});
            }
            auto r=registry_.create(life.address,life.size,life.generation,kind,c::StorageKind::guest_view,physical_allocations_.at(life.generation));
            const auto first=resources_.lower_bound({life.generation,0,0,c::ResourceKind{}});
            const auto last=resources_.upper_bound({life.generation,UINT32_MAX,UINT32_MAX,c::ResourceKind(UINT32_MAX)});
            if(first!=last)registry_.share(r,first->second);
            it=resources_.emplace(key,std::move(r)).first;
        }
        result_ptr=&it->second;cached->kind=kind;cached->resource=result_ptr;
    }
    auto& result=*result_ptr;
    result.mapping_generation=mapping;
    if(!writer_header) {
        address+=consumed_offset;length-=consumed_offset;
        registry_.check(result,life.generation,address-result.address,length);
        auto& checked=resource_draws_[life.generation];
        if(!snapshot_device_ || checked.sequence!=sequence_+1 || address<checked.first || uint64_t(address)+length>checked.end) {
            const bool observed=resource_stamps_.contains(life.generation);
            auto& stamp=watch_resource(life);
            const auto offset=address-life.address,end=offset+length;
            merge_range(stamp.ranges,offset,end);
            auto version=fixed<c::ResourceVersion>(result.version);
#if CORE_CAPTURE_MODE == 3
            const auto observation=id(result.cpu_observation);
#endif
            if(!version.bytes.value && version.origin==c::ContentOrigin::unclassified && !observed) {
                // First use establishes only the consumed bytes, never an allocation's unused capacity.
                auto input=physical_bytes(address,length,life.generation);
                registry_.begin(result,life.generation);registry_.complete(result,life.generation,address-life.address,input,pc_,lr_);
            } else {
#if CORE_CAPTURE_MODE == 3
                // Unknown/GPU bytes need a verification baseline too; observing them never classifies GPU output.
                auto baseline=result.cpu_observation;
                if(!baseline || baseline->header().byte_length!=baseline->bytes.size()) {
                    std::vector<std::pair<uint32_t,uint32_t>> holes;uint32_t covered=offset;
                    if(baseline)for(auto span:baseline->spans) {
                        if(span.offset>=end)break;
                        if(span.offset+span.length<=covered)continue;
                        if(span.offset>covered)holes.emplace_back(covered,span.offset);
                        covered=std::min(end,span.offset+span.length);
                    }
                    if(covered<end)holes.emplace_back(covered,end);
                    for(auto [first,last]:holes)baseline=registry_.patch(baseline,life.size,first,physical_bytes(life.address+first,last-first,life.generation));
                    result.cpu_observation=baseline;
                }
#endif
                if(result.cpu_observation) {
                    auto prior=result.cpu_observation;
                    auto matches=[&](uint32_t begin,uint32_t size) {
                        // Lifetime is validated above; the guest producer synchronizes this consumed range.
                        need(memory_.is_committed(begin,size),"unmapped capture resource bytes");
                        const auto input=std::as_bytes(std::span(memory_.base()+begin,size));
#if CORE_CAPTURE_MODE >= 2
                        resource_compare_bytes_+=size;
#endif
                        // Unknown exterior bytes stay unknown; only established spans can be compared.
                        if(prior->spans.empty()) {
                            return registry_.matches(prior,begin-life.address,input);
                        } else {
                            auto at=std::lower_bound(prior->spans.begin(),prior->spans.end(),begin-life.address,[](const auto& span,uint32_t offset){return uint64_t(span.offset)+span.length<=offset;});
                            for(;at!=prior->spans.end() && uint64_t(life.address)+at->offset<uint64_t(begin)+size;++at) {
                                const auto& span=*at;
                                const auto first=std::max<uint64_t>(begin,uint64_t(life.address)+span.offset);
                                const auto last=std::min<uint64_t>(uint64_t(begin)+size,uint64_t(life.address)+span.offset+span.length);
                                if(first<last && !registry_.matches(span.block,uint32_t(span.source+first-life.address-span.offset),input.subspan(size_t(first-begin),size_t(last-first))))return false;
                            }
                            return true;
                        }
                    };
                    auto compare=[&](uint32_t begin,uint32_t size) {
                        if(matches(begin,size))return;
                        auto copy=physical_bytes(begin,size,life.generation);
                        registry_.begin(result,life.generation);registry_.complete(result,life.generation,begin-life.address,copy,pc_,lr_,false);
                        prior=result.cpu_observation;
#if CORE_CAPTURE_MODE >= 2
                        ++direct_invalidations_;
#endif
                    };
                    auto compare_pages=[&](uint32_t first,uint32_t last) {
                        for(uint64_t begin=first;begin<last;) {
                            const auto end=std::min<uint64_t>(last,(begin/GuestMemory::page_size+1)*GuestMemory::page_size);
                            compare(uint32_t(begin),uint32_t(end-begin));begin=end;
                        }
                    };
                    // B4f: only frame polls and synchronized writers authorize production reads.
                    auto at=std::lower_bound(stamp.dirty.begin(),stamp.dirty.end(),offset,[](auto range,uint32_t first){return range.second<=first;});
                    for(;at!=stamp.dirty.end() && at->first<end;++at) {
                        const auto first=std::max(offset,at->first),last=std::min(end,at->second);
                        compare_pages(life.address+first,life.address+last);
                    }
#if CORE_CAPTURE_MODE == 3
                    if(!matches(address,length)) {
                        ++frame_contract_violations_;
                        if(++contract_violations_<=8)core::diagnostic_log("S2_CONTRACT_VIOLATION frame=%llu sequence=%llu pc=0x%08X address=0x%08X size=%u\n",frame_,sequence_+1,pc_,address,length);
                        unverified();compare_pages(address,address+length);
                    }
#endif
                }
            }
            stamp.clean(offset,end);
            const bool changed=id(result.version)!=version.header.id;
            if(changed
#if CORE_CAPTURE_MODE == 3
               || observation!=id(result.cpu_observation)
#endif
            ) {
                const auto aliases_first=resources_.lower_bound({life.generation,0,0,c::ResourceKind{}});
                const auto aliases_last=resources_.upper_bound({life.generation,UINT32_MAX,UINT32_MAX,c::ResourceKind(UINT32_MAX)});
                for(auto alias=aliases_first;alias!=aliases_last;++alias)if(&alias->second!=&result) {
                    if(changed)registry_.share(alias->second,result);
#if CORE_CAPTURE_MODE == 3
                    else alias->second.cpu_observation=result.cpu_observation;
#endif
                }
            }
            if(snapshot_device_) {
                const auto end=uint64_t(address)+length;
                if(checked.sequence==sequence_+1 && address<=checked.end && end>=checked.first){checked.first=std::min<uint64_t>(checked.first,address);checked.end=std::max(checked.end,end);}
                else checked={sequence_+1,address,end};
            }
        }
    }
    return result;
}
bool ReferenceCapture::SurfaceDescription::same(const SurfaceDescription& b) const {
    return storage==b.storage && offset==b.offset && length==b.length && pitch==b.pitch && format==b.format && aspects==b.aspects && extent.width==b.extent.width && extent.height==b.extent.height && extent.depth==b.extent.depth && extent.samples==b.extent.samples;
}
Registry::Resource& ReferenceCapture::surface(uint32_t handle,uint32_t slot,uint32_t device) {
    need(handle && memory_.is_committed(handle,48),"unmapped capture surface header");
    std::array<uint32_t,16> key{};for(uint32_t i=0;i<12;++i)key[i]=word(handle+i*4);
    key[12]=word(device+0x35BC);key[13]=word(device+0x35C0);key[14]=word(device+0x35CC);key[15]=slot==4;
    if(surfaces_.contains(handle) && surface_keys_.at(handle)==key)return *surfaces_.at(handle);
    SurfaceDescription d;
    if((handle==GuestDevice::color || handle==GuestDevice::depth) && (slot==4)==(handle==GuestDevice::depth) && key[12] && key[13] && key[14]<=2) {
        // Explicit host-default storage, never fabricated eDRAM fields in the zero header.
        d.storage=c::StorageKind::host_default;d.extent={key[12],key[13],1,1u<<key[14]};d.pitch=key[12];d.format=slot==4?1:0;d.aspects=slot==4?6:1;
        d.length=uint64_t(d.extent.width)*d.extent.height*d.extent.samples*4;
    } else {
        // Original 824F39B0 packs +24/+28/+36/+40/+44; 824F3FC0 bounds allocation to 2048 tiles.
        const auto mode=(key[6]>>16)&3,base=key[7]&0xFFF,format=(key[7]>>16)&15;
        const bool depth=(key[10]&63)==22 || (key[10]&63)==23;
        const bool known_format=slot==4?depth && format<=1:!depth && (format<=7 || format==10 || format==12 || format==14 || format==15);
        const uint64_t offset=uint64_t(base)*5120,length=key[11],capacity=2048ull*5120;
        if((key[0]&0x8010000Fu)==0x80100004u && mode<=2 && (key[6]&0x3FFF) && known_format && length && length%5120==0 && offset<=capacity && length<=capacity-offset) {
            d.storage=c::StorageKind::edram;d.offset=offset;d.length=length;d.pitch=key[6]&0x3FFF;d.format=format;d.aspects=slot==4?6:1;
            d.extent={((key[9]>>18)&0x3FFF)+1,((key[9]>>3)&0x7FFF)+1,1,1u<<mode};
        }
    }
    if(surfaces_.contains(handle) && surface_descriptions_.at(handle).same(d)) {
        surface_keys_[handle]=key;return *surfaces_.at(handle);
    }
    need(d.length<=UINT32_MAX,"capture surface span exceeds contract");
    if(d.storage==c::StorageKind::edram) {
        for(const auto& [other,description]:surface_descriptions_)if(other!=handle && description.same(d)) {
            surfaces_[handle]=surfaces_.at(other);surface_keys_[handle]=key;surface_descriptions_[handle]=d;return *surfaces_.at(handle);
        }
        if(!edram_){c::Allocation a{};a.generation=1;a.byte_length=2048ull*5120;a.storage=c::StorageKind::edram;edram_=registry_.add(c::BlockKind::allocation,a);}
    }
    if(surfaces_.contains(handle))flush_surface(*surfaces_.at(handle));
    auto r=registry_.create(handle,uint32_t(d.length),d.storage==c::StorageKind::edram?1:++synthetic_,slot==4?c::ResourceKind::depth_surface:c::ResourceKind::color_surface,d.storage,d.storage==c::StorageKind::edram?edram_:BlockPtr{},d.offset);
    surface_views_.erase(handle);
    surfaces_[handle]=std::make_shared<Registry::Resource>(std::move(r));surface_keys_[handle]=key;surface_descriptions_[handle]=d;
    if(d.storage==c::StorageKind::unclassified)unverified();return *surfaces_.at(handle);
}
void ReferenceCapture::surface_write(uint32_t handle) {
    const auto& written=surface_descriptions_.at(handle);if(written.storage!=c::StorageKind::edram)return;
    auto& invalidated=surface_invalidated_;invalidated.clear();
    for(auto& [other,ptr]:surfaces_) {
        const auto& d=surface_descriptions_.at(other);
        if(ptr==surfaces_.at(handle) || d.storage!=c::StorageKind::edram || written.offset+written.length<=d.offset || d.offset+d.length<=written.offset || std::find(invalidated.begin(),invalidated.end(),ptr.get())!=invalidated.end())continue;
        invalidated.push_back(ptr.get());
        auto old=fixed<c::ResourceVersion>(ptr->version);c::ResourceVersion v{};v.resource={id(ptr->resource)};v.version=old.version+1;v.byte_length=ptr->length;v.origin=c::ContentOrigin::unclassified;
        if(old.origin==c::ContentOrigin::unclassified && !old.bytes.value && !ptr->gpu_sequence)continue;
        ptr->gpu_sequence=0;ptr->version=registry_.add(c::BlockKind::resource_version,v,{ptr->resource});ptr->initialized=false;ptr->initialized_ranges.clear();unverified();
    }
}
BlockPtr ReferenceCapture::surface_view(uint32_t handle,uint32_t slot,uint32_t device) {
    need(uint64_t(handle)+48<=GuestMemory::size,"capture surface header wraps");
    surface(handle,slot,device);
    auto cached=surface_views_.find(handle);
    if(cached!=surface_views_.end() && cached->second.first==surface_keys_.at(handle))return cached->second.second;
    auto header=own(handle,40);
    auto tail=own(handle+40,8);
    c::SurfaceView v{};v.header_source_address=handle;v.header_present=1;v.header_bytes={id(header)};v.unclassified=1;
    v.header_tail_source_address=handle+40;v.header_tail_present=1;v.header_tail_bytes={id(tail)};
    const auto& d=surface_descriptions_.at(handle);auto& r=*surfaces_.at(handle);
    if(d.storage!=c::StorageKind::unclassified){v.unclassified=0;v.storage={id(r.allocation)};v.byte_length=d.length;v.extent=d.extent;v.pitch=d.pitch;v.format=d.format;v.aspects=d.aspects;}
    else unverified();
    auto result=registry_.add(c::BlockKind::surface_view,v,{header,tail,r.allocation});
    surface_views_[handle]={surface_keys_.at(handle),result};return result;
}
BlockPtr ReferenceCapture::texture_view(uint32_t handle,uint32_t fetch_address,const uint32_t* fetch,Registry::Resource& r,BlockPtr header,BlockPtr raw_fetch) {
    if(handle && !header)header=own(handle,52);if(!raw_fetch)raw_fetch=own(fetch_address,24);c::TextureView v{};
    v.header_source_address=handle;v.header_present=handle!=0;v.header_bytes={id(header)};
    v.fetch_source_address=fetch_address;v.fetch_present=1;v.fetch_bytes={id(raw_fetch)};
    std::vector<BlockPtr> deps{header,raw_fetch};
    if(fetch[1]&~0xFFFu){v.base_source_address=physical(fetch[1]&~0xFFFu);v.base_present=1;v.base_capture={id(r.version)};deps.push_back(r.version);}
    if(fetch[5]&~0xFFFu){const auto address=physical(fetch[5]&~0xFFFu);auto& mip=resource(address,1,c::ResourceKind::texture);v.mip_source_address=address;v.mip_present=1;v.mip_capture={id(mip.version)};deps.push_back(mip.version);}
    const auto layout=texture_layout(fetch);
    const auto [width,height,pitch,format,tiled,row,rows,length,known]=layout;
    const uint64_t offset=physical(fetch[1]&~0xFFFu)-uint64_t(r.address);
    const bool decoded=known && offset<=r.length && length<=r.length-offset;
    if(decoded) {
        v.base_version={id(r.version)};v.base_offset=offset;std::copy_n(fetch,6,v.fetch_words);
        v.width=width;v.height=height;v.depth=1;v.pitch=(fetch[0]>>22)&511;v.format=format;v.endian=(fetch[1]>>6)&3;v.tiled=tiled;v.swizzle=(fetch[3]>>1)&4095;v.sign=(fetch[0]>>2)&255;v.dimension=2;v.mip_count=v.layer_count=1;
        for(uint32_t i=0;i<4;++i)v.gamma|=((v.sign>>(i*2))&3)==3;
        v.numeric_integer=fetch[3]&1;const uint32_t exp=(fetch[3]>>13)&63;v.exponent_adjust=exp>=32?int32_t(exp)-64:int32_t(exp);
        c::MipLayout mip{0,0,0,length,width,height,1,uint32_t(row),uint32_t(length),0};
        deps.push_back(r.version);return registry_.section(c::BlockKind::texture_view,v,&c::TextureView::mips,std::span<const c::MipLayout>(&mip,1),std::move(deps));
    }
    // shortcut: other mip/volume/packed-tail recipes stay raw, extend after evidence-backed layout tests.
    v.unclassified=1;unverified();
    return registry_.add(c::BlockKind::texture_view,v,std::move(deps));
}
void ReferenceCapture::flush_surface(Registry::Resource& r) {
    if(r.gpu_sequence){registry_.gpu(r,r.gpu_sequence,c::ContentOrigin::gpu_write);r.gpu_sequence=0;}
}
BlockPtr ReferenceCapture::targets(uint32_t device,uint32_t mask) {
#if CORE_CAPTURE_MODE >= 2
    StageTimer timer{targets_ms_};
#endif
#if CORE_CAPTURE_MODE != 3
    std::array<uint32_t,5> selected{};
    for(uint32_t slot=0;slot<5;++slot)if(mask&(1u<<slot))selected[slot]=word(device+0x3148+slot*4);
    if(selected!=active_targets_) {
        for(auto handle:active_targets_)if(handle && surfaces_.contains(handle))flush_surface(*surfaces_.at(handle));
        active_targets_=selected;targets_.reset();target_entries_.clear();
    }
#endif
    std::array<c::TargetBinding,5> entries;std::array<BlockPtr,15> deps;size_t count=0;
    for(uint32_t slot=0;slot<5;++slot) {
        if(!(mask&(1u<<slot)))continue;
        const auto handle=word(device+0x3148+slot*4);if(!handle)continue;
        auto& r=surface(handle,slot,device);auto view=surface_view(handle,slot,device);
        surface_write(handle);
#if CORE_CAPTURE_MODE == 3
        auto before=registry_.gpu(r,sequence_+1,c::ContentOrigin::gpu_write);
#else
        auto before=r.version;r.gpu_sequence=sequence_+1;
#endif
        entries[count]={slot,slot==4?6u:1u,{id(before)},{id(r.version)},{id(view)}};
        deps[count*3]=before;deps[count*3+1]=r.version;deps[count*3+2]=view;++count;
    }
    if(!count){if(!empty_targets_)empty_targets_=registry_.add(c::BlockKind::target_set,c::TargetSet{});return empty_targets_;}
#if CORE_CAPTURE_MODE != 3
    auto current=std::span(entries).first(count);
    if(targets_ && std::ranges::equal(std::as_bytes(current),std::as_bytes(std::span(target_entries_))))return targets_;
    target_entries_.assign(current.begin(),current.end());
#endif
    return targets_=registry_.section(c::BlockKind::target_set,c::TargetSet{},&c::TargetSet::targets,std::span<const c::TargetBinding>(entries).first(count),std::span(deps).first(count*3));
}
// Constant observers are notifications; the draw's device diff sees their final values.
void ReferenceCapture::constants(uint32_t) {
    if(!on_owner())foreign_calls_.fetch_add(1,std::memory_order_relaxed);
}
void ReferenceCapture::materialize_constants() {
#if CORE_CAPTURE_MODE >= 2
    StageTimer timer{constants_ms_};
#endif
    constexpr uint32_t offsets[]={1920,6016,10144,10208,10112,10128};
    constexpr uint32_t lengths[]={4096,4096,64,64,4,4};
    bool changed=false;
    for(size_t i=0;i<6;++i) {
        if(constant_blobs_[i] && !device_changed(offsets[i],lengths[i]))continue;
        const auto current=std::span<const std::byte>(device_bytes_).subspan(offsets[i],lengths[i]);
        auto& prior=constant_bytes_[i];
        if(!constant_blobs_[i] || !std::equal(current.begin(),current.end(),prior.begin())) {
            if(!constant_blobs_[i]){constant_blobs_[i]=registry_.blob(current);std::copy(current.begin(),current.end(),prior.begin());}
            else {
                // Patch only changed runs of 64 bytes; untouched leaves remain owned by retained leases.
                for(uint32_t at=0;at<lengths[i];) {
                    const auto n=std::min(64u,lengths[i]-at);
                    if(std::equal(current.begin()+at,current.begin()+at+n,prior.begin()+at)){at+=n;continue;}
                    const auto first=at;at+=n;
                    while(at<lengths[i] && !std::equal(current.begin()+at,current.begin()+at+std::min(64u,lengths[i]-at),prior.begin()+at))at+=std::min(64u,lengths[i]-at);
                    constant_blobs_[i]=registry_.patch(constant_blobs_[i],lengths[i],first,current.subspan(first,at-first));
                    std::copy(current.begin()+first,current.begin()+at,prior.begin()+first);
                }
            }
            changed=true;
        }
    }
    if(!changed && constants_)return;
    if(changed || !plain_constants_) {
    std::array<c::ConstantRange,6> ranges{};
    for(size_t i=0;i<6;++i) {
        c::ConstantRange v{};v.stage=i%2?c::ShaderStage::pixel:c::ShaderStage::vertex;
        v.kind=i<2?c::ConstantKind::float4:i<4?c::ConstantKind::packed_loop:c::ConstantKind::boolean_bits;
        v.slot_count=i<2?256:i<4?16:32;v.bytes={id(constant_blobs_[i])};v.byte_length=lengths[i];ranges[i]=v;
    }
    std::sort(ranges.begin(),ranges.end(),[](auto a,auto b){return std::pair(a.stage,a.kind)<std::pair(b.stage,b.kind);});
    plain_constants_=registry_.section(c::BlockKind::constant,c::ConstantBlock{},&c::ConstantBlock::ranges,std::span<const c::ConstantRange>(ranges),constant_blobs_);
    }
    constants_=plain_constants_;
    if(raw_writes_.empty())return;
    std::array<uint64_t,6> key;for(size_t i=0;i<6;++i)key[i]=id(constant_blobs_[i]);
    if(raw_constants_ && key==raw_constant_groups_ && std::ranges::equal(std::as_bytes(std::span(raw_writes_)),std::as_bytes(std::span(raw_constant_key_)))){constants_=raw_constants_;return;}
    auto block=fixed<c::ConstantBlock>(plain_constants_);
    std::vector<std::byte> tail(plain_constants_->bytes.begin()+sizeof(block),plain_constants_->bytes.end());
    auto raw=std::as_bytes(std::span(raw_writes_));block.raw_writes={uint32_t(sizeof(block)+tail.size()),uint32_t(raw_writes_.size()),sizeof(c::RawConstantWrite),uint32_t(raw.size())};tail.insert(tail.end(),raw.begin(),raw.end());
    std::vector<BlockPtr> deps(constant_blobs_.begin(),constant_blobs_.end());deps.insert(deps.end(),raw_write_bytes_.begin(),raw_write_bytes_.end());
    constants_=raw_constants_=registry_.add(c::BlockKind::constant,std::as_bytes(std::span(&block,1)),tail,std::move(deps));
    raw_constant_key_=raw_writes_;raw_constant_groups_=key;
}
BlockPtr ReferenceCapture::state(uint32_t device,uint32_t primitive) {
#if CORE_CAPTURE_MODE >= 2
    StageTimer timer{state_ms_};
#endif
    const auto declaration=word(device+11992);
    std::array<std::byte,192> scratch;
    uint32_t count=0;
    if(declaration){count=word(declaration+24);need(count<=16,"capture declaration count");}
    if(count)read(declaration+52,std::span(scratch).first(count*12));
    const bool declaration_changed=!declaration_ || !std::ranges::equal(std::span(scratch).first(count*12),declaration_bytes_);
    auto elements=std::span(scratch).first(count*12);
    if(!declaration_ || !std::ranges::equal(elements,declaration_bytes_)) {
        declaration_bytes_.assign(elements.begin(),elements.end());auto b=registry_.blob(elements);c::Declaration d{};d.element_count=count;d.element_stride=12;d.elements={id(b)};
        declaration_=registry_.add(c::BlockKind::declaration,d,{b});
    }
    const bool fetch_changed=device_changed(0x480,1920-0x480);
    const bool fixed_changed=device_changed(10272,uint32_t(device_bytes_.size())-10272);
    const uint32_t topology=primitive==1?1:(primitive==2 || primitive==3)?2:(primitive>=4 && primitive<=6)?3:0;
    if(state_ && !fetch_changed && !fixed_changed && !declaration_changed && state_program_generation_==program_generation_ && fixed<c::StateBlock>(state_).topology_class==topology)return state_;
    state_program_generation_=program_generation_;
    std::array<BlockPtr,3> deps{declaration_};size_t dep_count=1;
    c::StateBlock s{};s.declaration={id(declaration_)};
    // shortcut: raw scalar state is retained; enable classified draws after the remaining A2 decoders are proved.
    s.topology_class=topology;s.unclassified=1;
    for(bool vertex:{true,false})if(auto p=program(device,vertex)) {
        if(vertex)s.vertex_program={id(p->block)};else s.pixel_program={id(p->block)};deps[dep_count++]=p->block;
    }
    for(size_t i=0;i<6;++i)s.viewport_words[i]=word(device+0x3218+uint32_t(i)*4);
    s.scissor={int32_t(word(device+0x3234)),int32_t(word(device+0x3238)),int32_t(word(device+0x323C)),int32_t(word(device+0x3240))};
    s.scissor_enable=word(device+0x2F00)!=0;
    constexpr uint32_t offsets[]={10372,10380,10384,10388,10420,10456,10460,10464,10468,10472,10476,10492,10496,10500,10540,10544,10548,10552,10556,10560,10564,10568,10572,10584,10588,10592,10616,10620,10624,10680,10688,10692,10696,10700,10704,10752,10832,10836,10840,10844,12024,12028,12032,12036,12040,12044,12048,12052,12056,12060,12068,12072,12076,12204,12208,12212,12216,13808,24200};
    auto& raw=raw_states_;
    if(raw.empty()) {
        for(auto at:offsets)raw.push_back({at,4,0});
        for(uint32_t at=0x480;at<1920;at+=4)raw.push_back({at,4,0});
        for(uint32_t i=0;i<16;++i){raw.push_back({12636+i*4,4,0});raw.push_back({12704+i,1,0});}
        for(uint32_t i=0;i<26;++i) {
            raw.push_back({12720+i*4,4,0});
            for(auto base:{0x2F44u,0x2F5Eu,0x2F78u,0x2F92u})raw.push_back({base+i,1,0});
        }
        raw.push_back({12612,4,0});
        std::sort(raw.begin(),raw.end(),[](auto a,auto b){return std::pair(a.device_offset,a.width)<std::pair(b.device_offset,b.width);});
    }
    for(auto& entry:raw)entry.value=entry.width==4?word(device+entry.device_offset):uint8_t(device_bytes_[entry.device_offset]);
    if(state_) {
        c::StateBlock previous;std::memcpy(&previous,state_bytes_.data(),sizeof(previous));
        s.raw_states=previous.raw_states;s.values=previous.values;
        if(!std::memcmp(&s,state_bytes_.data(),sizeof(s)) && !std::memcmp(raw.data(),state_bytes_.data()+s.raw_states.offset,raw.size()*sizeof(c::RawState)))return state_;
    }
    std::array<c::StateValue,40> value_storage{};size_t value_count=0;
    auto canonical=[&](uint32_t field,uint32_t value,uint32_t index=0){value_storage[value_count++]={c::StateField(field),index,value};};
    const auto control=word(device+10548),front=word(device+10496),back=word(device+10492);const bool depth_bound=word(device+0x3158)!=0;
    canonical(9,depth_bound && (control&2));canonical(10,(control>>2)&1);canonical(11,(control>>4)&7);canonical(12,depth_bound && (control&1));
    canonical(13,(control>>8)&7);canonical(14,(control>>11)&7);canonical(15,(control>>17)&7);canonical(16,(control>>14)&7);
    canonical(17,front&255);canonical(18,(front>>8)&255);canonical(19,(front>>16)&255);
    canonical(20,(control>>20)&7);canonical(21,(control>>23)&7);canonical(22,(control>>29)&7);canonical(23,(control>>26)&7);
    canonical(45,(control>>7)&1);canonical(46,back&255);canonical(47,(back>>8)&255);canonical(48,(back>>16)&255);
    for(uint32_t i=0;i<4;++i){canonical(8,word(device+12036+i*4),i);canonical(43,word(device+10464+i*4),i);}
    canonical(37,(word(device+10568)>>21)&1);
    canonical(33,(word(device+10556)>>3)&1);canonical(34,word(device+10556)&7);canonical(35,word(device+10500));
    auto values=std::span(value_storage).first(value_count);
    std::sort(values.begin(),values.end(),[](auto a,auto b){return std::pair(a.field,a.index)<std::pair(b.field,b.index);});
    s.raw_states={sizeof(s),uint32_t(raw.size()),sizeof(c::RawState),uint32_t(raw.size()*sizeof(c::RawState))};
    auto raw_bytes=std::as_bytes(std::span(raw));auto value_bytes=std::as_bytes(values);
    std::array<std::byte,8192> tail_storage;
    need(raw_bytes.size()+value_bytes.size()<=tail_storage.size(),"capture state scratch extent");
    auto tail=std::span(tail_storage).first(raw_bytes.size()+value_bytes.size());
    std::copy(raw_bytes.begin(),raw_bytes.end(),tail.begin());std::copy(value_bytes.begin(),value_bytes.end(),tail.begin()+raw_bytes.size());
    s.values={uint32_t(sizeof(s)+raw_bytes.size()),uint32_t(values.size()),sizeof(c::StateValue),uint32_t(value_bytes.size())};
    state_bytes_.resize(sizeof(s)+tail.size());std::memcpy(state_bytes_.data(),&s,sizeof(s));std::copy(tail.begin(),tail.end(),state_bytes_.begin()+sizeof(s));
    null_.unverified();
    state_=registry_.add(c::BlockKind::state,std::as_bytes(std::span(&s,1)),tail,std::span(deps).first(dep_count));return state_;
}

BlockPtr ReferenceCapture::bindings(uint32_t device,const Program* vs,const Program* ps) {
#if CORE_CAPTURE_MODE >= 2
    StageTimer timer{bindings_ms_};
#endif
    auto& bindings=binding_scratch_;auto& deps=binding_deps_;bindings.clear();deps.clear();
    for(auto [program,stage]:{std::pair{vs,c::ShaderStage::vertex},std::pair{ps,c::ShaderStage::pixel}}) {
        if(!program)continue;
        for(auto slot:program->reflection.textures) {
            need(slot<32,"capture texture slot exceeds physical fetch domain");c::TextureBinding b{};b.stage=stage;b.slot=slot;
            auto& cached=texture_cache_[slot];
            if(cached.view && !device_changed(0x480+slot*24,24))std::copy(cached.fetch.begin(),cached.fetch.end(),b.fetch_words);
            else for(uint32_t i=0;i<6;++i)b.fetch_words[i]=word(device+0x480+slot*24+i*4);
            const auto header=slot<26?word(device+12720+slot*4):0;
            const auto address=physical(b.fetch_words[1]&~0xFFFu);
            auto& r=resource(address,std::max(texture_layout(b.fetch_words).length,1u),c::ResourceKind::texture);b.version={id(r.version)};
            std::array<std::byte,52> header_bytes{};
            if(header)read(header,header_bytes);
            const auto mip_version=(b.fetch_words[5]&~0xFFFu)?id(resource(physical(b.fetch_words[5]&~0xFFFu),1,c::ResourceKind::texture).version):0;
            const bool same_fetch=std::equal(std::begin(b.fetch_words),std::end(b.fetch_words),cached.fetch.begin());
            if(cached.view && same_fetch && cached.version==id(r.version) && cached.mip_version==mip_version && cached.handle==header && cached.header==header_bytes) {
                b.view={id(cached.view)};b.sampler={id(cached.sampler)};
                bindings.push_back(b);deps.insert(deps.end(),{r.version,cached.view,cached.sampler});continue;
            }
            if(!same_fetch || !cached.fetch_blob)cached.fetch_blob=own(device+0x480+slot*24,24);
            if(!header)cached.header_blob.reset();
            else if(cached.handle!=header || cached.header!=header_bytes || !cached.header_blob)cached.header_blob=registry_.blob(header_bytes);
            auto view=texture_view(header,device+0x480+slot*24,b.fetch_words,r,cached.header_blob,cached.fetch_blob);b.view={id(view)};
            c::Sampler sampler{};std::copy_n(b.fetch_words,6,sampler.fetch_words);
            sampler.min_filter=(b.fetch_words[3]>>21)&3;sampler.mag_filter=(b.fetch_words[3]>>19)&3;sampler.mip_filter=(b.fetch_words[3]>>23)&3;
            sampler.address_u=(b.fetch_words[0]>>10)&7;sampler.address_v=(b.fetch_words[0]>>13)&7;sampler.address_w=(b.fetch_words[0]>>16)&7;sampler.anisotropy=(b.fetch_words[3]>>25)&7;sampler.border_color=b.fetch_words[5]&3;
            sampler.min_lod_bits=std::bit_cast<uint32_t>(float((b.fetch_words[4]>>2)&15));sampler.max_lod_bits=std::bit_cast<uint32_t>(float((b.fetch_words[4]>>6)&15));
            int32_t bias=int32_t((b.fetch_words[4]>>12)&1023);if(bias>=512)bias-=1024;sampler.lod_bias_bits=std::bit_cast<uint32_t>(float(bias)/32);
            auto sm=same_fetch && cached.sampler?cached.sampler:registry_.add(c::BlockKind::sampler,sampler);b.sampler={id(sm)};
            cached.handle=header;cached.version=id(r.version);cached.mip_version=mip_version;std::copy_n(b.fetch_words,6,cached.fetch.begin());cached.header=header_bytes;cached.view=view;cached.sampler=sm;
            bindings.push_back(b);deps.insert(deps.end(),{r.version,view,sm});
        }
    }
    if(bindings_ && bindings.size()==binding_entries_.size() && std::equal(std::as_bytes(std::span(bindings)).begin(),std::as_bytes(std::span(bindings)).end(),std::as_bytes(std::span(binding_entries_)).begin()))return bindings_;
    binding_entries_=bindings;
    bindings_=registry_.section(c::BlockKind::binding,c::BindingBlock{},&c::BindingBlock::textures,std::span<const c::TextureBinding>(bindings),deps);return bindings_;
}
BlockPtr ReferenceCapture::vertices(uint32_t device,const Program* program,BlockPtr immediate,uint32_t stride,uint32_t up,BlockPtr up_bytes) {
#if CORE_CAPTURE_MODE >= 2
    StageTimer timer{vertices_ms_};
#endif
    auto& fetches=vertex_scratch_;auto& deps=vertex_deps_;fetches.clear();deps.clear();deps.push_back(declaration_);
    size_t input_index=0;
    if(program)for(auto input:program->reflection.vertex_fetches) {
        c::VertexFetch f{};f.instruction=input.instruction;f.slot=input.slot;f.stride=input.stride_words*4;f.declaration_element=UINT32_MAX;
        const auto prior=input_index<vertex_entries_.size()?&vertex_entries_[input_index]:nullptr;++input_index;
        if(prior && prior->slot==input.slot && !device_changed(0x480+input.slot*8,8))std::copy_n(prior->fetch_words,2,f.fetch_words);
        else {f.fetch_words[0]=word(device+0x480+input.slot*8);f.fetch_words[1]=word(device+0x484+input.slot*8);}
        f.endian=f.fetch_words[1]&3;
        if(immediate){f.version={id(immediate)};f.byte_length=fixed<c::ResourceVersion>(immediate).byte_length;deps.push_back(immediate);}
        else {
            const auto address=physical(f.fetch_words[0]&0x1FFFFFFCu);const auto length=f.fetch_words[1]&0x03FFFFFCu;
            if(length==0) {
                // A reflected fetch whose constant is unbound (size 0): keep it inspectable, block replay, never stop the game.
                auto key=std::tuple(address,0u,c::ResourceKind::vertex_buffer);auto it=unmapped_.find(key);
                const auto mapping=memory_.mapping_generation();
                if(it!=unmapped_.end() && it->second.mapping_generation!=mapping){unmapped_.erase(it);it=unmapped_.end();}
                if(it==unmapped_.end())it=unmapped_.emplace(key,registry_.create(address,1,++synthetic_,c::ResourceKind::vertex_buffer,c::StorageKind::unclassified)).first;
                it->second.mapping_generation=mapping;it->second.observed_frame=frame_;null_.unverified(id(it->second.resource));f.version={id(it->second.version)};deps.push_back(it->second.version);fetches.push_back(f);continue;
            }
            auto& r=resource(address,length,c::ResourceKind::vertex_buffer);f.version={id(r.version)};f.byte_offset=address-r.address;f.byte_length=length;deps.push_back(r.version);
        }
        fetches.push_back(f);
    }
    c::VertexSet v{};v.declaration={id(declaration_)};v.up_source_address=up;v.up_stride=stride;v.up_bytes={id(up_bytes)};deps.push_back(up_bytes);
    if(vertices_) {
        auto prior=fixed<c::VertexSet>(vertices_);
        if(prior.declaration.value==v.declaration.value && prior.up_source_address==up && prior.up_stride==stride && prior.up_bytes.value==v.up_bytes.value &&
           fetches.size()==vertex_entries_.size() && std::ranges::equal(std::as_bytes(std::span(fetches)),std::as_bytes(std::span(vertex_entries_))))return vertices_;
    }
    vertex_entries_=fetches;
    vertices_=registry_.section(c::BlockKind::vertex_set,v,&c::VertexSet::fetches,std::span<const c::VertexFetch>(fetches),deps);return vertices_;
}
void ReferenceCapture::submit(c::RingSlot p,std::initializer_list<BlockPtr> roots) {
#if CORE_CAPTURE_MODE >= 2
    StageTimer packet_timer{packet_ms_};
#endif
    need(on_owner(),"capture has a second graphics producer");
    need(sequence_!=UINT64_MAX && frame_!=UINT64_MAX,"capture packet/frame identity exhausted");
    p.draw.header.logical_frame_id=frame_;p.draw.header.sequence=sequence_+1;p.draw.header.guest_pc=pc_;p.draw.header.guest_lr=lr_;
    const std::span<const BlockPtr> owned(roots.begin(),roots.size());
    const auto& lease=[&]() -> const m6::Lease& {
#if CORE_CAPTURE_MODE >= 2
        StageTimer timer{definitions_ms_};
#endif
        return registry_.synchronous_lease(owned);
    }();
    if(p.draw.header.kind==c::PacketKind::draw)p.draw.capture_batch_id={lease.id};else p.clear.capture_batch_id={lease.id};
#if CORE_CAPTURE_MODE >= 2
    const auto cpu=cpu_ms();
#endif
    {
#if CORE_CAPTURE_MODE >= 2
        StageTimer timer{consumer_wall_};
#endif
        null_.consume(p,lease);
    }
    ++sequence_;
    summary_packets_.store(sequence_,std::memory_order_relaxed);
    if(p.draw.header.kind==c::PacketKind::draw)summary_draws_.store(summary_draws_.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
#if CORE_CAPTURE_MODE >= 2
    consumer_cpu_+=cpu_ms()-cpu;++counts_[uint32_t(p.draw.header.kind)];
#endif
#if CORE_CAPTURE_MODE == 3
    if(writer_)writer_->packet(p,owned);
#endif
    last_=p;
    registry_.retire_lease();
}
bool ReferenceCapture::device_changed(uint32_t offset,uint32_t length) const {
    if(!length)return false;
    const auto first=offset/64,last=(offset+length-1)/64;
    for(uint32_t word=first/64;word<=last/64;++word) {
        const auto low=word==first/64?first%64:0,high=word==last/64?last%64:63;
        const auto mask=(UINT64_MAX<<low)&(UINT64_MAX>>(63-high));
        if(device_dirty_[word]&mask)return true;
    }
    return false;
}
void ReferenceCapture::snapshot(uint32_t device) {
#if CORE_CAPTURE_MODE >= 2
    StageTimer timer{snapshot_ms_};
#endif
    need(memory_.is_committed(device,device_bytes_.size()),"unmapped capture device");
    device_dirty_.fill(0);
    for(size_t group=0;group<device_bytes_.size();group+=256) {
        const auto end=std::min(group+256,device_bytes_.size());
        if(mirrored_device_==device && !std::memcmp(memory_.base()+device+group,device_bytes_.data()+group,end-group))continue;
        for(size_t offset=group;offset<end;offset+=64) {
            const auto length=std::min<size_t>(64,device_bytes_.size()-offset);
            if(mirrored_device_==device && !std::memcmp(memory_.base()+device+offset,device_bytes_.data()+offset,length))continue;
#if CORE_CAPTURE_MODE >= 2
            if(probe_)probe_->changed_chunk(uint32_t(offset),std::span(device_bytes_).subspan(offset,length),
                std::as_bytes(std::span(memory_.base()+device+offset,length)));
#endif
#if CORE_CAPTURE_MODE >= 2
            const auto begin=Clock::now();
#endif
            std::memcpy(device_bytes_.data()+offset,memory_.base()+device+offset,length);
#if CORE_CAPTURE_MODE >= 2
            snapshot_bytes_+=length;++copies_;largest_copy_=std::max<uint64_t>(largest_copy_,length);
            largest_copy_ms_=std::max(largest_copy_ms_,ms(Clock::now()-begin));
#endif
            const auto chunk=offset/64;device_dirty_[chunk/64]|=UINT64_C(1)<<(chunk%64);
        }
    }
    mirrored_device_=snapshot_device_=device;
}
void ReferenceCapture::draw(uint32_t device,uint32_t primitive,uint32_t start,uint32_t count,int32_t base,bool indexed,uint32_t up,uint32_t stride,bool up_draw) try {
#if CORE_CAPTURE_MODE >= 2
    std::optional<Probe::HostDraw> host_draw;
    if(probe_)host_draw.emplace(probe_.get());
#endif
    if(!producer("draw"))return;
    Scope scope(*this);if(!scope || failed_)return;
#if CORE_CAPTURE_MODE >= 2
    if(probe_) {
        need(memory_.is_committed(device,device_bytes_.size()),"unmapped capture device");
        probe_->begin_draw(std::as_writable_bytes(std::span(memory_.base()+device,device_bytes_.size())),device_bytes_,mirrored_device_==device,lr_,device);
    }
#endif
    snapshot(device);
    auto st=state(device,primitive);
    materialize_constants();
    if(failed_){snapshot_device_=0;return;}
    const auto vs=program(device,true),ps=program(device,false);BlockPtr immediate,index,up_bytes;up_draw|=up!=0;
    if(up_draw) {
#if CORE_CAPTURE_MODE >= 2
        StageTimer timer{up_ms_};
        ++up_draws_;
#endif
        const uint64_t size=uint64_t(count)*stride;need(size<=0x100000,"capture UP size exceeds original bound");
        const bool same_range=immediate_ && immediate_stamp_.address==up && immediate_stamp_.length==size;
        GuestMemory::validate(up,size);need(memory_.is_committed(up,size),"unmapped capture UP bytes");
#if CORE_CAPTURE_MODE >= 2
        if(probe_)probe_->volume(Probe::up,size);
#endif
        const auto input=std::as_bytes(std::span(memory_.base()+up,size_t(size)));
        if(!same_range || !registry_.matches(immediate_bytes_,0,input)) {
            if(!same_range)
                immediate_=registry_.create(up,uint32_t(std::max<uint64_t>(size,1)),++synthetic_,c::ResourceKind::immediate,size?c::StorageKind::guest_view:c::StorageKind::unclassified);
            auto& r=*immediate_;
            if(size){registry_.begin(r,r.generation);registry_.complete(r,r.generation,0,input,pc_,lr_);immediate_bytes_=*std::find_if(r.version->dependencies.begin(),r.version->dependencies.end(),[](const auto& p){return p->header().kind==c::BlockKind::byte_blob;});}
            else immediate_bytes_=registry_.blob(input);
            immediate_stamp_.address=up;immediate_stamp_.length=uint32_t(size);
        }
        immediate=immediate_->version;up_bytes=immediate_bytes_;
    }
    auto vert=vertices(device,vs,immediate,stride,up,up_bytes);
    auto binding=bindings(device,vs,ps);
    if(indexed) {
#if CORE_CAPTURE_MODE >= 2
        StageTimer timer{index_ms_};
#endif
        const auto header=word(device+12612),address=physical(word(header+24));const auto width=(word(header)&0x80000000u)?4u:2u;
        const auto span=(uint64_t(start)+count)*width;need(span<=UINT32_MAX,"capture index span overflows");
        auto& r=resource(address,uint32_t(span),c::ResourceKind::index_buffer,0,start*width);
        c::IndexBinding ix{};ix.version={id(r.version)};ix.byte_offset=address-r.address;ix.byte_length=r.length-ix.byte_offset;ix.index_bytes=width;ix.endian=2;
        auto previous=index_?fixed<c::IndexBinding>(index_):c::IndexBinding{};previous.header={};
        if(!index_ || std::memcmp(&previous,&ix,sizeof(ix)))index_=registry_.add(c::BlockKind::index_binding,ix,{r.version});
        index=index_;
    }
    auto ts=targets(device,31);c::RingSlot p{};p.draw.header.kind=c::PacketKind::draw;p.draw.header.flags=(indexed?1u:0u)|(up_draw?2u:0u);
    p.draw.state_id={id(st)};p.draw.bindings_id={id(binding)};p.draw.constants_id={id(constants_)};p.draw.vertex_set_id={id(vert)};p.draw.index_binding_id={id(index)};p.draw.target_set_id={id(ts)};
    p.draw.primitive=primitive;p.draw.vertex_count=indexed?0:count;p.draw.index_count=indexed?count:0;p.draw.first_vertex=indexed?0:start;p.draw.first_index=indexed?start:0;p.draw.base_vertex=indexed?base:0;p.draw.instance_count=1;
    submit(p,{st,binding,constants_,vert,index,ts});
    if(!raw_writes_.empty()){raw_writes_.clear();raw_write_bytes_.clear();constants_=plain_constants_;}
    snapshot_device_=0;
} catch(...) { snapshot_device_=0;handle_failure(); }
void ReferenceCapture::clear(uint32_t device,uint32_t count,uint32_t rectangles,uint32_t flags,uint32_t color,uint64_t depth,uint32_t stencil) try {
    if(!producer("clear"))return;
    Scope scope(*this);if(!scope || failed_)return;need(!rectangles || (count<=4096 && uint64_t(rectangles)+uint64_t(count)*16<=GuestMemory::size),"capture Clear rectangle range");auto ts=targets(device,(flags&15)|((flags&0x30)?16:0));c::ClearPayload v{};
    v.targets={id(ts)};v.flags=flags;v.color=color;v.raw_depth_bits=depth;v.depth_bits=std::bit_cast<uint32_t>(float(std::bit_cast<double>(depth)));v.stencil=stencil;
    for(uint32_t i=0;i<6;++i)v.viewport_words[i]=word(device+0x3218+i*4);
    v.scissor={int32_t(word(device+0x3234)),int32_t(word(device+0x3238)),int32_t(word(device+0x323C)),int32_t(word(device+0x3240))};v.scissor_enable=word(device+0x2F00)!=0;
    uint8_t raster_mode;memory_.read(device+0x2ABC,&raster_mode,1);v.raster_rectangle_mode=raster_mode;
    std::vector<c::Rect> rects;for(uint32_t i=0;rectangles && i<count;++i)rects.push_back({int32_t(word(rectangles+i*16)),int32_t(word(rectangles+i*16+4)),int32_t(word(rectangles+i*16+8)),int32_t(word(rectangles+i*16+12))});
    auto payload=registry_.section(c::BlockKind::clear_payload,v,&c::ClearPayload::rectangles,std::span<const c::Rect>(rects),{ts});
    c::RingSlot p{};p.clear.header.kind=c::PacketKind::clear;p.clear.target_set_id={id(ts)};p.clear.payload_id={id(payload)};submit(p,{ts,payload});
} catch(...) { handle_failure(); }
void ReferenceCapture::resolve(uint32_t device,std::array<uint32_t,8> args,uint64_t depth,uint32_t stack92,uint32_t stack100) try {
    if(!producer("resolve"))return;
    Scope scope(*this);if(!scope || failed_)return;const auto flags=args[1],slot=flags&7u;need(slot<5,"unknown Resolve source slot");
    auto src=word(device+0x3148+slot*4);auto& source=surface(src,slot,device);flush_surface(source);auto sv=surface_view(src,slot,device);
    const auto dest=args[3];need(dest!=0,"Resolve destination is null");uint32_t fetch[6];for(uint32_t i=0;i<6;++i)fetch[i]=word(dest+28+i*4);
    const auto address=physical(fetch[1]&~0xFFFu);auto& target=resource(address,std::max(texture_layout(fetch).length,1u),c::ResourceKind::texture);
    auto before=registry_.gpu(target,sequence_+1,c::ContentOrigin::gpu_resolve);auto tv=texture_view(dest,dest+28,fetch,target);
    auto& stamp=watch_resource({target.address,target.length,target.generation});
    stamp.clean(0,target.length);
    for(auto& [key,alias]:resources_)if(alias.generation==target.generation && &alias!=&target)registry_.share(alias,target);
    c::ResolveRecipe v{};v.source={id(source.version)};v.destination_before={id(before)};v.destination_after={id(target.version)};v.source_view={id(sv)};v.destination_view={id(tv)};v.flags=flags;v.source_slot=slot;v.aspects=slot==4?6:1;
    if(args[2])v.source_rect={int32_t(word(args[2])),int32_t(word(args[2]+4)),int32_t(word(args[2]+8)),int32_t(word(args[2]+12))};
    std::vector<BlockPtr> deps{source.version,before,target.version,sv,tv};
    if(args[7]){v.vector_source_address=args[7]&~15u;v.vector_present=1;auto b=own(v.vector_source_address,16);v.vector_bytes={id(b)};deps.push_back(b);}
    if(stack100){v.descriptor_source_address=stack100;v.descriptor_present=1;auto b=own(stack100,64);v.descriptor_bytes={id(b)};deps.push_back(b);}
    std::vector<c::RawArgument> raw;for(uint32_t i=0;i<8;++i)raw.push_back({3+i,0,args[i]});raw.push_back({0x100,0,depth});raw.push_back({0x1005C,0,stack92});raw.push_back({0x10064,0,stack100});
    auto recipe=registry_.section(c::BlockKind::resolve_recipe,v,&c::ResolveRecipe::raw_arguments,std::span<const c::RawArgument>(raw),std::move(deps));
    c::RingSlot p{};p.resolve.header.kind=c::PacketKind::resolve;p.resolve.recipe_id={id(recipe)};submit(p,{recipe});
} catch(...) { handle_failure(); }
void ReferenceCapture::collect() {
#if CORE_CAPTURE_MODE >= 2
    StageTimer timer{collect_ms_};
#endif
    const auto mapping=memory_.mapping_generation();
    const auto removed=mapping==collected_mapping_?0:std::erase_if(resources_,[&](const auto& entry) {
        const auto& r=entry.second;
        if(r.mapping_generation==mapping)return false;
        GuestMemory::PhysicalLifetime life{};return !memory_.try_physical_lifetime(r.address,r.length,life) || life.generation!=r.generation;
    });
    collected_mapping_=mapping;
    for(auto& [handle,r]:surfaces_)flush_surface(*r);
    if(removed) {
        auto live=[&](uint64_t generation) {
            const auto it=resources_.lower_bound({generation,0,0,c::ResourceKind{}});
            return it!=resources_.end() && std::get<0>(it->first)==generation;
        };
        std::erase_if(physical_allocations_,[&](const auto& entry){return !live(entry.first);});
        std::erase_if(resource_stamps_,[&](const auto& entry){return !live(entry.first);});
        bindings_.reset();vertices_.reset();index_.reset();texture_cache_.fill({});
    }
    resource_draws_.clear();
    std::erase_if(unmapped_,[&](const auto& entry){return entry.second.observed_frame!=frame_ || entry.second.mapping_generation!=memory_.mapping_generation();});
    // Keep current input IDs; evict transient misses when their mapping changes or they go unused.
    std::erase_if(physical_cache_,[&](const auto& entry){return entry.frame!=frame_ || entry.mapping!=memory_.mapping_generation();});
    binding_deps_.clear();vertex_deps_.clear();
    targets_.reset();target_entries_.clear();
    std::vector<BlockPtr> roots{edram_,constants_,plain_constants_,raw_constants_,state_,declaration_,index_,empty_targets_,bindings_,vertices_,targets_,immediate_bytes_};
    auto retain=[&](const Registry::Resource& r){roots.insert(roots.end(),{r.allocation,r.resource,r.version,r.cpu_observation});};
    for(const auto& [key,r]:resources_)retain(r);
    for(const auto& [key,r]:unmapped_)retain(r);
    for(const auto& [key,r]:surfaces_)retain(*r);
    for(const auto& [key,b]:physical_allocations_)roots.push_back(b);
    for(const auto& [key,b]:surface_views_)roots.push_back(b.second);
    for(const auto& [key,shader]:shaders_){roots.push_back(shader->container);for(const auto& p:shader->programs)roots.push_back(p.block);}
    roots.insert(roots.end(),constant_blobs_.begin(),constant_blobs_.end());roots.insert(roots.end(),raw_write_bytes_.begin(),raw_write_bytes_.end());
    for(const auto& cached:raw_cache_)roots.push_back(cached.bytes);
    for(const auto& cached:texture_cache_)roots.insert(roots.end(),{cached.view,cached.sampler,cached.header_blob,cached.fetch_blob});
    if(immediate_)retain(*immediate_);
    registry_.end_frame(roots);
    std::vector<std::pair<uint32_t,uint32_t>> ranges;
    for(const auto& [generation,stamp]:resource_stamps_)if(!stamp.ranges.empty())
        ranges.emplace_back(stamp.watch.address+stamp.ranges.front().first,stamp.ranges.back().second-stamp.ranges.front().first);
    memory_.capture_ranges(ranges);
}
void ReferenceCapture::end_frame(uint32_t device) {
    if(!producer("end_frame")){foreign_frames_.fetch_add(1,std::memory_order_relaxed);return;}
    try {
      Scope scope(*this);
      if(scope && !failed_) {
        auto& image=surface(word(device+0x3148),0,device);flush_surface(image);c::FrameInfo f{};
        const auto width=word(device+0x35BC),height=word(device+0x35C0);
        if(width!=extent_width_ || height!=extent_height_){need(extent_epoch_!=UINT64_MAX,"capture extent epoch exhausted");++extent_epoch_;extent_width_=width;extent_height_=height;}
        f.extent_epoch=extent_epoch_;f.guest={width,height,1,1};f.internal=f.guest;f.window={0,0,1,1};f.timing_policy=1;f.simulation_rate_num=f.presentation_rate_num=60;f.simulation_rate_den=f.presentation_rate_den=1;f.color_space=1;
        auto info=registry_.section(c::BlockKind::frame_info,f,&c::FrameInfo::callbacks,std::span<const c::CallbackOperand>(callbacks_));callbacks_.clear();c::RingSlot p{};p.end_frame.header.kind=c::PacketKind::end_frame;p.end_frame.frame_info_id={id(info)};p.end_frame.final_image={id(image.version)};submit(p,{info,image.version});
      }
      collect();
      {
#if CORE_CAPTURE_MODE >= 2
        StageTimer timer{frame_watch_ms_};
#endif
        dirty_pages_=memory_.capture_end_frame();
      }
    } catch(...) { handle_failure(); }
    try { report_frame(); } catch(...) { handle_failure(); }
    if(failed_){skipped_frames_.store(skipped_frames_.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);null_.resume(sequence_,frame_+1);failed_=false;}
    summary_frames_.store(frame_,std::memory_order_relaxed);
    ++frame_;
}
void ReferenceCapture::report_frame() {
#if CORE_CAPTURE_MODE >= 2
    if(probe_)probe_->end_frame();
    // B4f uses only frame/writer boundaries; no draw-time write-watch queries.
    const auto worker_cpu=worker_cpu_.exchange(0),worker_wall=worker_wall_.exchange(0);
    capture_cpu_+=worker_cpu;capture_wall_+=worker_wall;
    core::diagnostic_log(
        "S2_FRAME frame=%llu mode=%u capture_cpu_ms=%.6f capture_wall_ms=%.6f writer_wall_ms=%.6f "
        "consumer_cpu_ms=%.6f consumer_wall_ms=%.6f worker_capture_cpu_ms=%.6f worker_capture_wall_ms=%.6f "
        "main_capture_cpu_ms=%.6f main_capture_wall_ms=%.6f handoff_ms=%.6f queue_wait_ms=0 "
        "snapshot_bytes=%llu copies=%llu owned_copy_bytes=%llu owned_copies=%llu largest_copy_bytes=%llu largest_copy_ms=%.6f "
        "writer_events=%llu unclassified=%llu replayable=%u draw=%llu clear=%llu resolve=%llu end_frame=%llu upload=%llu readback=%llu release=%llu "
        "live_blocks=%llu live_bytes=%llu registration_ms=%.6f registration_worker_ms=%.6f registration_worker_cpu_ms=%.6f failures=%llu capture_failures_first_frame=%llu dirty_pages=%llu "
        "state_ms=%.6f constants_ms=%.6f bindings_ms=%.6f vertices_ms=%.6f unattributed_ms=%.6f "
        "constant_events=%llu raw_constant_events=%llu up_draws=%llu direct_invalidations=%llu physical_misses=%llu "
        "up_ms=%.6f raw_sources_ms=%.6f frame_watch_ms=%.6f collect_ms=%.6f resource_compare_bytes=%llu watch_queries=%llu watch_pages=%llu "
        "watch_frame_queries=%llu watch_writer_queries=%llu definitions_imported=%llu blocks_reclaimed=%llu "
        "draw_watch_queries=0 draw_watch_pages=0 draw_watch_ms=0 "
        "live_block_bytes=%llu live_blob_bytes=%llu arena_retained_bytes=%llu "
        "snapshot_ms=%.6f index_ms=%.6f targets_ms=%.6f definitions_ms=%.6f packet_ms=%.6f observers_ms=%.6f"
#if CORE_CAPTURE_MODE == 3
        " contract_violations=%llu"
#endif
        "\n",
        frame_,CORE_CAPTURE_MODE,std::max(0.0,capture_cpu_-consumer_cpu_),std::max(0.0,capture_wall_-consumer_wall_),writer_wall_,
        consumer_cpu_,consumer_wall_,worker_cpu,worker_wall,std::max(0.0,capture_cpu_-worker_cpu-consumer_cpu_),std::max(0.0,capture_wall_-worker_wall-consumer_wall_),handoff_ms_,
        snapshot_bytes_,copies_,registry_.copy_bytes,registry_.copy_count,std::max(largest_copy_,registry_.largest_copy),std::max(largest_copy_ms_,registry_.largest_copy_ms),
        writer_events_,null_.take_unclassified(),null_.replayable(),counts_[1],counts_[2],counts_[3],counts_[4],counts_[5],counts_[6],counts_[7],
        registry_.live_blocks(),registry_.live_bytes(),registration_ms_,registration_worker_ms_.exchange(0),registration_worker_cpu_ms_.exchange(0),frame_failures_,capture_failures_first_frame_,dirty_pages_,state_ms_,constants_ms_,bindings_ms_,vertices_ms_,
        std::max(0.0,capture_wall_-consumer_wall_-worker_wall-state_ms_-constants_ms_-bindings_ms_-vertices_ms_-up_ms_-raw_sources_ms_-frame_watch_ms_-collect_ms_-registration_ms_-writer_wall_-snapshot_ms_-index_ms_-targets_ms_-definitions_ms_-packet_ms_-handoff_ms_-observers_ms_),
        constant_events_,raw_constant_events_,up_draws_,direct_invalidations_,physical_misses_,
        up_ms_,raw_sources_ms_,frame_watch_ms_,collect_ms_,resource_compare_bytes_,memory_.capture_watch_queries()-watch_queries_,memory_.capture_watch_pages()-watch_pages_,
        memory_.capture_watch_queries()-watch_queries_-(memory_.capture_writer_queries()-watch_writer_queries_),memory_.capture_writer_queries()-watch_writer_queries_,registry_.definitions_imported,registry_.blocks_reclaimed,
        registry_.live_block_bytes(),registry_.live_blob_bytes(),registry_.live_bytes()-registry_.live_block_bytes(),
        snapshot_ms_,index_ms_,targets_ms_,definitions_ms_,packet_ms_,observers_ms_
#if CORE_CAPTURE_MODE == 3
        ,frame_contract_violations_
#endif
    );
#if CORE_CAPTURE_MODE == 3
    frame_contract_violations_=0;
#endif
    registry_.copy_bytes=registry_.copy_count=registry_.largest_copy=0;
    registry_.definitions_imported=registry_.blocks_reclaimed=0;
    registry_.largest_copy_ms=0;
    capture_cpu_=capture_wall_=consumer_cpu_=consumer_wall_=writer_wall_=largest_copy_ms_=0;snapshot_bytes_=copies_=largest_copy_=writer_events_=0;std::fill(std::begin(counts_),std::end(counts_),0);
    registration_ms_=state_ms_=constants_ms_=bindings_ms_=vertices_ms_=0;
    up_ms_=raw_sources_ms_=frame_watch_ms_=collect_ms_=0;resource_compare_bytes_=0;watch_queries_=memory_.capture_watch_queries();watch_pages_=memory_.capture_watch_pages();
    watch_writer_queries_=memory_.capture_writer_queries();
    snapshot_ms_=index_ms_=targets_ms_=definitions_ms_=packet_ms_=handoff_ms_=observers_ms_=0;
    constant_events_=raw_constant_events_=up_draws_=direct_invalidations_=physical_misses_=0;
#endif
    frame_failures_=dirty_pages_=0;
}
void ReferenceCapture::callback(uint32_t type,uint32_t routine,uint32_t argument) try {
    if(!on_owner()) {
#if CORE_CAPTURE_MODE >= 2
        WorkerTimer timer{worker_wall_,worker_cpu_};
#endif
        const auto pc=pc_,lr=lr_;
        enqueue([=,this]{site(pc,lr);callback(type,routine,argument);});return;
    }
    Scope scope(*this);if(!scope || failed_)return;null_.unverified();
    callbacks_.push_back({type,routine,argument,pc_,lr_,0,sequence_});
#if CORE_CAPTURE_MODE == 3
    core::diagnostic_log("S2_CALLBACK frame=%llu cutoff=%llu type=%u routine=0x%08X argument=0x%08X phase=unverified\n",frame_,sequence_,type,routine,argument);
#endif
} catch(...) { handle_failure(); }
void ReferenceCapture::lock(uint32_t resource_header,uint32_t address,uint32_t length) try {
    if(!on_owner()) {
#if CORE_CAPTURE_MODE >= 2
        WorkerTimer timer{worker_wall_,worker_cpu_};
#endif
        const auto life=memory_.physical_lifetime(address,length);const auto pc=pc_,lr=lr_;
        {
            std::lock_guard guard(observer_mutex_);auto& pending=writer_ranges_[resource_header];
            for(const auto& old:pending) {
                need(memory_.physical_lifetime(old.address,old.length).generation==old.generation,"foreign writer has stale lifetime");
                if(old.address==address && old.length==length && old.generation==life.generation)return;
            }
            pending.push_back({address,length,life.generation});
            enqueue_locked([=,this]{site(pc,lr);need(memory_.physical_lifetime(address,length).generation==life.generation,"queued Lock lifetime changed");lock(resource_header,address,length);});
        }
        return;
    }
    Scope scope(*this);if(!scope || failed_)return;auto kind=kinds_.contains(resource_header)?kinds_.at(resource_header):c::ResourceKind::texture;
    const auto life=memory_.physical_lifetime(address,length);
    auto& pending=locks_[resource_header];
    for(const auto& old:pending) {
        need(memory_.physical_lifetime(old.address,old.length).generation==old.generation,"nested writer has stale lifetime");
        if(old.address==address && old.length==length && old.generation==life.generation)return;
    }
    auto& r=resource(address,length,kind,resource_header);
    if(!r.writers)registry_.begin(r,life.generation);
    pending.push_back({address,length,life.generation,kind,{r.generation,r.address,r.length,kind}});
    if(!draining_) {
        std::lock_guard guard(observer_mutex_);
        auto& ranges=writer_ranges_[resource_header];
        if(std::none_of(ranges.begin(),ranges.end(),[&](const auto& w){return w.address==address && w.length==length && w.generation==life.generation;}))
            ranges.push_back({address,length,life.generation});
    }
} catch(...) { handle_failure(); }
void ReferenceCapture::complete(uint32_t header,uint32_t address,uint32_t length,c::ResourceKind kind,std::span<const std::byte> captured) {
#if CORE_CAPTURE_MODE >= 2
    const auto begin=Clock::now();
    StageTimer timer{writer_wall_};
#endif
    const auto life=memory_.physical_lifetime(address,length);
    auto it=std::find_if(resources_.begin(),resources_.end(),[&](const auto& entry){const auto& r=entry.second;return r.generation==life.generation && std::get<3>(entry.first)==kind && r.writers && address>=r.address && uint64_t(address)+length<=uint64_t(r.address)+r.length;});
    need(it!=resources_.end(),"writer completion missing capture allocation");
    auto& r=it->second;const auto previous=id(r.version);
    if(captured.empty() && address==life.address && length==life.size && r.initialized && r.cpu_observation) {
        // Full-allocation Unlock is a writer segment boundary, not permission to copy the whole allocation.
        {
#if CORE_CAPTURE_MODE >= 2
            StageTimer watch{frame_watch_ms_};
#endif
            memory_.capture_poll(address,length);
        }
        auto& stamp=watch_resource(life);
        need(r.writers==1,"capture completion while another writer is active");
        for(auto [begin,last]:stamp.dirty)for(uint64_t first=uint64_t(address)+begin;first<uint64_t(address)+last;) {
            const auto end=std::min<uint64_t>(uint64_t(address)+last,(first/GuestMemory::page_size+1)*GuestMemory::page_size);
            need(memory_.is_committed(uint32_t(first),end-first),"unmapped completed writer bytes");
            const auto input=std::as_bytes(std::span(memory_.base()+first,size_t(end-first)));
#if CORE_CAPTURE_MODE >= 2
            resource_compare_bytes_+=input.size();
#endif
            if(!registry_.matches(r.cpu_observation,uint32_t(first-r.address),input)) {
                auto owned=physical_bytes(uint32_t(first),uint32_t(end-first),life.generation);
                if(!r.writers)registry_.begin(r,life.generation);
                registry_.complete(r,life.generation,uint32_t(first-r.address),owned,pc_,lr_);
            }
            first=end;
        }
        if(r.writers)--r.writers;
    } else {
        auto owned=captured.empty()?physical_bytes(address,length,life.generation):std::vector<std::byte>{};
        const auto input=captured.empty()?std::span<const std::byte>(owned):captured;
        need(input.size()==length,"queued writer snapshot length changed");
        registry_.complete(r,life.generation,address-r.address,input,pc_,lr_);
    }
    for(auto& [alias_key,alias]:resources_)if(alias.generation==life.generation && &alias!=&it->second) {
        need(!alias.writers,"completed writer conflicts with an active alias");
        if(id(r.version)!=previous)registry_.share(alias,r);
    }
    auto& stamp=watch_resource(life);
    merge_range(stamp.ranges,address-life.address,address-life.address+length);
    stamp.clean(address-life.address,address-life.address+length);
    if(!captured.empty()) {
#if CORE_CAPTURE_MODE >= 2
        snapshot_bytes_+=length;++copies_;largest_copy_=std::max<uint64_t>(largest_copy_,length);
#endif
    }
    resource_draws_.erase(life.generation);
#if CORE_CAPTURE_MODE >= 2
    const auto elapsed=ms(Clock::now()-begin);largest_copy_ms_=std::max(largest_copy_ms_,elapsed);++writer_events_;
#endif
    if(fixed<c::ResourceVersion>(r.version).origin==c::ContentOrigin::unclassified){unverified();}
}
void ReferenceCapture::check_readback(uint32_t address,uint32_t length) {
    const auto life=memory_.physical_lifetime(address,length);
    for(const auto& [key,r]:resources_)if(r.generation==life.generation && uint64_t(address)+length>r.address && uint64_t(r.address)+r.length>address) {
        const auto origin=fixed<c::ResourceVersion>(r.version).origin;
        need(origin!=c::ContentOrigin::gpu_write && origin!=c::ContentOrigin::gpu_resolve,"Null CPU Lock of GPU content requires a verified readback ticket");
    }
}
void ReferenceCapture::unlock(uint32_t header,const std::vector<CompletedWrite>& captured) {
    const auto it=locks_.find(header);if(it==locks_.end()){unverified();return;}
    need(captured.empty() || captured.size()==it->second.size(),"queued Unlock writer count changed");
    std::set<ResourceKey> active;
    for(const auto& w:it->second){need(memory_.physical_lifetime(w.address,w.length).generation==w.generation,"writer allocation was freed/reused");active.insert(w.resource);}
    for(const auto& key:active){auto& r=resources_.at(key);need(r.writers==1,"outer Unlock has conflicting writer depth");--r.writers;}
    for(const auto& w:it->second) {
        std::span<const std::byte> input;
        if(!captured.empty()) {
            auto found=std::find_if(captured.begin(),captured.end(),[&](const auto& entry){return entry.range.address==w.address && entry.range.length==w.length && entry.range.generation==w.generation;});
            need(found!=captured.end(),"queued Unlock writer range changed");input=found->bytes;
        }
        auto& r=resources_.at(w.resource);registry_.begin(r,w.generation);complete(header,w.address,w.length,w.kind,input);
    }
    locks_.erase(it);
    if(!draining_){std::lock_guard guard(observer_mutex_);writer_ranges_.erase(header);}
}
#if CORE_CAPTURE_MODE >= 2
Call ReferenceCapture::enter(uint32_t pc,uint32_t lr,std::array<uint64_t,8> args) try {
    auto call=Probe::probe_only_reader(pc)?Call{}:enter_observed(pc,lr,args);
    if(!probe_)return call;
    if(pc==0x824F0B68)need(uint32_t(args[0])<=UINT32_MAX-24,"probe Unlock header wraps");
    if(pc==0x824F0B68 && (guest_word(uint32_t(args[0]))&0xF00)==0x100) {
        call.probe_unlock_header=uint32_t(args[0]);
        std::lock_guard guard(observer_mutex_);
        const auto it=writer_ranges_.find(call.probe_unlock_header);
        if(it!=writer_ranges_.end())for(const auto& range:it->second)call.probe_unlock_bytes+=range.length;
        else {
            // Texture/common Unlocks may have no capture resource; save dirty spans before the guest resets them.
            for(unsigned i=0;i<2;++i)if(args[i+1]) {
                const auto packed=guest_word(call.probe_unlock_header+20+4*i);
                if(packed==0xFFFF0000)continue;
                auto units=[](uint32_t n){return n&0x8000?(n&0x7FFF)*16:n;};
                const auto first=units(packed>>16),last=units(packed&0xFFFF);
                need(last>=first,"probe Unlock dirty interval reversed");call.probe_unlock_bytes+=uint64_t(last-first)*128;
            }
        }
    }
    if(Probe::reader(pc)) {
        uint32_t device=uint32_t(args[0]);
        if(pc==0x827918B0){need(device<=UINT32_MAX-4,"probe reader object address wraps");device=guest_word(device+4);}
        if(pc==0x827AAA98 || pc==0x827AD510)device=guest_word(device);
        need(device && memory_.is_committed(device,40),"unmapped probe reader device");
        probe_->reader_enter(pc,device,std::as_writable_bytes(std::span(memory_.base()+device,40)));
        call.probe_pc=pc;call.probe_device=device;
    }
    return call;
} catch(...) {handle_failure();return {};}
Call ReferenceCapture::enter_observed(uint32_t pc,uint32_t lr,std::array<uint64_t,8> args) try {
#else
Call ReferenceCapture::enter(uint32_t pc,uint32_t lr,std::array<uint64_t,8> args) try {
#endif
    site(pc,lr);
#if CORE_CAPTURE_MODE >= 2
    if(probe_)probe_->producer(pc,lr,args);
#endif
    if(!on_owner()) {
        if(constant_groups(pc) || pc==0x82508738) {
            // Device notifications carry no bytes; the producer compares the final registers at draw time.
            foreign_calls_.fetch_add(1,std::memory_order_relaxed);return {};
        }
        Call call{pc,lr,args};
        switch(pc) {
        case 0x824ED770:case 0x824ED588: {
#if CORE_CAPTURE_MODE >= 2
            WorkerTimer timer{worker_wall_,worker_cpu_};
#endif
            const auto address=args[0];need(address<=UINT32_MAX-8,"capture shader address wraps");
            const auto size=uint64_t(guest_word(uint32_t(address)+4))+guest_word(uint32_t(address)+8);
            need(size>=36 && size<=0x100000,"capture shader extent");
            call.shader.resize(size_t(size));memory_.read(uint32_t(address),call.shader.data(),size);
            return call;
        }
        case 0x824F0F18:case 0x824F0FF0:case 0x824F1F50:return call;
        case 0x824F0B68:call.resource=uint32_t(args[0]);call.depth=guest_word(call.resource)&0xF00;return call;
        case 0x824F1C08:
            if(args[6] && args[7]) {
#if CORE_CAPTURE_MODE >= 2
                WorkerTimer timer{worker_wall_,worker_cpu_};
#endif
                const auto address=uint32_t(args[6]),length=uint32_t(args[7]);const auto life=memory_.physical_lifetime(address,length);
                enqueue([=,this]{need(memory_.physical_lifetime(address,length).generation==life.generation,"queued readback lifetime changed");check_readback(address,length);});
            }
            return call;
        case 0x82508890:case 0x825084F8: {
#if CORE_CAPTURE_MODE >= 2
            WorkerTimer timer{worker_wall_,worker_cpu_};
#endif
            const uint32_t unit=pc==0x82508890?64:4;const auto mask=args[1];
            std::vector<std::byte> input(std::popcount(mask)*unit);size_t next=0;
            for(uint32_t i=0;i<64;++i)if(mask&(UINT64_C(1)<<(63-i))) {
                const auto address=args[3]+uint64_t(i)*unit;need(address>=args[3] && address<=UINT32_MAX,"raw constant source wraps");
                memory_.read(uint32_t(address),input.data()+next,unit);next+=unit;
            }
            enqueue([this,pc,args,unit,mask,input=std::move(input)] {
                if(failed_ || !mask)return;
                auto b=registry_.blob(input);
                raw_writes_.push_back({pc,uint32_t(args[3]),uint32_t(args[2]),unit,mask,{id(b)}});raw_write_bytes_.push_back(b);constants_.reset();
#if CORE_CAPTURE_MODE >= 2
                ++raw_constant_events_;snapshot_bytes_+=input.size();++copies_;largest_copy_=std::max<uint64_t>(largest_copy_,input.size());
#endif
            });return {};
        }
        default:if(!producer("observer"))return {};
        }
    }
    if(constant_groups(pc))return failed_?Call{}:Call{pc,lr,args};
    if(pc==0x82508738)return {};
    Scope scope(*this);if(!scope || (failed_ && !lifetime_observer(pc)))return {};Call call{pc,lr,args};
    if(pc==0x824ED770 || pc==0x824ED588) {
#if CORE_CAPTURE_MODE >= 2
        StageTimer timer{registration_ms_};
#endif
        const auto address=args[0];const auto size=uint64_t(word(address+4))+word(address+8);need(size>=36 && size<=0x100000,"capture shader extent");
        auto input=bytes(address,uint32_t(size));call.shader.resize(input.size());std::memcpy(call.shader.data(),input.data(),input.size());
    }
    if(pc==0x824F0B68){call.resource=args[0];call.depth=word(args[0])&0xF00;}
    if(pc==0x824F1C08 && args[6] && args[7]) {
        check_readback(uint32_t(args[6]),uint32_t(args[7]));
    }
    if(pc==0x827FBFB8){call.resource=ring_;call.depth=ring_?word(ring_)&0xF00:0;}
    if(failed_ && !lifetime_observer(pc))return {};
    if(pc==0x82508890 || pc==0x825084F8) {
#if CORE_CAPTURE_MODE >= 2
        ++raw_constant_events_;
#endif
        const uint32_t unit=pc==0x82508890?64:4;const auto mask=args[1];
        if(!mask)return call;
        auto& cached=raw_cache_[unit==64?0:1];const auto address=args[3];need(address<=UINT32_MAX,"raw constant source wraps");
#if CORE_CAPTURE_MODE >= 2
        StageTimer timer{raw_sources_ms_};
#endif
        std::array<std::byte,4096> scratch;auto selected=std::span(scratch).first(std::popcount(mask)*unit);size_t next=0;
        for(uint32_t i=0;i<64;++i)if(mask&(UINT64_C(1)<<(63-i))) {
            const uint64_t address=args[3]+uint64_t(i)*unit;need(address<=UINT32_MAX,"raw constant source wraps");read(uint32_t(address),std::span(selected).subspan(next,unit));next+=unit;
        }
        if(!cached.bytes || cached.mask!=mask || cached.address!=address || !registry_.matches(cached.bytes,0,selected))cached.bytes=registry_.blob(selected);
        cached.mask=mask;cached.address=uint32_t(address);
        if(mask){raw_writes_.push_back({pc,uint32_t(args[3]),uint32_t(args[2]),unit,mask,{id(cached.bytes)}});raw_write_bytes_.push_back(cached.bytes);constants_.reset();}
    }
    return call;
} catch(...) { handle_failure();return {}; }
#if CORE_CAPTURE_MODE >= 2
void ReferenceCapture::leave(const Call& call,uint32_t result) try {
    if(probe_) {
        if(call.probe_pc) {
            need(memory_.is_committed(call.probe_device,40),"probe reader device disappeared");
            probe_->reader_leave(call.probe_device,std::as_writable_bytes(std::span(memory_.base()+call.probe_device,40)));
        }
        if(call.probe_unlock_header) {
            need((guest_word(call.probe_unlock_header)&0xF00)==0,"probe outer Unlock did not complete");
            probe_->volume(Probe::unlock,call.probe_unlock_bytes);
        }
        if((call.pc==0x824ED770 || call.pc==0x824ED588) && result)probe_->volume(Probe::shader,call.shader.size());
    }
    leave_observed(call,result);
} catch(...) {handle_failure();}
void ReferenceCapture::leave_observed(const Call& call,uint32_t result) try {
#else
void ReferenceCapture::leave(const Call& call,uint32_t result) try {
#endif
    if(!call.pc)return;
    if(!on_owner()) {
        switch(call.pc) {
        case 0x824ED770:case 0x824ED588:case 0x824F0F18:case 0x824F0FF0:case 0x824F1F50: {
#if CORE_CAPTURE_MODE >= 2
            WorkerTimer timer{worker_wall_,worker_cpu_};
#endif
            enqueue([=,this]{
#if CORE_CAPTURE_MODE >= 2
                if(!call.shader.empty()){snapshot_bytes_+=call.shader.size();++copies_;largest_copy_=std::max<uint64_t>(largest_copy_,call.shader.size());}
#endif
#if CORE_CAPTURE_MODE >= 2
                leave_observed(call,result);
#else
                leave(call,result);
#endif
            });return;
        }
        case 0x824F1C08:if(result)lock(uint32_t(call.args[0]),result,uint32_t(call.args[7]));return;
        case 0x824F0B68: {
#if CORE_CAPTURE_MODE >= 2
            WorkerTimer timer{worker_wall_,worker_cpu_};
#endif
            if(call.depth!=0x100)return;
            need((guest_word(call.resource)&0xF00)==0,"original outer Unlock did not complete");
            std::vector<CompletedWrite> captured;
            {
                std::lock_guard guard(observer_mutex_);const auto it=writer_ranges_.find(call.resource);
                need(it!=writer_ranges_.end(),"foreign Unlock without matching Lock");
                for(const auto& w:it->second)captured.push_back({w,memory_.snapshot_physical(w.address,w.length,w.generation)});
                enqueue_locked([this,call,captured=std::move(captured)]{site(call.pc,call.lr);if(!failed_)unlock(call.resource,captured);});
                writer_ranges_.erase(it);
            }
            return;
        }
        default:reject("observer-leave");return;
        }
    }
    if(constant_groups(call.pc)) {
        site(call.pc,call.lr);
#if CORE_CAPTURE_MODE >= 2
        if(!failed_)++constant_events_;
#endif
        return;
    }
    Scope scope(*this);if(!scope || (failed_ && !lifetime_observer(call.pc)))return;const auto pc=call.pc;const auto& a=call.args;
    site(call.pc,call.lr);
    if((pc==0x824ED770 || pc==0x824ED588) && result) {
#if CORE_CAPTURE_MODE >= 2
        StageTimer timer{registration_ms_};
#endif
        auto found=shaders_.find(call.shader);
        if(found==shaders_.end()) {
            need(registration_worker_.joinable(),"capture shader worker unavailable");
            auto shader=std::make_shared<Shader>();
            shader->container=registry_.blob(as_bytes(call.shader));
            std::packaged_task<Reflections()> job([raw=call.shader] {
                Reflections result;
                result.key=sfr::shaders::make_key(raw);
                try {
                    result.values[0]=sfr::shaders::translate_hlsl(raw,{1u}).reflection;
                    std::sort(result.values[0].textures.begin(),result.values[0].textures.end());result.valid[0]=true;
                    // M7 reflects before replacing the specialization constant; PS1/PS5 share reflection.
                    if(result.key.type==sfr::shaders::ShaderType::pixel){result.values[1]=result.values[0];result.valid[1]=true;}
                }catch(const std::exception& e) {
#if CORE_CAPTURE_MODE == 3
                    core::diagnostic_log("S2_SHADER unresolved key=%016llX reason=%s\n",result.key.hash,e.what());
#endif
                }
                return result;
            });
            shader->pending=job.get_future().share();
            {std::lock_guard lock(registration_mutex_);registration_jobs_.push_back(std::move(job));}
            registration_ready_.notify_one();
            found=shaders_.emplace(call.shader,std::move(shader)).first;
        }
        programs_[result]=found->second;++program_generation_;
    }
    if((pc==0x824F0F18 || pc==0x824F0FF0) && result)kinds_[result]=pc==0x824F0F18?c::ResourceKind::vertex_buffer:c::ResourceKind::index_buffer;
    if(pc==0x824F1F50 && !result){need(!locks_.contains(uint32_t(a[0])) && (ring_!=a[0] || ring_ranges_.empty()),"Release of a resource with an active capture writer");kinds_.erase(a[0]);programs_.erase(uint32_t(a[0]));surfaces_.erase(a[0]);surface_keys_.erase(a[0]);surface_descriptions_.erase(a[0]);surface_views_.erase(a[0]);}
    if(pc==0x824F0B68 && call.depth==0x100) {
        need((word(call.resource)&0xF00)==0,"original outer Unlock did not complete");unlock(call.resource);
    }
    if(pc==0x824F1C08 && result)lock(uint32_t(a[0]),result,uint32_t(a[7]));
    if(pc==0x827FBF08){
        need(ring_ranges_.empty(),"dynamic ring re-registered while a writer is active");
        ring_=uint32_t(a[0]);need(ring_ && a[1],"null/empty dynamic ring registration");
        ring_address_=word(ring_+24)&~3u;ring_length_=uint32_t(a[1]);
        auto& r=resource(ring_address_,ring_length_,c::ResourceKind::vertex_buffer,ring_);
        ring_generation_=r.generation;
        ring_key_=std::tuple(r.generation,r.address,r.length,c::ResourceKind::vertex_buffer);
    }
    if(pc==0x827FBF38) {
        const uint32_t address=word(uint32_t(a[0])),length=uint32_t(a[1]);
        GuestMemory::PhysicalLifetime life{};
        if(!ring_ || !length || !memory_.try_physical_lifetime(address,length,life) || life.generation!=ring_generation_ ||
           address<ring_address_ || uint64_t(address)+length>uint64_t(ring_address_)+ring_length_) { if constexpr(CORE_CAPTURE_MODE==3)throw std::runtime_error("invalid dynamic ring allocation");failure("invalid dynamic ring allocation lifetime/range");return; }
        if(!ring_key_) {
            auto& r=resource(ring_address_,ring_length_,c::ResourceKind::vertex_buffer,ring_);
            ring_key_=std::tuple(r.generation,r.address,r.length,c::ResourceKind::vertex_buffer);
        }
        if(!resources_.contains(*ring_key_) || resources_.at(*ring_key_).generation!=life.generation) { if constexpr(CORE_CAPTURE_MODE==3)throw std::runtime_error("invalid dynamic ring allocation");failure("dynamic ring capture lifetime missing");return; }
        auto& r=resources_.at(*ring_key_);
        if(ring_ranges_.empty())registry_.begin(r,life.generation);
        for(auto [start,n]:ring_ranges_)if(uint64_t(address)+length>start && uint64_t(start)+n>address) { if constexpr(CORE_CAPTURE_MODE==3)throw std::runtime_error("invalid dynamic ring allocation");failure("overlapping active dynamic ring ranges");return; }
        ring_ranges_.emplace_back(address,length);
    }
    if(pc==0x827FBFB8 && call.depth==0x100) {
        need(ring_ && (word(ring_)&0xF00)==0,"original outer ring finish did not complete");
#if CORE_CAPTURE_MODE >= 2
        if(probe_) {
            uint64_t bytes=0;for(auto [address,length]:ring_ranges_)bytes+=length;
            probe_->volume(Probe::ring,bytes,ring_ranges_.size());
        }
#endif
        // Each completed span patches owned prior bytes before any reuse.
        for(size_t i=0;i<ring_ranges_.size();++i) {
            auto [address,length]=ring_ranges_[i];const auto life=memory_.physical_lifetime(address,length);need(ring_key_ && resources_.contains(*ring_key_),"dynamic ring lifetime missing");auto& r=resources_.at(*ring_key_);
            if(i)registry_.begin(r,life.generation);complete(ring_,address,length,c::ResourceKind::vertex_buffer);
        }
        ring_ranges_.clear();
    }
} catch(...) { handle_failure(); }
}
