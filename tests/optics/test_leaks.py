"""Coverage contracts must reject plausible but ineffective evidence."""

import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import check_leaks as gate


class LeakCoverage(unittest.TestCase):
    def test_config(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "lanes.toml"
            for body in ('lane = "one"\nlane = "two"', 'lane = 1', 'lane = bad',
                         'lane = ""', 'lanes = "typo"', 'lane = "x"\nrequires = "typo"'):
                with self.subTest(body=body), self.assertRaises(ValueError):
                    path.write_text("[kind.example]\n" + body, encoding="utf-8")
                    gate.read_config(path, "lane")
            path.write_text('[kind.example]\nlane = "a.c::f" # comment', encoding="utf-8")
            self.assertEqual(gate.read_config(path, "lane")["example"]["lane"], "a.c::f")

    def test_inventory_and_exemptions(self):
        kinds = {"thing_create"}
        row = {"reason": "arena", "replaces": "missing.c", "no_release_twin": "borrowed"}
        exempt = {"thing_create": row}
        self.assertTrue(gate.check_coverage(kinds, set(), {}, {}, set(), {}))
        self.assertTrue(gate.check_coverage(kinds, set(), {}, exempt, set(), {}))
        row["replaces"] = "tests/optics/test_leaks.py"
        self.assertEqual(gate.check_coverage(kinds, set(), {}, exempt, set(), {}), [])
        self.assertTrue(gate.check_coverage(kinds, set(), exempt, exempt, set(), {}))

    def test_enabled_lane_requires_registration(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(gate, "ROOT", Path(tmp).resolve()):
            source = gate.ROOT / "tests/lane.c"
            source.parent.mkdir()
            source.write_text(
                "void used(void) { thing_create(); thing_release(); }\n"
                "void unused(void) { thing_create(); thing_release(); }\n"
                "int main(void) { used(); }", encoding="utf-8",
            )
            row = {"lane": "tests/lane.c::used", "requires": "vulkan"}
            def check(enabled, sources):
                return gate.check_coverage({"thing_create"}, {"thing_release"},
                                           {"thing_create": row}, {}, sources, {"vulkan": enabled})

            self.assertTrue(check(True, set()))
            self.assertEqual(check(True, {source}), [])
            self.assertEqual(check(False, set()), [])
            row["lane"] = "tests/lane.c::unused"
            self.assertTrue(check(False, set()))
            row["lane"] = "tests/missing.c::used"
            self.assertTrue(check(True, {source}))

    def test_only_launched_executable_counts(self):
        def target(name):
            return {"type": "executable", "filename": ["/bin/" + name],
                    "target_sources": [{"sources": [name + ".c"]}]}

        tests = [{"cmd": ["/bin/other", "/bin/unused"], "depends": ["unused", "other"]}]
        sources = gate.registered_sources(tests, [target("unused"), target("other")])
        self.assertEqual(sources, {Path("other.c").resolve()})

    def test_lane_calls(self):
        bodies = gate.functions(gate.strip_comments("""
            static void drop(void) { release (); }
            static void good(void) { create(); drop(); }
            static void bad(void) { create(); /* release(); */ log("release()"); }
            static void also_bad(void) { recreate(); release(); }
        """))
        self.assertEqual(gate.missing_calls(bodies, "good", "create", "release"), [])
        self.assertEqual(gate.missing_calls(bodies, "bad", "create", "release"), ["release"])
        self.assertEqual(gate.missing_calls(bodies, "also_bad", "create", "release"), ["create"])


if __name__ == "__main__":
    unittest.main()
