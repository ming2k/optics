#!/usr/bin/env bash
# test_shader_tool_rejects.sh — the shader driver's failure modes are part of
# the contract (ADR-0197 / ADR-0199).
#
# Every case writes the smallest shader that should be refused, then asserts
# that `optics-sc` exits non-zero *and* names the reason. A gate that cannot
# fail is indistinguishable from no gate.
set -euo pipefail

SC="$1"
SLANGC="$2"
SPIRV_VAL="$3"
CONTRACT="$4"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

build() {
    "$SC" build \
        --slangc "$SLANGC" --spirv-val "$SPIRV_VAL" \
        --source "$1" --stage "$2" --entry main \
        --contract "$CONTRACT" \
        --out-spv "$WORK/out.spv" \
        --out-c "$WORK/out.shader.h" \
        --out-json "$WORK/out.shader.json" \
        "${@:3}"
}

expect_rejected() {
    local name="$1"
    local needle="$2"
    shift 2
    local log="$WORK/$name.log"
    if build "$@" >"$log" 2>&1; then
        fail "$name was accepted"
    fi
    grep -qi -- "$needle" "$log" || {
        echo "--- $name log ---" >&2
        cat "$log" >&2
        fail "$name failed without naming '$needle'"
    }
}

# 1. A three-component push field has no unambiguous std140/C layout.
cat >"$WORK/vec3.comp.slang" <<'SLANG'
struct Push { float3 bad; };
[[vk::push_constant]] Push pc;
[shader("compute")] [numthreads(1, 1, 1)]
void main() { if (pc.bad.x > 0.0f) return; }
SLANG
expect_rejected vec3 "3-component" "$WORK/vec3.comp.slang" compute

# 2. A push block past the published budget.
cat >"$WORK/budget.comp.slang" <<'SLANG'
struct Push { float data[64]; };
[[vk::push_constant]] Push pc;
[shader("compute")] [numthreads(1, 1, 1)]
void main() { if (pc.data[0] > 0.0f) return; }
SLANG
expect_rejected budget "contract guarantees" "$WORK/budget.comp.slang" compute

# 3. A fragment shader with two colour outputs; gfx has one attachment.
cat >"$WORK/two.frag.slang" <<'SLANG'
struct Out { float4 a : SV_Target0; float4 b : SV_Target1; };
[shader("fragment")] Out main() {
    Out o;
    o.a = float4(1.0f, 0.0f, 0.0f, 1.0f);
    o.b = float4(0.0f, 1.0f, 0.0f, 1.0f);
    return o;
}
SLANG
expect_rejected two_targets "colour outputs" "$WORK/two.frag.slang" fragment

# 4. Integer vertex inputs; gfx exposes float32 vertex formats only.
cat >"$WORK/int_attr.vert.slang" <<'SLANG'
struct In { [[vk::location(0)]] int2 p : POSITION; };
[shader("vertex")] float4 main(In input) : SV_Position {
    return float4(float2(input.p), 0.0f, 1.0f);
}
SLANG
expect_rejected int_attr "float32" "$WORK/int_attr.vert.slang" vertex

# 5. A stale artifact is refused by `check` against the installed contract.
cat >"$WORK/ok.frag.slang" <<'SLANG'
struct Push { float value; };
[[vk::push_constant]] Push pc;
[shader("fragment")] float4 main() : SV_Target {
    return float4(pc.value, 0.0f, 0.0f, 1.0f);
}
SLANG
build "$WORK/ok.frag.slang" fragment
sed 's/OPTICS_GFX_SHADER_ABI 1/OPTICS_GFX_SHADER_ABI 2/' "$CONTRACT" >"$WORK/abi2.h"
if "$SC" check --contract "$WORK/abi2.h" --spv "$WORK/out.spv" --json "$WORK/out.shader.json" \
    >"$WORK/abi.log" 2>&1; then
    fail "check accepted an artifact built against another ABI"
fi
grep -qi "contract" "$WORK/abi.log" || fail "ABI mismatch was not named"

# 6. Validation cannot be skipped.
if "$SC" build \
    --slangc "$SLANGC" --spirv-val "$SPIRV_VAL" --no-spirv-val \
    --source "$WORK/ok.frag.slang" --stage fragment --entry main \
    --contract "$CONTRACT" --out-spv "$WORK/x.spv" --out-c "$WORK/x.h" \
    >"$WORK/skip.log" 2>&1; then
    fail "--no-spirv-val was accepted"
fi
grep -qi "unrecognised" "$WORK/skip.log" || fail "--no-spirv-val failed without saying why"
