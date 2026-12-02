"""Round-three guest slices, emitted through the production instruction rewriter."""
from pathlib import Path
import hashlib
import os
import re
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from logic_rate_rewrites import DATA_PINS, INSTRUCTION, PINS, SITES, rewrite_logic_rate
from register_locals import parse


EXPECTED = {
    'sub_822C03D0': {
        0x822C093C: ('addi r11,r11,1', 'aligned', ''),
        0x822C0940: ('addi r10,r10,-1', 'aligned', ''),
    },
    'sub_822C1520': {
        0x822C17BC: ('addi r11,r11,1', 'aligned', ''),
        0x822C17C0: ('addi r10,r10,-1', 'aligned', ''),
    },
    'sub_822BC9C0': {
        0x822BD078: ('addic. r11,r11,-1', 'addic_tick', 'r11'),
        0x822BD080: ('bgt 0x822bd420', 'skip', '822BD420'),
    },
    'sub_822C09A0': {
        0x822C0D40: ('addi r11,r11,1', 'aligned', ''),
        0x822C0D44: ('addi r10,r10,-1', 'aligned', ''),
    },
    'sub_822C0F90': {
        0x822C1320: ('addi r10,r10,-1', 'aligned', ''),
        0x822C1324: ('addi r11,r11,1', 'aligned', ''),
    },
    'sub_822BF540': {
        0x822BF948: ('bne cr6,0x822bf9c4', 'skip', '822BF9C4'),
        0x822BF9DC: ('bne cr6,0x822bfa64', 'skip', '822BFA64'),
        0x822BFA74: ('bne cr6,0x822bfb14', 'skip', '822BFB14'),
        0x822BFB24: ('bne cr6,0x822bfb8c', 'skip', '822BFB8C'),
        0x822BFB9C: ('bne cr6,0x822bfc18', 'skip', '822BFC18'),
    },
    'sub_8238E278': {
        0x8238E468: ('lfs f0,0(r27)', 'scale', 'f0'),
        0x8238E484: ('lfs f10,104(r30)', 'scale', 'f10'),
        0x8238E48C: ('fadds f8,f9,f12', 'launcher_displacement', 'f8,f12'),
        0x8238E4B8: ('fadds f3,f9,f7', 'launcher_displacement', 'f3,f7'),
    },
    'sub_82370A08': {
        0x82370C8C: ('lwz r11,132(r7)', 'boarding_filter_callback', ''),
        0x82370C94: ('bctrl', 'aligned', ''),
        0x82370CEC: ('stvx128 v12,r0,r30', 'aligned', ''),
    },
}


def snippet(function, pc, original, after=''):
    _, operation, operand = SITES[function][pc]
    if operation == 'skip':
        operand = '10000008'
    name = 'sub_10000000'
    body = '\tPPC_FUNC_PROLOGUE();\n\t// nop\n' + original
    label = 'loc_10000008:\n' if operation == 'skip' or 'goto loc_10000008' in original + after else ''
    body += '\t// nop\n' + after + label + '\treturn;\n'
    digest = hashlib.sha256(b'nop\nnop\n').hexdigest()
    with patch.dict(PINS, {name: digest}), patch.dict(SITES, {name: {
            0x10000000: ('nop', operation, operand)}}):
        changed = rewrite_logic_rate(body, name)
    return body, changed


class Round3GuestTest(unittest.TestCase):
    def test_every_site_and_constant_is_pinned(self):
        for name, sites in EXPECTED.items():
            for pc, expected in sites.items():
                self.assertEqual(SITES[name][pc], expected)
        self.assertEqual(SITES['sub_822BF070'], {})
        self.assertEqual(DATA_PINS[0x82180884], 0x40000000)
        self.assertEqual(DATA_PINS[0x8218B598], 0x3E4CCCCD)
        # The direction filter's dt-aware movement stays on each half-step.
        for pc in (0x82370AA8, 0x82370AAC, 0x82370AB0, 0x82370C34, 0x82370CF0):
            self.assertNotIn(pc, SITES['sub_82370A08'])

    def test_new_operations_preserve_x1_and_parse(self):
        for function, sites in EXPECTED.items():
            for pc in sites:
                original = '\tctx.r11.u64 = ctx.r10.u64;\n'
                _, changed = snippet(function, pc, original)
                self.assertEqual(changed.count(original), 1)
                self.assertEqual(changed.count('core::logic_rate_snapshot<'), 1)
                self.assertNotIn('core::logic_rate()', changed)
                self.assertEqual(len(parse(('PPC_FUNC(sub_10000000) {\n' + changed + '}\n').splitlines())), 1)

    def test_generated_calls_consumers_and_register_dependencies(self):
        source = os.environ.get('CORE_LOGIC_RATE_GENERATED')
        if not source:
            self.skipTest('set CORE_LOGIC_RATE_GENERATED to inspect original generated instructions')
        names = set(EXPECTED) | {'sub_822BF070', 'sub_822BFC58', 'sub_82370588',
                                 'sub_8238E7B8', 'sub_824B2850', 'sub_8249A7E8'}
        bodies = {}
        for number in (13, 27, 29, 65, 66):
            for match in re.finditer(r'PPC_FUNC\((\w+)\) \{\n(.*?)^\}',
                                     (Path(source) / f'ppc_recomp.{number}.cpp').read_text(), re.M | re.S):
                if match[1] in names:
                    bodies[match[1]] = match[2]
        for function in set(EXPECTED) | {'sub_822BF070'}:
            body = bodies[function]
            changed = rewrite_logic_rate(body, function)
            self.assertEqual([m[1] for m in INSTRUCTION.finditer(body)],
                             [m[1] for m in INSTRUCTION.finditer(changed)])
            if function == 'sub_822BF070':
                self.assertEqual(body, changed)
            else:
                self.assertEqual(changed.count('core::logic_rate_snapshot<'), 1)
        def instructions(function):
            return {int(function[4:], 16) + 4*i: match[1].strip()
                    for i, match in enumerate(INSTRUCTION.finditer(bodies[function]))}
        consumers = instructions('sub_822BF070')
        for pc in (0x822BF08C, 0x822BF0D4, 0x822BF11C, 0x822BF15C, 0x822BF1A4):
            self.assertIn(',1572(r3)', consumers[pc])
        self.assertEqual(instructions('sub_822BFC58')[0x822C03B0], 'bl 0x822bf540')
        self.assertEqual(instructions('sub_822C09A0')[0x822C09E4], 'bl 0x822bfc58')
        self.assertEqual(instructions('sub_822C0F90')[0x822C0FCC], 'bl 0x822bfc58')
        self.assertEqual(instructions('sub_822C03D0')[0x822C0430], 'bl 0x822bfc58')
        self.assertEqual(instructions('sub_822C1520')[0x822C1560], 'bl 0x822bfc58')
        # The other shared callers initialize the same nominal-frame duration/elapsed pair.
        self.assertEqual(instructions('sub_822C03D0')[0x822C05B8], 'lwz r7,28(r30)')
        self.assertEqual(instructions('sub_822C03D0')[0x822C05BC], 'stw r7,0(r26)')
        self.assertEqual(instructions('sub_822C03D0')[0x822C05C0], 'stw r27,4(r26)')
        self.assertEqual(instructions('sub_822C1520')[0x822C1680], 'lwz r6,28(r30)')
        self.assertEqual(instructions('sub_822C1520')[0x822C1684], 'stw r6,0(r29)')
        self.assertEqual(instructions('sub_822C1520')[0x822C1688], 'stw r11,4(r29)')
        self.assertEqual(instructions('sub_82370588')[0x82370614], 'bl 0x82370a08')
        self.assertEqual(instructions('sub_8238E7B8')[0x8238EA6C], 'bl 0x8238e278')
        # +112 retains the unscaled velocity; both displacement sites precede f10's reuse.
        launcher = instructions('sub_8238E278')
        self.assertEqual(launcher[0x8238E490], 'stfs f9,112(r30)')
        self.assertEqual(launcher[0x8238E4D4], 'fmuls f10,f5,f1')
        boarding = instructions('sub_82370A08')
        stores = {pc for pc, ins in boarding.items()
                  if 0x82370C98 <= pc <= 0x82370CEC and ins.startswith('st')}
        self.assertEqual(stores, {0x82370CEC})


def emit_cpp(path):
    code = r'''#include "logic_rate_guest.h"
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>
union Register { uint64_t u64; int64_t s64; uint32_t u32; int32_t s32; double f64; };
struct Xer { bool ca{},so{}; };
struct Cr {
    bool lt{},gt{},eq{},so{};
    template<class T> void compare(T left,T right,const Xer& xer) {
        lt=left<right;gt=left>right;eq=left==right;so=xer.so;
    }
};
struct Context {
    Register r7{},r9{},r10{},r11{},f0{},f3{},f7{},f8{},f9{},f10{},f12{};
    Xer xer{};Cr cr0{};float acceleration{};
    std::array<float,3> direction{},target{},normalized{};
    unsigned events{},callbacks{},normalizations{};
};
using Hook=void(*)(Context&);
#define PPC_FUNC_PROLOGUE()
namespace core { [[noreturn]] void unsupported(uint32_t,const char* why) {throw std::runtime_error(why);} }
'''
    all_hooks = []
    def add(name, function, pc, original, after=''):
        nonlocal code
        old, changed = snippet('sub_' + function, pc, original, after)
        code += f'void {name}(Context& ctx) {{\n' + changed + '}\n'
        code += f'void original_{name}(Context& ctx) {{\n' + old + '}\n'
        all_hooks.append(name)
    add('lifetime', '822BC9C0', 0x822BD078,
        '\tctx.xer.ca = ctx.r11.u32 > 0;\n\tctx.r11.s64 = ctx.r11.s64 + -1;\n'
        '\tctx.cr0.compare<int32_t>(ctx.r11.s32, 0, ctx.xer);\n')
    add('expiry', '822BC9C0', 0x822BD080, '\tif(ctx.cr0.gt) goto loc_10000008;\n', '\t++ctx.events;\n')
    for family, pcs in [('822C03D0', (0x822C093C, 0x822C0940)),
                        ('822C09A0', (0x822C0D40, 0x822C0D44)),
                        ('822C0F90', (0x822C1324, 0x822C1320)),
                        ('822C1520', (0x822C17BC, 0x822C17C0))]:
        add('elapsed_' + family, family, pcs[0], '\tctx.r11.s64 = ctx.r11.s64 + 1;\n')
        add('remaining_' + family, family, pcs[1], '\tctx.r10.s64 = ctx.r10.s64 - 1;\n')
    for i, pc in enumerate(EXPECTED['sub_822BF540']):
        add(f'event_{i}', '822BF540', pc,
            '\tif(ctx.r11.u32 != ctx.r10.u32) goto loc_10000008;\n', '\t++ctx.events;\n')
    add('countdown_822C09A0', '822C09A0', 0x822C0A38, '\tctx.r7.u64=uint32_t(ctx.f0.f64);\n')
    add('countdown_822C0F90', '822C0F90', 0x822C1020, '\tctx.r7.u64=uint32_t(ctx.f0.f64);\n')
    add('fixed_displacement', '8238E278', 0x8238E468, '\tctx.f0.f64 = 2.0;\n')
    add('acceleration', '8238E278', 0x8238E484, '\tctx.f10.f64 = double(ctx.acceleration);\n')
    add('travel', '8238E278', 0x8238E48C, '\tctx.f8.f64 = double(float(ctx.f9.f64 + ctx.f12.f64));\n')
    add('base_travel', '8238E278', 0x8238E4B8, '\tctx.f3.f64 = double(float(ctx.f9.f64 + ctx.f7.f64));\n')
    add('callback_guard', '82370A08', 0x82370C8C, '\tctx.r11.u64 = ctx.r9.u64;\n')
    add('direction_filter', '82370A08', 0x82370C94,
        '\tfor(unsigned i=0;i<3;++i) ctx.direction[i]=float(double(float(1.0f-0.2f))*ctx.direction[i]+float(ctx.target[i]*0.2f));\n'
        '\t++ctx.callbacks;\n')
    add('direction_store', '82370A08', 0x82370CEC,
        '\tctx.direction=ctx.normalized;\n\t++ctx.normalizations;\n')
    code += 'struct Pair {Hook changed,original;};\nconst Pair hooks[]={'
    code += ','.join('{' + name + ',original_' + name + '}' for name in all_hooks) + '};\n'
    code += r'''
void setup(unsigned rate,bool aligned) {
    core::active_logic_rate=rate;core::active_logic_aligned=aligned;
}
void x1_bytes() {
    for(bool aligned:{false,true})for(const auto& pair:hooks) {
        Context left;std::memset(&left,0,sizeof left);
        left.r7.u64=0x821AA770;left.r9.u64=0x824B2850;left.r10.u64=4;left.r11.u64=4;
        left.f0.f64=2;left.f7.f64=3;left.f9.f64=7;left.f10.f64=0.5;left.f12.f64=8;
        left.acceleration=-0.25f;left.xer.ca=true;left.xer.so=true;left.cr0.gt=false;
        left.direction={1,0,0};left.target={0,1,0};left.normalized={0.6f,0.8f,0};
        Context right;std::memcpy(&right,&left,sizeof left);
        setup(1,aligned);pair.changed(left);pair.original(right);
        assert(std::memcmp(&left,&right,sizeof left)==0);
    }
}
void addic_flags() {
    for(unsigned rate:{1u,2u,3u,4u})for(bool aligned:{false,true})for(bool so:{false,true})
    for(uint32_t value:{0u,1u,2u,0x7FFFFFFFu,0x80000000u,0xFFFFFFFFu}) {
        setup(rate,aligned);Context c{};c.r11.u64=value;c.xer.ca=true;c.xer.so=so;
        c.cr0.gt=true;c.cr0.lt=true;c.cr0.eq=true;c.cr0.so=!so;
        const bool tick=rate==1||aligned;
        const uint32_t result=value-unsigned(tick);
        lifetime(c);
        assert(c.r11.u32==result);
        assert(c.xer.ca==(tick&&value>0));
        assert(c.cr0.lt==(int32_t(result)<0)&&c.cr0.gt==(int32_t(result)>0));
        assert(c.cr0.eq==(result==0)&&c.cr0.so==so&&c.xer.so==so);
        expiry(c);assert(c.events==unsigned(tick&&int32_t(result)<=0));
    }
}
void scripted_movement() {
    for(unsigned rate:{1u,2u,3u,4u})for(unsigned duration:{1u,2u,60u}) {
        Context c{};c.r11.u64=duration;double position=100;
        for(unsigned step=1;step<=duration*rate;++step) {
            setup(rate,step%rate==0);position+=12.0/rate;lifetime(c);expiry(c);
            assert(c.r11.u32==duration-step/rate);
            assert(c.events==unsigned(step==duration*rate));
        }
        assert(std::fabs(position-(100+12*duration))<0.000001);
    }
    const Hook elapsed[]={elapsed_822C03D0,elapsed_822C09A0,elapsed_822C0F90,elapsed_822C1520};
    const Hook remaining[]={remaining_822C03D0,remaining_822C09A0,remaining_822C0F90,remaining_822C1520};
    const Hook countdown[]={nullptr,countdown_822C09A0,countdown_822C0F90,nullptr};
    const Hook events[]={event_0,event_1,event_2,event_3,event_4};
    for(unsigned family=0;family<4;++family)for(unsigned rate:{1u,2u,3u,4u}) {
        Context c{};c.r10.u64=35;unsigned duration=35;
        std::array<unsigned,5> counts{};
        const unsigned thresholds[]={21,25,30,35,140};
        for(unsigned step=1;step<=145*rate;++step) {
            const bool tick=step%rate==0;setup(rate,tick);
            // The generated caller reads elapsed before its paired update.
            for(unsigned i=0;i<5;++i) {
                Context event{};event.r11=c.r11;event.r10.u64=thresholds[i];events[i](event);
                counts[i]+=event.events;
                assert(counts[i]==unsigned(step>=(thresholds[i]+1)*rate));
            }
            elapsed[family](c);remaining[family](c);
            if(countdown[family]) {
                c.f0.f64=1.0/rate;countdown[family](c);duration-=c.r7.u32;
            } else if(tick)--duration;
            assert(c.r11.u32==step/rate && c.r10.u32==35-step/rate);
            assert(c.r10.u32==duration); // The two +2292 countdowns stay in step with +1568.
            if(rate>1 && step==21*rate-1) {
                // Pause between halves cannot refire any held equality event.
                setup(rate,false);Context event{};event.r11.u64=21;event.r10.u64=21;
                for(Hook hook:events){hook(event);assert(event.events==0);}
            }
        }
    }
}
struct Launcher {float velocity{},travel{},x=100,y=40,z=-2;std::array<float,3> position{};};
void launcher_step(Launcher& p,float a,const std::array<float,3>& direction,bool disabled=false) {
    if(disabled)return; // entry +88 bypasses this native arithmetic block.
    Context c{};c.acceleration=a;c.f12.f64=p.travel;c.f7.f64=p.y;
    fixed_displacement(c);acceleration(c);
    c.f9.f64=double(float(c.f10.f64+p.velocity));travel(c);base_travel(c);
    p.velocity=float(c.f9.f64);p.travel=float(c.f8.f64);
    p.x=float(p.x+c.f0.f64);p.y=float(c.f3.f64);
    const float distance=float(p.travel*0.25f);
    p.position={float(p.x+float(direction[0]*distance)),
                float(p.y+float(direction[1]*distance)),float(p.z+float(direction[2]*distance))};
}
void launcher_integration() {
    const std::array<std::array<float,3>,3> directions={{{0,0,0},{1,0,0},{0.25f,-0.5f,1}}};
    for(float a:{-0.5f,0.0f,0.25f,2.0f})for(float velocity:{-1.0f,0.0f,4.0f})
    for(const auto& direction:directions)for(unsigned rate:{2u,3u,4u}) {
        Launcher actual{},expected{};actual.velocity=expected.velocity=velocity;
        for(unsigned frame=0;frame<12;++frame) {
            setup(1,true);launcher_step(expected,a,direction);
            for(unsigned sub=1;sub<=rate;++sub) {
                setup(rate,sub==rate);launcher_step(actual,a,direction);
            }
            assert(std::fabs(actual.velocity-expected.velocity)<0.0001f);
            assert(std::fabs(actual.travel-expected.travel)<0.0005f);
            assert(std::fabs(actual.x-expected.x)<0.0005f && std::fabs(actual.y-expected.y)<0.0005f);
            for(unsigned i=0;i<3;++i)assert(std::fabs(actual.position[i]-expected.position[i])<0.001f);
        }
        const auto before=actual;launcher_step(actual,a,direction,true);
        assert(std::memcmp(&before,&actual,sizeof before)==0);
    }
    Launcher p{};setup(2,false);launcher_step(p,0,{0,0,0});assert(p.x==101);
    setup(2,true);launcher_step(p,0,{0,0,0});assert(p.x==102);
}
void boarding_step(Context& c) {
    callback_guard(c);direction_filter(c);
    const float length=std::sqrt(c.direction[0]*c.direction[0]+c.direction[1]*c.direction[1]+c.direction[2]*c.direction[2]);
    for(unsigned i=0;i<3;++i)c.normalized[i]=length?c.direction[i]/length:c.direction[i];
    direction_store(c);
}
void boarding_filter() {
    for(unsigned rate:{2u,3u,4u})for(bool moving_target:{false,true}) {
        Context actual{},expected{};actual.r7.u64=expected.r7.u64=0x821AA770;
        actual.r9.u64=expected.r9.u64=0x824B2850;
        actual.direction=expected.direction={1,0,0};float distance=0;
        for(unsigned frame=0;frame<20;++frame) {
            actual.target=expected.target=moving_target&&frame%2?std::array<float,3>{0,0,1}:std::array<float,3>{0,1,0};
            setup(1,true);boarding_step(expected);
            for(unsigned sub=1;sub<=rate;++sub) {
                const auto previous=actual.direction;setup(rate,sub==rate);boarding_step(actual);
                distance+=float(2.0/rate); // 82370AAC remains dt-scaled on every call.
                if(sub<rate)assert(actual.direction==previous);
            }
            assert(actual.direction==expected.direction);
            assert(actual.callbacks==frame+1&&actual.normalizations==frame+1);
        }
        assert(std::fabs(distance-40.0f)<0.0001f);
        for(bool aligned:{false,true})for(bool wrong_vtable:{false,true}) {
            setup(rate,aligned);Context bad{};bad.r7.u64=wrong_vtable?0:0x821AA770;
            bad.r9.u64=wrong_vtable?0x824B2850:0;bool rejected=false;
            try {callback_guard(bad);}catch(const std::runtime_error&){rejected=true;}
            assert(rejected);
        }
    }
}
int main() {x1_bytes();addic_flags();scripted_movement();launcher_integration();boarding_filter();}
'''
    path.write_text(code, encoding='utf-8')


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--emit-cpp':
        emit_cpp(Path(sys.argv[2]))
    else:
        unittest.main()
