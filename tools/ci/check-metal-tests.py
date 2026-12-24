"""Reject skipped integration tests or missing native rendering coverage."""

import json
from pathlib import Path
import sys


REQUIRED = {
    "canvas_render", "canvas_consistency", "native_pixels", "text_render_pipeline",
    "frame_capture", "present_damage", "ui_gpu_render", "test_app_headless_gpu",
}


def check(log):
    missing = REQUIRED.copy()
    for line in log:
        test = json.loads(line)
        name = test["name"].rsplit(":", 1)[-1]
        if test["result"] != "OK":
            raise SystemExit(f"{name} did not pass ({test['result']})")
        missing.discard(name)
    if missing:
        raise SystemExit("Missing Metal tests: " + ", ".join(sorted(missing)))


if __name__ == "__main__":
    with Path(sys.argv[1]).open(encoding="utf-8") as log:
        check(log)
