#!/usr/bin/env python3
"""Exercise the installed Optics demo on one unlocked Android device."""

import argparse
import hashlib
import json
from io import BytesIO
import os
from pathlib import Path
import re
import subprocess
import time
from typing import NamedTuple

from verify import ACTIVITY, CHECKS, NATIVE_ACTIVITY, PACKAGE

SDK = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT")
ADB = Path(SDK) / "platform-tools/adb" if SDK else "adb"


def shell(*args):
    return subprocess.check_output([ADB, "shell", *args], timeout=15, text=True).strip()


def launch(component):
    shell("am", "start", "-W", "-a", "android.intent.action.MAIN", "-c",
          "android.intent.category.LAUNCHER", "-f", "0x10200000",
          "-n", component)


def focused():
    # A window transition may temporarily have no focused Activity.
    for _ in range(10):
        if PACKAGE + "/" in shell("dumpsys window | grep mCurrentFocus || true"):
            return
        time.sleep(0.15)
    raise SystemExit("Optics lost focus, stopping input")


def check_pixels(scale):
    """Check the upright rotation control against its dark background."""
    from PIL import Image
    # Allow the system's Activity transition to settle. Keep captures in memory.
    for _ in range(5):
        time.sleep(0.3)
        focused()
        data = subprocess.check_output([ADB, "exec-out", "screencap", "-p"], timeout=10)
        focused()
        with Image.open(BytesIO(data)) as screen:
            def pixel(x, y):
                return screen.getpixel((round(x * scale), round(y * scale)))[:3]
            r, g, b = pixel(55, 69)
            if g > 180 and g > r + 50 and b > 140 and max(pixel(87, 69)) < 125:
                # Restrict the animation probe to the scene, excluding system bars.
                return screen.crop((screen.width // 6, screen.height // 4,
                                    screen.width * 3 // 4, screen.height * 2 // 3)).convert("RGB")
    raise SystemExit("Missing upright rotation marker or background")


def log(pid, *, injected=False):
    if not pid.isdecimal() or (not injected and shell("pidof", PACKAGE) != pid):
        raise SystemExit("App process changed")
    output = shell("logcat", "-d", "--pid=" + pid, "-v", "brief",
                   "Optics:V", "vulkan:E", "Vulkan:E", "VulkanValidationLayer:E", "'*:S'")
    errors = [line for line in output.splitlines() if line.startswith(("E/", "F/"))]
    if injected:
        expected = [line for line in errors if line.startswith("E/Optics ")
                    and "present failed (OPTICS_GFX_ERROR_DEVICE_LOST)" in line]
        if len(expected) != 1 or output.count("device created:") != 2:
            raise SystemExit("Expected exactly one synthetic device loss and a fresh device")
        errors.remove(expected[0])
    if errors:
        raise SystemExit("\n".join(errors[:8]))
    return output


def pin_device():
    # Never redirect later input to another phone after a USB disconnect.
    serial = subprocess.check_output([ADB, "get-serialno"], text=True, timeout=10).strip()
    if not serial or serial == "unknown" or len(serial.split()) != 1:
        raise SystemExit("Select one Android device")
    os.environ["ANDROID_SERIAL"] = serial


def installed_digest():
    digest = shell(f'base=$(pm path {PACKAGE} | sed -n "1s/^package://p"); '
                   'test -f "$base" && sha256sum "$base" | cut -c1-64')
    if not re.fullmatch(r"[a-f0-9]{64}", digest):
        raise SystemExit("Could not identify the installed APK")
    return digest


class Surface(NamedTuple):
    generation: int
    rotation: int
    scale: float


EVENT = re.compile(r"(surface attached|surface detached|first present) generation=(\d+)(.*)")


def presented_surface(output):
    """Only the latest live attachment may satisfy a present or resume."""
    generation = 0
    attached = visible = None
    for event, number, details in EVENT.findall(output):
        if event == "surface attached":
            generation += 1
            info = re.fullmatch(r" extent=([1-9]\d*)x([1-9]\d*) rotation=(0|90|180|270) scale=(\d+\.\d+)", details)
            if int(number) != generation or not info or float(info[4]) <= 0:
                raise SystemExit("Invalid or incomplete surface configuration history")
            attached = Surface(generation, int(info[3]), float(info[4]))
            visible = None
        elif not attached or int(number) != generation:
            raise SystemExit("Stale surface generation")
        elif event == "surface detached":
            attached = visible = None
        elif visible:
            raise SystemExit("Duplicate first present")
        else:
            visible = attached
    return visible


def wait_present(pid, *, after=0, rotated_from=None, expected=None, requests=None):
    for _ in range(50):
        output = log(pid)
        if requests is not None:
            counts = re.findall(r"demo rotation requested count=(\d+)", output)
            if counts != [str(i + 1) for i in range(requests)]:
                raise SystemExit(f"Expected {requests} rotation requests, observed {counts}")
        surface = presented_surface(output)
        if surface and surface.generation > after:
            if ((rotated_from is None or surface.rotation % 180 != rotated_from % 180)
                    and (expected is None or surface.rotation == expected)):
                return surface
        time.sleep(0.2)
    raise SystemExit(f"No matching presentation after generation {after}, previous angle "
                     f"{rotated_from}, expected angle {expected}\n{output[-800:]}")


def home(pid):
    focused()
    before = log(pid)
    if not presented_surface(before):
        raise SystemExit("No live presentation to background")
    previous = before.count("surface detached generation=")
    shell("input", "keyevent", "KEYCODE_HOME")
    for _ in range(50):
        output = log(pid)
        if output.count("surface detached generation=") > previous and not presented_surface(output):
            return output.count("surface attached generation=")
        time.sleep(0.2)
    raise SystemExit("Home did not detach the live window")


def device_info(output, require_validation):
    devices = re.findall(r"device created: (.+)", output)
    if len(devices) != 1 or "headless=no" not in devices[0]:
        raise SystemExit("Expected one presenting device across all generations")
    if require_validation and "validation=on" not in devices[0]:
        raise SystemExit("Vulkan validation not enabled")
    return devices[0]


def services(require_validation):
    result = subprocess.check_output(
        [ADB, "shell", "am", "instrument", "-w", "-r", PACKAGE + "/" + CHECKS],
        timeout=65, text=True)
    pids = re.findall(r"\bOPTICS_CHECKS_OK pid=([1-9]\d*)\b", result)
    if len(pids) != 1 or not re.search(r"(?m)^INSTRUMENTATION_CODE: -1$", result) or "FAILED" in result:
        raise SystemExit("Instrumentation did not complete successfully\n" + result)
    # Use the PID returned by this run even if other log records survive.
    output = log(pids[0], injected=True)
    if require_validation and output.count("validation=on") != 2:
        raise SystemExit("Layer missing before or after injected device loss")
    print("Surface and device recovery, Unicode IME round trip, accessibility focus and click passed",
          flush=True)


def restart(component, pid, args, device):
    home(pid)
    # am kill respects the stopped task's saved state. Never kill a foreground process.
    for _ in range(10):
        shell("am", "kill", PACKAGE)
        time.sleep(0.4)
        if not shell("pidof", PACKAGE, "||", "true"):
            break
    else:
        raise SystemExit("Background process was retained")
    launch(component)
    replacement = shell("pidof", PACKAGE)
    if replacement == pid:
        raise SystemExit("Expected a fresh process")
    surface = wait_present(replacement)
    output = log(replacement)
    saved = re.findall(r"demo state restored rotations=(\d+)", output)
    if saved != [str(args.cycles)]:
        raise SystemExit(f"Incorrect restored state after {args.cycles} rotations: {saved}")
    if device_info(output, args.require_validation) != device:
        raise SystemExit("Device configuration changed after process restart")
    if args.pixels:
        check_pixels(surface.scale)
    print(f"Restored {args.cycles} rotations in a new process", flush=True)
    return replacement


def sample_animation(pid, scale, seconds):
    from PIL import ImageChops
    samples = []
    previous = None
    start = time.monotonic()
    for _ in range(seconds // 5 + 2):
        current = check_pixels(scale)
        if previous and not ImageChops.difference(previous, current).getbbox():
            raise SystemExit("Animation stopped advancing")
        previous = current
        log(pid)
        memory = shell("dumpsys", "meminfo", pid)
        pss = re.search(r"TOTAL PSS:\s+(\d+)", memory)
        if not pss:
            raise SystemExit("No memory sample")
        elapsed = time.monotonic() - start
        samples.append({"seconds": round(elapsed, 2), "pss_kib": int(pss[1])})
        if elapsed >= seconds:
            break
        time.sleep(min(5, seconds - elapsed))
    print(f"Animation advanced across {len(samples)} samples, PSS (KiB):",
          [s["pss_kib"] for s in samples], flush=True)
    return samples


def frame_history(dump):
    # AOSP FrameTracker::dumpStats writes desired, actual and ready times.
    # Ignore empty leading slots and pending fences at the end. Never bridge
    # a hole in the history or combine multiple layers into one interval.
    rows = dump.strip().splitlines()
    if not rows or not rows[0].isdigit() or int(rows[0]) <= 0:
        raise SystemExit("Missing SurfaceFlinger display period")
    stamps = []
    gap = False
    for row in rows[1:]:
        fields = row.split()
        if len(fields) != 3 or not all(f.removeprefix("-").isdigit() for f in fields):
            raise SystemExit("Unexpected SurfaceFlinger frame record")
        stamp = int(fields[1])
        if not 0 < stamp < 2**63 - 1:
            gap = bool(stamps)
            continue
        if gap or (stamps and stamp <= stamps[-1]):
            raise SystemExit("Discontinuous SurfaceFlinger presentation history")
        stamps.append(stamp)
    if not stamps:
        raise SystemExit("No presentation timestamps for demo layer")
    return int(rows[0]), stamps


def sample_intervals(component):
    focused()
    listing = shell("dumpsys SurfaceFlinger --list | grep -F '" + component + "'")
    pattern = r"^(?:RequestedLayerState\{)?(" + re.escape(component) + r"#\d+)(?:\s|\}|$)"
    layers = re.findall(pattern, listing, re.MULTILINE)
    if len(layers) != 1:
        raise SystemExit("Expected a single identifiable demo buffer layer")
    command = ("dumpsys", "SurfaceFlinger", "--latency", layers[0])
    _, baseline = frame_history(shell(*command))
    time.sleep(4)
    focused()
    period, stamps = frame_history(shell(*command))
    fresh = [t for t in stamps if t > baseline[-1]]
    intervals = [b - a for a, b in zip(fresh, fresh[1:])]
    if len(intervals) < 30:
        raise SystemExit("Insufficient new SurfaceFlinger presentation intervals")
    ordered = sorted(intervals)
    ranks = {f"p{p}": ordered[(len(ordered) * p - 1) // 100] for p in (50, 95, 99)}
    print(f"{len(intervals)} presentation intervals (ns): {ranks}, max={ordered[-1]}", flush=True)
    return {"display_period_ns": period, "intervals_ns": intervals, **ranks}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cycles", type=int, default=10)
    parser.add_argument("--require-validation", action="store_true")
    parser.add_argument("--pixels", action="store_true", help="verify visible pixels using Pillow")
    parser.add_argument("--keyboard", action="store_true", help="alternate taps and R key events")
    parser.add_argument("--services", action="store_true", help="debug UI instrumentation and recovery")
    parser.add_argument("--process-restart", action="store_true", help="reclaim the background demo")
    parser.add_argument("--soak-seconds", type=int, default=0, help="sample visible animation and PSS")
    parser.add_argument("--frame-times", action="store_true", help="sample recent SurfaceFlinger intervals")
    parser.add_argument("--apk", type=Path, help="require the installed APK to match this file")
    parser.add_argument("--report", type=Path, help="write successful measurements as JSON")
    args = parser.parse_args()
    if args.soak_seconds and (not args.pixels or not 5 <= args.soak_seconds <= 3600):
        parser.error("--soak-seconds requires --pixels and 5 to 3600 seconds")
    if not 1 <= args.cycles <= 100:
        parser.error("--cycles must be between 1 and 100")
    pin_device()
    digest = installed_digest() if args.report or args.apk else None
    if args.apk and digest != hashlib.sha256(args.apk.read_bytes()).hexdigest():
        raise SystemExit("Installed APK differs from the requested artifact")
    resolved = shell("cmd", "package", "resolve-activity", "--brief", PACKAGE)
    component = resolved.rsplit("\n", 1)[-1]
    if component not in (PACKAGE + "/" + ACTIVITY, PACKAGE + "/" + NATIVE_ACTIVITY):
        raise SystemExit("Install an Optics demo APK first")
    if args.services:
        if not component.endswith("/" + ACTIVITY):
            parser.error("--services requires the debug UI APK")
        services(args.require_validation)
    shell("am", "force-stop", PACKAGE)
    launch(component)
    pid = shell("pidof", PACKAGE)
    surface = wait_present(pid)
    device = device_info(log(pid), args.require_validation)
    print(device, flush=True)
    if args.pixels:
        check_pixels(surface.scale)
    transitions = []
    for cycle in range(args.cycles):
        # The launcher can reconfigure the display again after a valid resume.
        # Use the live orientation before input and reject unrequested actions.
        time.sleep(1)
        before = wait_present(pid, requests=cycle)
        focused()
        if args.keyboard and (cycle % 2 or args.cycles == 1):
            shell("input", "keyevent", "KEYCODE_R")
        else:
            shell("input", "tap", str(round(50 * before.scale)), str(round(61 * before.scale)))
        rotated = wait_present(pid, after=before.generation, rotated_from=before.rotation)
        if args.pixels:
            check_pixels(rotated.scale)
        detached = home(pid)
        launch(component)
        surface = wait_present(pid, after=detached, expected=rotated.rotation, requests=cycle + 1)
        if args.pixels:
            check_pixels(surface.scale)
        transitions.append({"from": before.rotation, "to": rotated.rotation,
                            "generation": surface.generation})
        print(f"cycle {cycle + 1}: {before.rotation} -> {rotated.rotation}, "
              f"resumed generation {surface.generation}", flush=True)
    focused()
    final = log(pid)
    if device_info(final, args.require_validation) != device or not presented_surface(final):
        raise SystemExit("Lost presentation after resume")
    configurations = final.count("surface attached generation=")
    detachments = final.count("surface detached generation=")
    if configurations > 3 + 4 * args.cycles:
        raise SystemExit("Unexpected swapchain churn")
    print(f"{configurations} configurations, {detachments} window detachments, one device")

    if args.process_restart:
        pid = restart(component, pid, args, device)
    samples = []
    timing = None
    if args.soak_seconds or args.frame_times:
        steady = wait_present(pid)
        if args.frame_times:
            timing = sample_intervals(component)
        if args.soak_seconds:
            samples = sample_animation(pid, steady.scale, args.soak_seconds)
        if presented_surface(log(pid)) != steady:
            raise SystemExit("Unexpected swapchain changes during steady animation")
    focused()
    if digest and installed_digest() != digest:
        raise SystemExit("Installed APK changed during verification")
    if args.report:
        report = {
            "apk_sha256": digest,
            "model": shell("getprop", "ro.product.model"),
            "sdk": int(shell("getprop", "ro.build.version.sdk")),
            "page_size": int(shell("getconf", "PAGE_SIZE")),
            "component": component, "gpu": device, "services_and_injected_loss": args.services,
            "pixels": args.pixels, "keyboard": args.keyboard, "process_restart": args.process_restart,
            "transitions": transitions, "configurations": configurations,
            "detachments": detachments, "animation_samples": samples,
            "presentation": timing,
        }
        args.report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
