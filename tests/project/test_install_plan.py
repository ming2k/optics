"""Check the installed headers and library inputs in this Meson build."""

import re
import sys
import unittest
from pathlib import Path

from meson_info import ROOT, Build

sys.path.insert(0, str(ROOT / "tools"))
from c_source import is_library_test
from check_library_purity import LIBRARY_DEPENDENCIES

VULKAN_ONLY = {"optics/gfx/vulkan.h", "optics/gfx/compute.h", "optics/gfx/effect.h"}


def expected_headers(root: Path, build: Build) -> dict[Path, Path]:
    expected = {}
    directories = [root / "libs" / mod / "include" for mod in build.modules]
    if not build.gfx_only:
        directories.append(root / "include")
    for directory in directories:
        for header in directory.rglob("*.h"):
            relative = header.relative_to(directory)
            if not build.vulkan and relative.as_posix() in VULKAN_ONLY:
                continue
            expected[header.resolve()] = Path("{includedir}") / relative
    return expected


class InstallPlan(unittest.TestCase):
    def test_android_device_suite(self):
        build = Build(build_dir)
        if build.system != "android" or not build.options.get("tests"):
            return
        cases = [t for t in build.read("tests") if "optics:android" in t["suite"]]
        names = {case["name"] for case in cases}
        self.assertEqual(len(names), len(cases))
        gfx = {"device", "wsi", "graphics_pipeline", "compute_golden", "buffer_retire",
               "canvas_render", "canvas_consistency"}
        text = {"text_render_pipeline", "text_caret", "text_layout_contracts", "text_atlas_leak"}
        self.assertFalse(gfx - names, gfx - names)
        self.assertEqual(text & names, text if build.text else set())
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
        targets = {t["name"]: t for t in build.read("targets")
                   if not t.get("subproject") and t["type"] == "shared library"
                   and t["installed"]}
        expected = {f"optics_{mod}": mod for mod in build.modules}
        self.assertEqual(set(targets), expected.keys())
        outputs = {Path(t["filename"][0]).name: expected[name] for name, t in targets.items()}
        for name, target in targets.items():
            inputs = {Path(arg).name for group in target["target_sources"] if "linker" in group
                      for arg in group["parameters"]}
            with self.subTest(library=name):
                self.assertFalse(any(arg.startswith(("libportico_", "-lportico_")) for arg in inputs))
                self.assertEqual({outputs[path] for path in inputs & outputs.keys()},
                                 LIBRARY_DEPENDENCIES[expected[name]] & build.modules)

    def test_package_boundaries(self):
        build = Build(build_dir)
        packages = {f"optics-{mod}" for mod in build.modules}
        if not build.gfx_only:
            packages.add("optics")
        installed = {Path(source).stem: Path(source)
                     for source, item in build.read("install_plan").get("data", {}).items()
                     if source.endswith(".pc") and not item.get("subproject")}
        self.assertEqual(set(installed), packages)
        for name, pc in installed.items():
            with self.subTest(package=name):
                flags = [line for line in pc.read_text(encoding="utf-8").splitlines()
                         if line.startswith(("Requires", "Libs", "Cflags"))]
                self.assertNotRegex(" ".join(flags), r"(?i)\s(?:portico\b|portico_|-lportico_|-DPORTICO_)")
                if build.system == "android":
                    for line in flags:
                        if line.startswith("Libs"):
                            self.assertNotRegex(line, r"\s(?:-L)?(?:/|[A-Za-z]:[\\/])")
                if name == "optics":
                    requires = next(line for line in flags if line.startswith("Requires:"))
                    self.assertEqual(set(re.findall(r"optics-[a-z]+", requires)), packages - {"optics"})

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
