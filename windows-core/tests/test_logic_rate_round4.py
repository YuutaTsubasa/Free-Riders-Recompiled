"""Round-four guarded guest contracts, including the real register-localization pass."""
from pathlib import Path
import hashlib
import os
import re
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import register_locals as rl
from logic_rate_rewrites import INSTRUCTION, PINS, SITES, rewrite_logic_rate

CLASSES = 'ctr,xer,cr,nonargument,nonvolatile'


# Explicit round-four instruction/operation contract, separate from production SITES.
EXPECTED = {
    'sub_8229C800': {0x8229C840: ('lis r11,-31771', 'skip', '8229CBDC')},
    'sub_8229FD40': {
        0x8229FDC8: ('fcmpu cr6,f13,f0', 'ai_lottery', ''),
    },
    'sub_822A0200': {
        0x822A05F0: ('bne cr6,0x822a0650', 'ai_waveform', ''),
        0x822A0610: ('lwz r6,68(r8)', 'ordinal', 'r6,68'),
        0x822A066C: ('lwz r6,68(r7)', 'ordinal', 'r6,68'),
        0x822A06DC: ('lwz r9,68(r3)', 'ordinal', 'r9,68'),
        0x822A07A8: ('lwz r5,68(r9)', 'ordinal', 'r5,68'),
    },
    'sub_82316DE8': {
        0x82316E44: ('lbz r11,160(r31)', 'skip', '82316F50'),
    },
    'sub_8229F1C0': {
        0x8229F4AC: ('bge cr6,0x8229f4ec', 'skip', '8229F4EC'),
        0x8229F560: ('ble cr6,0x8229f5b8', 'skip', '8229F5B8'),
        0x8229F78C: ('bge cr6,0x8229f7a8', 'skip', '8229F7A8'),
    },
    'sub_8238E278': {
        0x8238E420: ('lfs f13,26980(r11)', 'lerp_alpha', 'f13'),
        0x8238E540: ('bne cr6,0x8238e5c8', 'skip', '8238E5C8'),
    },
    'sub_8229A5C8': {
        0x8229A5C8: ('lbz r3,2037(r3)', 'decision_result', 'r3'),
    },
    'sub_822BBA10': {
        0x822BBCFC: ('lfs f13,2344(r31)', 'scale', 'f13'),
        0x822BBDC8: ('lfs f0,-4500(r9)', 'retention', 'f0'),
    },
    'sub_8238D6A0': {
        0x8238DA68: ('lfs f9,1916(r31)', 'scale', 'f9'),
        0x8238DA8C: ('lfs f0,26980(r10)', 'lerp_alpha', 'f0'),
    },
    'sub_8238DAD0': {
        0x8238DD90: ('lfs f13,26980(r11)', 'lerp_alpha', 'f13'),
        0x8238DDDC: ('lfs f11,1916(r31)', 'scale', 'f11'),
        0x8238DE1C: ('lfs f4,1916(r31)', 'scale', 'f4'),
        0x8238DF34: ('lfs f11,1916(r31)', 'scale', 'f11'),
        0x8238DF70: ('lfs f4,1916(r31)', 'scale', 'f4'),
    },
    'sub_823BD948': {
        0x823BD9D0: ('lwz r7,68(r8)', 'counter', 'r7,68'),
        0x823BDE20: ('lwz r11,68(r10)', 'counter', 'r11,68'),
    },
    'sub_823CBD60': {
        0x823CBE08: ('lfs f9,40(r3)', 'nominal_frame', 'f9'),
        0x823CBE68: ('lfs f12,-4576(r10)', 'scale', 'f12'),
    },
    'sub_822A0B70': {
        0x822A0C60: ('beq cr6,0x822a0ca0', 'ai_action', ''),
    },
    'sub_8228E378': {
        0x8228E3D4: ('lfs f10,40(r11)', 'nominal_frame', 'f10'),
        0x8228E3F0: ('stw r9,388(r3)', 'aligned', ''),
    },
    'sub_822DF430': {
        0x822DF510: ('cmplwi cr6,r9,0', 'skip', '822DF900'),
        0x822DF61C: ('lfs f9,40(r6)', 'nominal_frame', 'f9'),
    },
    'sub_8230B248': {
        0x8230BA10: ('lwz r9,24(r7)', 'skip', '8230BA8C'),
        0x8230BA48: ('lfs f12,40(r9)', 'nominal_frame', 'f12'),
        0x8230BA24: ('lwz r9,84(r1)', 'frame_integer', 'r9'),
    },
    'sub_8231F5F8': {
        0x8231F82C: ('frsp f5,f6', 'nominal_frame', 'f5'),  # Round 11: the consumer 0x822AB840 already scales the step.
        0x8231F8E4: ('lwz r9,100(r1)', 'frame_integer', 'r9'),
        0x8231F8FC: ('addi r11,r29,192', 'skip', '823202F4'),
        0x8231FDAC: ('lfs f9,40(r7)', 'nominal_frame', 'f9'),
    },
    'sub_82321370': {
        0x823217F0: ('lfs f12,40(r8)', 'nominal_frame', 'f12'),
    },
    'sub_82321BD8': {
        0x82322084: ('lwz r11,84(r1)', 'frame_integer', 'r11'),
        0x82322244: ('lwz r10,84(r1)', 'frame_integer', 'r10'),
    },
    'sub_823302F8': {
        0x82330380: ('lwz r8,68(r10)', 'counter', 'r8,68'),
        0x823304DC: ('lwz r7,68(r10)', 'counter', 'r7,68'),
    },
    'sub_82338028': {
        0x8233809C: ('lwz r8,68(r9)', 'ordinal', 'r8,68'),
        0x823380AC: ('bne 0x82338228', 'skip', '82338228'),
    },
}


def localize(text):
    functions = rl.parse(text.splitlines(), 'round4.cpp')
    program = rl.Program(functions, rl.parse_classes(CLASSES))
    program.solve()
    return rl.transform_text(text, program, functions)


def fixture(operation, operand, original, after='', target='10000008'):
    name = 'sub_10000000'
    if operation == 'skip':
        operand = target
    body = '\tPPC_FUNC_PROLOGUE();\n\t// nop\n' + original
    body += '\t// nop\n' + after + f'loc_{target}:\n\treturn;\n'
    with patch.dict(PINS, {name: hashlib.sha256(b'nop\nnop\n').hexdigest()}), \
            patch.dict(SITES, {name: {0x10000000: ('nop', operation, operand)}}):
        return body, rewrite_logic_rate(body, name)


def original_bodies(source):
    bodies = {}
    for path in Path(source).glob('ppc_recomp.*.cpp'):
        for match in re.finditer(r'PPC_FUNC\((?:core_original_)?(sub_[0-9A-F]+)\) \{\n(.*?)^\}',
                                 path.read_text(), re.M | re.S):
            if match[1] in SITES:
                bodies[match[1]] = match[2]
    return bodies


def rewritten_program(source):
    bodies = original_bodies(source)
    assert set(SITES) <= set(bodies), set(SITES) - set(bodies)
    return '\n'.join(f'PPC_FUNC({name}) {{\n' + rewrite_logic_rate(body, name) + '}\n'
                     for name, body in bodies.items() if SITES[name])


class Round4GuestTest(unittest.TestCase):
    def test_snapshot_masks_only_request_consumed_fields(self):
        for operation, operand, mask in [('scale', 'f13', 0), ('skip', '', 1),
                                         ('counter', 'r9,68', 4), ('ordinal', 'r9,68', 32),
                                         ('ordinal', 'r9,76', 64), ('ordinal', 'r9,56', 16),
                                         ('playback_counter', 'r9,76', 136),
                                         ('playback_integer', 'r9', 128),
                                         ('ai_lottery', '', 1), ('ai_waveform', '', 1),
                                         ('ai_action', '', 1)]:
            _, body = fixture(operation, operand, '\tctx.r11.u64 = ctx.r3.u64;\n')
            self.assertIn(f'logic_rate_snapshot<0x{mask:02X}>()', body)
        _, body = fixture('ordinal', 'r9,76', '\tctx.r9.u64 = 512;\n')
        self.assertIn('logic_rate_state.ordinal(76);', body)
        self.assertNotIn('ordinal(76,', body)

    def test_localization_declares_registers_before_snapshot(self):
        _, body = fixture('scale', 'f0', '\tctx.f0.f64 = ctx.f31.f64;\n',
                          '\tctx.r3.u64 = ctx.r31.u64;\n')
        source = 'PPC_FUNC(sub_10000000) {\n' + body + '}\n'
        result = localize(source)
        self.assertIn('PPCRegister f0', result)
        self.assertIn('PPCRegister r31', result)
        self.assertLess(result.index('PPCRegister r31'), result.index('logic_rate_snapshot<'))
        self.assertIn('f0.f64 = f31.f64;', result)
        # Round 3's pre-prologue insertion suppresses all localized declarations.
        broken = source.replace('\tPPC_FUNC_PROLOGUE();\n', '')
        broken = broken.replace(' {\n', ' {\n\tconst int misplaced = 0;\n\tPPC_FUNC_PROLOGUE();\n', 1)
        self.assertNotIn('PPCRegister r31', localize(broken))

    def test_guarded_sites_and_coupled_owners(self):
        for name, sites in EXPECTED.items():
            for pc, expected in sites.items():
                self.assertEqual(SITES[name][pc], expected, (name, hex(pc)))
        self.assertEqual(SITES['sub_8229F1C0'], {
            0x8229F4AC: ('bge cr6,0x8229f4ec', 'skip', '8229F4EC'),
            0x8229F560: ('ble cr6,0x8229f5b8', 'skip', '8229F5B8'),
            0x8229F78C: ('bge cr6,0x8229f7a8', 'skip', '8229F7A8')})
        self.assertEqual(SITES['sub_8238E278'][0x8238E540][1:], ('skip', '8238E5C8'))
        self.assertEqual(SITES['sub_8231F5F8'][0x8231F82C][1:], ('nominal_frame', 'f5'))
        self.assertEqual(SITES['sub_82321370'][0x823217F0][1], 'nominal_frame')
        self.assertEqual(SITES['sub_8228E378'][0x8228E3D4][1], 'nominal_frame')
        self.assertEqual(SITES['sub_8228E378'][0x8228E3F0][1], 'aligned')
        self.assertEqual(SITES['sub_822DF430'][0x822DF510][1:], ('skip', '822DF900'))

    def test_real_bodies_survive_register_localization(self):
        source = os.environ.get('CORE_LOGIC_RATE_GENERATED')
        if not source:
            self.skipTest('set CORE_LOGIC_RATE_GENERATED for original-source and localization checks')
        originals = original_bodies(source)
        for name, body in originals.items():
            changed = rewrite_logic_rate(body, name)
            self.assertEqual([m[1] for m in INSTRUCTION.finditer(body)],
                             [m[1] for m in INSTRUCTION.finditer(changed)])
        tween = rewrite_logic_rate(originals['sub_823D2A78'], 'sub_823D2A78')
        self.assertLess(tween.index('return;'), tween.index('logic_rate_snapshot<'))
        adapted = Path(source).parent / 'adapted'
        self.assertTrue(adapted.is_dir(), 'pre-localization source is required for this regression')
        source_text = rewritten_program(adapted)
        localized = localize(source_text)
        self.assertEqual(localized.count('logic_rate_snapshot<'), source_text.count('logic_rate_snapshot<'))
        self.assertIn('PPCRegister r31', localized)
        self.assertIn('logic_rate_state.ordinal(76);', localized)


def emit_localized(path):
    source = Path(os.environ['CORE_LOGIC_RATE_GENERATED']).parent / 'adapted'
    path.write_text('#include "ppc_recomp_shared.h"\n#include "logic_rate_guest.h"\n' +
                    localize(rewritten_program(source)), encoding='utf-8')


def emit_cpp(path):
    code = r'''#include "logic_rate_guest.h"
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <vector>
union Register { uint64_t u64; uint32_t u32; int64_t s64; int32_t s32; double f64; float f32; };
struct Context {
    Register r3{},r5{},r6{},r7{},r8{},r9{},r10{},r11{},r30{},r31{};
    Register f0{},f5{},f9{},f10{},f12{},f13{};
    float value{},target{},coefficient{},delta{},elapsed{};
    unsigned callbacks{},draws{},events{},counter{},seed{12345},other_seed{},decision{};
};
static std::array<uint8_t,8192> memory{};
uint32_t read32(uint32_t p){uint32_t v;std::memcpy(&v,memory.data()+p,4);return v;}
void write32(uint32_t p,uint32_t v){std::memcpy(memory.data()+p,&v,4);}
#define PPC_LOAD_U32(p) read32(p)
#define PPC_STORE_U32(p,v) write32(p,v)
#define PPC_LOAD_U8(p) memory[p]
#define PPC_STORE_U8(p,v) (memory[p]=uint8_t(v))
#define PPC_FUNC_PROLOGUE()
using Hook=void(*)(Context&);
'''
    pairs = []

    def add(name, operation, operand, original, after='', target='10000008'):
        nonlocal code
        old, changed = fixture(operation, operand, original, after, target)
        code += f'void {name}(Context& ctx) {{ Register temp{{}};\n' + changed + '}\n'
        code += f'void original_{name}(Context& ctx) {{ Register temp{{}};\n' + old + '}\n'
        pairs.append(name)

    add('ramp_up', 'skip', '', '\tif(ctx.value >= ctx.target) goto loc_10000008;\n',
        '\tctx.value=float(ctx.value+ctx.coefficient);\n\t++ctx.callbacks;\n')
    add('ramp_down', 'skip', '', '\tif(ctx.value <= ctx.target) goto loc_10000008;\n',
        '\tctx.value=float(ctx.value-ctx.coefficient);\n\t++ctx.callbacks;\n')
    add('allocation', 'skip', '', '\tif(ctx.counter!=30) goto loc_10000008;\n', '\t++ctx.events;\n')
    add('counter', 'frame_integer', 'r9', '\tctx.r9.u64=uint32_t(ctx.delta);\n')
    add('seed', 'nominal_frame', 'f12', '\tctx.f12.f64=ctx.delta;\n')
    add('acceleration', 'scale', 'f13', '\tctx.f13.f64=ctx.coefficient;\n',
        '\tctx.value=float(ctx.value+ctx.f13.f64);\n\tif(ctx.value>ctx.target)ctx.value=ctx.target;\n')
    add('approach', 'scale', 'f9', '\tctx.f9.f64=ctx.coefficient;\n', '\tctx.value=float(ctx.value+ctx.f9.f64);\n')
    add('damping', 'retention', 'f0', '\tctx.f0.f64=ctx.coefficient;\n', '\tctx.value=float(ctx.value*ctx.f0.f64);\n')
    add('yaw', 'lerp_alpha', 'f0', '\tctx.f0.f64=ctx.coefficient;\n',
        '\tctx.value=float(ctx.value+(ctx.target-ctx.value)*ctx.f0.f64);\n')
    add('motion_delta', 'float_copy', 'f5,f10', '\tctx.f5.f64=double(int(ctx.delta));\n',
        '\tctx.value=float(ctx.value+ctx.f5.f64*ctx.coefficient);\n')
    add('resource_delta', 'nominal_frame', 'f10', '\tctx.f10.f64=ctx.delta;\n',
        '\tctx.r9.u64=ctx.counter-uint32_t(float(ctx.coefficient*ctx.f10.f64));\n')
    add('resource_store', 'aligned', '', '\tctx.counter=ctx.r9.u32;\n')
    add('elapsed', 'nominal_frame', 'f9', '\tctx.f9.f64=ctx.delta;\n', '\tctx.elapsed+=float(ctx.f9.f64);\n')
    add('effect', 'skip', '', '\tif(ctx.counter==0) goto loc_10000008;\n',
        '\t--ctx.counter;\n\tctx.value+=ctx.coefficient;\n\t++ctx.events;\n')
    add('lottery', 'ai_lottery', '', '\tctx.seed=ctx.seed*1664525u+1013904223u;\n',
        '\t++ctx.draws;\n\tctx.decision=ctx.seed%50==0;\n'
        '\tctx.elapsed=float(ctx.elapsed+ctx.delta);\n', '8229FECC')
    add('item_lottery', 'skip', '', '\tctx.seed=ctx.seed*1664525u+1013904223u;\n',
        '\t++ctx.draws;\n\tctx.elapsed=float(ctx.seed%50);\n\tctx.counter=7;\n')
    add('decision', 'decision_result', 'r3', '\tctx.r3.u64=ctx.decision;\n')
    add('waveform', 'ai_waveform', '', '\t++ctx.counter;\n',
        '\tPPC_STORE_U8(3072+76,uint8_t(ctx.counter));\n'
        '\tPPC_STORE_U8(3072+78,uint8_t(255-ctx.counter));\n', '822A07F8')
    add('action', 'ai_action', '', '\t++ctx.draws;\n',
        '\tPPC_STORE_U32(3072+4,0x10000);\n', '822A0DA0')
    def add_body(name, parts, ending):
        nonlocal code
        guest_name = 'sub_10000000'
        body = '\tPPC_FUNC_PROLOGUE();\n' + ''.join('\t// nop\n' + text + '\t// nop\n' + after for _, _, text, after in parts) + ending
        specs = {0x10000000 + 8 * i: ('nop', operation, operand)
                 for i, (operation, operand, _, _) in enumerate(parts)}
        with patch.dict(PINS, {guest_name: hashlib.sha256(('nop\n' * (2 * len(parts))).encode()).hexdigest()}), \
                patch.dict(SITES, {guest_name: specs}):
            changed = rewrite_logic_rate(body, guest_name)
        code += f'void {name}(Context& ctx) {{ Register temp{{}};\n' + changed + '}\n'
        code += f'void original_{name}(Context& ctx) {{ Register temp{{}};\n' + body + '}\n'
        pairs.append(name)

    add_body('course_debit', [
        ('skip', '100000FC', '\tctx.r9.u64=0;\n', ''),
        ('frame_integer', 'r9', '\tctx.r9.u64=uint32_t(ctx.delta);\n', '\tctx.counter+=ctx.r9.u32;\n'),
        ('nominal_frame', 'f12', '\tctx.f12.f64=ctx.delta;\n', '\tif(int32_t(ctx.counter)>0)ctx.value=float(ctx.value-ctx.coefficient*ctx.f12.f64);\n')],
        'loc_100000FC:\n\treturn;\n')
    add_body('phase_one', [
        ('skip', '100000FC', '\t++ctx.counter;\n\tctx.value+=float(std::sin(float(ctx.counter)*.1f))*ctx.coefficient;\n', ''),
        ('nominal_frame', 'f9', '\tctx.f9.f64=ctx.delta;\n', '\tif(ctx.value>=ctx.target){ctx.decision=2;ctx.counter=uint32_t(ctx.f9.f64);++ctx.events;}\n')],
        'loc_100000FC:\n\treturn;\n')
    add_body('zero_emitter', [
        ('skip', '100000F0', '\tif(ctx.counter==0){++ctx.events;ctx.counter=uint32_t(ctx.target);}\n', 'loc_100000F0:\n'),
        ('frame_integer', 'r9', '\tctx.r9.u64=uint32_t(ctx.delta);\n', '\tif(ctx.counter>0)ctx.counter-=ctx.r9.u32;\n')], '\treturn;\n')
    add_body('speed_duration', [
        ('nominal_frame', 'f9', '\tctx.f9.f64=ctx.delta;\n', '\tctx.elapsed=float(ctx.elapsed+ctx.delta);\n\tif(ctx.elapsed>180*ctx.f9.f64)++ctx.events;\n')], '\treturn;\n')
    add('clock_now', 'counter', 'r7,68', '\tctx.r7.u64=ctx.counter;\n')
    code += 'struct Pair{Hook changed,original;};\nconst Pair pairs[]={'
    code += ','.join('{' + n + ',original_' + n + '}' for n in pairs) + '};\n'
    code += r'''
void setup(unsigned rate,bool aligned){core::active_logic_rate=rate;core::active_logic_aligned=aligned;}
void x1_bytes(){
    for(bool aligned:{false,true}) for(const auto& p:pairs){
        Context c{};c.value=0.2482638955116272f;c.target=.25f;c.coefficient=.0069444444961845875f;
        c.delta=1;c.counter=30;c.f13.f64=0;c.f0.f64=40;c.r9.u32=64;c.r31.u32=512;
        Context expected=c;memory.fill(0);auto before=memory;
        setup(1,aligned);p.original(expected);auto expected_memory=memory;
        memory=before;p.changed(c);
        assert(std::memcmp(&c,&expected,sizeof c)==0 && memory==expected_memory);
    }
}
void guarded_ramps(){
    for(Hook h:{ramp_up,ramp_down}) for(float coefficient:{.0069444444961845875f,.000771604944486171f}){
        Context baseline{};baseline.target=.25f;baseline.coefficient=coefficient;
        baseline.value=baseline.target+(h==ramp_up?-1:1)*coefficient*.25f;
        setup(1,true);h(baseline);
        for(unsigned rate:{2u,3u,4u}){
            Context c{};c.target=.25f;c.coefficient=coefficient;
            c.value=c.target+(h==ramp_up?-1:1)*coefficient*.25f;
            for(unsigned s=1;s<=rate;++s){setup(rate,s==rate);h(c);}
            assert(c.value==baseline.value && c.callbacks==1);
        }
    }
}
void timers_motion_and_allocation(){
    for(unsigned rate:{1u,2u,3u,4u}){
        Context c{};c.delta=1.0f/rate;c.counter=31;
        for(unsigned s=1;s<=3*rate;++s){setup(rate,s%rate==0);allocation(c);counter(c);c.counter-=c.r9.u32;}
        assert(c.events==1 && c.counter==28);
        c={};c.delta=1.0f/rate;seed(c);assert(c.f12.f64==1);
        c.counter=1;
        for(unsigned s=1;s<=500*rate;++s){setup(rate,s%rate==0);counter(c);c.counter+=c.r9.u32;}
        assert(c.counter==501);
        for(Hook h:{approach,motion_delta}){
            c={};c.delta=1.0f/rate;c.f10.f64=c.delta;c.coefficient=.694444418f;
            for(unsigned s=1;s<=rate;++s){setup(rate,s==rate);h(c);}
            assert(std::fabs(c.value-.694444418f)<1e-6);
        }
        c={};c.delta=1.0f/rate;c.coefficient=.046296295f;c.value=.5f;c.target=2;
        for(unsigned s=1;s<=rate;++s){setup(rate,s==rate);acceleration(c);}
        assert(std::fabs(c.value-.546296295f)<1e-6);
        c={};c.coefficient=.8f;c.value=.5f;c.target=0;
        for(unsigned s=1;s<=rate;++s){setup(rate,s==rate);yaw(c);}
        assert(std::fabs(c.value-.1f)<1e-6);
        c={};c.coefficient=.9f;c.value=1;
        for(unsigned s=1;s<=rate;++s){setup(rate,s==rate);damping(c);}
        assert(std::fabs(c.value-.9f)<1e-6);
        for(float debit:{0.0f,.9f,1.0f,2.9f,7.2f}){
            c={};c.counter=100;c.coefficient=debit;c.delta=1.0f/rate;
            for(unsigned s=1;s<=rate;++s){setup(rate,s==rate);resource_delta(c);resource_store(c);}
            assert(c.counter==100-unsigned(debit));
        }
    }
}
void coupled_phases_and_cooldowns(){
    Context reference{};reference.value=10;reference.counter=uint32_t(-2);reference.coefficient=.1f;reference.delta=1;
    setup(1,true);for(unsigned i=0;i<10;++i)course_debit(reference);
    Context phase_reference{};phase_reference.delta=1;phase_reference.coefficient=.05f;phase_reference.target=.5f;
    unsigned expected_transition=0;
    for(unsigned s=1;s<=100;++s){original_phase_one(phase_reference);if(phase_reference.decision==2){expected_transition=s;break;}}
    assert(expected_transition>0);
    for(unsigned rate:{1u,2u,3u,4u}){
        Context c{};c.delta=1.0f/rate;c.counter=uint32_t(-2);c.value=10;c.coefficient=.1f;
        for(unsigned s=1;s<=10*rate;++s){setup(rate,s%rate==0);course_debit(c);}
        assert(c.counter==reference.counter && c.value==reference.value);
        c={};c.delta=1.0f/rate;c.coefficient=.05f;c.target=.5f;
        unsigned transition=0;
        for(unsigned s=1;s<=100*rate;++s){setup(rate,s%rate==0);phase_one(c);if(c.decision==2){transition=s;break;}}
        assert(transition==expected_transition*rate && c.counter==1 && c.events==1);
        for(unsigned reload:{0u,1u,3u}){
            c={};c.delta=1.0f/rate;c.target=float(reload);
            for(unsigned s=1;s<=60*rate;++s){setup(rate,s%rate==0);zero_emitter(c);}
            assert(c.events==(reload<=1?60:20));
        }
        c={};c.delta=1.0f/rate;
        for(unsigned s=1;s<=180*rate-1;++s){setup(rate,s%rate==0);speed_duration(c);}
        assert(c.events==0);
        for(unsigned s=0;s<=rate;++s){setup(rate,true);speed_duration(c);}
        assert(c.events>0);
        // Same strict unsigned deadline and elapsed comparisons as the original owners.
        c={};const uint32_t origin=1000;core::logic_counter_source[1]=0;core::logic_counter_value[1]=origin;
        core::logic_counter_remainder[1]=0;core::logic_ordinal_value[1]=0;core::logic_ordinal_late68=0;
        setup(rate,true);
        for(unsigned ticks:{18u,30u,31u,120u,121u}){
            c.counter=ticks*rate;core::logic_counter_source[1]=c.counter;core::logic_counter_value[1]=origin+ticks;
            clock_now(c);const auto now=rate==1?origin+c.r7.u32:c.r7.u32;
            assert((origin+30<now)==(ticks>30));assert((uint32_t(now-origin)>120)==(ticks>120));
        }
    }
}
void lottery_shared_draws(){
    std::vector<unsigned> expected;
    for(unsigned rate:{1u,2u,3u,4u}){
        Context c{};c.delta=1.0f/rate;c.r9.u32=64;c.r31.u32=512;
        memory.fill(0);write32(64+24,128);Register delta{};delta.f32=c.delta;write32(128+40,delta.u32);
        std::vector<unsigned> trace;
        for(unsigned frame=0;frame<40;++frame){
            for(unsigned s=1;s<=rate;++s){
                setup(rate,s==rate);c.f13.f64=c.elapsed;c.f0.f64=40;lottery(c);
                if(s!=rate){Register elapsed{};elapsed.u32=read32(512+2012);c.elapsed=elapsed.f32;}
                decision(c);if(s!=rate)assert(c.r3.u32==0);
                if(s==rate){trace.push_back(c.seed);c.seed=c.seed*1664525u+1013904223u;trace.push_back(c.seed);}
            }
        }
        assert(c.draws==40 && std::abs(c.elapsed-40)<0.0001f);
        if(rate==1)expected=trace;else assert(trace==expected);
    }
    // A held successful flag must not be consumed on extra steps.
    for(unsigned rate:{1u,2u,3u,4u}){
        Context c{};c.decision=1;
        for(unsigned s=1;s<=rate;++s){setup(rate,s==rate);decision(c);assert(c.r3.u32==unsigned(s==rate));}
    }
}
void item_rank_lottery(){
    std::vector<unsigned> expected;
    for(unsigned rate:{1u,2u,3u,4u}){
        Context c{};c.other_seed=2;std::vector<unsigned> trace;
        for(unsigned frame=0;frame<40;++frame){
            for(unsigned s=1;s<=rate;++s){
                setup(rate,s==rate);
                // State0/mode2 stays eligible: the pure rank getter does not mutate it.
                if(c.decision==0 && c.other_seed==2)item_lottery(c);else ++c.callbacks;
                assert(c.decision==0 && c.other_seed==2);
                if(s==rate){trace.push_back(c.seed);c.seed=c.seed*1664525u+1013904223u;trace.push_back(c.seed);}
            }
        }
        assert(c.draws==40 && c.counter==7);
        if(rate==1)expected=trace;else assert(trace==expected);
        c.other_seed=3;
        for(unsigned s=1;s<=rate;++s){setup(rate,s==rate);if(c.decision==0 && c.other_seed==2)item_lottery(c);else ++c.callbacks;}
        assert(c.draws==40 && c.callbacks==rate);
    }
}
void rotating_input_hold(){
    for(unsigned rate:{2u,3u,4u}){
        Context c{};c.r31.u32=512;memory.fill(0);
        write32(512,3072);write32(512+8,0);write32(512+12,1);
        memory[3072+84+76]=17;memory[3072+84+78]=23;
        for(unsigned s=1;s<=rate;++s){
            setup(rate,s==rate);waveform(c);
            if(s!=rate){assert(c.counter==0);assert(memory[3072+76]==17 && memory[3072+78]==23);}
        }
        assert(c.counter==1 && memory[3072+76]==1 && memory[3072+78]==254);
        write32(512+16,3072);write32(512+24,0);write32(512+28,1);
        write32(3072+4,0x200);write32(3072+84+4,0x20000);
        for(unsigned s=1;s<rate;++s){
            setup(rate,false);action(c);assert(c.draws==0 && read32(3072+4)==0x20200);
            // The original end-of-step owner copies current to previous and clears the next input.
            write32(3072+84+4,read32(3072+4));write32(3072+4,0x200);
        }
    }
}
int main(){x1_bytes();guarded_ramps();timers_motion_and_allocation();coupled_phases_and_cooldowns();lottery_shared_draws();item_rank_lottery();rotating_input_hold();}
'''
    path.write_text(code, encoding='utf-8')


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--emit-cpp':
        emit_cpp(Path(sys.argv[2]))
    elif len(sys.argv) == 3 and sys.argv[1] == '--emit-localized-cpp':
        emit_localized(Path(sys.argv[2]))
    else:
        unittest.main()
