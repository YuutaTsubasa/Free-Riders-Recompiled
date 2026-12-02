import hashlib
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from finish_generation import INPUT_HOOKS, remove_host_hooks, check_generated_input_hooks


class InputHooksTest(unittest.TestCase):
    def test_wrapped_body_keeps_original_and_callers(self):
        for name in INPUT_HOOKS:
            text = f'PPC_FUNC({name}) {{\n\treturn;\n}}\nPPC_FUNC(other) {{\n\t{name}(ctx, base);\n}}\n'
            wrapped = remove_host_hooks(text)
            self.assertIn(f'PPC_FUNC(core_original_{name})', wrapped)
            self.assertIn(f'\t{name}(ctx, base);', wrapped)
            self.assertNotIn(f'PPC_FUNC({name})', wrapped)

    def test_pinned_hook_bodies_if_local_image_available(self):
        raw = ROOT / 'private/raw'
        if not raw.is_dir():
            self.skipTest('local image is not available')
        found = {}
        expected = {**{name:pin for name,pin in INPUT_HOOKS.items() if isinstance(pin,str)}, 'sub_824C39C8':
                    'f3f8034b7c962c2a0504b59e57fc1db6771bfe7c5c540e25e594ad5a90e1c05e'}
        for path in raw.glob('ppc_recomp.*.cpp'):
            for name, body in re.findall(r'PPC_FUNC_IMPL\(__imp__(\w+)\) \{\n(.*?)^\}\n', path.read_text(), re.M | re.S):
                if name in expected:
                    found[name] = hashlib.sha256(body.encode()).hexdigest()
                if name == 'sub_824C39C8':
                    self.assertIn('// bl 0x824d0b18\n\tWorkerDoneMidAsmHook();\n'
                                  '\tctx.lr = 0x824C3A3C;\n\tsub_824D0B18(ctx, base);\n'
                                  '\t// li r3,-2\n\tctx.r3.s64 = -2;\n'
                                  '\t// bl 0x824cff68', body)
        self.assertEqual(found, expected)

    def test_generated_pins_check_full_body_before_renaming(self):
        name='sub_823F5880'
        body='\tPPC_FUNC_PROLOGUE();\n\treturn;\n'
        saved=INPUT_HOOKS[name]
        try:
            INPUT_HOOKS[name]={'generated_sha256':hashlib.sha256(body.encode()).hexdigest()}
            text=f'PPC_FUNC({name}) {{\n{body}}}\n'
            self.assertEqual(check_generated_input_hooks(text.replace('\n','\r\n')), {name})
            with self.assertRaisesRegex(ValueError, 'original body changed'):
                check_generated_input_hooks(text.replace('return;', 'ctx.r3.u64=8; return;'))
            self.assertIn(f'PPC_FUNC(core_original_{name})', remove_host_hooks(text))
        finally:
            INPUT_HOOKS[name]=saved

    def test_radial_blur_hook_skips_only_its_draw(self):
        self.assertIn('sub_82446B80', INPUT_HOOKS)
        self.assertNotIn('sub_82446610', INPUT_HOOKS)
        self.assertNotIn('sub_82447580', INPUT_HOOKS)
        source = (ROOT / 'src/graphics_hooks.cpp').read_text()
        hook = re.search(r'^PPC_FUNC\(sub_82446B80\) \{\n(.*?)^\}\n', source, re.M | re.S)
        self.assertIsNotNone(hook)
        self.assertIn('radial_blur_config()', hook[1])
        self.assertIn('if (enabled) core_original_sub_82446B80(ctx,base);', hook[1])
        self.assertIn('PPC_FUNC(core_original_sub_82446B80);', source)

    def test_generation_does_not_target_private(self):
        cmake = (ROOT / 'CMakeLists.txt').read_text()
        self.assertIn('set(GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)', cmake)
        self.assertNotIn('include(private/generated/sources.cmake)', cmake)

    def test_photo_hook_skips_only_pause_draw(self):
        self.assertIn('sub_822724B0', INPUT_HOOKS)
        self.assertNotIn('sub_82272430', INPUT_HOOKS)
        source = (ROOT / 'src/nui_hooks.cpp').read_text()
        hook = re.search(r'^PPC_FUNC\(sub_822724B0\) \{\n(.*?)^\}\n', source, re.M | re.S)
        self.assertEqual(hook[1].strip(),
                         'if(!core::live::photo::mode.active.load(std::memory_order_relaxed))core_original_sub_822724B0(ctx,base);')
        self.assertIn('ORIGINAL(sub_822724B0);', source)

    def test_photo_ring_blank_draw_hooks_are_pinned(self):
        source = (ROOT / 'src/photo_ring.cpp').read_text()
        for name in ('sub_823F2880', 'sub_823F2318', 'sub_8223CE58'):
            self.assertIn('generated_sha256', INPUT_HOOKS[name])
            self.assertIn(f'PPC_FUNC(core_original_{name});', source)
            self.assertIn(f'PPC_FUNC({name}) {{', source)


if __name__ == '__main__':
    unittest.main()
