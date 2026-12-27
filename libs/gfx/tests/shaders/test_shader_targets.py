"""Exercise the portability plan without requiring foreign toolchains."""

from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import shaders


class ShaderSelection(unittest.TestCase):
    def check_targets(self, args, expected):
        with patch.object(shaders, "check_shader") as worker:
            shaders.check(args)
        jobs = [call.args[0][:2] for call in worker.call_args_list]
        # Each platform checks its release recipes. DXIL and Metal also
        # exercise the Vulkan manifest with the corresponding ABI define.
        shipped = [(t, row) for t in expected for row in shaders.recipes(t, "test")]
        self.assertCountEqual([job for job in jobs if job in shipped], shipped)
        extra = [(t, row) for t, row in jobs if (t, row) not in shipped]
        self.assertCountEqual(
            [(t, row[1]) for t, row in extra],
            [(t, row[1]) for t in expected if t != "spirv" for row in shaders.recipes("spirv", "test")],
        )
        for target, row in extra:
            self.assertIn(f"-DOPTICS_GFX_TARGET_{target.upper()}=1", row)

    def test_single_target(self):
        for target in ("spirv", "dxil", "metal"):
            with self.subTest(target=target):
                self.check_targets(["--target", target], [target])

    def test_all_desktop_targets(self):
        self.check_targets(["--target", "all"], ["spirv", "dxil", "metal"])


if __name__ == "__main__":
    unittest.main()
