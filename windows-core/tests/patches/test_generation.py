"""Exercise orchestration with synthetic inputs; never run prepare or XenonRecomp."""
import json
from pathlib import Path
import subprocess
import sys
import shutil
import uuid
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'tools/patches'))
import generate
from generation_paths import ROOT, generation_path


class GenerationTests(unittest.TestCase):
    def test_shared_private_and_resolved_junction_target_are_rejected(self):
        for private in (ROOT/'private', (ROOT/'private').resolve()):
            for target in (private, private/'m14-32-9', private/'raw/../generated'):
                with self.subTest(target=target), self.assertRaisesRegex(ValueError, 'shared private'):
                    generation_path(target)
        self.assertEqual(generation_path(ROOT/'build/m14-32-9'), (ROOT/'build/m14-32-9').resolve())

    def test_variant_cache_fences_and_failed_generation(self):
        root = ROOT/'build'/('m14-test-'+uuid.uuid4().hex)
        root.mkdir(parents=True)
        self.addCleanup(shutil.rmtree, root)
        inputs, output, tool = root/'inputs', root/'variant', root/'tool.exe'
        (inputs/'image').mkdir(parents=True)
        (inputs/'image/complete.txt').write_text('fixture')
        tool.write_bytes(b'fixture')
        manifest = {'aspect': '32:9', 'continuations': []}

        def import_set(patch_file, xex, image, build, aspect, hash_tool):
            self.assertEqual((xex, image, build), (inputs/'default.xex', inputs/'image', output))
            (build/'code-image.bin').write_bytes(b'overlay')
            (build/'manifest.json').write_text(json.dumps(manifest))
            return manifest

        def run(command, **kwargs):
            if command[1].endswith('prepare.py'):
                self.assertEqual(command[command.index('--private-dir')+1], str(output))
                self.assertIn('--code-image', command)
                self.assertIn('--patch-manifest', command)
            else:
                self.assertTrue(command[1].endswith('finish_generation.py'))
                self.assertEqual(command[2], str(output))
                self.assertEqual(command[command.index('--input-dir')+1], str(output))
                (output/'generated').mkdir(exist_ok=True)
                (output/'generated/complete.txt').write_text('finished')

        argv = ['generate.py', '--aspect', '32:9', '--patch-file', str(inputs/'synthetic.patch.toml'), '--build-dir', str(output),
                '--input-dir', str(inputs), '--tool', str(tool)]
        with patch.object(generate.patches, 'import_set', side_effect=import_set) as importer, \
                patch.object(generate.subprocess, 'run', side_effect=run) as runner:
            for fences, calls in [('OFF', 2), ('OFF', 0), ('ON', 2), ('OFF', 2)]:
                runner.reset_mock()
                with patch.object(sys, 'argv', argv+['--guest-fences', fences]):
                    generate.main()
                self.assertEqual(runner.call_count, calls)
                if calls:
                    self.assertEqual(runner.call_args.args[0][-2:], ['--guest-fences', fences])
                self.assertEqual((output/'image/image.bin').read_bytes(), b'overlay')
                self.assertEqual(json.loads((output/'generated/patch_manifest.json').read_text()), manifest)
            self.assertEqual(importer.call_count, 4)  # Live source is checked on cache hits too.

            with patch.object(sys, 'argv', argv+['--guest-fences', 'ON']):
                runner.side_effect = subprocess.CalledProcessError(1, 'mocked generation')
                with self.assertRaises(subprocess.CalledProcessError):
                    generate.main()
                self.assertFalse((output/'generated/complete.txt').exists())
                runner.side_effect = run
                runner.reset_mock()
                generate.main()
                self.assertEqual(runner.call_count, 2)


if __name__ == '__main__':
    unittest.main()
