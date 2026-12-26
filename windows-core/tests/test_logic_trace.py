import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'scripts'))
from logic_trace_rewrites import PINS, INSTRUCTION, INPUT_HOOKS, TAIL_WRAPPERS, trace_copy, write_entries

RAW=Path(os.environ['CORE_LOGIC_TRACE_RAW']) if os.environ.get('CORE_LOGIC_TRACE_RAW') else None
FUNCTION=re.compile(r'PPC_FUNC_IMPL\(__imp__(sub_[0-9A-F]+)\) \{\n(.*?)^\}\n',re.M|re.S)

class LogicTraceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bodies={}
        cls.translation_units=[]
        if RAW is None or not RAW.is_dir(): return
        for path in RAW.glob('ppc_recomp.*.cpp'):
            functions=dict(FUNCTION.findall(path.read_text()))
            cls.translation_units.append(functions)
            cls.bodies.update({name:body for name,body in functions.items() if name in PINS})

    def test_pinned_store_coverage_and_guards(self):
        if not self.bodies: self.skipTest('designated original guest input unavailable')
        self.assertEqual(set(self.bodies),set(PINS))
        for name,body in self.bodies.items():
            with self.subTest(name=name):
                self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),PINS[name]['sha256'])
                copy=trace_copy(body,name,body)
                self.assertLess(copy.index('PPC_FUNC_PROLOGUE();'),copy.index('core::logic_trace::Frame'))
                self.assertEqual(copy.count('logic_trace::speed_store('),sum(s[2]=='speed' for s in PINS[name]['sites']))
                with self.assertRaisesRegex(ValueError,'original body changed'): trace_copy(body,name,body+'\n')
        self.assertEqual(len(PINS['sub_822B5B90']['sites']),2) # Speed pointer aliases, not immediate offsets.
        self.assertTrue(any(s[0]==0x823CBD04 for s in PINS['sub_823CBC50']['sites']))

    def test_immediate_speed_store_and_same_tu_caller_coverage(self):
        if not self.bodies: self.skipTest('designated original guest input unavailable')
        for functions in self.translation_units:
            local_trace=set(functions)&set(PINS)
            for name,body in functions.items():
                calls=set(re.findall(r'\b(sub_[0-9A-F]+)\(ctx, base\);',body))
                if calls&local_trace: self.assertIn(name,PINS,'missing direct-caller closure: '+name)
                if int(name[4:],16)>=0x82450000: continue
                for index,instruction in enumerate(INSTRUCTION.findall(body)):
                    if re.fullmatch(r'(?:stfs|stw) \w+,(?:1820|1916)\(r(?!1\))\d+\)',instruction):
                        pc=int(name[4:],16)+index*4
                        self.assertIn([pc,instruction,'speed'],PINS.get(name,{}).get('sites',[]),f'{pc:08X}')

    def test_designated_generated_instruction_identity(self):
        source=os.environ.get('CORE_LOGIC_RATE_GENERATED')
        if not source or not Path(source).is_dir() or not self.bodies:
            self.skipTest('set CORE_LOGIC_TRACE_RAW and CORE_LOGIC_RATE_GENERATED to inspect original guest input')
        directory=Path(source)
        found=set()
        pattern=re.compile(r'PPC_FUNC\((?:core_original_)?(sub_[0-9A-F]+)\) \{\n(.*?)^\}\n',re.M|re.S)
        for path in directory.glob('ppc_recomp.*.cpp'):
            for name,body in pattern.findall(path.read_text()):
                if name in PINS:
                    self.assertEqual(INSTRUCTION.findall(body),INSTRUCTION.findall(self.bodies[name]),name)
                    found.add(name)
        self.assertEqual(found,set(PINS))

    def test_wrapper_calls_and_leaf_tail_ownership(self):
        if not self.bodies: self.skipTest('designated original guest unavailable')
        for name,body in self.bodies.items():
            traced=trace_copy(body,name,body)
            for callee in INPUT_HOOKS:
                if callee+'(ctx, base);' in body:
                    self.assertIn(callee+'(ctx, base);',traced)
                    self.assertNotIn('core_trace_'+callee+'(ctx, base);',traced)
        for name in TAIL_WRAPPERS:
            self.assertTrue(PINS[name]['closure'])
            self.assertEqual(PINS[name]['sites'],[])
            targets=re.findall(r'\b(sub_[0-9A-F]+)\(ctx, base\);',self.bodies[name])
            self.assertTrue(targets)
            self.assertTrue(any(n in PINS for n in targets))
            self.assertTrue(all(n not in TAIL_WRAPPERS for n in targets if n in PINS))

    def test_localization_keeps_frame_after_declarations(self):
        if not self.bodies: self.skipTest('designated original guest input unavailable')
        name='sub_823CBC50'; body=self.bodies[name]
        # Use the real original and register pass, not an imitation of its declaration placement.
        path=ROOT/'build/round4-trace/localization'
        source=path/'adapted'; target=path/'generated'
        source.mkdir(parents=True,exist_ok=True); target.mkdir(parents=True,exist_ok=True)
        (source/'ppc_recomp.0.cpp').write_text('#include "runtime.h"\n'+f'PPC_FUNC({name}) {{\n'+body+'}\n')
        subprocess.run([sys.executable,str(ROOT/'scripts/register_locals.py'),str(source),str(target),
            '--classes','ctr,xer,cr,nonargument,nonvolatile','--jobs','1','--report',str(path/'locals.json')],check=True,capture_output=True)
        localized=(target/'ppc_recomp.0.cpp').read_text()
        localized=re.search(r'PPC_FUNC\('+name+r'\) \{\n(.*?)^\}',localized,re.M|re.S)[1]
        generated=trace_copy(localized,name,body)
        self.assertLess(generated.index('PPC_FUNC_PROLOGUE();'),generated.index('PPCRegister r31'))
        self.assertLess(generated.index('PPCRegister r31'),generated.index('logic_trace_frame('))
        self.assertIn('logic_trace::speed_store(0x823CBD04',generated)
        self.assertNotIn('ctx.r31.u32 + 1916',generated)

    def test_generation_has_no_trace_branch_in_normal_body(self):
        source=(ROOT/'scripts/finish_generation.py').read_text()
        self.assertIn("return f'PPC_FUNC({name}) {{\\n'+body+'}\\n'",source)
        self.assertNotIn('logic_trace', (ROOT/'src/logic_rate_guest.h').read_text())
        self.assertIn('core::logic_trace::initialize();', (ROOT/'src/main.cpp').read_text())
        directory=ROOT/'build/round4-trace/entries-test'; directory.mkdir(parents=True,exist_ok=True)
        path=directory/'entries.inc'; write_entries(path,{'sub_822B72E0':None})
        text=path.read_text()
        if 'sub_822B72E0' in PINS: self.assertIn('core_original_sub_822B72E0',text)

if __name__=='__main__': unittest.main()
