"""All rewrite operations, real localization, and bitwise x2 comparison to the pre-x34 commit."""
from pathlib import Path
import hashlib
import json
import re
import subprocess
import sys
import types
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import logic_rate_rewrites as current
from test_logic_rate_round4 import localize
from test_logic_rate_round6 import ADDED, NEW_BODIES, NEW_DATA, REPLACED

BASELINE = 'e7073bd345d7854a8472cbf7313e0aceea4b3ae4'
GOLDEN = json.loads((ROOT / 'tests/logic_rate_x34_baseline.json').read_text())
# Independent PC/mnemonic contract: direct frame timers, never position/slope arithmetic.
EXPECTED = {
    'sub_822AB3B0': {0x822AC9EC: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1')},
    'sub_8238E7B8': {0x8238E8D4: ('fadds f12,f13,f0', 'frame_timer', 'f12,f0,1')},
    'sub_82370588': {0x82370644: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1')},
    'sub_8224B750': {0x8224BA5C: ('fadds f11,f12,f13', 'frame_timer', 'f11,f13,1')},
    'sub_8229FD40': {0x8229FE40: ('fadds f12,f13,f0', 'frame_timer', 'f12,f0,1')},
    'sub_822A15D8': {0x822A1754: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1')},
    'sub_8223F780': {0x8223FAA0: ('fadds f11,f12,f13', 'frame_timer', 'f11,f13,1')},
    'sub_82296348': {0x822963C0: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1')},
    'sub_822C24D0': {0x822C2558: ('fsubs f11,f13,f12', 'frame_timer', 'f11,f13,-1')},
    'sub_823D2A78': {0x823D2AA8: ('fadds f8,f9,f0', 'frame_timer', 'f8,f0,1')},
    'sub_823C1A68': {0x823C222C: ('fsubs f9,f10,f11', 'frame_timer', 'f9,f10,-1')},
    'sub_823CEAF0': {
        0x823CECFC: ('fadds f11,f12,f13', 'frame_timer', 'f11,f13,1'),
        0x823CED6C: ('fadds f10,f11,f12', 'frame_timer', 'f10,f12,1'),
    },
    'sub_822B8800': {0x822B896C: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1')},
    'sub_8229C800': {
        0x8229CB4C: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1'),
        0x8229CBD4: ('fadds f12,f13,f0', 'frame_timer', 'f12,f0,1'),
    },
    'sub_823CBD60': {0x823CBDF8: ('fadds f11,f12,f13', 'frame_timer', 'f11,f13,1')},
    'sub_822A0B70': {0x822A0C34: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1')},
}

# Synthetic original operations, independent of the proprietary guest bodies.
CASES = {
    'aligned': ('', 'ctx.r11.u64 -= 1;'),
    'addic_tick': ('r11', 'ctx.xer.ca=ctx.r11.u32!=0; ctx.r11.u64=uint32_t(ctx.r11.u32-1); ctx.cr0.compare<int32_t>(ctx.r11.s32,0,ctx.xer);'),
    'increment': ('r6,r11', 'ctx.r6.u64=ctx.r11.u64+1;'),
    'skip': ('10000008', 'ctx.r6.u64+=1;'),
    'scale': ('f13', 'ctx.f13.f64=ctx.f2.f64;'),
    'counter': ('r5,56', 'ctx.r5.u64=ctx.r8.u32;'),
    'ordinal': ('r5,68', 'ctx.r5.u64=ctx.r8.u32;'),
    'playback_counter': ('r5,76', 'ctx.r5.u64=ctx.r8.u32;'),
    'frame_integer': ('r7', 'ctx.r7.u64=uint32_t(ctx.delta);'),
    'playback_integer': ('r7', 'ctx.r7.u64=uint32_t(ctx.delta);'),
    'playback_aligned': ('', 'ctx.r6.u64+=1;'),
    'playback_tick': ('', 'ctx.r6.u64+=1;'),
    'nominal_frame': ('f13', 'ctx.f13.f64=ctx.delta;'),
    'lerp_alpha': ('f13', 'ctx.f13.f64=ctx.f2.f64;'),
    'retention': ('f13', 'ctx.f13.f64=ctx.f2.f64;'),
    'float_copy': ('f5,f10', 'ctx.f5.f64=double(int(ctx.delta));'),
    'decision_result': ('r3', 'ctx.r3.u64=ctx.r4.u64;'),
    'ai_lottery': ('', 'ctx.r6.u64+=1;'),
    'ai_waveform': ('', 'ctx.r6.u64+=1;'),
    'ai_action': ('', 'ctx.r6.u64+=1;'),
    'launcher_displacement': ('f8,f12', 'ctx.f8.f64=double(float(ctx.f9.f64+ctx.f12.f64));'),
    'interval': ('r8', 'ctx.r8.u64=ctx.r4.u32;'),
    'boarding_callback': ('', 'ctx.r10.u64=ctx.r9.u64;'),
    'boarding_filter_callback': ('', 'ctx.r11.u64=ctx.r9.u64;'),
    'boarding_alpha': ('', 'ctx.f1.f64=double(float(1.0/ctx.f0.f64));'),
    'frame_timer': ('f12,f0,1', 'ctx.f12.f64=double(float(ctx.f0.f64+ctx.delta));'),
    'state0_displacement': ('', 'ctx.r6.u64+=1;'),
    'counter_term': ('r5,r8', 'ctx.r5.u64=ctx.r5.u64+ctx.r8.u64;'),
    'counter_float': ('f13', 'ctx.f13.f64=ctx.f2.f64;'),
}
NO_SYNTHETIC_CPP = {'state0_displacement', 'counter_term', 'counter_float'}


def previous_source(path):
    return subprocess.check_output(['git', 'show', BASELINE + ':' + path], cwd=ROOT, text=True)


def previous_module():
    module = types.ModuleType('logic_rate_before_x34')
    module.__file__ = str(ROOT / 'scripts/logic_rate_rewrites.py')
    exec(compile(previous_source('scripts/logic_rate_rewrites.py'), module.__file__, 'exec'), module.__dict__)
    return module


def snippet(module, operation, operand, original):
    name = 'sub_10000000'
    body = '\tPPC_FUNC_PROLOGUE();\n\t// nop\n\t' + original + '\n'
    body += ''.join('loc_' + label + ':\n' for label in ('10000008', '8229FECC', '822A07F8', '822A0DA0'))
    body += '\treturn;\n'
    if operation not in {spec[1] for sites in module.SITES.values() for spec in sites.values()}:
        return body  # A newly pinned timer was an unmodified original operation before x34.
    with patch.dict(module.PINS, {name: hashlib.sha256(b'nop\n').hexdigest()}), \
            patch.dict(module.SITES, {name: {0x10000000: ('nop', operation, operand)}}):
        return module.rewrite_logic_rate(body, name)


class X34RewriteTest(unittest.TestCase):
    def test_operation_inventory_is_complete(self):
        self.assertEqual(set(CASES), {spec[1] for sites in current.SITES.values() for spec in sites.values()})

    def test_exact_timer_sites_and_no_source_overwrite(self):
        actual = {(name, pc): spec for name, sites in current.SITES.items() for pc, spec in sites.items()
                  if spec[1] == 'frame_timer' and pc not in ADDED.get(name, {})}  # Later rounds: test_logic_rate_round6.
        self.assertEqual(actual, {(name, pc): spec for name, sites in EXPECTED.items() for pc, spec in sites.items()})
        for _, _, operand in actual.values():
            dest, source, _ = operand.split(',')
            self.assertNotEqual(dest, source)
        with self.assertRaisesRegex(ValueError, 'frame timer operands'):
            snippet(current, 'frame_timer', 'f0,f0,1', 'ctx.f0.f64+=1;')

    def test_original_pins_retained(self):
        digest = lambda value: hashlib.sha256(json.dumps(value, sort_keys=True).encode()).hexdigest()
        self.assertEqual(GOLDEN['revision'], BASELINE)
        round6_bodies = NEW_BODIES
        round6_data = NEW_DATA
        self.assertEqual(digest({k: v for k, v in current.PINS.items() if k not in round6_bodies}), GOLDEN['pins_sha256'])
        self.assertEqual(digest({k: v for k, v in current.DATA_PINS.items() if k not in round6_data}), GOLDEN['data_pins_sha256'])
        original_sites = {name: {pc: REPLACED.get(name, {}).get(pc, spec) for pc, spec in sites.items()
                                 if spec[1] != 'frame_timer' and pc not in ADDED.get(name, {})}
                          for name, sites in current.SITES.items() if name not in round6_bodies}
        self.assertEqual(digest(original_sites), GOLDEN['sites_sha256'])

    def test_every_operation_passes_real_localization(self):
        for operation, (operand, original) in CASES.items():
            body = snippet(current, operation, operand, original)
            source = 'PPC_FUNC(sub_10000000) {\n' + body + '}\n'
            transformed = localize(source)
            self.assertEqual(transformed.count('logic_rate_snapshot<'), 1)
            self.assertIn('PPC_FUNC(sub_10000000)', transformed)


def emit_cpp(path, differential=False):
    before = previous_module() if differential else None
    registers = [f'r{i}' for i in range(32)] + [f'f{i}' for i in range(32)]
    code = '#include "logic_rate_guest.h"\n#include <cassert>\n#include <bit>\n#include <cstdio>\n#include <cstring>\n#include <stdexcept>\n#include <string_view>\n'
    if differential:
        code += previous_source('src/logic_rate_guest.h').replace('#pragma once', '').replace('namespace core {', 'namespace before {')
    else:
        code += 'namespace before = core;\n'
    code += 'constexpr bool differential=' + str(differential).lower() + ';\n'
    code += r'''
union PPCRegister {uint64_t u64;uint32_t u32;int64_t s64;int32_t s32;double f64;float f32;};
struct PPCXERRegister {bool ca{},so{};};
struct PPCCRRegister {
    bool lt{},gt{},eq{},so{};
    template<class T> void compare(T a,T b,const PPCXERRegister& x){lt=a<b;gt=a>b;eq=a==b;so=x.so;}
};
struct Context {
'''
    code += 'PPCRegister ' + ','.join(name + '{}' for name in registers) + ';\n'
    code += 'PPCXERRegister xer{};PPCCRRegister cr0{};double delta{};std::array<uint64_t,69> result{};\n};\n'
    code += r'''
static std::array<uint8_t,8192> memory{};
uint32_t read32(uint32_t p){assert(p+4<=memory.size());uint32_t v;std::memcpy(&v,memory.data()+p,4);return v;}
void write32(uint32_t p,uint32_t v){assert(p+4<=memory.size());std::memcpy(memory.data()+p,&v,4);}
#define PPC_LOAD_U32(p) read32(p)
#define PPC_STORE_U32(p,v) write32(p,v)
#define PPC_LOAD_U8(p) memory.at(p)
#define PPC_STORE_U8(p,v) (memory.at(p)=uint8_t(v))
#define PPC_FUNC_PROLOGUE() PPCRegister temp{};
#define PPC_FUNC(name) void name(Context& ctx,uint8_t* base)
namespace core {[[noreturn]] void unsupported(uint32_t,const char* message){throw std::runtime_error(message);}}
'''
    if differential:
        code += 'namespace before {[[noreturn]] void unsupported(uint32_t,const char* message){throw std::runtime_error(message);}}\n'
    capture = ''.join(f'\tctx.result[{i}]=ctx.{name}.u64;\n' for i, name in enumerate(registers))
    capture += ''.join(f'\tctx.result[{i+64}]=ctx.{name};\n' for i, name in enumerate(('xer.ca','cr0.lt','cr0.gt','cr0.eq','cr0.so')))
    # state0_displacement reads cr6 and guest stack memory, which this synthetic Context lacks; Round6Test checks its text.
    cases = [(op, operand, original) for op, (operand, original) in CASES.items() if op not in NO_SYNTHETIC_CPP]
    cases += [('counter', f'r5,{offset}', CASES['counter'][1]) for offset in (68, 76)]
    cases += [('ordinal', f'r5,{offset}', CASES['ordinal'][1]) for offset in (56, 76)]
    cases += [('frame_timer', 'f12,f0,-1', 'ctx.f12.f64=double(float(ctx.f0.f64-ctx.delta));')]
    table = []
    for index, (op, operand, original) in enumerate(cases):
        names = []
        for version, module in (enumerate((before, current)) if differential else [(1, current)]):
            body = snippet(module, op, operand, original).replace('return;', capture + '\treturn;')
            if module is before:
                body = body.replace('core::', 'before::')
            for localized in (False, True):
                name = f'sub_{0x10000000+index*0x1000+version*0x100+int(localized)*0x10:08X}'
                text = f'PPC_FUNC({name}) {{\n' + body + '}\n'
                code += localize(text) if localized else text
                names.append(name)
        direction = operand.split(',')[-1] if op == 'frame_timer' else '0'
        table.append('{' + ','.join(['"' + op + '"'] + (names if differential else names + names) + [direction]) + '}')
    code += 'using Hook=void(*)(Context&,uint8_t*);\nstruct Case{std::string_view name;Hook old,old_local,now,now_local;int direction;};\nconst Case cases[]={' + ','.join(table) + '};\n'
    assert [case[0] for case in cases] == [case['operation'] for case in GOLDEN['cases']]
    code += 'const uint64_t golden[][2]={' + ','.join('{0x' + case['x1'] + 'ull,0x' + case['x2'] + 'ull}' for case in GOLDEN['cases']) + '};\n'
    code += r'''
void setup(unsigned rate,unsigned phase,bool aligned){
    core::LogicRateSnapshot now;before::LogicRateSnapshot old;
    now.rate=old.rate=rate;now.aligned=old.aligned=aligned;
    for(unsigned i=0;i<3;++i){now.source[i]=old.source[i]=0xfffffff0u;now.value[i]=old.value[i]=19+i;now.remainder[i]=old.remainder[i]=phase;now.ordinal_value[i]=old.ordinal_value[i]=21+i;}
    now.ordinal_late68=old.ordinal_late68=phase;
    core::publish_logic_rate_state(now);before::publish_logic_rate_state(old);
}
Context seed(const Case& c,unsigned rate,unsigned variant){
    Context ctx{};ctx.delta=double(1.0f/rate);
    ctx.r4.u64=variant%2?0xffffffffu:variant;ctx.r6.u64=53;ctx.r8.u64=0xfffffff0u+variant;
    ctx.r9.u64=64;ctx.r31.u64=512;ctx.r11.u64=variant%3==0?0:variant%3==1?0xffffffffu:17;
    ctx.f0.f64=double(float(variant%7));ctx.f13.f64=double(float(variant%5));
    ctx.f2.f64=double(float(variant%17)/16);ctx.f5.f64=3;ctx.f7.f64=-3;ctx.f9.f64=-2.5;ctx.f10.f64=ctx.delta;ctx.f12.f64=7;
    ctx.xer.ca=variant%2;
    if(c.name=="interval")ctx.r31.u64=variant%2?0x83e53870:0x83e53880;
    if(c.name=="boarding_callback"){ctx.r11.u64=variant%2?0x821aa770:0;ctx.r9.u64=0x824b2850;}
    if(c.name=="boarding_filter_callback"){ctx.r7.u64=variant%2?0x821aa770:0;ctx.r9.u64=0x824b2850;}
    return ctx;
}
struct Result {std::array<uint64_t,69> registers;std::array<uint8_t,8192> bytes;bool rejected;};
Result run(Hook h,Context ctx){
    memory.fill(0);write32(64+24,128);write32(128+40,std::bit_cast<uint32_t>(float(ctx.delta)));
    write32(512,3072);write32(512+8,0);write32(512+12,1);
    write32(512+16,3072);write32(512+24,0);write32(512+28,1);
    memory[3072+84+76]=17;memory[3072+84+78]=23;write32(3072+84+4,0x30000);
    bool rejected=false;try{h(ctx,nullptr);}catch(const std::runtime_error&){rejected=true;}
    return {ctx.result,memory,rejected};
}
void equal(const Result& a,const Result& b,const char* kind,const Case& c,unsigned rate,unsigned variant){
    if(a.registers!=b.registers || a.bytes!=b.bytes || a.rejected!=b.rejected){
        std::fprintf(stderr,"%s failed operation=%.*s rate=%u variant=%u\n",kind,int(c.name.size()),c.name.data(),rate,variant);
        std::abort();
    }
}
void operation_matrix(){
    for(const auto& c:cases)for(unsigned rate:{1u,2u,3u,4u})for(unsigned phase=0;phase<rate;++phase)
    for(bool aligned:{false,true})for(unsigned variant=0;variant<64;++variant){
        setup(rate,phase,aligned);auto ctx=seed(c,rate,variant);
        const auto actual=run(c.now,ctx);const auto localized=run(c.now_local,ctx);
        equal(actual,localized,"register_locals",c,rate,variant);
        if(rate<=2 && differential){
            const auto original=run(c.old,ctx);const auto old_local=run(c.old_local,ctx);
            equal(original,old_local,"baseline register_locals",c,rate,variant);
            equal(original,actual,"pre-x34 bits",c,rate,variant);
            equal(old_local,localized,"localized pre-x34 bits",c,rate,variant);
        }
    }
}
double emitted_timer(const Case& c,Hook h,double previous,double delta,unsigned rate){
    auto ctx=seed(c,rate,0);ctx.f0.f64=previous;ctx.delta=delta;
    return std::bit_cast<double>(run(h,ctx).registers[32+12]);
}
void emitted_boundaries(){
    for(const auto& c:cases)if(c.name=="frame_timer")for(Hook h:{c.now,c.now_local})
    for(unsigned rate:{1u,2u,3u,4u}){
        const double delta=double(1.0f/rate);const double initial=c.direction<0?180:0;double value=initial;
        for(unsigned step=1;step<=181*rate;++step){
            setup(rate,(step-1)%rate,step%rate==0);value=emitted_timer(c,h,value,delta,rate);
            assert(value==double(float(initial+c.direction*double(step)/rate)));
            assert((value>180)==(c.direction>0 && step>180*rate));
            assert((value<0)==(c.direction<0 && step>180*rate));
        }
        for(double previous:{double(float(.1)),double(float(.2)),1.25}){
            if(double(float(std::round(previous*rate)/rate))!=previous)
                assert(emitted_timer(c,h,previous,delta,rate)==double(float(previous+c.direction*delta)));
        }
        for(double different_delta:{0.0,.125})
            assert(emitted_timer(c,h,1,different_delta,rate)==double(float(1+c.direction*different_delta)));
    }
    const Case* lottery=nullptr;const Case* timer=nullptr;
    for(const auto& c:cases){if(c.name=="ai_lottery")lottery=&c;if(c.name=="frame_timer" && c.direction==1)timer=&c;}
    assert(lottery && timer);
    for(bool localized:{false,true})for(unsigned rate:{1u,2u,3u,4u}){
        double elapsed=0;
        for(unsigned step=1;step<=40*rate;++step){
            const bool aligned=step%rate==0;setup(rate,(step-1)%rate,aligned);
            auto ctx=seed(*lottery,rate,0);ctx.f13.f64=elapsed;ctx.f0.f64=40;
            const auto actual=run(localized?lottery->now_local:lottery->now,ctx);
            if(aligned)elapsed=emitted_timer(*timer,localized?timer->now_local:timer->now,elapsed,ctx.delta,rate);
            else {float held;std::memcpy(&held,actual.bytes.data()+512+2012,4);elapsed=held;}
            assert(elapsed==double(float(double(step)/rate)));
        }
        assert(elapsed==40);
    }
}
void exact_boundaries(){
    for(unsigned rate:{1u,2u,3u,4u})for(int direction:{-1,1}){
        const double delta=double(1.0f/rate);double value=direction<0?180:0;
        for(unsigned step=1;step<=181*rate;++step){
            const double previous=value;const double native=double(float(previous+direction*delta));
            value=core::logic_rate_frame_timer(previous,native,direction,rate);
            if(step%rate==0)assert(value==(direction<0?180:0)+direction*double(step/rate));
            if(direction>0)assert((value>180)==(step>180*rate));
            else assert((value<0)==(step>180*rate));
        }
        for(double initial:{-0.1,0.1,0.2,1.25,40.1}){
            const double previous=double(float(initial));const double native=double(float(previous+direction*delta));
            const double ticks=std::round(previous*rate);
            if(rate<3 || double(float(ticks/rate))!=previous)
                assert(core::logic_rate_frame_timer(previous,native,direction,rate)==native);
        }
    }
    double naive=0;for(unsigned i=0;i<540;++i)naive=double(float(naive+double(1.0f/3)));
    assert(naive!=180); // The strict native comparison needs the correction.
    for(unsigned rate:{3u,4u}){
        double remaining=30;for(unsigned step=1;step<=29*rate;++step){
            remaining=core::logic_rate_frame_timer(remaining,double(float(remaining-double(1.0f/rate))),-1,rate);
            if(step==29*rate)assert(remaining==1 && core::logic_rate_boarding_alpha(remaining,rate)==1);
        }
        assert(core::logic_rate_frame_timer(0x1p30,17,1,rate)==17);
        assert(core::logic_rate_frame_timer(INFINITY,17,1,rate)==17);
        assert(core::logic_rate_frame_timer(NAN,17,1,rate)==17);
        assert(core::logic_rate_frame_timer(1,1,1,rate)==1); // Paused/zero delta.
        assert(core::logic_rate_frame_timer(1,1.125,1,rate)==1.125); // A different clock step.
    }
}
uint64_t digest(uint64_t hash,const Result& r){
    auto byte=[&](uint8_t value){hash=(hash^value)*1099511628211ull;};
    for(auto value:r.registers)for(unsigned i=0;i<8;++i)byte(uint8_t(value>>(8*i)));
    for(auto value:r.bytes)byte(value);byte(r.rejected);return hash;
}
void baseline_digests(){
    for(const auto& c:cases)for(unsigned rate:{1u,2u}){
        uint64_t hash=14695981039346656037ull;
        for(unsigned phase=0;phase<rate;++phase)for(bool aligned:{false,true})for(unsigned variant=0;variant<64;++variant){
            setup(rate,phase,aligned);hash=digest(hash,run(c.old,seed(c,rate,variant)));
        }
        std::printf("%.*s %u %016llx\n",int(c.name.size()),c.name.data(),rate,static_cast<unsigned long long>(hash));
    }
}
void golden_digests(){
    for(unsigned i=0;i<std::size(cases);++i)for(unsigned rate:{1u,2u}){
        const auto& c=cases[i];uint64_t hash=14695981039346656037ull;
        for(unsigned phase=0;phase<rate;++phase)for(bool aligned:{false,true})for(unsigned variant=0;variant<64;++variant){
            setup(rate,phase,aligned);hash=digest(hash,run(c.now,seed(c,rate,variant)));
        }
        if(hash!=golden[i][rate-1]){std::fprintf(stderr,"pre-x34 golden mismatch: case=%u rate=%u\n",i,rate);std::abort();}
    }
}
int main(int argc,char**){if(argc>1){baseline_digests();return 0;}operation_matrix();emitted_boundaries();exact_boundaries();golden_digests();std::puts("All rewrite operations: x1/x2 pre-x34 results and x1..x4 localized execution passed.");}
'''
    path.write_text(code, encoding='utf-8')


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--emit-cpp':
        emit_cpp(Path(sys.argv[2]))
    elif len(sys.argv) == 3 and sys.argv[1] == '--emit-differential-cpp':
        emit_cpp(Path(sys.argv[2]), differential=True)
    else:
        unittest.main()
