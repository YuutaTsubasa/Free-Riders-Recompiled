// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstddef>
#include <future>
#include <optional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>

namespace core::live {
inline constexpr uint32_t pso_boot=1, pso_misc=2, pso_phase_bits=(1u<<18)-1;
inline uint32_t pso_phase_mask(uint32_t id) {
    if(id<18)return 1u<<id;
    if(id<26)return 3u<<(2+2*(id-18));
    throw std::runtime_error("invalid PSO phase id");
}
inline std::string pso_phase_name(uint32_t id) {
    if(id==0)return "boot";
    if(id==1)return "misc";
    if(id<18)return "course:"+std::to_string((id-2)/2+1)+((id&1)?"n":"d");
    if(id<26)return "course:"+std::to_string(id-17)+"d,course:"+std::to_string(id-17)+"n";
    throw std::runtime_error("invalid PSO phase id");
}
inline uint32_t pso_parse_phases(std::string_view text) {
    uint32_t mask=0;
    for(;;) {
        const auto comma=text.find(',');const auto name=text.substr(0,comma);bool found=false;
        for(uint32_t id=0;id<18;++id)if(name==pso_phase_name(id)){mask|=1u<<id;found=true;break;}
        if(!found)throw std::runtime_error("invalid PSO phase tag");
        if(comma==text.npos)return mask;
        text.remove_prefix(comma+1);
    }
}
inline std::string pso_phase_tags(uint32_t mask) {
    std::string text;
    for(uint32_t id=0;id<18;++id)if(mask&(1u<<id)){if(!text.empty())text+=',';text+=pso_phase_name(id);}
    return text;
}
enum Pso1 : uint32_t {pso1_phases=1,pso1_boot_subset=2,pso1_load_enqueue=4,pso1_gate=8,pso1_all=15};
inline uint32_t pso1_flags(std::string_view text) {
    if(text=="all")return pso1_all;
    if(text=="none" || text=="off")return 0;
    uint32_t flags=0;
    for(;;) {
        const auto comma=text.find(',');const auto name=text.substr(0,comma);
        if(name=="phases")flags|=pso1_phases;
        else if(name=="boot_subset")flags|=pso1_boot_subset;
        else if(name=="load_enqueue")flags|=pso1_load_enqueue;
        else if(name=="gate")flags|=pso1_gate;
        else throw std::runtime_error("CORE_LIVE_PSO1 requires all, none, off, or phases,boot_subset,load_enqueue,gate");
        if(comma==text.npos)return flags;
        text.remove_prefix(comma+1);
    }
}
inline uint32_t pso1_config() {
    const auto* value=std::getenv("CORE_LIVE_PSO1");return pso1_flags(value?value:"all");
}
// PSO2: after boot, compile every non-boot manifest phase in the background (lowest priority).
inline bool pso_warm_enabled(std::string_view value) {
    if(value=="on")return true;
    if(value=="off")return false;
    throw std::runtime_error("CORE_LIVE_PSO_WARM requires on or off");
}
inline bool pso_warm_config() {
    const auto* value=std::getenv("CORE_LIVE_PSO_WARM");return pso_warm_enabled(value?value:"on");
}
// F4b: the scene manager ([0x83E52E24]) holds the committed race request before the race scene exists. The menu
// writes M+8740 = 2 (sub_82212C18 builds the race for scene kind 2), the 1-based course byte M+8744 (race+128,
// formatted as s%02d) and the variant byte M+8750 (race+160, an index into "tnd" at 0x821964D0). The request is
// consumed when the race is constructed, which opens the course archive (record-20261102-014157: ~99 frames later).
inline constexpr uint32_t pso_calib_manager=0x83E52E24,pso_calib_request=8740,pso_calib_course=8744,pso_calib_variant=8750;
inline std::optional<uint32_t> pso_calib_phase(uint32_t request,uint8_t course,uint8_t variant) {
    if(request!=2 || course<1 || course>8)return {};
    if(variant==2)return 2+2*uint32_t(course-1); // 'd'
    if(variant==1)return 3+2*uint32_t(course-1); // 'n'
    return {}; // 't' (tutorial stages map to misc) and unknown variants have no proven course phase.
}
inline bool pso_calib_enabled(std::string_view value) {
    if(value=="on")return true;
    if(value=="off")return false;
    throw std::runtime_error("CORE_LIVE_PSO_CALIB requires on or off");
}
inline bool pso_calib_config() {
    const auto* value=std::getenv("CORE_LIVE_PSO_CALIB");return pso_calib_enabled(value?value:"on");
}
// Producer side: report each distinct pending request once; a consumed request rearms the same course.
struct PsoCalibWatch {
    std::optional<uint32_t> last;
    std::optional<uint32_t> observe(std::optional<uint32_t> phase) {
        if(phase==last)return {};
        last=phase;return phase;
    }
};
// B7 GP-NEXT: Grand Prix plays courses 1..8 in order (record-20261102-014157: eight races, 1d..8d, each menu commit
// asks for the previous course + 1 with the same variant). When a GP race ends and the game returns to the menus, the
// following course is moved to the front of the warm queue (never urgent, no phase/epoch change). The GP race is
// recognised the way LOADHOOK does: race R=[0x83E52F8C], controller C=[R+80] with vtable 0x8219ECF0 and mode
// word C+12 == 1; course R+128 and variant index R+160 are u32 (race constructor sub_82246818).
inline constexpr uint32_t pso_gp_race_pointer=0x83E52F8C,pso_gp_vtable=0x8219ECF0;
enum class PsoRaceKind {none,unknown,gp,other};
struct PsoGpRace {PsoRaceKind kind=PsoRaceKind::none;uint32_t course=0,variant=0;};
// Read(address,width) returns a checked big-endian scalar or nullopt.
template<class Read> PsoGpRace pso_gp_race(Read read) {
    const auto pointer=[](std::optional<uint32_t> p) {return p && *p && !(*p&3);};
    const auto race=read(pso_gp_race_pointer,4);
    if(!race)return {PsoRaceKind::unknown,0,0};
    if(!*race)return {PsoRaceKind::none,0,0};
    if(!pointer(race))return {PsoRaceKind::unknown,0,0};
    const auto controller=read(uint64_t(*race)+80,4);
    if(!pointer(controller))return {PsoRaceKind::unknown,0,0};
    const auto table=read(*controller,4),mode=read(uint64_t(*controller)+12,4);
    if(!table || !mode)return {PsoRaceKind::unknown,0,0};
    if(*table!=pso_gp_vtable || *mode!=1)return {PsoRaceKind::other,0,0};
    const auto course=read(uint64_t(*race)+128,4),variant=read(uint64_t(*race)+160,4);
    if(!course || !variant || *course<1 || *course>8 || (*variant!=1 && *variant!=2))return {PsoRaceKind::unknown,0,0};
    return {PsoRaceKind::gp,*course,*variant};
}
// Next GP course after a finished race, as a PSO phase id (same numbering as pso_calib_phase); none after course 8.
inline std::optional<uint32_t> pso_gpnext_phase(uint32_t course,uint32_t variant) {
    if(course<1 || course>=8)return {};
    return pso_calib_phase(2,uint8_t(course+1),uint8_t(variant));
}
inline bool pso_gpnext_enabled(std::string_view value) {
    if(value=="on")return true;
    if(value=="off")return false;
    throw std::runtime_error("CORE_LIVE_PSO_GPNEXT requires on or off");
}
inline bool pso_gpnext_config() {
    const auto* value=std::getenv("CORE_LIVE_PSO_GPNEXT");return pso_gpnext_enabled(value?value:"on");
}
// Producer side, once per Present: remembers the GP race while it exists and reports the next course once, on the
// Present where the race object is gone. A non-GP race disarms; a race whose controller is not readable yet changes nothing.
struct PsoGpNextWatch {
    bool armed=false;
    uint32_t course=0,variant=0;
    std::optional<uint32_t> observe(const PsoGpRace& race) {
        switch(race.kind) {
        case PsoRaceKind::gp:armed=true;course=race.course;variant=race.variant;return {};
        case PsoRaceKind::other:armed=false;return {};
        case PsoRaceKind::unknown:return {};
        case PsoRaceKind::none:break;
        }
        if(!armed)return {};
        armed=false;return pso_gpnext_phase(course,variant);
    }
};
// Archive identity owns the loading epoch; common assets never end a course.
struct PsoPhaseState {
    uint32_t id=0;
    bool raced=false;
    std::optional<uint32_t> change(uint32_t next) {
        if(next==id)return {};
        id=next;raced=false;return id;
    }
    std::optional<uint32_t> open(std::string_view path) {
        std::string name(path.substr(path.find_last_of("\\/:")+1));
        for(auto& c:name)if(c>='A' && c<='Z')c+= 'a'-'A';
        if(name=="adve" || name=="advlg" || name=="l01e" || name=="l01e_st" || name.starts_with("titlemovie_"))return change(0);
        if(name.size()>=3 && name[0]=='s' && name[1]=='0' && name[2]>='1' && name[2]<='8') {
            const uint32_t course=uint32_t(name[2]-'1');
            if(name.size()>3 && (name[3]=='d' || name[3]=='n'))return change(2+2*course+(name[3]=='n'));
            if(name.size()==3 || name[3]=='_' || name[3]=='.')return change(18+course);
            return change(1); // Tutorial/unknown stage variants have no proven d/n identity.
        }
        if(name.starts_with("srn_course") && name.size()>10 && name[10]>='1' && name[10]<='8' &&
            (name.size()==11 || name[11]=='_' || name[11]=='.')) {
            const auto course=uint32_t(name[10]-'1');
            if((id>=2 && id<18 && (id-2)/2==course) || id==18+course)return {};
            return change(18+course); // Sound alone cannot distinguish d/n: conservatively use both.
        }
        return {};
    }
    std::optional<uint32_t> racing(bool value) {
        if(value){raced=true;return {};}
        if(raced){raced=false;return change(0);}
        return {};
    }
};
struct PsoGateStatus {size_t total{},pending{},failed{};};
struct PsoPhaseCounts {uint64_t prepared{},hit{},miss{},skip{};};
struct Pso1Statistics {std::mutex mutex;std::array<PsoPhaseCounts,26> phases{};};
enum class PsoReadiness {pending,ready,failed};
template<class T> PsoReadiness pso_readiness(const std::shared_future<T>& future) {
    if(!future.valid())return PsoReadiness::failed;
    if(future.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return PsoReadiness::pending;
    try {return future.get()?PsoReadiness::ready:PsoReadiness::failed;}catch(const std::exception&){return PsoReadiness::failed;}
}
enum class PsoGateResult {waiting,ready,failed,timeout};
inline PsoGateResult pso_gate_result(PsoGateStatus s,double elapsed_ms) {
    if(s.failed)return PsoGateResult::failed;
    if(!s.pending)return PsoGateResult::ready;
    return elapsed_ms>=120000?PsoGateResult::timeout:PsoGateResult::waiting;
}
}
