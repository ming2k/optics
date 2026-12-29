"""Check the installed headers and library inputs in this Meson build."""

import sys
import unittest
from pathlib import Path

from meson_info import ROOT, Build

sys.path.insert(0, str(ROOT / "tools"))
from android.verify import CORE_TESTS, UPPER_TESTS
from c_source import is_library_test
from check_library_purity import LIBRARY_DEPENDENCIES

VULKAN_ONLY = {"optics/gfx/vulkan.h", "optics/gfx/compute.h", "optics/gfx/effect.h"}


def expected_headers(root: Path, build: Build) -> dict[Path, Path]:
    expected = {}
    for directory in [root / "include", *sorted((root / "libs").glob("*/include"))]:
        if build.gfx_only and directory != root / "libs/gfx/include":
            continue
        if not build.text and directory.parent.name in {"text", "ui", "app"}:
            continue
        for header in directory.rglob("*.h"):
            relative = header.relative_to(directory)
            if not build.vulkan and relative.as_posix() in VULKAN_ONLY:
                continue
            if build.system != "android" and relative.as_posix() == "optics/window/android.h":
                continue
            expected[header.resolve()] = Path("{includedir}") / relative
    return expected


class InstallPlan(unittest.TestCase):
    def test_android_device_suite(self):
        build = Build(build_dir)
        if build.system != "android" or not build.options["tests"]:
            return
        cases = [t for t in build.read("tests") if "optics:android" in t["suite"]]
        names = {case["name"] for case in cases}
        self.assertEqual(len(names), len(cases))
        self.assertFalse(CORE_TESTS - names, CORE_TESTS - names)
        self.assertEqual(UPPER_TESTS & names, UPPER_TESTS if build.text else set())
        for case in cases:
            with self.subTest(test=case["name"]):
                self.assertFalse(case["is_parallel"])
                self.assertEqual(Path(case["cmd"][1]).resolve(), ROOT / "tests/android/run.py")
                self.assertEqual(Path(case["cmd"][2]).name, "test_" + case["name"])

    def test_linux_shared_library_graph(self):
        build = Build(build_dir)
        if build.system != "linux" or build.options["default_library"] == "static":
            return
        # Meson expands declare_dependency transitively on the linker line.
        # Compare its inputs before --as-needed can hide an unwanted edge.
        targets = {t["name"].removeprefix("optics_"): t for t in build.read("targets")
                   if not t.get("subproject") and t["type"] == "shared library"
                   and t["installed"] and t["name"].startswith("optics_")}
        expected = set(LIBRARY_DEPENDENCIES) if build.text else {"gfx", "window"}
        self.assertEqual(set(targets), expected)
        outputs = {Path(t["filename"][0]).name: name for name, t in targets.items()}
        for name, target in targets.items():
            inputs = {Path(arg).name for group in target["target_sources"] if "linker" in group
                      for arg in group["parameters"]}
            with self.subTest(library=name):
                self.assertEqual({outputs[path] for path in inputs & outputs.keys()},
                                 LIBRARY_DEPENDENCIES[name])

    def test_installed_libraries_exclude_tests(self):
        for target in Build(build_dir).read("targets"):
            if target.get("subproject") or not target["installed"] or not target["type"].endswith(" library"):
                continue
            for group in target["target_sources"]:
                for source in group.get("sources", []):
                    path = Path(source).resolve()
                    if path.is_relative_to(ROOT):
                        relative = path.relative_to(ROOT)
                        with self.subTest(library=target["name"], source=relative):
                            self.assertFalse(relative.parts[0] == "tests" or is_library_test(relative))

    def test_android_framework_sources(self):
        build = Build(build_dir)
        plan = build.read("install_plan")
        for category, relative in [("install_subdirs", "java"), ("data", "consumer-rules.pro")]:
            source = ROOT / "libs/window/android" / relative
            entry = plan.get(category, {}).get(str(source))
            with self.subTest(source=source):
                if build.system == "android":
                    self.assertIsNotNone(entry)
                    self.assertEqual(entry["destination"], "{datadir}/optics/android/" + relative)
                else:
                    self.assertIsNone(entry)

    def test_public_headers(self):
        build = Build(build_dir)
        expected = expected_headers(ROOT, build)
        actual = {Path(source).resolve(): Path(item["destination"])
                  for source, item in build.read("install_plan").get("headers", {}).items()
                  if not item.get("subproject")}
        for source in sorted(expected.keys() | actual.keys()):
            with self.subTest(header=source):
                self.assertEqual(actual.get(source), expected.get(source))


if __name__ == "__main__":
    build_dir = Path(sys.argv.pop(1))
    unittest.main()
