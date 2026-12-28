#!/usr/bin/env python3
"""Build once and qualify the same Android artifacts on all assigned lab devices."""

import argparse
from contextlib import contextmanager
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import shutil
import tempfile

import evidence
import lab
import qualify
from verify import require


@contextmanager
def selected(serial):
    previous = os.environ.get("ANDROID_SERIAL")
    try:
        os.environ["ANDROID_SERIAL"] = serial
        qualify.pin_device()
        require(os.environ["ANDROID_SERIAL"] == serial, "device changed after preflight")
        yield
    finally:
        if previous is None:
            os.environ.pop("ANDROID_SERIAL", None)
        else:
            os.environ["ANDROID_SERIAL"] = previous


def run(policy):
    source = qualify.revision()
    require(not source["dirty"], "start the lab from a clean checkout")
    lab.check_host()
    inventory = lab.discover()
    phones = {name: info for name, (_, info) in inventory.items()}
    evidence.check_coverage(list(phones.values()), policy)
    budgets = {}
    if policy.mode == "nightly":
        budgets = lab.read_config("OPTICS_ANDROID_BUDGETS")
        evidence.check_budgets(phones, budgets)

    layer = Path(os.environ["OPTICS_ANDROID_VALIDATION_LAYER"]).resolve(strict=True)
    layer_hash = qualify.digest(layer)
    devices = {}
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        key = root / "debug.keystore"
        shutil.copyfile(os.environ["OPTICS_ANDROID_TEST_KEY"], key)
        key.chmod(0o600)
        packages = qualify.build_packages(root, layer)
        sdk = qualify.build_sdk(root)
        require(qualify.digest(layer) == layer_hash, "validation layer changed during build")
        with qualify.staged_sdk(sdk) as lib:
            for name, (serial, expected) in inventory.items():
                if os.environ.get("GITHUB_ACTIONS") == "true":
                    print("::add-mask::" + serial, flush=True)
                print(f"Testing {name}", flush=True)
                with selected(serial):
                    lab.check_awake(name, serial)
                    device = qualify.exercise_device(sdk, lib, packages, policy)
                ui = device["runs"]["ui_release"]
                require(all(ui[k] == v for k, v in expected.items()), f"{name} changed after preflight")
                devices[name] = device

    require(qualify.revision() == source, "checkout changed during device qualification")
    observed = evidence.evaluate(devices, budgets, policy)
    return {"schema": evidence.SCHEMA, "mode": policy.mode, "source": source,
            "completed_utc": datetime.now(timezone.utc).isoformat(), "layer_sha256": layer_hash,
            "devices": devices, "measurements": observed, "budgets": budgets}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mode", choices=evidence.MODES, required=True)
    parser.add_argument("--report", type=Path, required=True, help="new JSON file outside the checkout")
    args = parser.parse_args()
    if args.report.exists() or args.report.resolve().is_relative_to(qualify.ROOT):
        parser.error("choose a new report file outside the checkout")
    report = run(evidence.Policy(args.mode))
    serialized = json.dumps(report, allow_nan=False, indent=2)
    args.report.parent.mkdir(parents=True, exist_ok=True)
    with args.report.open("x", encoding="utf-8") as output:
        output.write(serialized + "\n")
    print(f"Completed {args.mode} on {len(report['devices'])} devices at {report['source']['commit']}")


if __name__ == "__main__":
    main()
