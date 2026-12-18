from pathlib import Path
import hashlib
import io
import os
import re
import sys
import struct
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from logic_rate_rewrites import DATA_PINS, INSTRUCTION, PINS, SITES, rewrite_logic_rate, verify_logic_rate_image
from register_locals import parse, Program, parse_classes, transform_text, PLAIN


def fixture(operation, operand, original, func_census=False):
    name = 'sub_10000000'
    body = '\tPPC_FUNC_PROLOGUE();\n\t// nop\n' + original
    body += 'loc_10000008:\n\treturn;\n'
    digest = hashlib.sha256(b'nop\n').hexdigest()
    with patch.dict(PINS, {name: digest}), patch.dict(SITES, {name: {0x10000000: ('nop', operation, operand)}}):
        return rewrite_logic_rate(body, name, func_census)


class LogicRateHooksTest(unittest.TestCase):
    def test_guards_use_the_shared_policy_in_both_builds(self):
        for operation, pc, message in (
                ('boarding_callback', '82370714', 'boarding callback'),
                ('boarding_filter_callback', '82370C94', 'boarding filter callback')):
            original = '\tctx.r10.u64 = ctx.r9.u64;\n'
            before = fixture(operation, '', original)
            census = fixture(operation, '', original, True)
            self.assertEqual(census, before)
            self.assertIn(f'core::logic_rate_guard(0x{pc}, "logic-rate {message} changed");', census)
            self.assertTrue(census.startswith('\tPPC_FUNC_PROLOGUE();\n'))
            source = 'PPC_FUNC(sub_10000000) {\n' + census + '}\n'
            functions = parse(source.splitlines())
            program = Program(functions, parse_classes('ctr,xer,cr,nonargument,nonvolatile'))
            program.solve()
            localized = transform_text(source, program, functions)
            self.assertIn('core::logic_rate_guard(', localized)
            guard_line = next(i for i, line in enumerate(source.splitlines()) if 'core::logic_rate_guard(' in line)
            self.assertEqual(next(node.kind for node in functions[0].nodes if node.line == guard_line), PLAIN)

    def test_x1_original_instruction_retained(self):
        for operation, operand in [('aligned', ''), ('increment', 'r6,r11'), ('skip', '10000008'),
                                   ('scale', 'f13'), ('counter', 'r5,56'), ('ordinal', 'r5,56'), ('playback_counter', 'r5,76'), ('interval', 'r8'), ('frame_integer', 'r7'), ('nominal_frame', 'f13'), ('lerp_alpha', 'f13'), ('playback_tick', ''), ('playback_integer', 'r8'), ('playback_aligned', ''), ('boarding_callback', ''), ('boarding_alpha', '')]:
            original = '\tctx.r6.u64 = ctx.r11.u64 + 1;\n'
            body = fixture(operation, operand, original)
            self.assertEqual(body.count(original), 1)
            self.assertTrue('logic_rate_state.rate == 1' in body or 'logic_rate_state.rate > 1' in body)
            self.assertEqual(body.count('core::logic_rate_snapshot<'), 1)
            self.assertNotIn('core::logic_rate()', body)
            self.assertNotIn('core::logic_rate_aligned()', body)
            self.assertLess(body.index(original), body.index('loc_10000008:'))
            parsed = parse(('PPC_FUNC(sub_10000000) {\n' + body + '}\n').splitlines())
            self.assertEqual(len(parsed), 1)

    def test_hash_rejects_changed_instruction(self):
        with self.assertRaisesRegex(ValueError, 'instruction body changed'):
            rewrite_logic_rate('\t// nop\n', 'sub_822AB3B0')

    def test_boarding_vtable_pins(self):
        base = min(DATA_PINS)
        data = bytearray(max(DATA_PINS) - base + 4)
        for address, expected in DATA_PINS.items():
            struct.pack_into('>I', data, address - base, expected)
        with patch.object(Path, 'read_text', return_value=f'base\t{base}\n'), patch.object(Path, 'open', side_effect=lambda *a, **kw: io.BytesIO(data)):
            verify_logic_rate_image(ROOT)
            data[0] ^= 1
            with self.assertRaisesRegex(ValueError, 'data pin changed'):
                verify_logic_rate_image(ROOT)
        if source := os.environ.get('CORE_LOGIC_RATE_IMAGE'):
            verify_logic_rate_image(Path(source))

    def test_periodic_gate_preserves_nonperiodic_fallthrough(self):
        body = fixture('aligned', '', '\tif (ctx.r5.u32 == 0) goto loc_10000008;\n')
        self.assertIn('if (logic_rate_state.rate == 1 || logic_rate_state.aligned) {', body)
        self.assertNotIn('!logic_rate_state.aligned) goto', body)

    def test_generation_applies_before_localization(self):
        source = (ROOT / 'scripts/finish_generation.py').read_text()
        self.assertLess(source.index("rewrite_logic_rate('\\n'.join(lines)"), source.index("scripts/register_locals.py"))
        self.assertIn('#include "logic_rate_guest.h"', source)
        self.assertEqual(set(PINS), set(SITES))

    def test_pins_against_generated_originals(self):
        source = os.environ.get('CORE_LOGIC_RATE_GENERATED')
        if not source:
            self.skipTest('set CORE_LOGIC_RATE_GENERATED to inspect original generated instructions')
        found = set()
        for path in Path(source).glob('ppc_recomp.*.cpp'):
            for match in re.finditer(r'PPC_FUNC\((\w+)\) \{\n(.*?)^\}', path.read_text(), re.M | re.S):
                name, body = match.groups()
                if name not in SITES:
                    continue
                changed = rewrite_logic_rate(body, name)
                if not SITES[name]:
                    self.assertEqual(changed, body)
                self.assertEqual([m[1] for m in INSTRUCTION.finditer(body)], [m[1] for m in INSTRUCTION.finditer(changed)])
                for pc, (_, operation, _) in SITES[name].items():
                    self.assertLess(pc, int(name[4:], 16) + len(list(INSTRUCTION.finditer(body))) * 4)
                found.add(name)
        self.assertEqual(found, set(SITES))


def emit_cpp(path):
    cases = {
        'decrement': ('aligned', '', '\tctx.r11.u64 -= 1;\n'),
        'increment': ('increment', 'r6,r11', '\tctx.r6.u64 = ctx.r11.u64 + 1;\n'),
        'scale': ('scale', 'f13', '\tctx.f13.f64 = 16.0;\n'),
        'interval': ('interval', 'r8', '\tctx.r8.u64 = ctx.r9.u32;\n'),
        'counter': ('counter', 'r5,56', '\tctx.r5.u64 = ctx.r8.u32;\n'),
        'frame_integer': ('frame_integer', 'r7', '\tctx.r7.u64 = ctx.r8.u32;\n'),
        'nominal_frame': ('nominal_frame', 'f13', '\tctx.f13.f64 = ctx.f0.f64;\n'),
        'skip': ('skip', '10000008', '\tctx.r6.u64 += 1;\n'),
        'boarding_callback': ('boarding_callback', '', '\tctx.r10.u64 = ctx.r9.u64;\n'),
        'boarding_filter_callback': ('boarding_filter_callback', '', '\tctx.r11.u64 = ctx.r9.u64;\n'),
        'boarding_alpha': ('boarding_alpha', '', '\tctx.f1.f64 = double(float(1.0/ctx.f0.f64));\n'),
    }
    text = '#include "logic_rate_guest.h"\n#include <cassert>\n#include <cstring>\n#include <cmath>\n#include <stdexcept>\n'
    text += 'union Register { uint64_t u64; uint32_t u32; double f64; };\n'
    text += 'struct Context { Register r5{},r6{},r7{},r8{},r9{},r10{},r11{},r28{},r31{},f0{},f1{},f13{}; };\n'
    text += '#define PPC_FUNC_PROLOGUE()\nnamespace core { [[noreturn]] void unsupported(uint32_t,const char* message) {throw std::runtime_error(message);} }\n'
    for name, (operation, operand, original) in cases.items():
        text += 'void ' + name + '(Context& ctx) {\n' + fixture(operation, operand, original) + '}\n'
    text += '''int main() {
    using namespace core;
    for(unsigned rate : {1u,2u,3u,4u}) {
        active_logic_rate=rate;
        Context ctx{}; ctx.r11.u64=100;
        for(unsigned step=1;step<=12*rate;++step) {
            active_logic_aligned=step%rate==0;
            decrement(ctx);
        }
        assert(ctx.r11.u64==88);
        ctx.r11.u64=30;
        active_logic_aligned=false;increment(ctx);assert(ctx.r6.u64==(rate==1?31:30));
        active_logic_aligned=true;increment(ctx);assert(ctx.r6.u64==31);
        ctx.r8.u64=rate==1?1:0;
        active_logic_aligned=false;frame_integer(ctx);assert(ctx.r7.u64==(rate==1?1:0));
        active_logic_aligned=true;frame_integer(ctx);assert(ctx.r7.u64==1);
        scale(ctx);assert(ctx.f13.f64==16.0/rate);
        ctx.f0.f64=1.0/rate;nominal_frame(ctx);assert(ctx.f13.f64==1.0);
        ctx.r6.u64=9;active_logic_aligned=false;skip(ctx);assert(ctx.r6.u64==(rate==1?10:9));
        active_logic_aligned=true;skip(ctx);assert(ctx.r6.u64==(rate==1?11:10));
        for(uint32_t ticks : {0u,1u,3u,68266u,0xFFFFFFFFu}) {
            ctx.r9.u64=ticks;ctx.r31.u64=0x83E53870;interval(ctx);
            assert(ctx.r8.u64==(rate==1?ticks:logic_rate_interval(ticks,rate)));
            ctx.r31.u64=0x83E53880;interval(ctx);assert(ctx.r8.u64==ticks);
        }
        logic_counter_source[0]=111;logic_counter_value[0]=111;logic_counter_remainder[0]=0;
        ctx.r8.u64=111+12*rate;counter(ctx);assert(ctx.r5.u64==123);
        ctx.r11.u64=0x821AA770;ctx.r9.u64=0x824B2850;boarding_callback(ctx);
        assert(ctx.r10.u64==0x824B2850);
        for(uint32_t table:{0x821AA770u,0x821A9C74u,0u})for(uint32_t callback:{0x824B2850u,0u}) {
            ctx.r11.u64=table;ctx.r9.u64=callback;bool rejected=false;
            try {boarding_callback(ctx);}catch(const std::runtime_error&){rejected=true;}
            assert(rejected==(rate>1 && (!table || callback!=0x824B2850)));
            ctx.r7.u64=table;rejected=false;
            try {boarding_filter_callback(ctx);}catch(const std::runtime_error&){rejected=true;}
            assert(rejected==(rate>1 && (!table || callback!=0x824B2850)));
        }
        ctx.r11.u64=0;bool rejected=false;
        try {boarding_callback(ctx);}catch(const std::runtime_error&){rejected=true;}
        assert(rejected==(rate>1));
        ctx.f0.f64=1;boarding_alpha(ctx);assert(ctx.f1.f64==1);
        for(float initial : {1.0f,1.25f,2.0f,2.5f,30.0f}) {
            float original_timer=initial,substep_timer=initial,original_value=-2,substep_value=-2;
            for(unsigned frame=0;frame<32;++frame) {
                original_timer=std::fmax(1.0f,original_timer-1.0f);
                const float alpha=1.0f/original_timer;
                original_value=float(double(float(1-alpha))*original_value+float(3*alpha));
                for(unsigned substep=0;substep<rate;++substep) {
                    substep_timer=std::fmax(1.0f,float(double(substep_timer)-1.0/rate));
                    ctx.f0.f64=substep_timer;boarding_alpha(ctx);
                    const float a=float(ctx.f1.f64);
                    substep_value=float(double(float(1-a))*substep_value+float(3*a));
                }
                assert(std::fabs(original_value-substep_value)<0.00003f);
            }
            assert(original_value==3 && substep_value==3);
        }
    }
    assert(logic_rate_interval(0,2)==0);
    assert(logic_rate_interval(1,2)==1);
    assert(logic_rate_interval(68266,2)==34133);
    assert(logic_rate_interval(68266,3)==22755);
    assert(logic_rate_interval(0xFFFFFFFF,1)==0xFFFFFFFF);
}
'''
    path.write_text(text)


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--emit-cpp':
        emit_cpp(Path(sys.argv[2]))
    else:
        unittest.main()
