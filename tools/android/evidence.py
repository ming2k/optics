"""Policy shared by the Android lab and independent release report verification."""

from dataclasses import dataclass
import re
from statistics import median

PACKAGE = "org.portico.demo"
NATIVE_ACTIVITY = "android.app.NativeActivity"
ACTIVITY = "org.portico.window.PorticoActivity"

# Minimum coverage for an independently submitted nightly. The runner also
# compares against every test in both Meson plans, including any newer cases.
CORE_TESTS = {
    "format", "wsi", "device", "bindless", "buffer", "buffer_retire", "sampler",
    "image_update", "image_update_strided", "image_retire", "upload_batch",
    "compute", "compute_golden", "graphics_pipeline", "canvas_render", "canvas_consistency",
    "canvas_damage_replay", "native_headless", "capability", "android_recovery",
    "platform_input", "a11y_util", "audio_api", "audio_queue", "audio_aaudio",
    "gamepad_connections", "sdk_versions",
}
UPPER_TESTS = {
    "text_caret", "text_layout_contracts", "text_render_pipeline", "text_atlas_leak",
    "textedit", "clipboard", "a11y_activate", "app_driver", "app_headless_gpu",
}

# Exact artifact inventory in a paired SDK qualification report. Portico
# validates DT_NEEDED edges at packaging time before collecting these hashes.
SDK_LIBRARIES = {"liboptics_gfx.so", "liboptics_text.so",
                 "libportico_window.so", "libportico_audio.so", "libportico_gamepad.so",
                 "libportico_render.so", "libportico_ui.so", "libportico_app.so"}


def require(condition, message):
    if not condition:
        raise SystemExit(f"Android verification failed: {message}")


FRAME_WINDOW_SECONDS = 4
SOAK_TIMEOUT_MARGIN_SECONDS = 30


def presentation_window_count(seconds):
    """Schedule at least three windows across a soak, about a minute apart at most."""
    return max(3, 1 + (seconds + 59) // 60) if seconds else 0


def check_evidence(report, profile, release, args):
    expected = ACTIVITY if profile == "ui" else NATIVE_ACTIVITY
    require(report["component"] == PACKAGE + "/" + expected, "wrong activity")
    require(("validation=off" if release else "validation=on") in report["gpu"],
            "unexpected validation mode")
    require(report["services_and_injected_loss"] is (not release and profile == "ui"),
            "unexpected instrumentation coverage")
    require(all(report[k] is True for k in ("pixels", "keyboard", "process_restart")),
            "missing pixel, key or process restoration checks")
    require(len(report["transitions"]) == args.cycles and report["detachments"] >= args.cycles,
            "incomplete lifecycle coverage")
    last = 1
    for turn in report["transitions"]:
        require((turn["to"] - turn["from"]) % 180 == 90 and turn["generation"] >= last + 2,
                "missing rotation or resumed presentation")
        last = turn["generation"]
    require(last <= report["configurations"] <= 3 + 4 * args.cycles, "unexpected surface history")
    if profile == "ui" and not release:
        samples = report["animation_samples"]
        require(len(samples) >= 2 and samples[-1]["seconds"] >= args.soak_seconds,
                "animation sampling ended early")
    if profile == "ui" and release and args.frame_times:
        require(report["presentation"], "missing presentation timings")


SCHEMA = "optics-android-matrix-v2"
MODES = ("check", "calibrate", "nightly")
IDENTITY = ("model", "sdk", "page_size")
LIMITS = {"p95_ns", "p99_ns", "peak_pss_kib", "growth_pss_kib"}


@dataclass(frozen=True)
class Policy:
    mode: str
    cycles: int = 10
    soak_seconds: int = 60

    def __post_init__(self):
        require(self.mode in MODES, "unknown Android lab mode")

    @property
    def frame_times(self):
        return self.mode != "check"

    @property
    def release_seconds(self):
        return 1800 if self.frame_times else 0


def check_coverage(phones, policy):
    require(len(phones) >= 2, "assign at least two physical phones")
    for info in phones:
        require(isinstance(info["model"], str) and info["model"].strip()
                and type(info["sdk"]) is int and info["sdk"] >= 33
                and type(info["page_size"]) is int and info["page_size"] in (4096, 16384),
                "invalid device identity")
    if policy.frame_times:
        require({33, 36} <= {p["sdk"] for p in phones}, "cover Android API 33 and 36")
        require({4096, 16384} == {p["page_size"] for p in phones}, "cover 4 KiB and 16 KiB devices")


def check_budgets(phones, budgets):
    require(isinstance(budgets, dict) and budgets.keys() == phones.keys(),
            "nightly requires approved budgets for the exact inventory")
    for name, info in phones.items():
        budget = budgets[name]
        require(isinstance(budget, dict) and set(budget) == {*IDENTITY, "gpu", "display_period_ns", "limits"}
                and all(budget[key] == info[key] for key in IDENTITY)
                and isinstance(budget["gpu"], str) and budget["gpu"]
                and type(budget["display_period_ns"]) is int and budget["display_period_ns"] > 0,
                f"{name} needs a matching device budget")
        limits = budget["limits"]
        require(isinstance(limits, dict) and set(limits) == LIMITS
                and all(type(v) is int and v >= (0 if k == "growth_pss_kib" else 1) for k, v in limits.items())
                and limits["p95_ns"] <= limits["p99_ns"], f"{name} has invalid limits")


def memory_samples(run, duration):
    series = run["animation_samples"]
    require(series and series[0]["seconds"] == 0, "missing initial memory sample")
    previous = -1
    for point in series:
        t = point["seconds"]
        require(type(t) in (int, float) and previous < t <= previous + SOAK_TIMEOUT_MARGIN_SECONDS
                and type(point["pss_kib"]) is int and point["pss_kib"] > 0, "invalid memory history")
        previous = t
    require(duration <= previous <= duration + SOAK_TIMEOUT_MARGIN_SECONDS, "incomplete memory history")
    return series


def measurements(run, duration):
    samples = memory_samples(run, duration)
    steady = [p["pss_kib"] for p in samples if p["seconds"] >= 60]
    windows = run["presentation_windows"]
    count = presentation_window_count(duration)
    require(len(windows) == count, "incomplete presentation sampling")
    period = windows[0]["display_period_ns"]
    require(type(period) is int and period > 0, "missing refresh period")
    for i, window in enumerate(windows):
        due = FRAME_WINDOW_SECONDS + (duration - FRAME_WINDOW_SECONDS) * i / (count - 1)
        # Recorded end times are rounded to hundredths of a second.
        t = window["seconds"]
        require(type(t) in (int, float) and round(due, 2) <= t <= round(due + SOAK_TIMEOUT_MARGIN_SECONDS, 2)
                and window["display_period_ns"] == period, "late window or display mode change")
        intervals = window["intervals_ns"]
        require(isinstance(intervals, list) and len(intervals) >= 30
                and all(type(v) is int and v > 0 for v in intervals), "invalid frame intervals")
        ordered = sorted(intervals)
        for p in (50, 95, 99):
            require(window[f"p{p}"] == ordered[(len(ordered) * p - 1) // 100], "incorrect interval percentile")
    require(run["presentation"] == {k: v for k, v in windows[-1].items() if k != "seconds"},
            "inconsistent final window")
    return {"display_period_ns": period,
            "p95_ns": max(w["p95"] for w in windows), "p99_ns": max(w["p99"] for w in windows),
            "peak_pss_kib": max(p["pss_kib"] for p in samples),
            "growth_pss_kib": max(0, median(steady[-5:]) - median(steady[:5]))}


def _digest(value):
    require(re.fullmatch(r"[a-f0-9]{64}", value), "invalid artifact hash")
    return value


def check_native(native):
    """Validate the paired SDK before Activity testing and again on release."""
    names = native["passed"]
    require(names == sorted(set(names)) and CORE_TESTS | UPPER_TESTS <= set(names),
            "incomplete native suite")
    libs = native["libraries"]
    require(set(libs) == SDK_LIBRARIES, "incomplete shared SDK")
    for value in libs.values():
        _digest(value)


def check_device(device, policy):
    native = device["native"]
    check_native(native)
    runs = device["runs"]
    require(set(runs) == {"canvas_validation", "ui_validation", "canvas_release", "ui_release"},
            "incomplete Activity coverage")
    ui = runs["ui_release"]
    info = {key: ui[key] for key in (*IDENTITY, "gpu")}
    require("headless=no" in info["gpu"] and "driver=" in info["gpu"], "missing presenting driver")
    packages = {}
    for name, run in runs.items():
        profile, variant = name.split("_")
        release = variant == "release"
        check_evidence(run, profile, release, policy)
        require(all(run[k] == ui[k] for k in IDENTITY)
                and run["gpu"].replace("validation=on", "validation=off") == info["gpu"],
                "inconsistent device identities")
        packages[name] = _digest(run["apk_sha256"])
        if release:
            packages[profile + "_unsigned"] = _digest(run["unsigned_sha256"])
    require(len(set(packages.values())) == len(packages), "reused APK between profiles")
    memory_samples(runs["ui_validation"], policy.soak_seconds)
    if policy.frame_times:
        info.update(measurements(ui, policy.release_seconds))
    return info, (native, packages)


def evaluate(devices, budgets, policy):
    """Recompute the result from raw measurements, including on the release runner."""
    observed = {}
    reference = None
    families = set()
    for name, device in devices.items():
        require(re.fullmatch(r"[a-z][a-z0-9-]{0,39}", name), "invalid device label")
        info, build = check_device(device, policy)
        if reference is None:
            reference = build
        require(build == reference, "native tests, SDK or APKs differ across devices")
        observed[name] = info
        family = re.match(r"^(Adreno|Mali)\b", info["gpu"])
        if family:
            families.add(family[1])
    check_coverage(list(observed.values()), policy)
    require(families == {"Adreno", "Mali"}, "require observed Adreno and Mali drivers")
    if policy.mode == "nightly":
        check_budgets(observed, budgets)
        for name, info in observed.items():
            budget = budgets[name]
            require(info["gpu"] == budget["gpu"] and info["display_period_ns"] == budget["display_period_ns"],
                    f"{name} driver or refresh period changed")
            for key, limit in budget["limits"].items():
                require(info[key] <= limit, f"{name} {key} measured {info[key]}, limit {limit}")
    else:
        require(budgets == {}, "budgets are for nightly runs only")
    return observed


def validate_release(report, sha):
    policy = Policy("nightly")
    require(report["schema"] == SCHEMA and report["mode"] == policy.mode
            and re.fullmatch(r"[a-f0-9]{40}", sha)
            and re.fullmatch(r"[a-f0-9]{40}", report["source"]["portico_commit"])
            and report["source"]["commit"] == sha and report["source"]["dirty"] is False,
            "require a clean nightly run for the exact source revision")
    _digest(report["layer_sha256"])
    require(report["measurements"] == evaluate(report["devices"], report["budgets"], policy),
            "incorrect measurement summary")
