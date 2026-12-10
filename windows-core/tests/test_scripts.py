import importlib.util
import os
from pathlib import Path
import unittest
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('abi_guard', ROOT / 'scripts/abi_guard.py')
guard = importlib.util.module_from_spec(spec)
spec.loader.exec_module(guard)
sys.path.insert(0,str(ROOT / 'scripts'))
from instruction_rewrites import rewrite
from finish_generation import remove_host_hooks, HOST_HOOKS
from finish_generation import replace_resource_coherency, COHERENCY, observe_shader_return, SHADER_OBSERVERS
from finish_generation import observe_texture_return, TEXTURE_OBSERVERS, observe_capture, CAPTURE_OBSERVERS
from finish_generation import PROBE_ONLY_OBSERVERS
from unittest.mock import patch
import hashlib
import re

class AbiTest(unittest.TestCase):
    def test_memexport_manifest(self):
        private = os.environ.get('SFR_PRIVATE_SHADER_USE')
        if not private or not Path(private).exists():
            self.skipTest('supply SFR_PRIVATE_SHADER_USE for the private shader-use inventory comparison')
        rows = re.findall(r'^\| `([0-9a-f]{16})-vs-00000001`.*?\| ([ER]):',
                          Path(private).read_text(encoding='utf-8'), re.M)
        self.assertEqual(sum(kind == 'E' for _, kind in rows), 55)
        self.assertEqual(sum(kind == 'R' for _, kind in rows), 9)
        keys = re.findall(r'0x([0-9a-f]{16})ULL',
                          (ROOT / 'src/capture/shader_use.h').read_text(encoding='utf-8'))
        self.assertEqual(keys, sorted({key for key, _ in rows}))

    def test_guest_fences(self):
        for op,order in [('sync','seq_cst'),('lwsync','acq_rel'),('eieio','acq_rel')]:
            for unsupported in (False,True):
                self.assertIsNone(rewrite(op,'',unsupported))
                self.assertIsNone(rewrite(op,'',unsupported,guest_fences=False))
                self.assertEqual(rewrite(op,'',unsupported,guest_fences=True),[
                    f'std::atomic_thread_fence(std::memory_order_{order});'])
        self.assertIsNone(rewrite('isync','',False,guest_fences=True))

    def test_stbux(self):
        self.assertEqual(rewrite('stbux','r31,r31,r31',True),[
            'update_address = ctx.r31.u64 + ctx.r31.u64;',
            'PPC_STORE_U8(uint32_t(update_address), ctx.r31.u8);',
            'ctx.r31.u64 = update_address;'])
        self.assertIsNone(rewrite('stbux','r3,r0,r4',True))

    def test_vcfpuxws128(self):
        for scale in (0,31):
            self.assertEqual(rewrite('vcfpuxws128',f'v127,v127,{scale}',True),[
                f'ctx.v127 = core::convert_unsigned_words(ctx.v127, {scale});'])
        for scale in (-1,32):
            self.assertIsNone(rewrite('vcfpuxws128',f'v1,v2,{scale}',True))

    def check_record_compare(self,op,intrinsic):
        lines=rewrite(op,'v23,v23,v14',True)
        self.assertIn(f'simde_mm_{intrinsic}',lines[0])
        self.assertEqual(lines[1:],[
            'ctx.cr6.lt = (ctx.v23.u64[0] & ctx.v23.u64[1]) == UINT64_MAX;',
            'ctx.cr6.gt = 0;',
            'ctx.cr6.eq = (ctx.v23.u64[0] | ctx.v23.u64[1]) == 0;',
            'ctx.cr6.so = 0;'])

    def test_vcmpgtsw_record(self):
        self.check_record_compare('vcmpgtsw.','cmpgt_epi32')

    def test_vaddsws(self):
        self.assertEqual(rewrite('vaddsws','v1,v1,v2',True),[
            'ctx.v1 = core::add_signed_words(ctx.v1, ctx.v2);'])

    def test_lfsux(self):
        self.assertEqual(rewrite('lfsux','f3,r31,r31',True),[
            'update_address = ctx.r31.u64 + ctx.r31.u64;',
            'ctx.f3.u64 = core::single_to_double_bits(PPC_LOAD_U32(uint32_t(update_address)));',
            'ctx.r31.u64 = update_address;'])
        self.assertIsNone(rewrite('lfsux','f3,r0,r4',True))

    def check_binary_intrinsic(self,op,intrinsic):
        a,b=('2','1') if op.startswith('vpk') else ('1','2')
        self.assertEqual(rewrite(op,'v1,v1,v2',True),[
            f'simde_mm_store_si128((simde__m128i*)ctx.v1.u8, simde_mm_{intrinsic}('
            f'simde_mm_load_si128((const simde__m128i*)ctx.v{a}.u8), '
            f'simde_mm_load_si128((const simde__m128i*)ctx.v{b}.u8)));'])

    def test_vmaxuh(self):
        self.check_binary_intrinsic('vmaxuh','max_epu16')

    def test_vminuh(self):
        self.check_binary_intrinsic('vminuh','min_epu16')

    def test_vpkuwum128(self):
        self.assertEqual(rewrite('vpkuwum128','v127,v126,v127',True),[
            'ctx.v127 = core::pack_modulo_words(ctx.v126, ctx.v127);'])

    def test_vaddsbs(self):
        self.check_binary_intrinsic('vaddsbs','adds_epi8')

    def test_vslo128(self):
        self.assertEqual(rewrite('vslo128','v127,v126,v127',True),[
            'ctx.v127 = core::shift_left_octets(ctx.v126, ctx.v127);'])

    def test_vcmpgtsh_record(self):
        self.check_record_compare('vcmpgtsh.','cmpgt_epi16')

    def test_vsel128(self):
        self.assertEqual(rewrite('vsel128','v126,v10,v11,v126',True),[
            'ctx.v126 = core::select_vector(ctx.v10, ctx.v11, ctx.v126);'])
        self.assertEqual(rewrite('vsel128','v11,v11,v11,v11',True),[
            'ctx.v11 = core::select_vector(ctx.v11, ctx.v11, ctx.v11);'])
        self.assertIsNone(rewrite('vsel128','v126,v10,v11',True))

    def test_vadduhs(self):
        self.check_binary_intrinsic('vadduhs','adds_epu16')

    def test_sthux(self):
        self.assertEqual(rewrite('sthux','r31,r31,r3',True),[
            'update_address = ctx.r31.u64 + ctx.r3.u64;',
            'PPC_STORE_U16(uint32_t(update_address), ctx.r31.u16);',
            'ctx.r31.u64 = update_address;'])
        self.assertIsNone(rewrite('sthux','r3,r0,r4',True))

    def test_lhau(self):
        self.assertEqual(rewrite('lhau','r3,-2(r31)',True),[
            'ctx.r3.u64 = int64_t(int16_t(PPC_LOAD_U16(uint32_t(ctx.r31.u32 + (-2)))));',
            'ctx.r31.u64 = ctx.r31.u64 + uint64_t(int64_t(-2));'])
        for args in ('r3,2(r0)','r3,2(r3)','r3,32768(r4)','r3,-32769(r4)'):
            self.assertIsNone(rewrite('lhau',args,True))

    def test_vpkswus128(self):
        self.check_binary_intrinsic('vpkswus128','packus_epi32')

    def test_lfdux(self):
        self.assertEqual(rewrite('lfdux','f3,r31,r31',True),[
            'update_address = ctx.r31.u64 + ctx.r31.u64;',
            'ctx.f3.u64 = PPC_LOAD_U64(uint32_t(update_address));',
            'ctx.r31.u64 = update_address;'])
        self.assertIsNone(rewrite('lfdux','f3,r0,r4',True))

    def test_vpkuhus128(self):
        self.assertEqual(rewrite('vpkuhus128','v127,v126,v127',True),[
            'ctx.v127 = core::pack_unsigned_halfwords(ctx.v126, ctx.v127);'])

    def test_vsrab(self):
        self.assertEqual(rewrite('vsrab','v1,v1,v2',True),[
            'ctx.v1 = core::shift_right_bytes(ctx.v1, ctx.v2);'])

    def test_vminuw(self):
        self.check_binary_intrinsic('vminuw','min_epu32')

    def test_vcmpgtuw(self):
        self.assertEqual(rewrite('vcmpgtuw','v1,v1,v2',True),[
            'ctx.v1 = core::compare_unsigned_words(ctx.v1, ctx.v2);'])

    def test_lvehx(self):
        for base in ('0','r0','r31'):
            address=('ctx.r31.u32 + ' if base=='r31' else '')+'ctx.r30.u32'
            self.assertEqual(rewrite('lvehx',f'v11,{base},r30',True),[
                f'ea = {address};',
                'ctx.v11.u16[7 - ((ea & 15) >> 1)] = PPC_LOAD_U16(ea & ~1u);'])

    def test_vsubuhs(self):
        self.check_binary_intrinsic('vsubuhs','subs_epu16')

    def test_vpkuwus128(self):
        self.assertEqual(rewrite('vpkuwus128','v127,v126,v127',True),[
            'ctx.v127 = core::pack_unsigned_words(ctx.v126, ctx.v127);'])

    def test_vmaxuw(self):
        self.check_binary_intrinsic('vmaxuw','max_epu32')

    def test_stfdux(self):
        self.assertEqual(rewrite('stfdux','f3,r31,r31',True),[
            'update_address = ctx.r31.u64 + ctx.r31.u64;',
            'PPC_STORE_U64(uint32_t(update_address), ctx.f3.u64);',
            'ctx.r31.u64 = update_address;'])
        self.assertIsNone(rewrite('stfdux','f3,r0,r4',True))

    def test_mullhwu_record(self):
        self.assertEqual(rewrite('mullhwu.','r8,r8,r31',True),[
            'ctx.r8.u64 = uint32_t(ctx.r8.u16) * uint32_t(ctx.r31.u16);',
            'ctx.cr0.compare<int32_t>(ctx.r8.s32, 0, ctx.xer);'])

    def test_pinned_mullhwu_alias_is_vmx128_on_xenon(self):
        expected=['simde_mm_store_si128((simde__m128i*)ctx.v8.u8, simde_mm_alignr_epi8('
                  'simde_mm_load_si128((const simde__m128i*)ctx.v8.u8), '
                  'simde_mm_load_si128((const simde__m128i*)ctx.v63.u8), 4));']
        self.assertEqual(rewrite('mullhwu.','r8,r8,r31',True,0x82A054FC),expected)
        self.assertEqual(rewrite('vsldoi128','v8,v8,v63,12',True),expected)
        self.assertIn('ctx.cr0.compare',rewrite('mullhwu.','r8,r8,r31',True,0x82A054F8)[1])
        self.assertIn('ctx.cr0.compare',rewrite('mullhwu.','r8,r8,r30',True,0x82A054FC)[1])
        self.assertIsNone(rewrite('mullhwu.','r8,r8,r31',False,0x82A054FC))
        self.assertIsNone(rewrite('vsldoi128','v8,v8,v63,16',True))

    def test_a9_rejects_unmatched_and_supported_forms(self):
        ops=('stbux','vcfpuxws128','vcmpgtsw.','vaddsws','lfsux','vmaxuh','vminuh',
             'vpkuwum128','vaddsbs','vslo128','vcmpgtsh.','vsel128','vadduhs','sthux',
             'lhau','vpkswus128','lfdux','vpkuhus128','vsrab','vminuw','vcmpgtuw',
             'lvehx','vsubuhs','vpkuwus128','vmaxuw','stfdux','mullhwu.')
        for op in (*ops,'unmapped'):
            with self.subTest(op=op):
                self.assertIsNone(rewrite(op,'invalid',True))
                for args in ('v1,v2,v3','v1,v2,0','v1,v2,v3,v1','r3,r4,r5','f1,r4,r5','r3,2(r4)'):
                    self.assertIsNone(rewrite(op,args,False))

    def test_decoder_pack_compare_and_variable_halfword_shifts(self):
        self.assertEqual(rewrite('vsrh','v1,v0,v12',True),[
            'ctx.v1 = core::shift_right_halfwords(ctx.v0, ctx.v12);'])
        self.assertEqual(rewrite('vrlh','v10,v12,v12',True),[
            'ctx.v10 = core::rotate_halfwords(ctx.v12, ctx.v12);'])
        packed=rewrite('vpkswss','v14,v15,v16',True)[0]
        self.assertIn('simde_mm_packs_epi32',packed)
        self.assertLess(packed.index('ctx.v16.u8'),packed.index('ctx.v15.u8'))
        self.assertIn('simde_mm_cmpeq_epi16',rewrite('vcmpequh','v14,v15,v16',True)[0])
        self.assertEqual(rewrite('vsrah','v14,v14,v15',True),[
            'ctx.v14 = core::shift_halfwords<true>(ctx.v14, ctx.v15);'])
        self.assertEqual(rewrite('vslh','v15,v14,v15',True),[
            'ctx.v15 = core::shift_halfwords<false>(ctx.v14, ctx.v15);'])
        self.assertIsNone(rewrite('vmaxsh.','v14,v15,v16',True))
        recorded=rewrite('vcmpequh.','v23,v0,v8',True)
        self.assertEqual(recorded[0],rewrite('vcmpequh','v23,v0,v8',True)[0])
        self.assertEqual(recorded[1:],[
            'ctx.cr6.lt = (ctx.v23.u64[0] & ctx.v23.u64[1]) == UINT64_MAX;',
            'ctx.cr6.gt = 0;',
            'ctx.cr6.eq = (ctx.v23.u64[0] | ctx.v23.u64[1]) == 0;',
            'ctx.cr6.so = 0;'])
        for op,intrinsic in [('vpkswss128','packs_epi32'),('vpkshss128','packs_epi16'),
                             ('vmaxsh','max_epi16'),('vminsh','min_epi16'),
                             ('vcmpgtsh','cmpgt_epi16'),('vsububm','sub_epi8'),('vavguh','avg_epu16')]:
            line=rewrite(op,'v62,v21,v0',True)[0]
            self.assertIn(f'simde_mm_{intrinsic}',line)
            self.assertIn('ctx.v62.u8',line)
            if op.startswith('vpk'): self.assertLess(line.index('ctx.v0.u8'),line.index('ctx.v21.u8'))
            else: self.assertLess(line.index('ctx.v21.u8'),line.index('ctx.v0.u8'))

    def test_condition_bit_or_and_or_complement(self):
        self.assertEqual(rewrite('cror','4*cr1+eq,gt,4*cr6+eq',True),[
            'ctx.cr1.eq = (ctx.cr0.gt | ctx.cr6.eq) & 1;'])
        self.assertEqual(rewrite('crorc','eq,4*cr1+eq,4*cr5+lt',True),[
            'ctx.cr0.eq = (ctx.cr1.eq | !ctx.cr5.lt) & 1;'])
        self.assertEqual(rewrite('crorc','so,so,so',True),[
            'ctx.cr0.so = (ctx.cr0.so | !ctx.cr0.so) & 1;'])
        self.assertIsNone(rewrite('cror','eq,4*cr8+eq,gt',True))
        self.assertIsNone(rewrite('cror','eq,lt,gt',False))

    def test_texture_observer_preserves_prologue_and_return(self):
        body='\tPPC_FUNC_PROLOGUE();\n\t// blr \n\treturn;\n'
        with patch.dict(TEXTURE_OBSERVERS,{'fixture':hashlib.sha256(body.encode()).hexdigest()}):
            observed=observe_texture_return(body,'fixture')
            self.assertTrue(observed.startswith('\tPPC_FUNC_PROLOGUE();\n'))
            self.assertIn('uint64_t(ctx.r1.u32)+148',observed)
            self.assertIn('core::texture_created(ctx.r3.s32,texture_output);\n\treturn;',observed)
            with self.assertRaises(ValueError): observe_texture_return(body+'changed','fixture')

    def test_halfword_vector_immediates_and_saturated_subtract(self):
        for value in (-16,-1,0,15):
            self.assertEqual(rewrite('vspltish',f'v13,{value}',True),[
                'ctx.v13 = PPCVRegister{.s16 = {'+', '.join([str(value)]*8)+'}};'])
        self.assertIsNone(rewrite('vspltish','v13,16',True))
        self.assertIsNone(rewrite('vspltish','v13,-17',True))
        self.assertIn('simde_mm_subs_epi16',rewrite('vsubshs','v14,v14,v15',True)[0])
        self.assertIsNone(rewrite('vsubshs','v14,v14,v15',False))
    def test_indexed_word_load_captures_old_index(self):
        self.assertEqual(rewrite('lwzux','r3,r31,r3',True),[
            'update_address = ctx.r31.u64 + ctx.r3.u64;',
            'ctx.r3.u64 = PPC_LOAD_U32(uint32_t(update_address));',
            'ctx.r31.u64 = update_address;'])
        self.assertIsNone(rewrite('lwzux','r3,r0,r4',True))
        self.assertIsNone(rewrite('lwzux','r3,r3,r4',True))
        self.assertIsNone(rewrite('lwzux','r3,r4,r5',False))
        self.assertEqual(rewrite('lbzux','r3,r31,r3',True),[
            'update_address = ctx.r31.u64 + ctx.r3.u64;',
            'ctx.r3.u64 = PPC_LOAD_U8(uint32_t(update_address));',
            'ctx.r31.u64 = update_address;'])
        self.assertIsNone(rewrite('lbzux','r3,r0,r4',True))
        self.assertIsNone(rewrite('lbzux','r3,r3,r4',True))
        self.assertEqual(rewrite('ldux','r3,r31,r3',True),[
            'update_address = ctx.r31.u64 + ctx.r3.u64;',
            'ctx.r3.u64 = PPC_LOAD_U64(uint32_t(update_address));',
            'ctx.r31.u64 = update_address;'])
        self.assertEqual(rewrite('stdux','r31,r31,r3',True),[
            'update_address = ctx.r31.u64 + ctx.r3.u64;',
            'PPC_STORE_U64(uint32_t(update_address), ctx.r31.u64);',
            'ctx.r31.u64 = update_address;'])
        self.assertIsNone(rewrite('ldux','r3,r3,r4',True))
        self.assertIsNone(rewrite('stdux','r3,r0,r4',True))
        self.assertEqual(rewrite('lhzux','r3,r31,r3',True),[
            'update_address = ctx.r31.u64 + ctx.r3.u64;',
            'ctx.r3.u64 = PPC_LOAD_U16(uint32_t(update_address));',
            'ctx.r31.u64 = update_address;'])
        self.assertIsNone(rewrite('lhzux','r3,r0,r4',True))
        self.assertIsNone(rewrite('lhzux','r3,r3,r4',True))

    def test_addc_plain_form(self):
        self.assertEqual(rewrite('addc','r3,r3,r4',True),['core::addc(ctx.r3.u64, ctx.r3.u64, ctx.r4.u64, ctx.xer.ca);'])
        self.assertIsNone(rewrite('addc.','r3,r3,r4',True))
        self.assertIsNone(rewrite('addc','r3,r3,r4',False))

    def test_double_store_update(self):
        self.assertEqual(rewrite('stfdu','f3,-8(r31)',True),[
            'PPC_STORE_U64(uint32_t(ctx.r31.u32 + (-8)), ctx.f3.u64);',
            'ctx.r31.u64 = ctx.r31.u64 + uint64_t(int64_t(-8));'])
        self.assertIsNone(rewrite('stfdu','f3,8(r0)',True))
        self.assertIsNone(rewrite('stfdu','f3,-32769(r4)',True))
        self.assertIsNone(rewrite('stfdu','f3,8(r4)',False))

    def test_double_load_update(self):
        self.assertEqual(rewrite('lfdu','f3,-8(r31)',True),[
            'ctx.f3.u64 = PPC_LOAD_U64(uint32_t(ctx.r31.u32 + (-8)));',
            'ctx.r31.u64 = ctx.r31.u64 + uint64_t(int64_t(-8));'])
        self.assertIsNone(rewrite('lfdu','f3,8(r0)',True))
        self.assertIsNone(rewrite('lfdu','f3,32768(r4)',True))
        self.assertIsNone(rewrite('lfdu','f3,8(r4)',False))

    def test_shader_observation_keeps_original_return(self):
        body='\t// blr \n\treturn;\n'
        with patch.dict(SHADER_OBSERVERS,{'fixture':hashlib.sha256(body.encode()).hexdigest()}):
            self.assertEqual(observe_shader_return(body,'fixture'),
                '\t// blr \n\tcore::shader_created(ctx.r3.u32);\n\treturn;\n')
            with self.assertRaises(ValueError): observe_shader_return(body+'\n','fixture')

    def test_capture_observer_preserves_returns_and_full_arguments(self):
        body='\tPPC_FUNC_PROLOGUE();\n\tif (ctx.r3.u32) {\n\treturn;\n\t}\n\treturn;\n'
        pin=hashlib.sha256(body.encode()).hexdigest()
        with patch.dict(CAPTURE_OBSERVERS, {'sub_824FAB08':pin}):
            result=observe_capture(body,'sub_824FAB08')
            self.assertEqual(result.count('core::capture_leave(capture_call,ctx.r3.u32);'),2)
            self.assertEqual(result.count('\treturn;\n'),2)
            self.assertIn('ctx.r10.u64}',result)
            self.assertIn('ctx.f1.u64,ctx.r1.u32',result)
            with self.assertRaises(ValueError): observe_capture(body+'changed','sub_824FAB08')
        self.assertEqual(observe_capture(body,'unobserved'),body)

    def test_count_only_and_entry_only_capture_skip_production_scope_work(self):
        body='\tPPC_FUNC_PROLOGUE();\n\treturn;\n'
        for pc in ('824EB758', '824EB830', '824EB908', '824EB968', '824EB9C8', '824EBA20', '82500B38'):
            name='sub_'+pc
            with patch.dict(CAPTURE_OBSERVERS, {name:hashlib.sha256(body.encode()).hexdigest()}):
                result=observe_capture(body,name)
                self.assertEqual(result.count('#if CORE_CAPTURE_MODE >= 2\n'),2)
                self.assertIn('core::capture_leave(capture_call,ctx.r3.u32);',result)
                self.assertEqual(result.count('\treturn;\n'),1)
        for pc in ('82508890', '825084F8'):
            name='sub_'+pc
            with patch.dict(CAPTURE_OBSERVERS, {name:hashlib.sha256(body.encode()).hexdigest()}):
                result=observe_capture(body,name)
                self.assertIn('core::capture_enter(',result)
                self.assertNotIn('core::capture_leave(',result)
                self.assertIn('ctx.r4.u64',result)
                self.assertEqual(result.count('\treturn;\n'),1)

    def test_inline_capture_follows_completed_store(self):
        anchor='\tPPC_STORE_U64(ctx.r11.u32 + 8, ctx.r9.u64);\n'
        body='first_store();\n'+anchor+'next_operation();\n'
        with patch.dict(CAPTURE_OBSERVERS, {'sub_8243D728':hashlib.sha256(body.encode()).hexdigest()}):
            result=observe_capture(body,'sub_8243D728')
            self.assertLess(result.index(anchor),result.index('core::capture_constants(ctx.r11.u32);'))
            self.assertLess(result.index('core::capture_constants'),result.index('next_operation'))
            with self.assertRaises(ValueError): observe_capture(body+anchor,'sub_8243D728',body)

    def test_mask_reader_observers_have_pinned_balanced_production_boundaries(self):
        body='\tPPC_FUNC_PROLOGUE();\n\tif (ctx.r3.u32) {\n\treturn;\n\t}\n\treturn;\n'
        for name in PROBE_ONLY_OBSERVERS:
            self.assertIn(name, CAPTURE_OBSERVERS)
            with patch.dict(CAPTURE_OBSERVERS, {name:hashlib.sha256(body.encode()).hexdigest()}):
                observed=observe_capture(body, name)
                self.assertEqual(observed.count('#if CORE_CAPTURE_MODE || CORE_LIVE_COMMANDS\n'), 3)
                self.assertEqual(observed.count('core::capture_leave('), 2)
                self.assertNotIn('#if CORE_CAPTURE_MODE >= 2\n', observed)
                with self.assertRaises(ValueError): observe_capture(body+'changed', name)
        raw=ROOT/'private/raw'
        if not raw.is_dir():
            return
        found={}
        for path in raw.glob('ppc_recomp.*.cpp'):
            for name, original in re.findall(r'PPC_FUNC_IMPL\(__imp__(\w+)\) \{\n(.*?)^\}\n', path.read_text(), re.M|re.S):
                if name in PROBE_ONLY_OBSERVERS:
                    found[name]=hashlib.sha256(original.encode()).hexdigest()
                    self.assertTrue(original.startswith('\tPPC_FUNC_PROLOGUE();\n'))
                    self.assertEqual(original.count('\treturn;\n'), 1)
        self.assertEqual(found, {name:CAPTURE_OBSERVERS[name] for name in PROBE_ONLY_OBSERVERS})

    def test_single_load_update(self):
        self.assertEqual(rewrite('lfsu','f3,-4(r31)',True),[
            'ctx.f3.u64 = core::single_to_double_bits(PPC_LOAD_U32(uint32_t(ctx.r31.u32 + (-4))));',
            'ctx.r31.u64 = ctx.r31.u64 + uint64_t(int64_t(-4));'])
        self.assertIsNone(rewrite('lfsu','f3,4(r0)',True))
        self.assertIsNone(rewrite('lfsu','f3,32768(r4)',True))
        self.assertIsNone(rewrite('lfsu','f3,4(r4)',False))

    def test_addme_requires_plain_unsupported_form(self):
        self.assertEqual(rewrite('addme','r3,r3',True),['ctx.r3.u64 = core::addme(ctx.r3.u64, ctx.xer.ca);'])
        self.assertIsNone(rewrite('addme.','r3,r4',True))
        self.assertIsNone(rewrite('addme','r3,r4',False))

    def test_coherency_preserves_comments_and_scalar_work(self):
        body='\t// li r3,0\n\tbefore();\n\t// li r4,1\n\thardware();\nloc_1008:\n\t// blr \n\tafter();\n'
        digest=hashlib.sha256(body.encode()).hexdigest()
        with patch.dict(COHERENCY,{'fixture':(0x1004,0x1008,digest)}):
            result=replace_resource_coherency(body,'fixture',0x1000)
            self.assertIn('before();',result); self.assertIn('after();',result)
            self.assertNotIn('hardware();',result)
            self.assertIn('core::resource_coherency(ctx.r26.u32, ctx.r23.u32, ctx.r24.u32);',result)
            self.assertEqual(result.count('//'),body.count('//'))
            with self.assertRaises(ValueError): replace_resource_coherency(body+'changed','fixture',0x1000)
        self.assertEqual(replace_resource_coherency(body,'other',0x1000),body)

    def test_only_verified_host_bodies_are_removed(self):
        text=''.join(f'PPC_FUNC({name}) {{\n original();\n}}\n' for name in sorted(HOST_HOOKS))+'PPC_FUNC(sub_82500B38) {\n defaults();\n}\n'
        self.assertEqual(remove_host_hooks(text),'PPC_FUNC(sub_82500B38) {\n defaults();\n}\n')
        self.assertIn('sub_824F4CF0(ctx, base);',remove_host_hooks('sub_824F4CF0(ctx, base);'))

    def test_rejects_local_register_families_and_allows_return_addresses(self):
        for register in ['cr0','xer','ctr','r0','r2','r11','r12','f0','f14','v14','v63','v127'] + [f'r{i}' for i in range(14,32)]:
            self.assertTrue(guard.FORBIDDEN.search(f'ctx . {register};'),register)
        self.assertFalse(guard.FORBIDDEN.search('ctx.r1; ctx.r3; ctx.r13; ctx.f1; ctx.v13; ctx.lr; ctx.msr;'))

    def test_generator_flags_are_off(self):
        config=tomllib.loads((ROOT/'config/recomp.toml').read_text())['main']
        for flag in ('skip_lr','skip_msr','ctr_as_local','xer_as_local','reserved_as_local',
                     'cr_as_local','non_argument_as_local','non_volatile_as_local'):
            self.assertIs(config[flag],False,flag)

    def test_instruction_rewrites(self):
        self.assertEqual(rewrite('vcmpbfp128','v64,v65,v66',False),['ctx.v64 = core::compare_bounds(ctx.v65, ctx.v66);'])
        self.assertEqual(rewrite('vupkd3d128','v64,v64,12',False),['ctx.v64 = core::unpack_half(ctx.v64, 2);'])
        self.assertIsNone(rewrite('vupkd3d128','v64,v64,16',False))
        self.assertIsNone(rewrite('eqv','r3,r4,r5',False))
        self.assertEqual(rewrite('bdzf','4*cr6+eq,0x82400000',True),['if (core::counter_zero_false(ctx.ctr.u64, ctx.cr6.eq)) goto loc_82400000;'])
        self.assertIsNone(rewrite('stfsu','f1,32768(r3)',True))
        self.assertEqual(rewrite('stfsu','f1,-4(r31)',True),['core::store_single(uint32_t(ctx.r31.u32 + (-4)), ctx.f1.u64);','ctx.r31.u64 = ctx.r31.u64 + uint64_t(int64_t(-4));'])

    def test_halfword_update(self):
        self.assertEqual(rewrite('sthu','r3,2(r3)',True),[
            'PPC_STORE_U16(uint32_t(ctx.r3.u32 + (2)), ctx.r3.u16);',
            'ctx.r3.u64 = ctx.r3.u64 + uint64_t(int64_t(2));'])
        self.assertIsNone(rewrite('sthu','r3,2(r0)',True))
        self.assertIsNone(rewrite('sthu','r3,32768(r4)',True))
        self.assertIsNone(rewrite('sthu','r3,2(r4)',False))

    def test_halfword_load_update(self):
        self.assertEqual(rewrite('lhzu','r9,12(r10)',True),[
            'ctx.r9.u64 = PPC_LOAD_U16(uint32_t(ctx.r10.u32 + (12)));',
            'ctx.r10.u64 = ctx.r10.u64 + uint64_t(int64_t(12));'])
        for operands in ('r3,2(r0)','r3,2(r3)','r3,-32769(r4)'):
            self.assertIsNone(rewrite('lhzu',operands,True))
