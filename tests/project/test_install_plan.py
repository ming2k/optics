"""Check the installed headers and library inputs in this Meson build."""

import sys
import unittest
from pathlib import Path

from meson_info import ROOT, Build

sys.path.insert(0, str(ROOT / "tools"))
from c_source import is_library_test

VULKAN_ONLY = {"optics/gfx/vulkan.h", "optics/gfx/compute.h", "optics/gfx/effect.h"}


def expected_headers(root: Path, *, text: bool, vulkan: bool) -> dict[Path, Path]:
    expected = {}
    for directory in [root / "include", *sorted((root / "libs").glob("*/include"))]:
        if not text and directory.parent.name in {"text", "ui", "app"}:
            continue
        for header in directory.rglob("*.h"):
            relative = header.relative_to(directory)
            if not vulkan and relative.as_posix() in VULKAN_ONLY:
                continue
            expected[header.resolve()] = Path("{includedir}") / relative
    return expected


class InstallPlan(unittest.TestCase):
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
        expected = expected_headers(ROOT, text=build.text, vulkan=build.vulkan)
        actual = {Path(source).resolve(): Path(item["destination"])
                  for source, item in build.read("install_plan").get("headers", {}).items()
                  if not item.get("subproject")}
        for source in sorted(expected.keys() | actual.keys()):
            with self.subTest(header=source):
                self.assertEqual(actual.get(source), expected.get(source))


if __name__ == "__main__":
    build_dir = Path(sys.argv.pop(1))
    unittest.main()
