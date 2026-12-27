"""Built-in shader recipes shared by Meson, release assembly and portability tests."""

from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import shlex
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
STAGES = {"vert": "vertex", "frag": "fragment", "comp": "compute"}
INCLUDES = ["src/canvas/shaders", "src/shaders", "include"]
TARGETS = ("spirv", "dxil", "metal", "wgsl")
BUNDLE = ROOT / "generated"
RELEASE_SLANG = "2026.21"

# [directory, source stem, stage, output stem, compile-time defines]
SHADERS = [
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


def recipes(target, version):
    if target == "spirv":
        for directory, stem, ext, out, defines in SHADERS:
            source = f"src/{directory}/shaders/{stem}.{ext}.slang"
            yield (f"{out}.{ext}.spv", source, "-target", target, "-profile", "spirv_1_6",
                   "-Wno-41012", "-entry", "main", "-stage", STAGES[ext],
                   *("-I" + path for path in INCLUDES), *("-D" + d for d in defines))
    else:
        name = f"composite-{version}.wgsl" if target == "wgsl" else f"composite.{target}"
        profile = ["-profile", "sm_6_6"] if target == "dxil" else []
        yield (name, "src/native/composite.slang", "-entry", "opticsComposite",
               "-stage", "compute", "-target", target, *profile)


def inputs():
    yield "shaders.py"
    yield "include/optics/gfx/shader_abi.h"
    yield "src/native/stream.h"
    yield "src/native/composite.slang"
    for directory in ("src/canvas/shaders", "src/effect/shaders", "src/shaders"):
        for path in sorted((ROOT / directory).iterdir()):
            if path.suffix in {".slang", ".h"}:
                yield path.relative_to(ROOT).as_posix()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def metadata(version):
    return {"format": 1, "version": version, "slangc": RELEASE_SLANG,
            "sources": {name: digest(ROOT / name) for name in inputs()}}


def compile_shader(job):
    target, (name, source, *args) = job
    output = BUNDLE / name
    # Reject new transitive includes outside the manifest's input set.
    # Slang emits one Make rule with absolute prerequisites on the Linux release host.
    depfile = BUNDLE / (name + ".d")
    subprocess.run(["slangc", source, *args, "-o", output, "-depfile", depfile],
                   cwd=ROOT, check=True)
    _, separator, deps = depfile.read_text(encoding="utf-8").partition(": ")
    depfile.unlink()
    if not separator or not deps.strip():
        sys.exit(f"Missing dependencies for {name}")
    tracked = {ROOT / path for path in inputs()}
    for path in shlex.split(deps):
        if Path(path).resolve() not in tracked:
            sys.exit(f"Untracked shader input for {name}: {path}")
    if target == "spirv":
        subprocess.run(["spirv-val", "--target-env", "vulkan1.3", output], check=True)
    elif target == "dxil":
        subprocess.run(["dxv", output], check=True)
    if not output.stat().st_size:
        sys.exit(f"Empty shader: {name}")
    return name, digest(output)


def generate(version):
    compiler = subprocess.check_output(["slangc", "-version"], stderr=subprocess.STDOUT, text=True).strip()
    if compiler != RELEASE_SLANG:
        sys.exit(f"Release shaders require slangc {RELEASE_SLANG}, found {compiler}")
    info = metadata(version)
    BUNDLE.mkdir()
    jobs = [(target, row) for target in TARGETS for row in recipes(target, version)]
    with ThreadPoolExecutor(max_workers=min(8, os.cpu_count() or 1)) as pool:
        info["outputs"] = dict(pool.map(compile_shader, jobs))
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
