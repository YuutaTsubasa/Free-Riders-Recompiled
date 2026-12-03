// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "state.h"
#include "pso_phase.h"
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <map>

namespace core::live {
struct PipelineLess {bool operator()(const PipelineKey& a,const PipelineKey& b) const {return std::memcmp(&a,&b,sizeof(a))<0;}};
struct CopyKey {
    uint32_t format{},depth{};
    auto operator<=>(const CopyKey&) const = default;
};
struct PsoManifest {
    std::set<PipelineKey,PipelineLess> keys;
    std::set<CopyKey> copies;
    uint32_t generation{};
    std::map<PipelineKey,uint32_t,PipelineLess> key_phases;
    std::map<CopyKey,uint32_t> copy_phases;
    uint32_t phases(const PipelineKey& k) const {auto i=key_phases.find(k);return i==key_phases.end()?pso_boot:i->second;}
    uint32_t phases(CopyKey k) const {auto i=copy_phases.find(k);return i==copy_phases.end()?pso_boot:i->second;}
    void add(const PipelineKey& k,uint32_t tags) {const auto prior=keys.contains(k)?phases(k):0;keys.insert(k);key_phases[k]=prior|tags;}
    void add(CopyKey k,uint32_t tags) {const auto prior=copies.contains(k)?phases(k):0;copies.insert(k);copy_phases[k]=prior|tags;}
    PsoManifest subset(uint32_t tags) const;
    void merge(const PsoManifest&);
};
using PsoBytes=std::vector<uint8_t>;
// CORE_MSAA: a catalog key with samples>=2 drew to a multisampled surface, whatever level recorded it. It becomes the
// running level (samples>=2) or drops out (samples=1, no multisampled draw can ask for it); samples=1 keys never change.
// a2c is CORE_TRANSPARENCY_AA: ps_options 13 identifies alpha tests; CLEAR (3) excludes additive RT0 blending; FULL is 1.
inline bool rt0_blends(const PipelineKey& k) {return (k.blend_flags&16)!=0 && k.blend[0]!=0x10001u;}
inline bool rt0_additive(const PipelineKey& k) {return rt0_blends(k) && ((k.blend[0]>>8)&31)==1;}
inline bool transparency_aa_coverage(const PipelineKey& k,uint32_t mode) {return mode==1 || (mode==3 && !rt0_additive(k));}
std::optional<PipelineKey> pso_key_for_level(PipelineKey,uint32_t samples,uint32_t a2c=0);
PsoManifest pso_manifest_for_level(const PsoManifest&,uint32_t samples,uint32_t a2c=0);
std::string pso_hex(const PipelineKey&);
PipelineKey pso_unhex(std::string_view);
PipelineKey copy_log_key(CopyKey);
PsoBytes encode_manifest(const PsoManifest&);
bool decode_manifest(std::span<const uint8_t>,PsoManifest&,std::string& reason) noexcept;
PsoManifest read_manifest(const std::filesystem::path&); // Also accepts recorder/gap logs; throws on invalid input.
PsoManifest parse_pso_log(std::string_view);
void write_pso_file(const std::filesystem::path&,std::span<const uint8_t>);
bool write_pso_file_if_changed(const std::filesystem::path&,std::span<const uint8_t>);
PsoBytes read_pso_file(const std::filesystem::path&,size_t cap);
std::filesystem::path pso_exe_directory();
class PsoRecorder {
    std::ofstream file_;
    PsoManifest seen_;
public:
    PsoRecorder(const std::filesystem::path&,bool gaps,uint32_t generation,uint32_t vendor,uint32_t device);
    void record(uint64_t frame,const PipelineKey&,const std::string& id,const char* source,uint32_t phases=pso_boot);
};
// Explicit little-endian fields, shared by the two cache envelopes.
namespace pso_wire {
void word(PsoBytes&,uint32_t);
void wide(PsoBytes&,uint64_t);
struct Reader {
    std::span<const uint8_t> bytes;size_t at{};
    std::span<const uint8_t> take(size_t);
    uint32_t word();uint64_t wide();
};
}
}
