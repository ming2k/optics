"""Shared lexical behavior for source-level contract checks."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from c_source import function_spans, strip_comments


class SourceMask(unittest.TestCase):
    def test_offsets_and_literals(self):
        literal = r'"http://host/\"/*x*/"'
        source = f"/* a\nb */ {literal} // note\\\ncontinued\nint c = L'}}'; fn(1'000);"
        for keep in (True, False):
            masked = strip_comments(source, keep_strings=keep)
            self.assertEqual(len(masked), len(source))
            self.assertEqual(masked.index("fn"), source.index("fn"))
            self.assertEqual(masked.count("\n"), source.count("\n"))
            self.assertEqual(literal in masked, keep)
            self.assertNotIn("continued", masked)
            self.assertNotIn("}", masked)
            self.assertIn("1'000", masked)

    def test_definitions(self):
        code = strip_comments('void f(void);\nstatic void g(void) { if (1) { log("}"); } end(); }')
        [(name, start, end)] = function_spans(code)
        self.assertEqual(name, "g")
        self.assertTrue(code[start:end].endswith("end(); }"))


if __name__ == "__main__":
    unittest.main()
