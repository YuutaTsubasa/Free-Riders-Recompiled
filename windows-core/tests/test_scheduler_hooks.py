from pathlib import Path
import re
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from finish_generation import install_scheduler_hooks, SCHEDULER_HOOKS
from register_locals import parse


class SchedulerHooksTest(unittest.TestCase):
    def test_guarded_hook_reinstallation_without_private_image(self):
        hook={'function':'sub_80000000','address':0x80000000,'instruction':'beq cr6,0x80000008',
              'name':'GuardMidAsmHook','jump_address_on_true':0x80000008}
        body='\tPPC_FUNC_PROLOGUE();\n\t// beq cr6,0x80000008\n\tif (ctx.cr6.eq) goto loc_80000008;\nloc_80000008:\n\treturn;\n'
        with patch('finish_generation.SCHEDULER_HOOKS',[hook]):
            installed=install_scheduler_hooks(body,hook['function'])
            self.assertEqual(installed.count('GuardMidAsmHook()'),1)
            self.assertEqual(install_scheduler_hooks(installed,hook['function']),installed)

    def test_pinned_sites_in_prepared_raw(self):
        addresses = [h['address'] for h in SCHEDULER_HOOKS]
        self.assertEqual(len(addresses), len(set(addresses)))  # XenonRecomp accepts one hook per instruction.
        raw = ROOT / 'private/raw'
        if not raw.is_dir():
            self.skipTest('local image unavailable')
        expected = {h['function'] for h in SCHEDULER_HOOKS}
        found = set()
        for path in raw.glob('ppc_recomp.*.cpp'):
            for name, body in re.findall(r'PPC_FUNC_IMPL\(__imp__(\w+)\) \{\n(.*?)^\}\n', path.read_text(), re.M | re.S):
                if name not in expected:
                    continue
                installed = install_scheduler_hooks(body, name)
                self.assertEqual(install_scheduler_hooks(installed, name), installed)
                # The ordinary localization parser must accept the explicit hook operands.
                parsed = parse((f'PPC_FUNC({name}) {{\n' + installed + '}\n').splitlines())
                self.assertEqual(len(parsed), 1)
                if name == 'sub_823B5D40':
                    call = installed.index('\tsub_824D0B10(ctx, base);')
                    done = installed.index('\tWorkShareWaitDoneMidAsmHook(ctx.r3);')
                    label = installed.index('loc_823B5EA0:')
                    self.assertLess(call, done)
                    self.assertLess(done, label)
                    self.assertNotIn('HelperQueueTakeMidAsmHook', installed)
                if name == 'sub_8249F048':
                    self.assertLess(installed.index('RaceWaitMidAsmHook(ctx.r3)'), installed.index('\tsub_824D0150(ctx, base);'))
                    self.assertLess(installed.index('\tsub_824D0150(ctx, base);'), installed.index('RaceWaitDoneMidAsmHook(ctx.r3)'))
                if name in ('sub_8249EF00', 'sub_823B60C0'):
                    done = 'RaceWorkerDoneMidAsmHook' if name == 'sub_8249EF00' else 'HelperDoneMidAsmHook'
                    self.assertLess(installed.index(done), installed.index('\tsub_824D0B18(ctx, base);'))
                    self.assertLess(installed.index('\tsub_824D0B18(ctx, base);'), installed.index('\tsub_824CFF68(ctx, base);'))
                    self.assertEqual(installed.count('WorkerCycleMidAsmHook();'), 2)
                    self.assertLess(installed.index('WorkerCycleMidAsmHook();'), installed.index('loc_' + ('8249EF18' if name == 'sub_8249EF00' else '823B60E4') + ':'))
                    self.assertLess(installed.index('\tsub_824CFF68(ctx, base);'), installed.rindex('WorkerCycleMidAsmHook();'))
                # Fail closed if a configured instruction no longer matches.
                hook = next(h for h in SCHEDULER_HOOKS if h['function'] == name)
                changed = body.replace('// ' + hook['instruction'], '// unexpected instruction', 1)
                with self.assertRaises(ValueError):
                    install_scheduler_hooks(changed, name)
                found.add(name)
        self.assertEqual(found, expected)


if __name__ == '__main__':
    unittest.main()
