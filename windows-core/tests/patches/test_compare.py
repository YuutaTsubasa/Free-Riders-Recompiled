from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'tools/patches'))
from compare import instruction_blocks


class ComparisonTests(unittest.TestCase):
    def test_instruction_addresses_ignore_branch_labels(self):
        body = '\t// li r3,0\n\tctx.r3.u64 = 0;\nloc_1004:\n\t// blr \n\treturn;\n'
        blocks = instruction_blocks({'sub_00001000': body})
        self.assertEqual(set(blocks), {0x1000, 0x1004})
        self.assertEqual(blocks[0x1000], '\t// li r3,0\n\tctx.r3.u64 = 0;\n')
        self.assertEqual(blocks, instruction_blocks({'sub_00001000': body.replace('loc_1004:\n', '')}))


if __name__ == '__main__': unittest.main()
