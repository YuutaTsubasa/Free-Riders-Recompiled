"""Local rider/AI contracts, using the production rewriter and guest helpers.

--emit-cpp writes a standalone CORE_GUEST=OFF fixture. This is an instruction
slice harness, not a substitute for race traces or a full guest interpreter.
"""
from pathlib import Path
import hashlib
import re
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from logic_rate_rewrites import PINS, SITES, rewrite_logic_rate

# function, loaded ordinal PC, branch PC, destination, branch contract, divisor
PERIODIC = [
    ('8229FD40', 0x8229FEE8, 0x8229FF0C, '8229FF34', 'aligned', 60),
    ('822A0200', 0x822A0448, 0x822A0468, '822A0490', 'aligned', 60),
    ('822A0848', 0x822A0950, 0x822A0970, '822A0998', 'aligned', 60),
    ('822A09C8', 0x822A0A68, 0x822A0A88, '822A0AB0', 'aligned', 60),
    ('822A0E80', 0x822A101C, 0x822A103C, '822A1064', 'aligned', 60),
    ('822A15D8', 0x822A179C, 0x822A17C0, '822A17E8', 'aligned', 60),
    ('822A1140', 0x822A11B0, 0x822A11BC, '822A1200', 'skip', 2048),
    ('8228FDA8', 0x8228FF58, 0x8228FF64, '8228FF8C', 'skip', 16),
    ('82296348', 0x822964B4, 0x822964C0, '82296784', 'skip', 16),
    ('822AEB90', 0x822AEBEC, 0x822AEBF8, '822AEC30', 'skip', 8),
    ('822AEC48', 0x822AEF08, 0x822AEF14, '822AEFF0', 'skip', 2),
    ('822AEC48', 0x822AEF38, 0x822AEF50, '822AEFF0', 'skip', 5),
    ('822AEC48', 0x822AEFAC, 0x822AEFC4, '822AEFF0', 'skip', 15),
    ('822B3610', 0x822B3B70, 0x822B3B7C, '822B3E0C', 'skip', 8),
    ('822B9990', 0x822B9D3C, 0x822B9D48, '822B9D7C', 'skip', 8),
    ('822BC9C0', 0x822BCE58, 0x822BCE64, '822BCE88', 'skip', 4),
    ('822C24D0', 0x822C2510, 0x822C2520, '822C2534', 'skip', 7),
]
SCALES = [('8223F780', 0x8223F848), ('822D3B20', 0x822D3B50)]
EASING = [('8228E428', 0x8228E460, '8228E480'),
          ('8228E428', 0x8228E488, '8228E4A8'),
          ('8228E428', 0x8228E4B0, '8228E4D0')]
NOMINAL = [('822B8800', 0x822B8BE4), ('822B8800', 0x822B8BFC),
           ('822B8800', 0x822B8C10), ('822B8800', 0x822B8C28),
           ('822B8D70', 0x822B8FD8), ('822B8D70', 0x822B8FEC),
           ('822B8D70', 0x822B9000), ('822B8D70', 0x822B9010)]
TIMESTAMPS = [('82280828', 0x82280934, 2), ('822820F0', 0x82282114, 2),
              ('822B4CE8', 0x822B4D3C, 10)]


def site(function, pc, expected):
    result = SITES['sub_' + function][pc]
    assert result[1] == expected, (function, hex(pc), result)
    return result


def snippet(operation, operand, original, after='', end='\treturn;\n'):
    """Rewrite one instruction; later instructions stay outside its guard."""
    name = 'sub_10000000'
    if operation == 'skip':
        operand = '10000008'
    body = '\tPPC_FUNC_PROLOGUE();\n\t// nop\n' + original
    label = 'loc_10000008:\n' if operation == 'skip' or 'goto loc_10000008' in original + after else ''
    body += '\t// nop\n' + after + label + end
    digest = hashlib.sha256(b'nop\nnop\n').hexdigest()
    with patch.dict(PINS, {name: digest}), patch.dict(SITES, {name: {
            0x10000000: ('nop', operation, operand)}}):
        changed = rewrite_logic_rate(body, name)
    return body, changed


class RiderAdaptationTest(unittest.TestCase):
    def test_periodic_registration_preserves_branch_contract(self):
        for function, load, branch, target, operation, _ in PERIODIC:
            instruction, _, operand = site(function, load, 'ordinal')
            self.assertEqual(operand, instruction.split()[1].split(',')[0] + ',68')
            self.assertIn(',68(', instruction)
            instruction, _, operand = site(function, branch, operation)
            self.assertTrue(instruction.endswith('0x' + target.lower()))
            self.assertEqual(operand, '' if operation == 'aligned' else target)
            self.assertTrue(instruction.startswith('beq' if operation == 'aligned' else 'bne'))

    def test_local_register_contracts_and_continuous_consumers(self):
        for function, pc in SCALES:
            instruction, _, operand = site(function, pc, 'scale')
            self.assertEqual(operand, instruction.split()[1].split(',')[0])
        for function, pc in NOMINAL:
            instruction, _, operand = site(function, pc, 'nominal_frame')
            self.assertIn(',40(', instruction)
            self.assertEqual(operand, instruction.split()[1].split(',')[0])
        self.assertEqual(site('8223F780', 0x8223F870, 'frame_integer')[2], 'r9')
        self.assertEqual(site('822D3B20', 0x822D3B3C, 'increment')[2], 'r8,r10')
        for function, pc, target in EASING:
            self.assertEqual(site(function, pc, 'skip')[2], target)
        for function, pc, _ in TIMESTAMPS:
            self.assertTrue(site(function, pc, 'counter')[2].endswith(',68'))
        for pc in (0x822B8888, 0x822B88CC, 0x822B8954, 0x822B8968):
            self.assertNotIn(pc, SITES['sub_822B8800'])
        self.assertNotIn(0x822B8E00, SITES['sub_822B8D70'])
        # These OR conditions cannot safely share the pure-periodic skip gate.
        for pc in (0x822B3B1C, 0x822B3BA8, 0x822B3C00, 0x822B3C58,
                   0x822B3CB0, 0x822B3D08, 0x822B3D60, 0x822B3DB8):
            self.assertNotIn(pc, SITES['sub_822B3610'])


def emit_cpp(path):
    code = '''#include "logic_rate_guest.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <vector>
#include <array>
union Register { uint64_t u64; uint32_t u32; double f64; };
struct Context {
    Register r4{},r5{},r6{},r7{},r8{},r9{},r10{},r11{},r12{},r31{};
    Register f0{},f1{},f7{},f8{},f9{},f10{},f11{},f12{},f13{};
    uint32_t raw{},clock{}; double input{}; bool periodic{},nonperiodic{},event{};
    int32_t value{},increment{}; uint32_t updates{};
};
using Hook=void(*)(Context&);
#define PPC_FUNC_PROLOGUE()
'''
    all_hooks = []

    def add(name, function, pc, expected, original, after='', end='\treturn;\n'):
        nonlocal code
        _, operation, operand = site(function, pc, expected)
        old, new = snippet(operation, operand, original, after, end)
        code += 'void ' + name + '(Context& ctx) {\n' + new + '}\n'
        code += 'void original_' + name + '(Context& ctx) {\n' + old + '}\n'
        all_hooks.append(name)

    periodic_rows = []
    for i, (function, load, branch, _, operation, divisor) in enumerate(PERIODIC):
        reg = site(function, load, 'ordinal')[2].split(',')[0]
        add(f'counter_{i}', function, load, 'ordinal', f'\tctx.{reg}.u64=ctx.raw;\n',
            f'\tctx.clock=ctx.{reg}.u32;\n')
        if operation == 'aligned':
            add(f'branch_{i}', function, branch, operation,
                '\tif(ctx.periodic) goto loc_10000008;\n',
                '\tif(!ctx.nonperiodic) return;\n', '\tctx.event=true;\n\treturn;\n')
        else:
            add(f'branch_{i}', function, branch, operation,
                '\tif(!ctx.periodic) goto loc_10000008;\n', '\tctx.event=true;\n')
        periodic_rows.append(f'{{counter_{i},branch_{i},{divisor}u,{str(operation=="aligned").lower()}}}')

    scale_rows = []
    for i, (function, pc) in enumerate(SCALES):
        reg = site(function, pc, 'scale')[2]
        add(f'scale_{i}', function, pc, 'scale', f'\tctx.{reg}.f64=ctx.input;\n')
        scale_rows.append(f'{{scale_{i},&Context::{reg}}}')
    for i, (function, pc, _) in enumerate(EASING):
        add(f'easing_{i}', function, pc, 'skip',
            '\tif(ctx.increment==0) goto loc_10000008;\n',
            '\t{const int old=ctx.value; ctx.value+=ctx.increment;\n'
            '\tif(old*ctx.value<0) ctx.value=ctx.increment=0; ++ctx.updates;}\n')
    nominal_rows = []
    for i, (function, pc) in enumerate(NOMINAL):
        reg = site(function, pc, 'nominal_frame')[2]
        add(f'nominal_{i}', function, pc, 'nominal_frame', f'\tctx.{reg}.f64=ctx.input;\n')
        nominal_rows.append(f'{{nominal_{i},&Context::{reg}}}')
    timestamp_rows = []
    for i, (function, pc, threshold) in enumerate(TIMESTAMPS):
        reg = site(function, pc, 'counter')[2].split(',')[0]
        add(f'timestamp_{i}', function, pc, 'counter', f'\tctx.{reg}.u64=ctx.raw;\n',
            f'\tctx.clock=ctx.{reg}.u32;\n')
        timestamp_rows.append(f'{{timestamp_{i},{threshold}u}}')
    add('frame_integer', '8223F780', 0x8223F870, 'frame_integer', '\tctx.r9.u64=uint32_t(ctx.input);\n')
    add('counter_increment', '822D3B20', 0x822D3B3C, 'increment', '\tctx.r8.u64=ctx.r10.u64+1;\n')
    code += 'struct Periodic {Hook counter,branch; unsigned divisor; bool mixed;};\n'
    code += 'const Periodic periodic[]={' + ','.join(periodic_rows) + '};\n'
    code += 'struct FloatHook {Hook hook; Register Context::*reg;};\n'
    code += 'const FloatHook scales[]={' + ','.join(scale_rows) + '};\n'
    code += 'const FloatHook nominal[]={' + ','.join(nominal_rows) + '};\n'
    code += 'const Hook easing[]={easing_0,easing_1,easing_2};\n'
    code += 'struct Timestamp {Hook counter; unsigned threshold;};\n'
    code += 'const Timestamp timestamps[]={' + ','.join(timestamp_rows) + '};\n'
    code += 'struct Pair {Hook changed,original;};\nconst Pair hooks[]={'
    code += ','.join('{' + name + ',original_' + name + '}' for name in all_hooks) + '};\n'
    code += r'''
void epoch(unsigned rate,uint32_t anchor) {
    core::active_logic_rate=rate;
    core::logic_counter_source[1]=anchor;
    core::logic_counter_value[1]=anchor;
    core::logic_ordinal_value[1]=anchor;
    core::logic_counter_remainder[1]=0;
}
void x1_bytes() {
    epoch(1,0xFFFFF000u);
    for(bool aligned:{false,true}) for(bool flag:{false,true}) for(const auto& pair:hooks) {
        Context left; std::memset(&left,0xA5,sizeof left);
        left.raw=0xFFFFFFFD;left.input=0.625;left.periodic=flag;
        left.nonperiodic=!flag;left.event=false;left.value=-5;left.increment=3;
        left.r10.u64=0xFFFFFFFE;left.updates=7;
        Context right;std::memcpy(&right,&left,sizeof left);
        core::active_logic_aligned=aligned;
        pair.changed(left);pair.original(right);
        assert(std::memcmp(&left,&right,sizeof left)==0);
    }
}
// Ordered events carry the same synthetic shared RNG so a duplicate or omitted
// event changes every subsequent state. No claim is made about unadapted RNG.
std::vector<uint64_t> event_trace(unsigned rate,uint32_t anchor) {
    epoch(rate,anchor);uint32_t seed=0xBADC0DE;
    std::vector<uint64_t> events;
    for(unsigned step=1;step<=4200*rate;++step) {
        core::active_logic_aligned=step%rate==0;
        const unsigned frame=(step+rate-1)/rate;
        for(unsigned i=0;i<std::size(periodic);++i) {
            const auto& p=periodic[i];Context c{};c.raw=anchor+step;p.counter(c);
            unsigned divisor=p.divisor;
            if(p.mixed)divisor=frame<2100?60:120;
            if(i==std::size(periodic)-1)divisor=frame<2100?7:11;
            c.periodic=c.clock%divisor==0;
            p.branch(c);
            if(c.event) {
                seed=seed*1664525u+1013904223u;
                events.push_back((uint64_t(c.clock)<<32)|seed);
                events.push_back(i);
            }
        }
    }
    return events;
}
void periodic_contracts() {
    for(uint32_t anchor:{0u,2039u,0xFFFFFFF0u}) {
        const auto baseline=event_trace(1,anchor);
        assert(!baseline.empty());
        for(unsigned rate:{2u,3u,4u})assert(event_trace(rate,anchor)==baseline);
    }
    // Nonperiodic progress/input decisions may change between legacy edges.
    for(unsigned rate:{2u,3u,4u})for(const auto& p:periodic) {
        if(!p.mixed)continue;
        epoch(rate,0);core::active_logic_aligned=false;
        Context c{};c.periodic=true;p.branch(c);assert(!c.event);
        c.nonperiodic=true;p.branch(c);assert(c.event);
        c.event=false;c.periodic=false;p.branch(c);assert(c.event);
        c.event=false;c.nonperiodic=false;p.branch(c);assert(!c.event);
        core::active_logic_aligned=true;c.periodic=true;p.branch(c);assert(c.event);
    }
}
void ramps_and_timers() {
    for(unsigned rate:{1u,2u,3u,4u}) {
        epoch(rate,0);
        for(const auto& s:scales)for(float slope:{-0.75f,0.5f,2.0f}) {
            float value=3.0f;Context c{};c.input=slope;
            for(unsigned step=1;step<=24*rate;++step) {
                core::active_logic_aligned=step%rate==0;s.hook(c);
                value=float(value+(c.*s.reg).f64);
            }
            assert(std::fabs(value-(3.0f+24*slope))<0.0002f);
        }
        Context c{};int remaining=3;float applied_timer=3;
        for(unsigned step=1;step<=4*rate;++step) {
            core::active_logic_aligned=step%rate==0;c.input=1.0/rate;
            frame_integer(c);remaining-=int(c.r9.u32);
            applied_timer-=float(1.0/rate);
            assert(remaining==3-int(step/rate));
            if(step==3*rate)assert(remaining==0);
        }
        assert(remaining==-1 && std::fabs(applied_timer+1)<0.00001f);
        c={};float phase=0;
        for(unsigned step=1;step<=601*rate;++step) {
            core::active_logic_aligned=step%rate==0;
            counter_increment(c);c.r10.u64=c.r8.u64;
            c.input=1.0;scale_1(c);phase=float(phase+c.f13.f64);
            assert(c.r10.u32==step/rate);
            assert((c.r10.u32>600)==(step>=601*rate));
        }
        assert(std::fabs(phase-601.0f)<0.01f);
    }
}
void integer_easing() {
    for(Hook h:easing) for(const auto initial:std::array<std::array<int,2>,7>{{
        {{5,-3}},{{-5,3}},{{6,-3}},{{-6,3}},{{0,2}},{{9,0}},{{2,-5}}}}) {
        Context baseline{};baseline.value=initial[0];baseline.increment=initial[1];
        std::vector<std::array<int,2>> expected;
        epoch(1,0);core::active_logic_aligned=true;
        for(unsigned frame=0;frame<8;++frame) {
            h(baseline);expected.push_back({baseline.value,baseline.increment});
        }
        for(unsigned rate:{2u,3u,4u}) {
            Context c{};c.value=initial[0];c.increment=initial[1];epoch(rate,0);
            unsigned matrix_evaluations=0;
            for(unsigned step=1;step<=8*rate;++step) {
                core::active_logic_aligned=step%rate==0;
                const int old=c.value,old_increment=c.increment;
                h(c);++matrix_evaluations;
                if(step%rate)assert(c.value==old && c.increment==old_increment);
                else assert(c.value==expected[step/rate-1][0] &&
                            c.increment==expected[step/rate-1][1]);
            }
            assert(matrix_evaluations==8*rate);
            assert(c.updates==baseline.updates);
        }
    }
}
void stored_slopes() {
    // The two branches store min(speed,target)*first-factor and
    // max(speed,target)*second-factor. Each later consumer supplies dt once.
    for(unsigned family=0;family<2;++family)for(bool above:{false,true}) {
        const float speed=above?24.0f:12.0f,target=18.0f;
        const float first_factor=0.03125f,second_factor=family?first_factor:0.0625f;
        const float source[2]={std::fmin(speed,target)*first_factor,
                               std::fmax(speed,target)*second_factor};
        for(unsigned rate:{1u,2u,3u,4u}) {
            epoch(rate,0);float coefficients[2]{};Context c{};c.input=double(float(1.0/rate));
            const unsigned base=family*4+(above?0:2);
            for(unsigned i=0;i<2;++i) {
                nominal[base+i].hook(c);
                coefficients[i]=float(source[i]*(c.*nominal[base+i].reg).f64);
                assert(coefficients[i]==source[i]);
            }
            float actual[2]={speed,speed},reference[2]={speed,speed},timer=20;
            for(unsigned frame=0;frame<12;++frame) {
                for(unsigned i=0;i<2;++i)reference[i]-=source[i];
                for(unsigned sub=0;sub<rate;++sub) {
                    for(unsigned i=0;i<2;++i)actual[i]=float(actual[i]-coefficients[i]/rate);
                    timer-=float(1.0/rate);
                }
                for(unsigned i=0;i<2;++i)assert(std::fabs(actual[i]-reference[i])<0.0001f);
            }
            assert(std::fabs(timer-8)<0.0001f);
        }
    }
}
bool retrigger(const Timestamp& t,Context& c,uint32_t& previous) {
    t.counter(c);
    if(uint32_t(c.clock-previous)<=t.threshold)return false;
    previous=c.clock;return true;
}
std::vector<uint32_t> timestamp_trace(const Timestamp& t,unsigned rate,uint32_t anchor,uint32_t reset) {
    epoch(rate,anchor);std::vector<uint32_t> trace;uint32_t previous=reset;
    for(unsigned step=1;step<=50*rate;++step) {
        core::active_logic_aligned=step%rate==0;
        Context c{};c.raw=anchor+step;
        for(unsigned repeat=0;repeat<3;++repeat)
            if(retrigger(t,c,previous))trace.push_back(c.clock);
    }
    return trace;
}
void timestamps_and_wrap() {
    for(const auto& t:timestamps) {
        for(const auto initial:std::array<std::array<uint32_t,2>,3>{{
            {{0,0}},{{0,0xFFFFFFFFu}},{{0xFFFFFFF0u,0xFFFFFFF0u}}}}) {
            const auto baseline=timestamp_trace(t,1,initial[0],initial[1]);
            for(unsigned rate:{2u,3u,4u})
                assert(timestamp_trace(t,rate,initial[0],initial[1])==baseline);
        }
        for(unsigned rate:{1u,2u,3u,4u}) {
            epoch(rate,0);uint32_t previous=0;Context c{};
            c.raw=t.threshold*rate;assert(!retrigger(t,c,previous));
            c.raw=(t.threshold+1)*rate;
            core::active_logic_aligned=false;assert(retrigger(t,c,previous));
            assert(!retrigger(t,c,previous));
            // An unadvanced source remains unadvanced, regardless of alignment.
            for(unsigned i=0;i<8;++i) {
                core::active_logic_aligned=i%2;assert(!retrigger(t,c,previous));
            }
        }
    }
}
int main() {
    x1_bytes();periodic_contracts();ramps_and_timers();integer_easing();
    stored_slopes();timestamps_and_wrap();
}
'''
    path.write_text(code, encoding='utf-8')


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--emit-cpp':
        emit_cpp(Path(sys.argv[2]))
    else:
        unittest.main()
