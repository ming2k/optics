"""Compare public include paths with the configured Meson installation plan."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from meson_info import ROOT, Build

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
