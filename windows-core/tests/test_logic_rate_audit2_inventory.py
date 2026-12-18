"""Keep production rewrite sites covered by instruction fixtures."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from logic_rate_rewrites import SITES
from test_logic_rate_audit2_course import EXPECTED
from test_logic_rate_audit2_riders import PERIODIC, SCALES, EASING, NOMINAL, TIMESTAMPS
from test_logic_rate_audit2_visual import CASES
from test_logic_rate_round3_guest import EXPECTED as ROUND3
from test_logic_rate_round4 import EXPECTED as ROUND4
from test_logic_rate_x34 import EXPECTED as X34
from test_logic_rate_round6 import ADDED as ROUND6


class Audit2InventoryTest(unittest.TestCase):
    def test_every_new_adaptation_has_a_fixture(self):
        round1 = {'822AB3B0', '8238E7B8', '82370588', '824B24A8', '824B2850',
                  '8249A7E8', '829337A8', '822ACF10', '82232600', '8229FC30',
                  '822C09A0', '822C0F90', '824C58F8', '8224B750', '8224F868'}
        changed = {(name, pc) for name, sites in SITES.items()
                   if name[4:] not in round1 for pc in sites}
        changed -= {(name, pc) for name, sites in ROUND3.items() for pc in sites}
        changed -= {(name, pc) for name, sites in X34.items() for pc in sites}
        changed -= {(name, pc) for name, sites in ROUND6.items() for pc in sites}
        covered = {(name, pc) for name, sites in EXPECTED.items() for pc in sites}
        covered.update((name, pc) for name, sites in ROUND4.items() for pc in sites)
        covered.update((name, pc) for name, pc, _ in CASES.values())
        for name, load, branch, *_ in PERIODIC:
            covered.update({('sub_' + name, load), ('sub_' + name, branch)})
        covered.update(('sub_' + row[0], row[1])
                       for row in SCALES + EASING + NOMINAL + TIMESTAMPS)
        covered.update({('sub_8223F780', 0x8223F870), ('sub_822D3B20', 0x822D3B3C)})
        self.assertEqual(changed, covered)


if __name__ == '__main__':
    unittest.main()
