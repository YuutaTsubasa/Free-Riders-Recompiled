"""Pinned course-site regressions; emit C++ with --emit-cpp PATH.

The native fixture executes production rewrite output, with guest register/memory
effects modeled at each audited instruction. It does not claim whole-game parity.
"""
from pathlib import Path
import hashlib
import os
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from logic_rate_rewrites import INSTRUCTION, PINS, SITES, ROUND13_EXTENSIONS


def audited(name):
    # Later rounds may add sites to an audited function; the audited ones must stay exactly as pinned here.
    return {pc: spec for pc, spec in SITES[name].items() if pc not in ROUND13_EXTENSIONS.get(name, {})}
from test_logic_rate_hooks import fixture


EXPECTED = {
    'sub_82308038': {
        0x8230917C: ('lfs f13,40(r9)', 'nominal_frame', 'f13'),
        0x82309400: ('lfs f13,40(r7)', 'nominal_frame', 'f13'),
    },
    'sub_82309720': {
        0x82309804: ('lwz r8,84(r1)', 'frame_integer', 'r8'),
        0x82309810: ('bne 0x823098a4', 'skip', '823098A4'),
    },
    'sub_82316DE8': {
        0x82316E44: ('lbz r11,160(r31)', 'skip', '82316F50'),
        0x82316F70: ('lwz r9,84(r1)', 'frame_integer', 'r9')},
    'sub_82387030': {0x823871C4: ('lwz r8,92(r1)', 'frame_integer', 'r8')},
    'sub_823AD810': {0x823AD9AC: ('lwz r11,84(r1)', 'frame_integer', 'r11')},
    'sub_82344E10': {0x82344EC4: ('addi r9,r11,-1', 'increment', 'r9,r11')},
    'sub_82345B70': {
        pc: ('addi r10,r10,-1', 'aligned', '')
        for pc in (0x82345C7C, 0x82345C90, 0x82345CA4,
                   0x82345CB8, 0x82345CCC, 0x82345CE0)
    },
    'sub_82306900': {
        0x82306968: ('lwz r8,68(r10)', 'counter', 'r8,68'),
        0x82306A8C: ('lwz r7,68(r10)', 'counter', 'r7,68'),
    },
    'sub_82350E98': {
        0x82351154: ('lwz r11,68(r9)', 'ordinal', 'r11,68'),
        0x82351168: ('bne 0x823511d0', 'skip', '823511D0'),
    },
    'sub_823515E8': {
        0x8235177C: ('lwz r11,68(r9)', 'ordinal', 'r11,68'),
        0x82351790: ('bne 0x823517f8', 'skip', '823517F8'),
    },
    'sub_82353288': {
        0x823534FC: ('lwz r7,68(r8)', 'ordinal', 'r7,68'),
        0x82353510: ('bne 0x82353544', 'skip', '82353544'),
    },
    'sub_82379B30': {
        0x82379BE0: ('lfs f0,20(r10)', 'scale', 'f0'),
        0x82379CB8: ('lfs f12,20(r9)', 'scale', 'f12'),
        0x82379D10: ('lfs f12,20(r9)', 'scale', 'f12'),
        0x82379C20: ('lfs f0,17236(r10)', 'lerp_alpha', 'f0'),
    },
    'sub_82379D40': {
        0x8237A0CC: ('lfs f9,20(r8)', 'scale', 'f9'),
        0x8237A084: ('lfs f0,8804(r10)', 'scale', 'f0'),
    },
}


class CourseAuditTest(unittest.TestCase):
    def test_exact_sites(self):
        for name, sites in EXPECTED.items():
            self.assertEqual(audited(name), sites, name)
        self.assertNotIn('sub_822E0510', SITES,
                         'unresolved countdown producer must not be patched alone')


    def test_accepted_original_instruction_pins(self):
        source = os.environ.get('CORE_LOGIC_RATE_GENERATED')
        if not source:
            self.skipTest('set CORE_LOGIC_RATE_GENERATED to inspect original generated code')
        found = set()
        for path in Path(source).glob('ppc_recomp.*.cpp'):
            for match in re.finditer(r'PPC_FUNC\((\w+)\) \{\n(.*?)^\}', path.read_text(), re.M | re.S):
                name, body = match.groups()
                if name not in EXPECTED:
                    continue
                instructions = [m[1].strip() for m in INSTRUCTION.finditer(body)]
                digest = hashlib.sha256(('\n'.join(instructions) + '\n').encode()).hexdigest()
                self.assertEqual(PINS[name], digest, name)
                for pc, (instruction, _, _) in EXPECTED[name].items():
                    self.assertEqual(instructions[(pc - int(name[-8:], 16)) // 4], instruction)
                found.add(name)
        self.assertEqual(found, set(EXPECTED))


def original_operation(operation, operand):
    if operation in ('nominal_frame', 'scale', 'lerp_alpha'):
        return f'\tctx.{operand}.f64 = ctx.input_f;\n'
    if operation in ('counter', 'ordinal', 'frame_integer'):
        register = operand.split(',')[0]
        return f'\tctx.{register}.u64 = ctx.input_u;\n'
    if operation == 'aligned':
        return '\tctx.r10.u64 -= 1;\n'
    if operation == 'increment':
        return '\tctx.r9.u64 = ctx.r11.u64 - 1;\n'
    if operation == 'skip':
        return '\tif (ctx.condition) goto loc_10000008;\n\tctx.hits += 1;\n'
    raise AssertionError(operation)


def emit_cpp(path):
    # Fail early when a selected instruction/operation changes.
    for name, sites in EXPECTED.items():
        assert audited(name) == sites, name
    text = '''#include "logic_rate_guest.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <array>
#include <vector>
union Register { uint64_t u64; uint32_t u32; double f64; };
struct Context {
    Register r7{},r8{},r9{},r10{},r11{},f0{},f9{},f12{},f13{};
    uint32_t input_u=0,hits=0; double input_f=0; bool condition=false;
};
#define PPC_FUNC_PROLOGUE()
'''
    pairs = []
    for name, sites in EXPECTED.items():
        for pc, (_, operation, operand) in sites.items():
            original = original_operation(operation, operand)
            emitted = fixture(operation, '10000008' if operation == 'skip' else operand, original)
            text += f'void site_{pc:X}(Context& ctx) {{\n{emitted}}}\n'
            text += f'void original_{pc:X}(Context& ctx) {{\n{original}loc_10000008:\nreturn;\n}}\n'
            pairs.append(f'{{site_{pc:X}, original_{pc:X}}}')
    text += 'using Site=void(*)(Context&);\n'
    text += 'const std::pair<Site,Site> all_sites[]={' + ','.join(pairs) + '};\n'
    text += r'''
void setup(unsigned k,uint32_t epoch=0) {
    core::active_logic_rate=k; core::active_logic_aligned=true;
    core::logic_counter_source[1]=epoch;core::logic_counter_value[1]=epoch;
    core::logic_ordinal_value[1]=epoch;
    core::logic_counter_remainder[1]=0;
}
void phase(unsigned step,unsigned k) {core::active_logic_aligned=step%k==0;}
uint32_t delta(Site site, unsigned k) {
    Context c{};c.input_u=k==1?1:0;site(c);
    if(site==site_82309804 || site==site_823871C4)return c.r8.u32;
    if(site==site_82316F70)return c.r9.u32;
    assert(site==site_823AD9AC);return c.r11.u32;
}
uint32_t clock_read(Site site,uint32_t raw) {
    Context c{};c.input_u=raw;site(c);
    if(site==site_82306968)return c.r8.u32;
    if(site==site_82306A8C || site==site_823534FC)return c.r7.u32;
    return c.r11.u32;
}
void x1_bytes() {
    setup(1);
    for(auto [adapted,original]:all_sites)for(bool aligned:{false,true})
    for(uint32_t value:{0u,1u,17u,0xffffffffu})for(bool branch:{false,true}) {
        Context a{};a.input_u=value;a.input_f=double(float(0.05));
        a.r9.u64=0x1234000000000055ull;a.r10.u64=value;a.r11.u64=value;
        a.condition=branch;Context b=a;core::active_logic_aligned=aligned;
        original(a);adapted(b);assert(std::memcmp(&a,&b,sizeof a)==0);
    }
}
void producer_countdown(unsigned k) {
    setup(k);
    for(Site producer:{site_8230917C,site_82309400})
    for(uint32_t duration:{1u,7u,30u,180u})for(unsigned entry_phase=0;entry_phase<k;++entry_phase) {
        Context init{};init.input_f=double(float(1.0f/k));producer(init);
        uint32_t timer=uint32_t(float(float(duration)/float(init.f13.f64)));
        assert(timer==duration);uint32_t events=0;bool active=true;
        for(unsigned step=1;step<=duration*k+2*k;++step) {
            phase(step+entry_phase,k);
            if(active) {
                timer-=delta(site_82309804,k);
                Context branch{};branch.condition=timer!=0;site_82309810(branch);
                if(branch.hits) {events+=branch.hits;active=false;assert(step==duration*k-entry_phase);}
            }
        }
        assert(events==1 && timer==0);
    }
    // Zero is not a fresh expiry. On its first nominal decrement it underflows.
    uint32_t timer=0,events=0;
    for(unsigned step=1;step<=3*k;++step) {
        phase(step,k);timer-=delta(site_82309804,k);
        Context branch{};branch.condition=timer!=0;site_82309810(branch);events+=branch.hits;
    }
    assert(events==0 && timer==uint32_t(-3));
}
void integer_ages(unsigned k) {
    setup(k);
    for(auto [site,limit]:{std::pair<Site,unsigned>{site_823871C4,150},
                         std::pair<Site,unsigned>{site_823AD9AC,180}}) {
        uint16_t age=0;unsigned transitions=0;bool active=true;
        for(unsigned step=1;step<=limit*k+5*k;++step) {
            phase(step,k);
            if(active) {
                age=uint16_t(age+delta(site,k));
                if(age>=limit) {++transitions;active=false;assert(step==limit*k);}
            }
        }
        assert(transitions==1 && age==limit);
    }
    for(unsigned period:{1u,10u,37u}) {
        unsigned timer=period,events=0;
        for(unsigned step=1;step<=period*20*k;++step) {
            phase(step,k);
            // 82316F48 reload falls through to decrement in the SAME invocation.
            if(timer==0) {++events;timer=period;}
            if(timer>0)timer-=delta(site_82316F70,k);
        }
        assert(events==19 && timer==0);
    }
}
void clockless_cooldowns(unsigned k) {
    setup(k);uint32_t timer=37;unsigned continuous_calls=0;
    for(unsigned step=1;step<=37*k;++step) {
        phase(step,k);++continuous_calls;
        if(timer) {Context c{};c.r11.u64=timer;c.r9.u64=0xDEADBEEF;
                   site_82344EC4(c);timer=c.r9.u32;}
        assert(timer==37-step/k);
    }
    assert(timer==0 && continuous_calls==37*k);
    const Site slots[]={site_82345C7C,site_82345C90,site_82345CA4,
                        site_82345CB8,site_82345CCC,site_82345CE0};
    std::array<uint32_t,12> cooldown{},events{};
    for(unsigned step=1;step<=120*k;++step) {
        phase(step,k);
        for(unsigned rider=0;rider<12;++rider) {
            const unsigned period=1+rider;
            // Contact/reset occurs before the six-slot, two-iteration decay.
            if(!cooldown[rider]) {cooldown[rider]=period;++events[rider];}
            if(cooldown[rider]) {Context c{};c.r10.u64=cooldown[rider];
                slots[rider%6](c);cooldown[rider]=c.r10.u32;}
            const unsigned expected=period-(step/k)%period;
            assert(cooldown[rider]==(step%k==0?expected%period:expected));
        }
    }
    for(unsigned rider=0;rider<12;++rider)
        assert(events[rider]==(120+rider)/(rider+1));
}
std::array<unsigned,2> timestamp_run(unsigned k,uint32_t epoch,bool freeze) {
    setup(k,epoch);std::array<uint32_t,2> last={epoch,epoch-60};
    std::array<unsigned,2> events{};
    for(unsigned step=1;step<=600*k;++step) {
        phase(step,k);const uint32_t raw=epoch+(freeze?0:step);
        for(unsigned player=0;player<2;++player) {
            const uint32_t now=clock_read(site_82306968,raw);
            if(uint32_t(now-last[player])>120) {
                ++events[player];last[player]=clock_read(site_82306A8C,raw);
            }
        }
    }
    return events;
}
void timestamp_tests(unsigned k) {
    for(uint32_t epoch:{0u,17u,0xfffffff0u}) {
        const auto reference=timestamp_run(1,epoch,false);
        assert(timestamp_run(k,epoch,false)==reference);
        assert((timestamp_run(k,epoch,true)==std::array<unsigned,2>{0,0}));
    }
}
std::array<unsigned,2> sound_run(unsigned k,Site clock,Site branch,uint32_t epoch,bool freeze) {
    setup(k,epoch);std::array<unsigned,2> sounds{};unsigned unaffected=0;
    for(unsigned step=1;step<=600*k;++step) {
        phase(step,k);++unaffected;
        const uint32_t now=clock_read(clock,epoch+(freeze?0:step));
        Context c{};c.condition=now%30!=0;branch(c);
        if(c.hits) {++sounds[0];if(now%60==0)++sounds[1];}
    }
    assert(unaffected==600*k);return sounds;
}
void sound_tests(unsigned k) {
    for(auto [clock,branch]:{std::pair<Site,Site>{site_82351154,site_82351168},
                            {site_8235177C,site_82351790},{site_823534FC,site_82353510}})
    for(uint32_t epoch:{0u,17u})for(bool freeze:{false,true}) {
        const auto reference=sound_run(1,clock,branch,epoch,freeze);
        assert(sound_run(k,clock,branch,epoch,freeze)==reference);
    }
}
void fixed_increments_and_lerp(unsigned k) {
    setup(k);
    const Site fixed[]={site_82379BE0,site_82379CB8,site_82379D10,site_8237A0CC,site_8237A084};
    for(Site site:fixed)for(float value:{0.0f,1.0f,0.05f,-0.25f}) {
        double total=0;
        for(unsigned step=1;step<=120*k;++step) {
            Context c{};c.input_f=value;site(c);
            const double d=site==site_82379CB8 || site==site_82379D10?c.f12.f64:
                           site==site_8237A0CC?c.f9.f64:c.f0.f64;
            total+=d;
        }
        assert(std::fabs(total-120.0*value)<1e-10);
    }
    for(float alpha:{0.0f,0.05f,0.5f,1.0f})for(float target:{-20.0f,0.0f,25.0f}) {
        Context c{};c.input_f=alpha;site_82379C20(c);
        const float adapted_alpha=float(c.f0.f64);
        assert(adapted_alpha>=0 && adapted_alpha<=1);
        float original=3,adapted=3;
        for(unsigned frame=0;frame<240;++frame) {
            // PPC fmadds: single-precision inputs, one rounding after multiply/add.
            original=std::fma(float(target-original),alpha,original);
            for(unsigned substep=0;substep<k;++substep)
                adapted=std::fma(float(target-adapted),adapted_alpha,adapted);
            assert(std::fabs(original-adapted)<0.00012f);
        }
        if(alpha==0)assert(adapted==3);
        if(alpha==1)assert(adapted==target);
    }
}
int main() {
    x1_bytes();
    for(unsigned k:{1u,2u,3u,4u}) {
        producer_countdown(k);integer_ages(k);clockless_cooldowns(k);
        timestamp_tests(k);sound_tests(k);fixed_increments_and_lerp(k);
    }
}
'''
    path.write_text(text, encoding='utf-8')


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--emit-cpp':
        emit_cpp(Path(sys.argv[2]))
    else:
        unittest.main()
