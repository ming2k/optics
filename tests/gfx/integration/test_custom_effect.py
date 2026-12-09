"""Check the headless effect example's image and exit status."""

import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


def run_example(executable: str, output: Path) -> subprocess.CompletedProcess[str]:
    result = subprocess.run(
        [executable, str(output)], capture_output=True, text=True, timeout=15,
    )
    print(result.stdout, end="")
    print(result.stderr, end="", file=sys.stderr)
    if "vulkan-validation:0:" in result.stderr:
        raise RuntimeError("unexpected Vulkan validation diagnostic")
    return result


def main(executable: str) -> int:
    with TemporaryDirectory() as scratch:
        output = Path(scratch) / "effect.ppm"
        result = run_example(executable, output)
        if result.returncode != 0:
            if (
                os.environ.get("OPTICS_TEST_REQUIRE_GPU", "0") in ("", "0")
                and "device_create -> " in result.stderr
            ):
                return 77
            return 1

        header = b"P6\n480 320\n255\n"
        ppm = output.read_bytes()
        if (
            not ppm.startswith(header)
            or len(ppm) != len(header) + 480 * 320 * 3
            or len(set(ppm[len(header):])) < 8
        ):
            raise RuntimeError("expected a complete, nonuniform 480x320 PPM")

        failing_outputs = [Path(scratch) / "missing" / "effect.ppm"]
        full_device = Path("/dev/full")
        if sys.platform == "linux" and full_device.exists():
            failing_outputs.append(full_device)
        for path in failing_outputs:
            result = run_example(executable, path)
            if (
                result.returncode != 1
                or f"could not write {path}" not in result.stderr
                or "wrote " in result.stdout
            ):
                raise RuntimeError(f"expected a reported write failure for {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
