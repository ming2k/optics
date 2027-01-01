"""Built-in shader recipes shared by Meson, release assembly and portability tests."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
STAGES = {"vert": "vertex", "frag": "fragment", "comp": "compute"}
INCLUDES = ["src/canvas/shaders", "src/shaders", "include"]
PROFILES = {
    "spirv": ("-profile", "spirv_1_6", "-Wno-41012"),
    "dxil": ("-profile", "sm_6_6"),
    "metal": (),
    "wgsl": (),
}
TARGETS = tuple(PROFILES)
DESKTOP_TARGETS = tuple(t for t in TARGETS if t != "wgsl")
COMPOSITOR = "src/native/composite.slang"
BUNDLE = ROOT / "generated"
RELEASE_SLANG = "2026.21"
WORKERS = min(8, os.cpu_count() or 1)

# [directory, source stem, stage, output stem, compile-time defines]
SHADERS = [
    ['vulkan', 'indexed',            'vert', 'indexed',                 []],
    ['vulkan', 'indexed',            'vert', 'indexed_material',        ['MATERIAL=1']],
    ['vulkan', 'indexed',            'vert', 'indexed_depth',           ['DEPTH_ONLY=1']],
    ['vulkan', 'indexed',            'frag', 'indexed_depth',           ['DEPTH_ONLY=1']],
    ['vulkan', 'indexed',            'frag', 'indexed',                 []],
    ['vulkan', 'indexed',            'frag', 'indexed_unorm',           ['ENCODE_SRGB=1']],
    ['vulkan', 'indexed',            'frag', 'indexed_blend',           ['BLEND=1']],
    ['vulkan', 'indexed',            'frag', 'indexed_blend_unorm',     ['BLEND=1', 'ENCODE_SRGB=1']],
    ['canvas', 'canvas_solid',       'vert', 'canvas_solid',            []],
    ['canvas', 'canvas_solid',       'frag', 'canvas_solid',            []],
    ['canvas', 'canvas_gradient',    'frag', 'canvas_gradient',         []],
    ['canvas', 'canvas_image',       'frag', 'canvas_image',            []],
    ['canvas', 'canvas_glyph',       'frag', 'canvas_glyph',            []],
    ['canvas', 'canvas_sdf',         'vert', 'canvas_sdf',              []],
    ['canvas', 'canvas_sdf',         'frag', 'canvas_sdf',              []],
    ['canvas', 'canvas_output',      'vert', 'canvas_output',           []],
    ['canvas', 'canvas_output',      'frag', 'canvas_output',           []],
    ['canvas', 'canvas_tile_raster', 'comp', 'canvas_tile_raster',      []],
    ['canvas', 'canvas_tile_clear',  'comp', 'canvas_tile_clear',       []],
    ['canvas', 'canvas_tile_bin',    'comp', 'canvas_tile_bin_count',   []],
    ['canvas', 'canvas_tile_bin',    'comp', 'canvas_tile_bin_scatter', ['FOR_SCATTER=1']],
    ['canvas', 'canvas_tile_scan',   'comp', 'canvas_tile_scan_offsets', []],
    ['canvas', 'canvas_tile_scan',   'comp', 'canvas_tile_scan_backdrop', ['FOR_BACKDROP=1']],
    ['canvas', 'canvas_vector',      'frag', 'canvas_vector',           []],
    ['effect', 'effect_blur',        'comp', 'effect_blur',             []],
    ['effect', 'effect_backdrop',    'comp', 'effect_backdrop',         []],
    ['effect', 'effect_shadow',      'comp', 'effect_shadow',           []],
    # ADR-0069: rgba16f storage variants for working-space (16F) content.
    ['effect', 'effect_blur',        'comp', 'effect_blur_16f',           ['EFFECT_STORAGE_RGBA16F']],
    ['effect', 'effect_backdrop',    'comp', 'effect_backdrop_16f',       ['EFFECT_STORAGE_RGBA16F']],
    ['effect', 'effect_shadow',      'comp', 'effect_shadow_16f',         ['EFFECT_STORAGE_RGBA16F']],
]


def pipeline_recipes(target):
    """Graphics and effect pipelines, including the cross-native ABI checks."""
    suffix = "spv" if target == "spirv" else target
    flags = () if target == "spirv" else (f"-DOPTICS_GFX_TARGET_{target.upper()}=1",)
    for directory, stem, ext, out, defines in SHADERS:
        source = f"src/{directory}/shaders/{stem}.{ext}.slang"
        yield (f"{out}.{ext}.{suffix}", source, "-target", target, *PROFILES[target], *flags,
               "-entry", "main", "-stage", STAGES[ext],
               *("-I" + path for path in INCLUDES), *("-D" + d for d in defines))


def recipes(target, version, *, portability=False):
    # Only Vulkan ships these graphics and effect pipelines. ADR-0212 also
    # requires the same sources to compile as DXIL and MSL.
    if target == "spirv" or portability:
        yield from pipeline_recipes(target)
    if target != "spirv":
        name = f"composite-{version}.wgsl" if target == "wgsl" else f"composite.{target}"
        yield (name, COMPOSITOR, "-entry", "opticsComposite",
               "-stage", "compute", "-target", target, *PROFILES[target])


def inputs():
    yield "shaders.py"
    yield "include/optics/gfx/shader_abi.h"
    yield "src/native/stream.h"
    yield COMPOSITOR
    for directory in ("src/canvas/shaders", "src/effect/shaders", "src/vulkan/shaders", "src/shaders"):
        for path in sorted((ROOT / directory).iterdir()):
            if path.suffix in {".slang", ".h"}:
                yield path.relative_to(ROOT).as_posix()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def metadata(version):
    return {"format": 1, "version": version, "slangc": RELEASE_SLANG,
            "sources": {name: digest(ROOT / name) for name in inputs()}}


def compile_shader(target, recipe, directory, *options):
    name, source, *args = recipe
    output = directory / name
    subprocess.run(["slangc", source, *args, "-o", output, *options], cwd=ROOT, check=True)
    if not output.stat().st_size:
        sys.exit(f"Empty shader: {name}")
    if target == "spirv":
        subprocess.run(["spirv-val", "--target-env", "vulkan1.3", output], check=True)
    return output


def check_shader(job):
    target, recipe, directory = job
    native = recipe[1] == COMPOSITOR
    reflection = directory / "composite.json"
    options = ("-reflection-json", reflection) if native and target == "dxil" else ()
    output = compile_shader(target, recipe, directory, *options)
    if native and target == "dxil":
        params = json.loads(reflection.read_text(encoding="utf-8"))["parameters"]
        bindings = [(p["name"], p["binding"]["kind"], p["binding"]["index"]) for p in params]
        if bindings != [("commands", "shaderResource", 0), ("pixels", "unorderedAccess", 0)]:
            sys.exit(f"{output.name}: expected root descriptors t0 and u0")
    if target == "metal":
        msl = output.read_text(encoding="utf-8")
        if native and any(f"[[buffer({slot})]]" not in msl for slot in (0, 1)):
            sys.exit(f"{output.name}: missing Metal command or output buffer")
        for line in msl.splitlines():
            if "[]" in line and any(tag in line for tag in ("[[vertex]]", "[[fragment]]", "[[kernel]]")):
                sys.exit(f"{output.name}: bare unbounded array in Metal entry: {line.strip()}")


def check(args):
    parser = argparse.ArgumentParser(prog="shaders.py check", description="Check desktop shader portability.")
    parser.add_argument("--target", choices=[*DESKTOP_TARGETS, "all"], required=True)
    target = parser.parse_args(args).target
    targets = DESKTOP_TARGETS if target == "all" else [target]
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(WORKERS) as pool:
        jobs = [(t, row, Path(tmp)) for t in targets for row in recipes(t, None, portability=True)]
        list(pool.map(check_shader, jobs))
    print(f"Checked {len(jobs)} shaders across {', '.join(targets)}")


def bundle_shader(job):
    target, recipe = job
    name = recipe[0]
    # Reject new transitive includes outside the manifest's input set.
    # Slang emits one Make rule with absolute prerequisites on the Linux release host.
    depfile = BUNDLE / (name + ".d")
    output = compile_shader(target, recipe, BUNDLE, "-depfile", depfile)
    _, separator, deps = depfile.read_text(encoding="utf-8").partition(": ")
    depfile.unlink()
    if not separator or not deps.strip():
        sys.exit(f"Missing dependencies for {name}")
    tracked = {ROOT / path for path in inputs()}
    for path in shlex.split(deps):
        if Path(path).resolve() not in tracked:
            sys.exit(f"Untracked shader input for {name}: {path}")
    if target == "dxil":
        subprocess.run(["dxv", output], check=True)
    return name, digest(output)


def generate(version):
    compiler = subprocess.check_output(["slangc", "-version"], stderr=subprocess.STDOUT, text=True).strip()
    if compiler != RELEASE_SLANG:
        sys.exit(f"Release shaders require slangc {RELEASE_SLANG}, found {compiler}")
    info = metadata(version)
    BUNDLE.mkdir()
    jobs = [(target, row) for target in TARGETS for row in recipes(target, version)]
    with ThreadPoolExecutor(WORKERS) as pool:
        info["outputs"] = dict(pool.map(bundle_shader, jobs))
    (BUNDLE / "manifest.json").write_text(json.dumps(info, sort_keys=True, indent=2) + "\n", encoding="utf-8")


def verify(target, version):
    info = json.loads((BUNDLE / "manifest.json").read_text(encoding="utf-8"))
    if not isinstance(info, dict) or not isinstance(info.get("outputs"), dict):
        sys.exit("Invalid built-in shader manifest")
    for key, value in metadata(version).items():
        if info.get(key) != value:
            sys.exit(f"Shader bundle {key} mismatch. Rebuild with -Dshader_mode=source.")
    for name, *_ in recipes(target, version):
        if info["outputs"].get(name) != digest(BUNDLE / name):
            sys.exit(f"Shader checksum mismatch: {name}")


if __name__ == "__main__":
    command, *args = sys.argv[1:]
    if command == "inputs":
        print(*inputs(), sep="\n")
    elif command == "check":
        try:
            check(args)
        except (OSError, subprocess.CalledProcessError) as error:
            sys.exit(str(error))
    elif command == "plan":
        for row in recipes(*args):
            print(*row)
    elif command == "verify":
        try:
            verify(*args[:2])
        except (OSError, ValueError) as error:
            sys.exit(f"Cannot verify shader bundle: {error}")
    elif command == "dist":
        # Run the archived recipes against the exact sources Meson staged.
        script = Path(os.environ["MESON_DIST_ROOT"]) / "libs/gfx/shaders.py"
        subprocess.run([sys.executable, script, "generate", *args], check=True)
    elif command == "generate" and ROOT == Path(os.environ["MESON_DIST_ROOT"]).resolve() / "libs/gfx":
        generate(*args)
    else:
        sys.exit(f"Unknown shader command: {command}")
