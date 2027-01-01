"""Production-emitter fixtures for audited visual/UI arithmetic (no guest execution)."""
from pathlib import Path
import hashlib
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from logic_rate_rewrites import PINS, SITES, rewrite_logic_rate


# A fixture keeps the actual instruction/operation/operand tuple, while isolating
# its translated register operation from the proprietary guest implementation.
CASES = {
    'timeline_advance': ('sub_824AE3E8', 0x824AE3E8, '\tctx.advance = true;\n'),
    'camera_tick': ('sub_824B08C0', 0x824B0CD4, '\tctx.r10.u64 = ctx.raw_integer;\n'),
    'hud_subtract_tick': ('sub_823FFB98', 0x823FFEDC, '\tctx.r8.u64 = ctx.raw_integer;\n'),
    'hud_truncated_store': ('sub_82406620', 0x82406794, '\tctx.integer_store = int(ctx.input);\n'),
    'render_angle_a': ('sub_823EEDF8', 0x823EEE68, '\tctx.r7.u64 = ctx.raw_integer;\n'),
    'render_angle_b': ('sub_82489438', 0x824894A4, '\tctx.r7.u64 = ctx.raw_integer;\n'),
    'scalar_step': ('sub_823D2A78', 0x823D2A90, '\tctx.f12.f64 = ctx.input;\n'),
    'emission_counter_a': ('sub_823D3D00', 0x823D40B8, '\tctx.r7.u64 = ctx.raw_integer;\n'),
    'emission_gate_a': ('sub_823D3D00', 0x823D40C4, '\tif (!ctx.trigger) goto loc_823D40EC;\n\tctx.emitted = true;\nloc_823D40EC:\n\treturn;\n'),
    'emission_counter_b': ('sub_823D5350', 0x823D5700, '\tctx.r7.u64 = ctx.raw_integer;\n'),
    'emission_gate_b': ('sub_823D5350', 0x823D570C, '\tif (!ctx.trigger) goto loc_823D5734;\n\tctx.emitted = true;\nloc_823D5734:\n\treturn;\n'),
    'emission_counter_shared': ('sub_823D8670', 0x823D86FC, '\tctx.r9.u64 = ctx.raw_integer;\n'),
    'emission_gate_shared': ('sub_823D8670', 0x823D8708, '\tif (!ctx.trigger) goto loc_823D8734;\n\tctx.emitted = true;\nloc_823D8734:\n\treturn;\n'),
    'emission_counter_collision': ('sub_823C1A68', 0x823C21BC, '\tctx.r9.u64 = ctx.raw_integer;\n'),
    'emission_gate_collision': ('sub_823C1A68', 0x823C21C8, '\tif (!ctx.trigger) goto loc_823C21F0;\n\tctx.emitted = true;\nloc_823C21F0:\n\treturn;\n'),
    'emission_counter_nonzero': ('sub_823CEAF0', 0x823CEDAC, '\tctx.r4.u64 = ctx.raw_integer;\n'),
    'emission_gate_nonzero': ('sub_823CEAF0', 0x823CEDC4, '\tif (!ctx.trigger) goto loc_823CEDE8;\n\tctx.emitted = true;\nloc_823CEDE8:\n\treturn;\n'),
}


def emitted_case(case):
    owner, pc, original = CASES[case]
    instruction, operation, operand = SITES[owner][pc]
    name = f'sub_{pc:08X}'
    body = '\tPPC_FUNC_PROLOGUE();\n\t// ' + instruction + '\n' + original
    digest = hashlib.sha256((instruction + '\n').encode()).hexdigest()
    with patch.dict(PINS, {name: digest}), patch.dict(SITES, {name: {pc: (instruction, operation, operand)}}):
        return rewrite_logic_rate(body, name)


class VisualAdaptationTest(unittest.TestCase):
    def test_each_required_site_has_expected_local_operation(self):
        expected = ['playback_tick', 'frame_integer', 'playback_integer', 'playback_aligned', 'playback_counter', 'playback_counter', 'scale',
                    'ordinal', 'skip', 'ordinal', 'skip', 'ordinal', 'skip', 'ordinal', 'skip', 'ordinal', 'skip']
        self.assertEqual(len(CASES), len(expected))
        for (owner, pc, _), operation in zip(CASES.values(), expected):
            self.assertEqual(SITES[owner][pc][1], operation)

    def test_x1_original_operations_remain_once(self):
        for name, (_, _, original) in CASES.items():
            result = emitted_case(name)
            self.assertEqual(result.count(original), 1, name)
            self.assertIn('logic_rate_state.rate', result)

    def test_draw_counter_cases_never_gate_or_return(self):
        for name in ('render_angle_a', 'render_angle_b'):
            result = emitted_case(name)
            self.assertNotIn('goto', result)
            self.assertNotIn('return', result)
            self.assertIn('logic_rate_state.playback_counter(', result)

    def test_only_countdown_store_is_aligned(self):
        result = emitted_case('hud_truncated_store')
        self.assertIn('logic_rate_state.rate == 1 || logic_rate_state.playback_step()', result)
        self.assertEqual(result.count('integer_store'), 1)

    def test_timeline_evidence_pins_have_no_direct_mutations(self):
        evidence = ['824AE728', '824AE2A0', '824A8600', '824ACD78', '824AD880', '824A7EE0',
                    '824A82C8', '824A8EA0', '824AD800', '824ACF78', '8249AC48', '824AE9B0']
        for address in evidence:
            name = 'sub_' + address
            self.assertIn(name, PINS)
            self.assertEqual(SITES[name], {})


def emit_cpp(path):
    text = '''// Generated from actual production rewrite operations; CORE_GUEST=OFF.
#include "logic_rate_guest.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <vector>
#include <cstdio>
#include <array>
#include <bit>
union Register { uint64_t u64; uint32_t u32; double f64; };
struct VisualContext {
    Register r3{},r4{},r7{},r8{},r9{},r10{},f0{},f12{},f13{};
    double input{};
    uint64_t raw_integer{};
    int integer_store{};
    bool advance=false;
    bool trigger=false,emitted=false;
};
#define PPC_FUNC_PROLOGUE()
'''
    for name in CASES:
        text += 'static void ' + name + '(VisualContext& ctx) {\n' + emitted_case(name) + '}\n'
    text += (ROOT / 'tests/logic_rate_audit2_visual_test.cpp').read_text()
    path.write_text(text)


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--emit-cpp':
        emit_cpp(Path(sys.argv[2]))
    else:
        unittest.main()
