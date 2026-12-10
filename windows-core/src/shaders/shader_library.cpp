// SPDX-License-Identifier: GPL-3.0-or-later
#include "shader_library.h"
#include "shadow_gate.h"
#include "ps_diagnostic.h"
#include "dxc.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <xxhash.h>

namespace sfr::shaders {
namespace {
using Bytes=std::vector<uint8_t>;
using Result=std::shared_ptr<const TranslatedShader>;
void word(Bytes& bytes,uint32_t v) {for(unsigned i=0;i<4;++i)bytes.push_back(uint8_t(v>>(8*i)));}
void wide(Bytes& bytes,uint64_t v) {word(bytes,uint32_t(v));word(bytes,uint32_t(v>>32));}
struct Reader {
    std::span<const uint8_t> bytes;size_t at=0;
    std::span<const uint8_t> take(size_t n) {
        if(n>bytes.size()-at)throw std::runtime_error("truncated shader cache");
        auto result=bytes.subspan(at,n);at+=n;return result;
    }
    uint32_t word() {auto p=take(4);return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
    uint64_t wide() {uint64_t low=word();return low|(uint64_t(word())<<32);}
    uint32_t count(size_t stride) {uint32_t n=word();if(n>(bytes.size()-at)/stride)throw std::runtime_error("invalid cache array extent");return n;}
};
Bytes header(uint32_t format=2) {
    Bytes result{'S','F','R','S','H','C','0','1'};
    word(result,format);word(result,translator_version);wide(result,dxc_version());word(result,15);word(result,0);
    wide(result,XXH64(result.data(),result.size(),0));return result;
}
Bytes encode(const ShaderKey& key,const TranslatedShader& shader) {
    Bytes b;wide(b,key.hash);word(b,uint32_t(key.type));word(b,key.options.bits);word(b,shader.version);
    word(b,uint32_t(shader.dxil.size()));word(b,uint32_t(shader.spirv.size()));
    const auto ranges=[&](auto& rs) {word(b,uint32_t(rs.size()));for(auto r:rs){word(b,r.first);word(b,r.count);}};
    const auto& r=shader.reflection;ranges(r.floats);ranges(r.integers);ranges(r.booleans);
    word(b,uint32_t(r.vertex_fetches.size()));
    for(auto f:r.vertex_fetches) {
        word(b,f.instruction);word(b,f.slot);word(b,f.source_register);word(b,f.source_component);
        word(b,f.stride_words);word(b,f.format);word(b,f.signed_format);word(b,f.integer);
        word(b,uint32_t(f.offset_words));word(b,uint32_t(f.exponent_adjust));word(b,f.rounded_index);
    }
    for(auto* slots:{&r.textures,&r.samplers}) {word(b,uint32_t(slots->size()));for(uint32_t v:*slots)word(b,v);}
    word(b,uint32_t(r.interpolators.size()));
    for(auto i:r.interpolators) {word(b,i.index);word(b,i.usage);word(b,i.usage_index);word(b,i.register_index);}
    word(b,r.fetch_descriptor_bytes);
    b.insert(b.end(),shader.dxil.begin(),shader.dxil.end());b.insert(b.end(),shader.spirv.begin(),shader.spirv.end());
    return b;
}
std::pair<ShaderKey,Result> decode(std::span<const uint8_t> bytes) {
    Reader in{bytes};ShaderKey key{in.wide(),ShaderType(in.word()),{in.word()}};
    if(uint32_t(key.type)>1 || (key.options.bits&~15u))throw std::runtime_error("invalid cached shader key");
    auto s=std::make_shared<TranslatedShader>();s->version=in.word();
    if(s->version!=translator_version)throw std::runtime_error("old shader record version");
    uint32_t dxil=in.word(),spirv=in.word();auto& r=s->reflection;
    const auto ranges=[&](auto& rs,uint32_t limit) {
        uint32_t n=in.count(8),end=0;
        for(uint32_t i=0;i<n;++i) {ConstantRange v{in.word(),in.word()};
            if(v.first<end || v.first>=limit || !v.count || v.count>limit-v.first)throw std::runtime_error("invalid constant range");
            end=v.first+v.count;rs.push_back(v);}
    };
    ranges(r.floats,256);ranges(r.integers,32);ranges(r.booleans,16);
    uint32_t count=in.count(44);if(count>256)throw std::runtime_error("invalid fetch count");
    for(uint32_t i=0;i<count;++i) {
        VertexFetch f{in.word(),in.word(),in.word(),in.word(),in.word(),in.word(),in.word(),in.word(),int32_t(in.word()),int32_t(in.word()),in.word()};
        if(f.slot>=96 || f.source_register>=32 || f.source_component>3 || f.format>63 || f.signed_format>1 || f.integer>1 || f.rounded_index>1)
            throw std::runtime_error("invalid cached vertex fetch");
        r.vertex_fetches.push_back(f);
    }
    for(auto* slots:{&r.textures,&r.samplers}) {
        uint32_t n=in.count(4);if(n>32)throw std::runtime_error("invalid sampler count");
        for(uint32_t i=0;i<n;++i) {uint32_t v=in.word();if(v>=32)throw std::runtime_error("invalid sampler slot");slots->push_back(v);}
    }
    count=in.count(16);if(count>31)throw std::runtime_error("invalid interpolator count");
    for(uint32_t i=0;i<count;++i) {
        Interpolator v{in.word(),in.word(),in.word(),in.word()};
        if(v.index>=31 || v.usage>13 || v.usage_index>15 || v.register_index>=16)throw std::runtime_error("invalid interpolator");
        r.interpolators.push_back(v);
    }
    r.fetch_descriptor_bytes=in.word();
    if(r.fetch_descriptor_bytes!=(key.type==ShaderType::vertex && key.options.raw_fetch() ? r.vertex_fetches.size()*48 : 0))
        throw std::runtime_error("invalid fetch descriptor size");
    auto code=in.take(dxil);s->dxil.assign(code.begin(),code.end());code=in.take(spirv);s->spirv.assign(code.begin(),code.end());
    if(in.at!=bytes.size() || dxil<32 || std::memcmp(s->dxil.data(),"DXBC",4) ||
       (spirv && (spirv<20 || s->spirv[0]!=3 || s->spirv[1]!=2 || s->spirv[2]!=35 || s->spirv[3]!=7)))
        throw std::runtime_error("invalid cached shader payload");
    return {key,std::move(s)};
}
struct KeyHash { size_t operator()(const ShaderKey& key) const {return size_t(key.hash^(uint64_t(key.options.bits)<<32)^uint32_t(key.type));} };
}
struct ShaderLibrary::Impl {
    mutable std::mutex mutex;
    std::unordered_map<ShaderKey,std::shared_future<Result>,KeyHash> entries;
    struct DiskRecord {uint64_t offset,sum;uint32_t size,spirv;};
    std::unordered_map<ShaderKey,DiskRecord,KeyHash> disk;
    std::unordered_map<std::string,std::shared_future<Result>> programs;
    HANDLE file=INVALID_HANDLE_VALUE;
    unsigned jobs;
    bool compile_spirv;
    CacheStats stats;
    explicit Impl(const std::filesystem::path& path,unsigned workers,ShaderFormats formats,bool lazy)
        :jobs(std::clamp(workers,1u,6u)),compile_spirv(formats==ShaderFormats::dxil_and_spirv) {
        auto start=std::chrono::steady_clock::now();
        if(!path.empty()) {
            if(path.has_parent_path())std::filesystem::create_directories(path.parent_path());
            file=CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(file==INVALID_HANDLE_VALUE)throw std::runtime_error("cannot open shader cache for exclusive writing: "+path.string());
            try {
                if(lazy) {
                    load_index();
                    stats.load_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();return;
                }
                LARGE_INTEGER size; if(!GetFileSizeEx(file,&size) || size.QuadPart>2ll*1024*1024*1024)throw std::runtime_error("invalid cache file size");
                Bytes bytes(size_t(size.QuadPart));DWORD read=0;
                if(!bytes.empty() && (!ReadFile(file,bytes.data(),DWORD(bytes.size()),&read,nullptr) || read!=bytes.size()))throw std::runtime_error("cache read failed");
                const auto expected=header();
                bool old_header=false;
                try {
                    Reader in{bytes};auto h=in.take(expected.size());
                    const auto previous=header(1);
                    old_header=std::equal(h.begin(),h.end(),previous.begin());
                    if(!old_header && !std::equal(h.begin(),h.end(),expected.begin()))throw std::runtime_error("old or invalid cache header");
                    while(in.at<bytes.size()) {
                        uint32_t n=in.word(),reserved=in.word();uint64_t sum=in.wide();
                        if(n>64*1024*1024 || reserved)throw std::runtime_error("invalid cache record header");
                        auto payload=in.take(n);
                        if(sum!=XXH64(payload.data(),payload.size(),0))throw std::runtime_error("cache checksum mismatch");
                        auto [key,result]=decode(payload);
                        if(old_header && result->spirv.empty())throw std::runtime_error("v1 cache requires SPIR-V");
                        auto prior=entries.find(key);
                        if(prior!=entries.end() && (!prior->second.get()->spirv.empty() || result->spirv.empty()))
                            throw std::runtime_error("duplicate cache key without a SPIR-V upgrade");
                        std::promise<Result> ready;ready.set_value(std::move(result));
                        entries.insert_or_assign(key,ready.get_future().share());
                    }
                    // Dual-format consumers lazily upgrade DXIL-only entries on a miss.
                    if(compile_spirv)std::erase_if(entries,[](const auto& entry){return entry.second.get()->spirv.empty();});
                    stats.loaded=entries.size();
                } catch(const std::exception&) {
                    old_header=false;entries.clear();stats.rebuilt=!bytes.empty();
                    LARGE_INTEGER zero{};
                    if(!SetFilePointerEx(file,zero,nullptr,FILE_BEGIN) || !SetEndOfFile(file))throw std::runtime_error("cannot rebuild invalid cache");
                    write(expected);
                }
                if(old_header) {
                    LARGE_INTEGER zero{};
                    if(!SetFilePointerEx(file,zero,nullptr,FILE_BEGIN))throw std::runtime_error("cache header seek failed");
                    write(expected);
                }
                LARGE_INTEGER end{};if(!SetFilePointerEx(file,end,nullptr,FILE_END))throw std::runtime_error("cache seek failed");
            } catch(...) {CloseHandle(file);file=INVALID_HANDLE_VALUE;throw;}
        }
        stats.load_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    }
    ~Impl() {if(file!=INVALID_HANDLE_VALUE)CloseHandle(file);}
    Bytes read_at(uint64_t offset,uint32_t size) {
        LARGE_INTEGER position{};position.QuadPart=offset;Bytes bytes(size);DWORD read{};
        if(!SetFilePointerEx(file,position,nullptr,FILE_BEGIN) ||
            !ReadFile(file,bytes.data(),size,&read,nullptr) || read!=size)throw std::runtime_error("cache read failed");
        return bytes;
    }
    void rebuild() {
        disk.clear();stats.loaded=0;stats.rebuilt=true;LARGE_INTEGER zero{};
        if(!SetFilePointerEx(file,zero,nullptr,FILE_BEGIN) || !SetEndOfFile(file))throw std::runtime_error("cannot rebuild invalid cache");
        write(header());
    }
    void load_index() {
        LARGE_INTEGER size{};
        if(!GetFileSizeEx(file,&size) || size.QuadPart<0 || size.QuadPart>2ll*1024*1024*1024)throw std::runtime_error("invalid cache file size");
        const auto expected=header();
        if(!size.QuadPart){write(expected);return;}
        try {
            const auto bytes=read_at(0,uint32_t(expected.size()));const bool old=bytes==header(1);
            if(!old && bytes!=expected)throw std::runtime_error("old or invalid cache header");
            for(uint64_t at=expected.size();at<uint64_t(size.QuadPart);) {
                if(uint64_t(size.QuadPart)-at<44)throw std::runtime_error("truncated cache index");
                const auto prefix=read_at(at,44);Reader in{prefix};const auto n=in.word(),reserved=in.word();const auto sum=in.wide();
                if(n<28 || n>64*1024*1024 || reserved || n>uint64_t(size.QuadPart)-at-16)throw std::runtime_error("invalid cache record extent");
                ShaderKey key{in.wide(),ShaderType(in.word()),{in.word()}};const auto version=in.word(),dxil=in.word(),spirv=in.word();
                if(uint32_t(key.type)>1 || (key.options.bits&~15u) || version!=translator_version || dxil<32 ||
                    uint64_t(dxil)+spirv>n-28 || (old && !spirv))throw std::runtime_error("invalid cache index");
                const auto prior=disk.find(key);
                if(prior!=disk.end() && (prior->second.spirv || !spirv))throw std::runtime_error("duplicate cache key without a SPIR-V upgrade");
                disk.insert_or_assign(key,DiskRecord{at+16,sum,n,spirv});at+=16+n;
            }
            if(compile_spirv)std::erase_if(disk,[](const auto& entry){return !entry.second.spirv;});
            stats.loaded=disk.size();
            if(old){LARGE_INTEGER zero{};if(!SetFilePointerEx(file,zero,nullptr,FILE_BEGIN))throw std::runtime_error("cache header seek failed");write(expected);}
        }catch(const std::exception&){rebuild();}
    }
    void materialize(const ShaderKey& key) {
        const auto found=disk.find(key);if(found==disk.end())return;
        try {
            const auto record=found->second;const auto bytes=read_at(record.offset,record.size);
            if(XXH64(bytes.data(),bytes.size(),0)!=record.sum)throw std::runtime_error("cache checksum mismatch");
            auto [decoded,result]=decode(bytes);if(decoded!=key)throw std::runtime_error("cache key changed");
            std::promise<Result> ready;ready.set_value(std::move(result));entries.emplace(key,ready.get_future().share());disk.erase(found);
        }catch(const std::exception&){rebuild();}
    }
    TranslatedShader translate_program(std::span<const uint8_t> bytes,const ShaderKey& key) {
        using Clock=std::chrono::steady_clock;auto start=Clock::now();
        auto hlsl=translate_hlsl(bytes,key.options);auto emitted=Clock::now();
        std::shared_future<Result> future;std::shared_ptr<std::promise<Result>> work;
        {
            std::lock_guard lock(mutex);
            auto found=programs.find(hlsl.source);
            if(found!=programs.end())future=found->second;
            else {work=std::make_shared<std::promise<Result>>();future=work->get_future().share();programs.emplace(hlsl.source,future);}
        }
        // Driver-resolved containers often emit identical raw-fetch HLSL.
        // Keep each key's reflection, but compile the identical program once.
        if(work)try {
            auto binary=std::make_shared<TranslatedShader>();auto before=Clock::now();
            const auto profile=key.type==ShaderType::vertex ? L"vs_6_0" : L"ps_6_0";
            binary->dxil=compile_hlsl(hlsl.source,profile,false);auto dxil=Clock::now();
            if(compile_spirv)binary->spirv=compile_hlsl(hlsl.source,profile,true);
            auto spirv=Clock::now();
            binary->dxil_ms=std::chrono::duration<double,std::milli>(dxil-before).count();
            if(compile_spirv)binary->spirv_ms=std::chrono::duration<double,std::milli>(spirv-dxil).count();
            {std::lock_guard lock(mutex);++stats.compiled;}
            work->set_value(std::move(binary));
        } catch(...) {work->set_exception(std::current_exception());}
        auto result=*future.get();result.reflection=std::move(hlsl.reflection);
        result.translation_ms=std::chrono::duration<double,std::milli>(emitted-start).count();
        if(!work)result.dxil_ms=result.spirv_ms=0;
        return result;
    }
    void write(std::span<const uint8_t> bytes) {
        DWORD written=0;
        if(!WriteFile(file,bytes.data(),DWORD(bytes.size()),&written,nullptr) || written!=bytes.size())throw std::runtime_error("cache write failed");
    }
    void append(const ShaderKey& key,const TranslatedShader& shader) {
        if(file==INVALID_HANDLE_VALUE)return;
        auto payload=encode(key,shader);Bytes record;word(record,uint32_t(payload.size()));word(record,0);
        wide(record,XXH64(payload.data(),payload.size(),0));record.insert(record.end(),payload.begin(),payload.end());
        LARGE_INTEGER rollback{},zero{};
        if(!SetFilePointerEx(file,zero,&rollback,FILE_END))throw std::runtime_error("cache position failed");
        try {write(record);if(!FlushFileBuffers(file))throw std::runtime_error("cache flush failed");}
        catch(...) {SetFilePointerEx(file,rollback,nullptr,FILE_BEGIN);SetEndOfFile(file);throw;}
    }
};
ShaderLibrary::ShaderLibrary(std::filesystem::path file,unsigned jobs,ShaderFormats formats,bool lazy):impl_(std::make_unique<Impl>(ps_diagnostic_cache_path(shadow_gate_cache_path(std::move(file))),jobs,formats,lazy)) {
    if(ps_diagnostic().active()) {
        for(const auto& [key,entry]:impl_->entries)log_ps_diagnostic(key);
        for(const auto& [key,entry]:impl_->disk)log_ps_diagnostic(key);
    }
}
ShaderLibrary::~ShaderLibrary()=default;
std::shared_ptr<const TranslatedShader> ShaderLibrary::cached(const ShaderKey& key) const {
    std::shared_future<Result> future;
    {std::lock_guard lock(impl_->mutex);impl_->materialize(key);const auto it=impl_->entries.find(key);if(it==impl_->entries.end())return {};future=it->second;}
    if(future.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return {};
    try {return future.get();}catch(const std::exception&){return {};}
}
std::shared_ptr<const TranslatedShader> ShaderLibrary::get(const ShaderKey& key,std::span<const uint8_t> bytes) {
    if(make_key(bytes,key.options)!=key)throw std::invalid_argument("shader key does not match microcode");
    std::shared_future<Result> future;std::shared_ptr<std::promise<Result>> work;
    {
        std::lock_guard lock(impl_->mutex);
        impl_->materialize(key);
        auto it=impl_->entries.find(key);
        if(it!=impl_->entries.end())future=it->second;
        else {work=std::make_shared<std::promise<Result>>();future=work->get_future().share();impl_->entries.emplace(key,future);}
    }
    if(work) {
        try {
            auto result=std::make_shared<TranslatedShader>(impl_->translate_program(bytes,key));
            {std::lock_guard lock(impl_->mutex);impl_->append(key,*result);++impl_->stats.translated;}
            work->set_value(std::move(result));
        } catch(...) {work->set_exception(std::current_exception());}
    }
    return future.get();
}
std::future<PrewarmResult> ShaderLibrary::prewarm(std::vector<ShaderSource> manifest) {
    return std::async(std::launch::async,[this,manifest=std::move(manifest)] {
        std::atomic<size_t> next=0;std::mutex mutex;PrewarmResult result;
        auto worker=[&] {
            for(size_t i;(i=next.fetch_add(1))<manifest.size();) {
                const auto& shader=manifest[i];
                try {get(shader.key,shader.microcode);std::lock_guard lock(mutex);++result.succeeded;}
                catch(const std::exception& e) {
                    std::string reason=e.what();for(char& c:reason)if(c=='\n' || c=='\r')c=' ';
                    std::lock_guard lock(mutex);result.failures.push_back(key_string(shader.key)+" "+shader.origin+" "+reason);
                }
            }
        };
        std::vector<std::thread> workers;
        for(unsigned i=1;i<impl_->jobs;++i)workers.emplace_back(worker);
        worker();for(auto& thread:workers)thread.join();
        std::sort(result.failures.begin(),result.failures.end());return result;
    });
}
CacheStats ShaderLibrary::stats() const {std::lock_guard lock(impl_->mutex);return impl_->stats;}
}
