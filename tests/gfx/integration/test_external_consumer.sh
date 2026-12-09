#!/usr/bin/env bash
# test_external_consumer.sh — prove the published shader seam is usable from
# outside this repository (ADR-0197).
#
# The unit of the claim is not "the example compiles in-tree"; it is "a project
# that has never seen this source tree can write a shader, compile it, and hand
# the result to liboptics_gfx". So this script writes its own shader and its own
# C file into a scratch directory, discovers everything through pkg-config and
# `optics-sc`, and never includes a path from the repository.
#
# Usage:
#   test_external_consumer.sh [--uninstalled | --prefix DIR]
#
#   --uninstalled   consume the meson build tree (build/meson-uninstalled/*.pc,
#                   build/tools/optics-sc). What CI can run without installing.
#   --prefix DIR    consume a staged install (meson install --destdir DIR, where
#                   DIR/usr/local/... is the prefix). Proves the *shipped*
#                   headers, .pc variables and installed tool agree.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
MODE="${1:---uninstalled}"

case "$MODE" in
    --uninstalled)
        BUILD_DIR="${OPTICS_BUILD_DIR:-$ROOT/build}"
        if [ ! -d "$BUILD_DIR/meson-uninstalled" ]; then
            echo "error: $BUILD_DIR/meson-uninstalled is missing; configure and build first" >&2
            exit 1
        fi
        export PKG_CONFIG_PATH="$BUILD_DIR/meson-uninstalled${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
        LD_PATH="$BUILD_DIR/libs/gfx"
        ;;
    --prefix)
        PREFIX="${2:?--prefix needs a directory}"
        if [ -z "${PKG_CONFIG_PATH:-}" ]; then
            echo "error: --prefix needs PKG_CONFIG_PATH pointing at the install's pkgconfig" >&2
            exit 1
        fi
        LD_PATH="$(pkg-config --variable=libdir optics-gfx)"
        PREFIX="$PREFIX"
        ;;
    *)
        echo "usage: $0 [--uninstalled | --prefix DIR]" >&2
        exit 2
        ;;
esac

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

# --- 1. Discover the contract and the tool through pkg-config ----------------
pkg-config --exists optics-gfx-shaders || fail "pkg-config cannot find optics-gfx-shaders"
SHADERDIR="$(pkg-config --variable=shaderdir optics-gfx-shaders)"
ABI="$(pkg-config --variable=shader_abi optics-gfx-shaders)"
BUDGET="$(pkg-config --variable=push_constant_bytes optics-gfx-shaders)"
SC="$(pkg-config --variable=optics_sc optics-gfx-shaders)"

[ -n "$SHADERDIR" ] || fail "optics-gfx-shaders publishes no shaderdir"
[ -f "$SHADERDIR/optics_gfx_abi.h" ] || fail "shaderdir has no optics_gfx_abi.h: $SHADERDIR"
[ -f "$SHADERDIR/optics_gfx_bindless.slang" ] || fail "shaderdir has no bindless contract"
[ -x "$SC" ] || fail "optics_sc is not an executable: $SC"
[ -n "$ABI" ] && [ -n "$BUDGET" ] || fail "contract variables are empty"

SLANGC="$(command -v slangc)" || fail "slangc not on PATH (needed on the build machine)"
SPIRV_VAL="$(command -v spirv-val)" || fail "spirv-val not on PATH (optics-sc validates by default)"

# --- 2. A scratch project that knows nothing about this repository -----------
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/shaders"

cat >"$WORK/shaders/probe.comp.slang" <<'SLANG'
#include "optics_gfx_bindless.slang"

struct ProbePush {
    uint32_t input_handle;
    uint32_t sampler_handle;
    uint32_t output_handle;
    float    gain;
    uint32_t width;
    uint32_t height;
};

[[vk::push_constant]]
ProbePush pc;

[shader("compute")] [numthreads(4, 2, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;
    float2 uv = (float2(id.xy) + 0.5f) / float2(float(pc.width), float(pc.height));
    float4 c = optics_gfx_bindless_sample_level(pc.input_handle, pc.sampler_handle, uv, 0.0f);
    optics_gfx_bindless_store(pc.output_handle, int2(id.xy), c * pc.gain);
}
SLANG

# --- 3. Compile it with optics-sc, never with a hand-written slangc command --
"$SC" build \
    --slangc "$SLANGC" --spirv-val "$SPIRV_VAL" \
    --source "$WORK/shaders/probe.comp.slang" \
    --stage compute --entry main \
    --contract "$SHADERDIR/optics_gfx_abi.h" \
    --out-spv "$WORK/probe.comp.spv" \
    --out-c "$WORK/probe.comp.shader.h" \
    --out-json "$WORK/probe.comp.shader.json" \
    --include "$SHADERDIR" \
    || fail "optics-sc build failed"

# --- 4. A consumer that only knows the public headers ------------------------
cat >"$WORK/main.c" <<'C'
#include <optics/gfx/compute.h>
#include <optics/gfx/shader.h>
#include <stdio.h>
#include <string.h>

#include "probe.comp.shader.h" /* generated next to the .spv, embedded by it */

int main(void) {
    /* The generated structs and constants are the *only* description of the
     * layout: nothing here re-types a field or an offset. */
    static_assert(sizeof(probe_comp_push) == PROBE_COMP_PUSH_BYTES,
                  "reflected push size");
    static_assert(PROBE_COMP_STORAGE_FORMAT == OPTICS_GFX_FORMAT_RGBA8_UNORM,
                  "reflected storage format");
    static_assert(PROBE_COMP_WORKGROUP_X == 4u && PROBE_COMP_WORKGROUP_Y == 2u,
                  "reflected workgroup");

    /* Device-free: a module is validated bytecode plus reflected facts, so a
     * consumer (or a CI job) can verify the artifact without a Vulkan ICD. */
    optics_gfx_shader_module *module = nullptr;
    optics_gfx_result r =
        optics_gfx_shader_module_create(&(optics_gfx_shader_module_desc)PROBE_COMP_MODULE_DESC,
                                        &module);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_error_info ei;
        optics_gfx_get_last_error(&ei);
        fprintf(stderr, "shader_module_create -> %s (%s)\n", optics_gfx_result_string(r),
                ei.message ? ei.message : "(no detail)");
        return 1;
    }

    optics_gfx_shader_info info = optics_gfx_shader_module_info(module);
    printf("probe: words=%zu push=%u workgroup=%ux%ux%u format=%s hash=0x%08x abi=%u\n",
           (size_t)PROBE_COMP_SPV_WORDS, (unsigned)info.push_constant_bytes,
           (unsigned)info.workgroup[0], (unsigned)info.workgroup[1],
           (unsigned)info.workgroup[2],
           PROBE_COMP_STORAGE_FORMAT_NAME, (unsigned)info.content_hash,
           (unsigned)info.contract_abi);

    int status = 0;
    if (info.push_constant_bytes != PROBE_COMP_PUSH_BYTES) {
        fprintf(stderr, "module disagrees with the generated header about push bytes\n");
        status = 1;
    }
    if (info.storage_format != PROBE_COMP_STORAGE_FORMAT) {
        fprintf(stderr, "module disagrees with the generated header about the format\n");
        status = 1;
    }
    if (strcmp(optics_gfx_shader_module_entry_point(module), PROBE_COMP_ENTRY_POINT) != 0) {
        fprintf(stderr, "module entry point disagrees with the generated header\n");
        status = 1;
    }
    optics_gfx_shader_module_release(module);
    return status;
}
C

# --- 5. Build and run it the way an outside project would --------------------
CC="${CC:-cc}"
$CC -std=c23 -Wall -Wextra -Werror \
    $(pkg-config --cflags optics-gfx) \
    -I"$WORK" -o "$WORK/consumer" "$WORK/main.c" \
    $(pkg-config --libs optics-gfx) \
    -Wl,-rpath,"$LD_PATH" \
    || fail "the out-of-tree consumer did not compile"

OUTPUT="$(LD_LIBRARY_PATH="$LD_PATH${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$WORK/consumer")" \
    || fail "the out-of-tree consumer rejected the artifact"
echo "  $OUTPUT"

# --- 6. Re-validate the artifact against the installed contract --------------
"$SC" check --contract "$SHADERDIR/optics_gfx_abi.h" --spv "$WORK/probe.comp.spv" \
    --json "$WORK/probe.comp.shader.json" \
    || fail "optics-sc check rejected the artifact"

echo "shader external consumer ok ($MODE, contract $ABI, budget $BUDGET)"
