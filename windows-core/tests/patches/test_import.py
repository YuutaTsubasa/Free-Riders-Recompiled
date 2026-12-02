import copy
from pathlib import Path
import struct
import sys
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'tools/patches'))
import import_patches as p

SOURCE = b'''title_id = "5345084D"
hash = ["0123456789ABCDEF"]
[[patch]] # comments are parsed by tomllib
name = "camera"
is_enabled = true
[[patch.f32]]
address = 0x1000
value = 3.5555556 # 32:9
[[patch]]
name = "code"
is_enabled = false
[[patch.be32]]
address = 0x2000
value = 0x60000000 # nop
'''


class ImportTests(unittest.TestCase):
    def test_types_comments_disabled(self):
        hashes, groups = p.parse_patches(SOURCE)
        self.assertEqual(hashes, ['0123456789ABCDEF'])
        self.assertEqual(groups[0]['entries'][0]['bytes'], struct.pack('>f', 3.5555556).hex())
        self.assertFalse(groups[1]['enabled'])
        self.assertEqual(groups[1]['entries'][0]['bytes'], '60000000')

    def test_reject_invalid_entries_even_when_disabled(self):
        for old, new in [(b'patch.be32', b'patch.be64'), (b'0x2000', b'0x2001'), (b'0x60000000', b'0x100000000'),
                         (b'is_enabled = false', b'is_enabled = "false"'), (b'3.5555556', b'nan')]:
            with self.subTest(new=new), self.assertRaises((ValueError, OverflowError)):
                p.parse_patches(SOURCE.replace(old,new))

    def test_classification_and_padding_rejection(self):
        groups = p.parse_patches(SOURCE)[1]
        sections = [{'name': '.rdata', 'address': 0x1000, 'size': 4, 'executable': False},
                    {'name': '.text', 'address': 0x2000, 'size': 4, 'executable': True}]
        with patch.object(p.analyse_switches.Image, 'pdata', return_value={0x2000:0x2004}):
            p.classify(groups, bytes(0x1004), 0x1000, sections)
            self.assertEqual(groups[0]['entries'][0]['classification'], 'data')
            self.assertEqual(groups[1]['entries'][0]['function'], 'sub_00002000')
            self.assertEqual(groups[1]['entries'][0]['classification'], 'code')
            groups[0]['entries'][0]['address'] = 0x1004
            with self.assertRaisesRegex(ValueError, 'outside a unique PE section'):
                p.classify(groups, bytes(0x1004), 0x1000, sections)

    def test_enabled_overlap_rejected(self):
        groups = p.parse_patches(SOURCE)[1]
        duplicate = copy.deepcopy(groups[0]); duplicate['name'] = 'duplicate'
        with patch.object(p.analyse_switches.Image, 'pdata', return_value={}):
            with self.assertRaisesRegex(ValueError, 'overlapping enabled'):
                p.classify([groups[0], duplicate], bytes(4), 0x1000,
                           [{'name': '.data','address':0x1000,'size':4,'executable':False}])

    def test_master_input_and_texture_observers_are_special(self):
        for hooks in (p.finish_generation.INPUT_HOOKS, p.finish_generation.TEXTURE_OBSERVERS):
            address = int(next(iter(hooks)).removeprefix('sub_'), 16)
            groups = [{'enabled': True, 'entries': [dict(address=address, bytes='60000000')]}]
            with patch.object(p.analyse_switches.Image, 'pdata', return_value={address: address+4}):
                p.classify(groups, bytes(4), address,
                           [dict(name='.text', address=address, size=4, executable=True)])
            self.assertTrue(groups[0]['entries'][0]['special'])

    def test_padding_requires_zero_present_nonsection_image_bytes(self):
        entry = {'address': 0x2000, 'type': 'be32', 'bytes': '3f800000'}
        groups = [{'name': 'padding', 'enabled': True, 'entries': [entry]}]
        descriptors = [dict(index=0, offset=0x200, word=0x13, address=0x1000, end=0x11000)]
        with patch.object(p.analyse_switches.Image, 'pdata', return_value={}):
            p.classify(groups, bytes(0x2000), 0x1000, [], descriptors)
            self.assertEqual(entry['classification'], 'padding data')
            self.assertEqual(entry['page_descriptor']['word'], 0x13)
            for image, sections, pages in [
                    (bytes(0x1000), [], descriptors),
                    (bytes(0x1000)+b'\x01'+bytes(0xFFF), [], descriptors),
                    (bytes(0x2000), [], []),
                    (bytes(0x2000), [dict(name='.data', address=0x2002, size=8, executable=False)], descriptors)]:
                with self.subTest(image_size=len(image), sections=sections, pages=pages), self.assertRaises(ValueError):
                    p.classify(groups, image, 0x1000, sections, pages)
        entry['classification'] = 'padding data'
        output = Mock(spec=Path)
        p.write_table(groups, output, '32:9')
        self.assertIn('0x00002000', output.write_text.call_args.args[0])

    def test_xex_page_descriptors(self):
        xex = bytearray(0x400)
        security = 0x40
        struct.pack_into('>I', xex, 16, security)
        struct.pack_into('>II', xex, security, 0x184+48, 0x30000)
        struct.pack_into('>I', xex, security+0x110, 0x82000000)
        struct.pack_into('>I', xex, security+0x180, 2)
        struct.pack_into('>I', xex, security+0x184, 0x23)
        struct.pack_into('>I', xex, security+0x184+24, 0x11)
        pages = p.page_descriptors(xex, 0x82000000, 0x30000)
        self.assertEqual(pages[1]['address'], 0x82020000)
        self.assertEqual(pages[1]['end'], 0x82030000)
        for word in (0x10, 0x14, 0x03, 0x31):
            struct.pack_into('>I', xex, security+0x184, word)
            with self.subTest(word=word), self.assertRaises(ValueError):
                p.page_descriptors(xex, 0x82000000, 0x30000)

    def test_cave_branch_continuation(self):
        groups = [{'enabled': True, 'entries': [
            dict(address=0x2000, bytes='4bfff008', classification='code'),  # b 0x1008
            dict(address=0x1000, bytes='48000008', classification='code'),  # internal b 0x1008
            dict(address=0x2004, bytes='4bfff005', classification='code')]}]  # bl 0x1008
        with patch.object(p.analyse_switches.Image, 'pdata', return_value={0x1000: 0x1010}):
            self.assertEqual(p.branch_continuations(groups, b''), [dict(address=0x1008, size=8)])
            groups[0]['enabled'] = False
            self.assertEqual(p.branch_continuations(groups, b''), [])

    def test_pe_flags_not_value_type(self):
        image = bytearray(0x1004); image[:2] = b'MZ'
        struct.pack_into('<I',image,60,0x80); image[0x80:0x84] = b'PE\0\0'
        struct.pack_into('<H',image,0x86,1); struct.pack_into('<H',image,0x94,0xE0)
        struct.pack_into('<H',image,0x98,0x10B); struct.pack_into('<I',image,0x98+28,0x1000)
        image[0x178:0x180] = b'.text\0\0\0'
        struct.pack_into('<II',image,0x180,4,0x1000); struct.pack_into('<I',image,0x178+36,0x60000020)
        base, sections = p.pe_sections(image)
        groups = p.parse_patches(SOURCE)[1][:1]; groups[0]['entries'][0]['address'] = 0x2000
        with patch.object(p.analyse_switches.Image,'pdata',return_value={}):
            p.classify(groups,image,base,sections)
        self.assertEqual(groups[0]['entries'][0]['type'],'f32')
        self.assertEqual(groups[0]['entries'][0]['classification'],'code')

    def test_data_table_modes(self):
        groups = p.parse_patches(SOURCE)[1]
        groups[0]['entries'][0]['classification'] = 'data'
        groups[1]['entries'][0]['classification'] = 'code'
        output = Mock(spec=Path)
        p.write_table(groups, output, '32:9')
        text = output.write_text.call_args.args[0]
        self.assertIn('0x00001000', text)
        self.assertNotIn('0x00002000', text)
        p.write_table(groups, output, '16:9')
        text = output.write_text.call_args.args[0]
        self.assertIn('return {};', text)
        self.assertNotIn('0x00001000', text)

    def test_xex_fingerprint_rejected_before_hash_tool(self):
        with patch.object(Path, 'read_bytes', side_effect=[SOURCE,b'bad']), patch.object(Path,'mkdir') as mkdir:
            root = Path('fixture')
            with self.assertRaisesRegex(ValueError,'unsupported XEX fingerprint'):
                p.import_set(root/'patch.toml',root/'bad.xex',root,root/'output','32:9',root/'not-run.exe')
            mkdir.assert_not_called()

    def test_hash_mismatch_rejected_before_outputs(self):
        with patch.object(Path,'read_bytes',side_effect=[SOURCE,b'fixture',b'fixture']), patch.object(Path,'mkdir') as mkdir:
            root = Path('fixture')
            with patch.object(p,'SHA256',p.hashlib.sha256(b'fixture').hexdigest()), patch.object(p,'pe_sections',return_value=(0x1000,[])), patch.object(p,'module_hash_span',return_value=(0,4)), patch.object(p.subprocess,'check_output',return_value='FEDCBA9876543210\n'):
                with self.assertRaisesRegex(ValueError,'module hash mismatch'):
                    p.import_set(root/'patch.toml',root/'source.xex',root,root/'output','32:9',root/'hash.exe')
            mkdir.assert_not_called()

    def test_report_identifies_patch_without_source_directory(self):
        root = p.ROOT/'build/synthetic-private-source'
        with patch.object(Path, 'read_bytes', side_effect=[SOURCE, b'fixture', b'fixture']), \
                patch.object(p, 'SHA256', p.hashlib.sha256(b'fixture').hexdigest()), \
                patch.object(p, 'pe_sections', return_value=(0x1000, [])), \
                patch.object(p, 'module_hash_span', return_value=(0, 4)), \
                patch.object(p.subprocess, 'check_output', return_value='0123456789ABCDEF\n'), \
                patch.object(p, 'page_descriptors', return_value=[]), \
                patch.object(p, 'classify', side_effect=ValueError('synthetic rejection')), \
                patch.object(p, 'write_report') as report:
            with self.assertRaisesRegex(ValueError, 'synthetic rejection'):
                p.import_set(root/'fixture.patch.toml', root/'source.xex', root,
                             root/'output', '32:9', root/'hash.exe')
        manifest = report.call_args.args[0]
        self.assertEqual(manifest['patch_file'], 'fixture.patch.toml')
        self.assertEqual(manifest['patch_sha256'], p.hashlib.sha256(SOURCE).hexdigest())
        self.assertEqual(report.call_args.args[2], root/'output/patch-report.md')

    def test_report_creates_build_output_directory(self):
        manifest = dict(groups=[], patch_sha256='synthetic', patch_file='fixture.toml',
                        xex_sha256='synthetic', module_hash='synthetic',
                        hash_offset=0, hash_length=4)
        output = Mock()
        p.write_report(manifest, 'synthetic rejection', output, p.ROOT/'build/synthetic-report')
        output.parent.mkdir.assert_called_once_with(parents=True, exist_ok=True)
        self.assertIn('Classification failed: synthetic rejection',
                      output.write_text.call_args.args[0])


if __name__ == '__main__': unittest.main()
