"""Exercise shader selection without loading any foreign shader compiler."""

import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import check_shader_targets as gate


class ShaderSelection(unittest.TestCase):
    def check_targets(self, args, expected):
        # Simulate a fully provisioned SDK. Tool discovery must never add targets.
        with (
            patch.object(sys, "argv", ["check_shader_targets.py", *args]),
            patch.object(gate.shutil, "which", side_effect=lambda tool: tool) as lookup,
            patch.object(gate, "parse_shaders", return_value=[("canvas", "solid", "vert", "solid", [])]),
            patch.object(gate, "compile_one", return_value=("solid", None)) as compile_one,
        ):
            self.assertEqual(gate.main(), 0)
            calls = compile_one.call_args_list
            self.assertCountEqual([call.args[3] for call in calls if call.args[5][0] == "canvas"], expected)
            self.assertCountEqual(
                [call.args[3] for call in calls if call.args[5][0] == "native"],
                [target for target in expected if target in ("dxil", "metal")],
            )
            tools = ["slangc", "spirv-val"] if "spirv" in expected else ["slangc"]
            self.assertCountEqual([call.args[0] for call in lookup.call_args_list], tools)

    def test_meson_host_overrides_build_machine(self):
        for system, target in (("linux", "spirv"), ("windows", "dxil"), ("darwin", "metal")):
            with self.subTest(system=system):
                self.check_targets(["--system", system], [target])

    def test_standalone_and_explicit_selection(self):
        with patch.object(sys, "platform", "win32"):
            self.check_targets([], ["dxil"])
            self.check_targets(["--target", "metal"], ["metal"])
            self.check_targets(["--target", "all"], ["spirv", "dxil", "metal"])

    def test_legacy_strict_flag_still_checks_all_targets(self):
        self.check_targets(["--require-dxil"], ["spirv", "dxil", "metal"])

    def test_unknown_host_skips_before_tool_discovery(self):
        with (
            patch.object(sys, "argv", ["check_shader_targets.py", "--system", "unknown"]),
            patch.object(gate.shutil, "which") as lookup,
        ):
            self.assertEqual(gate.main(), 77)
            lookup.assert_not_called()


if __name__ == "__main__":
    unittest.main()
