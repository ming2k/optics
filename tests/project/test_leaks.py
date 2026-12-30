"""Check lifecycle test references and compiled observer attribution."""

import json
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from meson_info import ROOT, Build

sys.path.insert(0, str(ROOT / "tools"))
from c_source import CALL_RE, is_library_test, strip_comments


def symbols(path: Path) -> set[str]:
    return set(CALL_RE.findall(strip_comments(path.read_text(encoding="utf-8"))))


def check_pairs(public: set[str], cases: list[set[str]]) -> list[str]:
    """Require both ends in one test. Only the running test can verify the drain."""
    constructors = sorted(s for s in public if s.startswith("optics_") and s.endswith("_create"))
    if not constructors:
        return ["no public constructors found"]
    errors = []
    for create in constructors:
        stem = create.removesuffix("_create")
        releases = {stem + suffix for suffix in ("_release", "_destroy", "_free")} & public
        # Paths borrow their storage from the caller's arena.
        if create == "optics_gfx_path_create" and not releases:
            releases = {"optics_gfx_arena_reset"} & public
        if not releases:
            errors.append(f"{create}: no public release function")
        elif not any(create in case and case & releases for case in cases):
            errors.append(f"{create}: exercise creation and {' or '.join(sorted(releases))} "
                          "in the same lifecycle test")
    return errors


def is_test_source(path: Path) -> bool:
    if path.suffix != ".c" or not path.is_relative_to(ROOT):
        return False
    rel = path.relative_to(ROOT)
    return is_library_test(rel) or rel.is_relative_to("tests/optics")


def lifecycle_sources(tests: list[dict], targets: list[dict]) -> set[Path]:
    """Use the executables Meson builds for this check and actually runs as tests."""
    gate = next((test for test in tests if test["name"] == "leak_coverage"), None)
    if not gate:
        raise ValueError("configure with -Dtests=true")
    layers = {"unit", "integration", "e2e"}
    commands = {Path(test["cmd"][0]).resolve() for test in tests
                if any(s.rsplit(":", 1)[-1] in layers for s in test["suite"])}
    sources = set()
    for target in targets:
        if target["id"] not in gate["depends"] or target["type"] != "executable":
            continue
        if not any(Path(f).resolve() in commands for f in target["filename"]):
            raise ValueError(f"{target['name']}: lifecycle executable is not registered in a runtime layer")
        for group in target["target_sources"]:
            for source in group.get("sources", []):
                path = Path(source).resolve()
                if is_test_source(path):
                    sources.add(path)
    if not sources:
        raise ValueError("no lifecycle test sources registered")
    return sources


def references(table: str) -> set[str]:
    # Darwin prefixes C symbols with _, MinGW imports may use __imp_.
    return set(re.findall(r"\bU\s+(?:__imp_)?_?(optics_\w+)$", table, re.M))


def check(build: Build, unbuilt: set[Path]) -> list[str]:
    public = set()
    for header, item in build.read("install_plan")["headers"].items():
        if not item.get("subproject"):
            public.update(symbols(Path(header)))
    for path in unbuilt:
        if not is_test_source(path):
            raise ValueError(f"expected a library or SDK test source: {path}")

    sources = lifecycle_sources(build.read("tests"), build.read("targets"))
    observe = ROOT / "libs/gfx/src/core/observe.c"
    objects = {}
    for cmd in json.loads((build.directory / "compile_commands.json").read_bytes()):
        directory = Path(cmd["directory"])
        source = (directory / cmd["file"]).resolve()
        if source in unbuilt:
            raise ValueError(f"{source} is compiled, use the registered test target")
        if source == observe or source in sources:
            objects.setdefault(source, set()).add(directory / cmd["output"])

    cases = []
    for source in sorted(sources | {observe}):
        if source not in objects:
            raise ValueError(f"no compile command for {source}")
        if source != observe and len(objects[source]) != 1:
            raise ValueError(f"ambiguous lifecycle test objects for {source}")
        for obj in sorted(objects[source]):
            table = subprocess.check_output(["nm", str(obj)], text=True, timeout=30)
            if not table.strip():
                raise ValueError(f"empty symbol table for {obj}")
            if source == observe:
                enabled = build.options["observe_attribution"]
                if bool(re.search(r"\b[tT] _?name_render(?:\.|$)", table, re.M)) != enabled:
                    raise ValueError(f"{obj}: name_render disagrees with observe_attribution={enabled}")
            else:
                cases.append(references(table))

    # Retain source inventory checks for tests unavailable in this configuration.
    cases.extend(symbols(path) for path in unbuilt)
    return check_pairs(public, cases)


class LeakCoverage(unittest.TestCase):
    def test_configured_lifetimes(self):
        errors = check(Build(build_dir), unbuilt_sources)
        self.assertFalse(errors, "\n".join(errors))

    def test_only_imports_count(self):
        table = """\
                 U optics_gfx_image_create
                 U _optics_gfx_image_release
                 U __imp_optics_text_create
0000000000000000 T optics_text_destroy
0000000000000010 t optics_gfx_buffer_create
"""
        self.assertEqual(references(table), {
            "optics_gfx_image_create", "optics_gfx_image_release", "optics_text_create",
        })

    def test_only_test_sources_count(self):
        self.assertTrue(is_test_source(ROOT / "libs/gfx/tests/color/test_icc.c"))
        self.assertTrue(is_test_source(ROOT / "tests/optics/test_public_frame.c"))
        self.assertFalse(is_test_source(ROOT / "tests/support/gfx_test.c"))
        self.assertFalse(is_test_source(ROOT / "libs/gfx/tests/canvas/coverage_harness.h"))
        self.assertFalse(is_test_source(ROOT / "libs/gfx/src/tests/helper.c"))
        self.assertFalse(is_test_source(ROOT / "libs/gfx/src/core/observe.c"))

    def test_source_inventory_ignores_prose(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "test.c"
            source.write_text('/* optics_a_create() */ "optics_b_create()";\n'
                              'optics_c_create(); // optics_c_release()\n', encoding="utf-8")
            self.assertEqual(symbols(source), {"optics_c_create"})

    def test_lifecycle_pair(self):
        create, release = "optics_gfx_sample_create", "optics_gfx_sample_release"
        public = {create, release}
        self.assertEqual(check_pairs(public, [public]), [])
        self.assertTrue(check_pairs(public, [{create}, {release}]))
        self.assertTrue(check_pairs(public, [{create, "optics_gfx_other_release"}]))
        self.assertTrue(check_pairs({create}, [public]))
        self.assertTrue(check_pairs(public | {"optics_gfx_new_create"}, [public]))
        borrowed = {"optics_gfx_path_create", "optics_gfx_arena_reset"}
        self.assertEqual(check_pairs(borrowed, [borrowed]), [])
        self.assertTrue(check_pairs(borrowed, [{"optics_gfx_path_create"}]))

    def test_only_launched_executable_counts(self):
        source = ROOT / "libs/gfx/tests/color/test_icc.c"
        target = {"id": "id", "type": "executable", "name": "case", "filename": ["case"],
                  "target_sources": [{"sources": [str(source), str(ROOT / "libs/helper.c")]}]}
        check = {"name": "leak_coverage", "cmd": ["python", "case"],
                 "suite": ["optics:lint"], "depends": ["id"]}
        with self.assertRaisesRegex(ValueError, "not registered"):
            lifecycle_sources([check], [target])
        case = {"name": "case", "cmd": ["case"], "suite": ["optics:bench"]}
        tests = [check, case]
        with self.assertRaisesRegex(ValueError, "not registered"):
            lifecycle_sources(tests, [target])
        case["suite"] = ["optics:unit"]
        self.assertEqual(lifecycle_sources(tests, [target]), {source})
        check["depends"] = []
        with self.assertRaisesRegex(ValueError, "no lifecycle"):
            lifecycle_sources(tests, [target])


if __name__ == "__main__":
    build_dir = Path(sys.argv[1])
    unbuilt_sources = {Path(p).resolve() for p in sys.argv[2:]}
    unittest.main(argv=sys.argv[:1])
