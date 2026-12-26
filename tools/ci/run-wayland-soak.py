#!/usr/bin/env python3
"""Exercise one Wayland client in private headless Sway. No hardware qualification."""

import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
PROBES = HERE.parent / "probes"
VALIDATION = re.compile(
    r"\b(?:validation[ \t]+error\b|VUID-[\w-]+|SYNC-HAZARD\b|vulkan-validation:0:)",
    re.IGNORECASE,
)
SWAY_CONFIG = """xwayland disable
output HEADLESS-1 resolution 1280x800
default_border none
for_window [app_id=".+"] floating enable, resize set width 920 px height 600 px, move position center
"""


def environment(root):
    # No inherited display, preconnected Wayland FD, desktop IPC or session bus.
    env = {key: os.environ[key] for key in (
        "PATH", "LD_LIBRARY_PATH", "VK_LAYER_PATH", "VK_INSTANCE_LAYERS",
        "VK_LAYER_ENABLES", "VK_LAYER_SETTINGS_PATH", "FONTCONFIG_FILE",
    ) if key in os.environ}
    for key in ("HOME", "XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
                "XDG_STATE_HOME", "XDG_CACHE_HOME", "TMPDIR"):
        path = root / key
        path.mkdir(mode=0o700)
        env[key] = str(path)
    icd = subprocess.check_output(["sh", HERE / "find-lavapipe-icd.sh"],
                                  env=env, timeout=5, text=True).strip()
    env.update(LANG="C.UTF-8", WLR_BACKENDS="headless", WLR_HEADLESS_OUTPUTS="1",
               WLR_RENDERER="pixman", WLR_LIBINPUT_NO_DEVICES="1",
               VK_DRIVER_FILES=icd, VK_ICD_FILENAMES=icd, OPTICS_GFX_ALLOW_SOFTWARE_DEVICE="1",
               DBUS_SESSION_BUS_ADDRESS=f"unix:path={root}/no-bus",
               OPTICS_TRACE_PACE_FILE=str(root / "shutdown.trace"))
    if "VK_LAYER_KHRONOS_validation" in env.get("VK_INSTANCE_LAYERS", "").split(":"):
        env["VK_LOADER_DEBUG"] = "layer"
    return env


@contextmanager
def bounded(command, env, log, seconds):
    # Independent process groups and watchdogs also cover a lost CI controller.
    with log.open("xb") as output:
        proc = subprocess.Popen(["timeout", "-k", "5", str(seconds), *command],
                                stdout=output, stderr=subprocess.STDOUT,
                                stdin=subprocess.DEVNULL, env=env, start_new_session=True)
        try:
            yield proc
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=7)
                except subprocess.TimeoutExpired:
                    os.killpg(proc.pid, signal.SIGKILL)
                    proc.wait(timeout=2)


def ipc(env, operation, *args):
    data = subprocess.check_output(
        ["swaymsg", "-s", env["SWAYSOCK"], "-r", "-t", operation, *args],
        env=env, timeout=3,
    )
    return json.loads(data)


def connect(sway, env):
    runtime = Path(env["XDG_RUNTIME_DIR"])
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline and sway.poll() is None:
        displays = [p for p in runtime.glob("wayland-*") if p.is_socket()]
        sockets = [p for p in runtime.glob("sway-ipc.*.sock") if p.is_socket()]
        if len(displays) == len(sockets) == 1:
            env.update(WAYLAND_DISPLAY=displays[0].name, SWAYSOCK=str(sockets[0]))
            outputs = ipc(env, "get_outputs")
            if len(outputs) != 1 or outputs[0]["name"] != "HEADLESS-1":
                raise RuntimeError("expected exactly one private headless output")
            return
        time.sleep(0.1)
    raise RuntimeError("private Sway did not start, see sway.log")


def windows(node):
    if node.get("app_id"):
        yield node
    for child in node["nodes"] + node["floating_nodes"]:
        yield from windows(child)


def command(env, text):
    reply = ipc(env, "command", text)
    if not reply or not all(item["success"] for item in reply):
        raise RuntimeError(f"Sway refused interaction: {reply}")


def interact(env, client, log, deadline):
    # Confirm both IPC acceptance and the resulting window geometry.
    # No clicks, key presses or application-specific actions.
    target = None
    count = 0
    with log.open("x") as output:
        while time.monotonic() < deadline and client.poll() is None:
            views = list(windows(ipc(env, "get_tree")))
            if not views:
                time.sleep(0.1)
                continue
            if len(views) != 1:
                raise RuntimeError("expected one mapped Wayland application")
            view = views[0]
            identifier = int(view["id"])
            if target is not None and target != identifier:
                raise RuntimeError("client window replaced during interaction")
            target = identifier
            width, height, x, y = ((960, 620, 480, 330), (880, 560, 720, 430))[count % 2]
            command(env, f"seat seat0 cursor set {x} {y}")
            # The first floating transaction may still be settling when the
            # window appears. Retry an absolute size until get_tree confirms it.
            retry_at = 0
            wait_until = min(deadline, time.monotonic() + 4)
            size = None
            while time.monotonic() < wait_until and client.poll() is None:
                if time.monotonic() >= retry_at:
                    command(env, f"[con_id={target}] resize set width {width} px height {height} px")
                    retry_at = time.monotonic() + 1
                time.sleep(0.1)
                updated = [v for v in windows(ipc(env, "get_tree")) if v["id"] == target]
                if updated:
                    rect = updated[0]["rect"]
                    size = (rect["width"], rect["height"])
                    if size == (width, height):
                        break
            if size != (width, height):
                if time.monotonic() >= deadline or client.poll() is not None:
                    break
                raise RuntimeError(f"Sway resize expected {width}x{height}, observed {size}")
            count += 1
            print(json.dumps(dict(time_ns=time.monotonic_ns(), width=width, height=height,
                                  cursor_x=x, cursor_y=y)), file=output, flush=True)
            time.sleep(0.55)
    return count


def exercise(args, root, summary):
    env = environment(root)
    out = args.output
    config = root / "sway.conf"
    config.write_text(SWAY_CONFIG)
    with bounded(["sway", "-c", config], env, out / "sway.log", args.seconds + 35) as sway:
        connect(sway, env)
        command = [sys.executable, "-B", PROBES / "capture_wayland_pace.py",
                   "--duration", str(args.seconds), out / "pace.log", "--", *args.command]
        summary["started_ns"] = time.monotonic_ns()
        with bounded(command, env, out / "client.log", args.seconds + 12) as client:
            if args.workload == "interaction":
                # Leave the final half second for the collector to terminate
                # its application without racing an IPC size observation.
                deadline = summary["started_ns"] / 1e9 + args.seconds - 0.5
                summary["verified_resizes"] = interact(env, client, out / "interaction.jsonl", deadline)
            summary["capture_status"] = client.wait(timeout=args.seconds + 15)
            summary["capture_elapsed_s"] = (time.monotonic_ns() - summary["started_ns"]) / 1e9
            if sway.poll() is not None:
                raise RuntimeError("private Sway exited early, see sway.log")


def analyze(args, summary):
    out = args.output
    trace = out / "pace.log"
    with (out / "analysis.json").open("x") as report:
        subprocess.run([sys.executable, "-B", PROBES / "analyze_wayland_pace.py", trace,
                        "--hz", "60", "--output", "headless", "--workload", args.workload],
                       stdout=report, check=True, timeout=90)
    analysis = json.loads((out / "analysis.json").read_text())
    # A headless backend may provide no wp_presentation feedback. Check the
    # actual successful WSI submissions across the entire requested interval.
    stamps = []
    with trace.open() as lines:
        for line in lines:
            if " present " in line and " result=0 " in line:
                stamps.append(int(line.split()[1].split("=")[1]))
    summary["present_results"] = analysis["present_results"]
    summary["callback_timeouts"] = analysis["callback_timeouts"]
    if any(code != "0" for code in analysis["present_results"]):
        raise RuntimeError("unsuccessful WSI submission, see present_results")
    if len(stamps) < 2:
        raise RuntimeError("too few successful presentations")
    start = summary["started_ns"]
    span = (stamps[-1] - stamps[0]) / 1e9
    elapsed = [(stamp - start) / 1e9 for stamp in stamps]
    gaps = [b - a for a, b in zip([0, *elapsed], [*elapsed, args.seconds])]
    summary.update(successful_submissions=len(stamps), submission_span_s=span,
                   longest_submission_gap_s=max(gaps))
    if span < max(args.seconds * 0.5, args.seconds - 15) or max(gaps) > 15:
        raise RuntimeError("client did not sustain successful submissions")
    if args.workload == "interaction" and summary.get("verified_resizes", 0) < max(2, args.seconds // 3):
        raise RuntimeError("insufficient verified interaction")
    if "incomplete_trace" in analysis["reasons"]:
        raise RuntimeError("incomplete pacing trace")



def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("seconds", type=int)
    parser.add_argument("workload", choices=("continuous", "interaction"))
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if args.command[:1] == ["--"]:
        args.command = args.command[1:]
    if not args.command or not 5 <= args.seconds <= 86400:
        parser.error("provide a command and a duration between 5 and 86400 seconds")
    args.output.mkdir(parents=True, exist_ok=True)
    if any(args.output.iterdir()):
        parser.error("output directory must be empty")
    summary = dict(output="headless", release_gate="not_evaluated", workload=args.workload,
                   requested_seconds=args.seconds, errors=[])
    try:
        with tempfile.TemporaryDirectory(prefix="optics-soak-", dir="/tmp") as tmp:
            exercise(args, Path(tmp), summary)
        if summary["capture_status"] != 0:
            summary["errors"].append(f"capture failed with status {summary['capture_status']}, see client.log")
        elif summary["capture_elapsed_s"] < args.seconds:
            summary["errors"].append("client exited before the end of the requested interval")
        analyze(args, summary)
    except (RuntimeError, OSError, ValueError, subprocess.SubprocessError) as error:
        summary["errors"].append(str(error))
    requested = "VK_LAYER_KHRONOS_validation" in os.environ.get("VK_INSTANCE_LAYERS", "").split(":")
    inserted = False
    for log in ("client.log", "sway.log"):
        path = args.output / log
        if path.exists():
            with path.open(errors="replace") as lines:
                for i, line in enumerate(lines, 1):
                    if log == "client.log" and "Insert" in line and "VK_LAYER_KHRONOS_validation" in line:
                        inserted = True
                    if VALIDATION.search(line):
                        summary["errors"].append(f"{log}:{i}: {line.strip()[:500]}")
                        break
    if requested:
        summary["validation_layer_inserted"] = inserted
        if not inserted:
            summary["errors"].append("Vulkan loader did not report inserting the requested Khronos layer")
    result = json.dumps(summary, indent=2)
    (args.output / "soak.json").write_text(result + "\n")
    print(result)
    return int(bool(summary["errors"]))


if __name__ == "__main__":
    sys.exit(main())
