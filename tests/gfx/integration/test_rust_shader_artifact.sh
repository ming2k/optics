#!/usr/bin/env bash
# test_rust_shader_artifact.sh — `optics-sc --out-rs` produces a Rust module a
# Cargo consumer can actually include (ADR-0199).
#
# Arguments: rustc optics-sc slangc spirv-val contract shader include...
#
# The generated file is included inside a module, which is how a build script's
# OUT_DIR artifact is normally used. That rejects inner attributes and C numeric
# suffixes — the two defects the first version of the emitter had.
set -euo pipefail

RUSTC="$1"
SC="$2"
SLANGC="$3"
SPIRV_VAL="$4"
CONTRACT="$5"
SHADER="$6"
shift 6

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

"$SC" build \
    --slangc "$SLANGC" --spirv-val "$SPIRV_VAL" \
    --source "$SHADER" --stage fragment --entry main \
    --contract "$CONTRACT" \
    --out-spv "$WORK/probe.spv" \
    --out-c "$WORK/probe.shader.h" \
    --out-rs "$WORK/probe.shader.rs" \
    --out-json "$WORK/probe.shader.json" \
    "$@"

cat >"$WORK/main.rs" <<'RS'
#[allow(dead_code)]
mod generated {
    include!(concat!(env!("ARTIFACT_DIR"), "/probe.shader.rs"));
}
fn main() {
    assert_eq!(generated::CONTRACT_ABI, 1);
    assert_eq!(generated::COLOR_OUTPUT_COUNT, 1);
    assert!(!generated::SPIRV.is_empty());
}
RS

ARTIFACT_DIR="$WORK" "$RUSTC" --edition 2024 "$WORK/main.rs" -o "$WORK/probe"
"$WORK/probe"
