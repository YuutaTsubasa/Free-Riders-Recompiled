// SPDX-License-Identifier: GPL-3.0-or-later
#include "pso_manifest.h"
#include <Windows.h>
#include <xxhash.h>
#include <charconv>
#include <iterator>
#include <sstream>

namespace core::live {
static_assert(std::endian::native==std::endian::little);
namespace {
void validate_key(const PipelineKey& k) {
    require(k.topology>=1 && k.topology<=4 && k.strip_cut<=2 && (k.samples==1 || k.samples==2 || k.samples==4 || k.samples==8) &&
        (k.vs_options&~15u)==0 && (k.ps_options&~15u)==0 && std::isfinite(std::bit_cast<float>(k.bias[0])),"manifest invalid draw key");
    for(auto format:k.formats)require(format<=191,"manifest invalid target format");require(k.depth_format<=191,"manifest invalid depth format");
}
}
namespace pso_wire {
void word(PsoBytes& b,uint32_t v) {for(unsigned i=0;i<4;++i)b.push_back(uint8_t(v>>(8*i)));}
void wide(PsoBytes& b,uint64_t v) {word(b,uint32_t(v));word(b,uint32_t(v>>32));}
std::span<const uint8_t> Reader::take(size_t n) {require(at<=bytes.size() && n<=bytes.size()-at,"short PSO file");auto out=bytes.subspan(at,n);at+=n;return out;}
uint32_t Reader::word() {auto b=take(4);return uint32_t(b[0])|(uint32_t(b[1])<<8)|(uint32_t(b[2])<<16)|(uint32_t(b[3])<<24);}
uint64_t Reader::wide() {const uint64_t lo=word();return lo|(uint64_t(word())<<32);}
}
void PsoManifest::merge(const PsoManifest& b) {
    for(const auto& k:b.keys)add(k,b.phases(k));for(auto k:b.copies)add(k,b.phases(k));generation=std::max(generation,b.generation);
}
PsoManifest PsoManifest::subset(uint32_t tags) const {
    PsoManifest out;out.generation=generation;
    for(const auto& k:keys)if(phases(k)&tags)out.add(k,phases(k));
    for(auto k:copies)if(phases(k)&tags)out.add(k,phases(k));return out;
}
std::optional<PipelineKey> pso_key_for_level(PipelineKey k,uint32_t samples,uint32_t a2c) {
    require(a2c==0 || a2c==1 || a2c==3,"transparency AA requires 0/off, 3/clear or 1/full; 2 was removed");
    if(k.samples<2)return k;
    if(samples<2)return std::nullopt;
    if(k.ps_options==13 && k.formats[0])k.blend_flags=transparency_aa_coverage(k,a2c)?k.blend_flags|1:k.blend_flags&~1u;
    k.samples=samples;return k;
}
PsoManifest pso_manifest_for_level(const PsoManifest& m,uint32_t samples,uint32_t a2c) {
    PsoManifest out;out.generation=m.generation;out.copies=m.copies;out.copy_phases=m.copy_phases;
    for(const auto& k:m.keys)if(const auto key=pso_key_for_level(k,samples,a2c))out.add(*key,m.phases(k));
    return out;
}
std::string pso_hex(const PipelineKey& k) {
    constexpr char hex[]="0123456789abcdef";std::string out;out.reserve(240);
    for(auto b:std::as_bytes(std::span(&k,1))){const auto n=uint8_t(b);out+=hex[n>>4];out+=hex[n&15];}return out;
}
PipelineKey pso_unhex(std::string_view s) {
    require(s.size()==240,"PSO key must have 240 hex digits");PipelineKey k{};auto bytes=std::as_writable_bytes(std::span(&k,1));
    const auto digit=[](char c)->unsigned {if(c>='0' && c<='9')return c-'0';if(c>='a' && c<='f')return c-'a'+10;if(c>='A' && c<='F')return c-'A'+10;throw std::runtime_error("invalid PSO hex digit");};
    for(size_t i=0;i<bytes.size();++i)bytes[i]=std::byte((digit(s[2*i])<<4)|digit(s[2*i+1]));return k;
}
PipelineKey copy_log_key(CopyKey c) {PipelineKey k{};k.vs_options=k.ps_options=0;k.formats[0]=c.format;k.write_mask[0]=15;k.depth_format=c.depth;return k;}
PsoBytes encode_manifest(const PsoManifest& m) {
    using namespace pso_wire;PsoManifest clean;clean.generation=m.generation;
    for(auto k:m.keys){const auto tags=m.phases(k);k.sanitize();validate_key(k);clean.add(k,tags);}
    for(auto k:m.copies)clean.add(k,m.phases(k));
    require(clean.keys.size()<=1000000 && clean.copies.size()<=4096,"PSO manifest too large");
    PsoBytes body;
    const auto tags=[&](uint32_t value){require(value && !(value&~pso_phase_bits),"invalid PSO phase mask");word(body,value);};
    for(const auto& k:clean.keys){const auto* b=reinterpret_cast<const uint8_t*>(&k);body.insert(body.end(),b,b+sizeof(k));tags(clean.phases(k));}
    for(auto c:clean.copies){require(c.format && c.format<=191 && c.depth<=1,"invalid copy PSO key");word(body,c.format);word(body,c.depth);tags(clean.phases(c));}
    PsoBytes out{'S','F','R','L','3','P','S','O'};word(out,3);word(out,sfr::shaders::translator_version);word(out,sizeof(PipelineKey));
    word(out,uint32_t(clean.keys.size()));word(out,uint32_t(clean.copies.size()));word(out,clean.generation);wide(out,XXH3_64bits(body.data(),body.size()));out.insert(out.end(),body.begin(),body.end());return out;
}
bool decode_manifest(std::span<const uint8_t> b,PsoManifest& out,std::string& reason) noexcept {
    out={};
    try {
        pso_wire::Reader r{b};const auto magic=r.take(8);const bool old=!std::memcmp(magic.data(),"SFRL1PSO",8);
        const bool tagged=!std::memcmp(magic.data(),"SFRL3PSO",8);
        require(old || tagged || !std::memcmp(magic.data(),"SFRL2PSO",8),"manifest magic");require(r.word()==(old?1u:tagged?3u:2u),"manifest wire version");
        require(r.word()==sfr::shaders::translator_version,"manifest translator version");require(r.word()==sizeof(PipelineKey),"manifest key size");
        const auto count=r.word(),copies=old?0:r.word(),generation=old?0:r.word();const auto hash=r.wide();
        require(count<=1000000 && copies<=4096 && b.size()-r.at==uint64_t(count)*(tagged?124:120)+uint64_t(copies)*(tagged?12:8),"manifest extent");
        auto body=b.subspan(r.at);require(hash==XXH3_64bits(body.data(),body.size()),"manifest checksum");PsoManifest parsed;parsed.generation=generation;
        const auto tags=[&]{const auto value=tagged?r.word():pso_boot;require(value && !(value&~pso_phase_bits),"manifest phase mask");return value;};
        for(uint32_t i=0;i<count;++i){PipelineKey k;auto raw=r.take(sizeof(k));std::memcpy(&k,raw.data(),sizeof(k));k.sanitize();
            validate_key(k);parsed.add(k,tags());}
        for(uint32_t i=0;i<copies;++i){CopyKey c{r.word(),r.word()};require(c.format && c.format<=191 && c.depth<=1,"manifest invalid copy key");parsed.add(c,tags());}
        out=std::move(parsed);reason.clear();return true;
    }catch(const std::exception& e){reason=e.what();return false;}catch(...){reason="manifest decode failed";return false;}
}
PsoManifest parse_pso_log(std::string_view text) {
    PsoManifest out;std::istringstream lines{std::string(text)};std::string line;bool current=true;
    while(std::getline(lines,line)) {
        const auto header=line.rfind("# sfr pso gaps v1 ");
        if(header!=line.npos) {
            if(header && current)out.merge(parse_pso_log(std::string_view(line).substr(0,header)));
            try {
            const auto translator=line.find("translator=",header);require(translator!=line.npos,"gap header translator");
            const auto version=std::string_view(line).substr(translator+11);uint32_t number{};
            const auto [version_end,version_error]=std::from_chars(version.data(),version.data()+version.size(),number);
            require(version_error==std::errc{} && (version_end==version.data()+version.size() || *version_end==' '),"gap header translator");current=number==sfr::shaders::translator_version;
            const auto start=line.find("manifest_generation=",header);
            require(start!=line.npos,"gap header generation");const auto value=std::string_view(line).substr(start+20);uint32_t generation{};
            const auto [end,error]=std::from_chars(value.data(),value.data()+value.size(),generation);
            require(error==std::errc{} && (end==value.data()+value.size() || *end==' '),"gap header generation");if(current)out.generation=std::max(out.generation,generation);
            }catch(const std::exception&){if(lines.eof())break;throw;}
            continue;
        }
        if(line.empty() || line[0]=='#')continue;
        if(!current)continue;
        std::istringstream fields(line);std::string field,hex,source,phase;bool frame=false,id=false,tagged=false;
        while(fields>>field){if(field.starts_with("key="))hex=field.substr(4);if(field.starts_with("source="))source=field.substr(7);if(field.starts_with("phase=")){phase=field.substr(6);tagged=true;}if(field.starts_with("frame="))frame=true;if(field.starts_with("id="))id=true;}
        if(lines.eof() && line.starts_with("frame=") && (!frame || !id || hex.size()!=240 || (source!="draw" && source!="blit")))break; // Crash may leave the final append incomplete.
        require(frame && id && (source=="draw" || source=="blit"),"invalid PSO recorder line");auto k=pso_unhex(hex);
        const auto tags=tagged?pso_parse_phases(phase):pso_boot;
        if(source=="draw"){k.sanitize();validate_key(k);out.add(k,tags);}
        else {CopyKey c{k.formats[0],k.depth_format};require(c.format && c.format<=191 && c.depth<=1 && k==copy_log_key(c),"invalid copy recorder key");out.add(c,tags);}
    }
    return out;
}
PsoBytes read_pso_file(const std::filesystem::path& path,size_t cap) {
    std::ifstream file(path,std::ios::binary|std::ios::ate);require(bool(file),"cannot open PSO input");const auto size=file.tellg();
    require(size>=0 && uint64_t(size)<=cap,"PSO file exceeds size cap");PsoBytes b(static_cast<size_t>(size));file.seekg(0);
    if(!b.empty()){file.read(reinterpret_cast<char*>(b.data()),std::streamsize(b.size()));require(bool(file),"short PSO input");}return b;
}
PsoManifest read_manifest(const std::filesystem::path& path) {
    auto b=read_pso_file(path,128u<<20);PsoManifest m;std::string reason;
    if(b.size()>=4 && !std::memcmp(b.data(),"SFRL",4)){if(!decode_manifest(b,m,reason))throw std::runtime_error(reason);return m;}
    return parse_pso_log({reinterpret_cast<const char*>(b.data()),b.size()});
}
void write_pso_file(const std::filesystem::path& path,std::span<const uint8_t> bytes) {
    if(path.has_parent_path())std::filesystem::create_directories(path.parent_path());auto temp=path;temp+=L".tmp";
    const auto handle=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    require(handle!=INVALID_HANDLE_VALUE,"cannot open PSO temporary file");DWORD written{};
    const bool ok=bytes.size()<=UINT32_MAX && WriteFile(handle,bytes.data(),DWORD(bytes.size()),&written,nullptr) && written==bytes.size() && FlushFileBuffers(handle);
    const bool closed=CloseHandle(handle)!=0;require(ok && closed,"cannot flush PSO file");
    require(MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0,"cannot replace PSO file");
}
bool write_pso_file_if_changed(const std::filesystem::path& path,std::span<const uint8_t> bytes) {
    if(std::filesystem::exists(path) && std::filesystem::file_size(path)==bytes.size()) {
        const auto prior=read_pso_file(path,bytes.size());
        if(std::equal(prior.begin(),prior.end(),bytes.begin()))return false;
    }
    write_pso_file(path,bytes);return true;
}
std::filesystem::path pso_exe_directory() {
    std::wstring path(32768,L'\0');const auto n=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));require(n && n<path.size(),"cannot find PSO executable directory");path.resize(n);return std::filesystem::path(path).parent_path();
}
PsoRecorder::PsoRecorder(const std::filesystem::path& path,bool gaps,uint32_t generation,uint32_t vendor,uint32_t device) {
    if(path.empty())return;
    if(gaps && std::filesystem::exists(path))seen_=read_manifest(path);
    if(path.has_parent_path())std::filesystem::create_directories(path.parent_path());
    file_.exceptions(std::ios::badbit|std::ios::failbit);file_.open(path,std::ios::app|std::ios::binary);
    if(gaps){char adapter[32];std::snprintf(adapter,sizeof(adapter),"%04x:%04x",vendor,device);
        file_<<"# sfr pso gaps v1 translator="<<sfr::shaders::translator_version<<" manifest_generation="<<generation<<" adapter="<<adapter<<'\n';file_.flush();}
}
void PsoRecorder::record(uint64_t frame,const PipelineKey& k,const std::string& id,const char* source,uint32_t phases) {
    if(!file_.is_open())return;
    require(phases && !(phases&~pso_phase_bits),"invalid recorder phase mask");
    const bool copy=std::string_view(source)=="blit";const CopyKey c{k.formats[0],k.depth_format};
    const auto prior=copy?(seen_.copies.contains(c)?seen_.phases(c):0):(seen_.keys.contains(k)?seen_.phases(k):0);
    if((prior&phases)==phases)return;
    if(copy)seen_.add(c,phases);else seen_.add(k,phases);
    file_<<"frame="<<frame<<" key="<<pso_hex(k)<<" id="<<id<<" phase="<<pso_phase_tags(phases)<<" source="<<source<<'\n';file_.flush();
}
}
