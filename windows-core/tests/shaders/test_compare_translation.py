# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
import io
import subprocess
import sys
import unittest
from unittest.mock import patch

import compare_translation


class CompareTranslationTest(unittest.TestCase):
    def compare(self, *results):
        with patch.object(sys, 'argv', ['compare_translation.py', 'current', 'baseline', 'pack']), \
                patch.object(subprocess, 'run', side_effect=results), \
                contextlib.redirect_stdout(io.StringIO()) as output:
            status = compare_translation.main()
        return status, output.getvalue()

    def result(self, code=0, text=b'synthetic shader', error=b''):
        return subprocess.CompletedProcess([], code, text, error)

    def test_missing_private_corpus_is_skipped(self):
        status, output = self.compare(self.result(77, b'SKIP private corpus\n'))
        self.assertEqual(status, 77)
        self.assertIn('SKIP private corpus', output)

    def test_identical_outputs_pass(self):
        status, output = self.compare(self.result(), self.result())
        self.assertIsNone(status)
        self.assertIn('byte-identical', output)

    def test_different_outputs_fail(self):
        with self.assertRaisesRegex(AssertionError, 'differs at byte'):
            self.compare(self.result(), self.result(text=b'changed shader'))

    def test_present_but_invalid_corpus_fails(self):
        with self.assertRaisesRegex(RuntimeError, 'malformed corpus'):
            self.compare(self.result(1, error=b'malformed corpus'))

    def test_empty_output_fails(self):
        with self.assertRaisesRegex(RuntimeError, 'empty translation output'):
            self.compare(self.result(text=b''))


if __name__ == '__main__':
    unittest.main()
