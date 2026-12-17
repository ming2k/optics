# liboptics_gfx — the rendering foundation: Vulkan 1.3 RHI, 2D canvas (GPU and CPU
# backends), compute pipelines, image effects, the analytic curve kernel, and
# distance fields.
#
# gfx is one library with one ABI. There are no per-module build switches:
# every installed liboptics_gfx exports the same symbols and ships the same headers,
# so "which gfx is this?" is answered by the version alone.

vulkan_dep  = dependency('vulkan',  version : '>=1.3', required : true)
threads_dep = dependency('threads')

gfx_inc = [include_directories('include'), include_directories('.')]

# dma-buf (fd-based external memory import/export + sync_file fences) is
# Linux-only. Elsewhere src/core/dmabuf_stub.c answers every public entry point
# with OPTICS_GFX_ERROR_UNSUPPORTED, so call sites need no #ifdef (ADR-0052).
have_dmabuf = host_machine.system() == 'linux'

gfx_sources = files(
  'src/core/device.c',
  'src/core/surface.c',
  'src/core/memory.c',
  'src/core/oneshot.c',
  'src/core/frame.c',
  'src/core/damage_history.c',
  'src/core/plan.c',
  'src/core/render_plan.c',
  'src/core/result.c',
  'src/core/version.c',
  'src/core/log.c',
  'src/core/format.c',
  'src/core/sampler.c',
  'src/core/buffer.c',
  'src/core/target.c',
  'src/core/graphics_pipeline.c',
  'src/core/shader.c',
  'src/core/vk_allocator.c',
  'src/core/observe.c',
  'src/core/profile.c',
  'src/core/icc.c',
  'src/math/vec.c',
  'src/math/mat.c',
  'src/math/quat.c',
  'src/math/color.c',
  'src/math/colorspace.c',
  'src/math/arena.c',
  'src/curve/curve.c',
  'src/sdf/sdf.c',
  'src/canvas/image.c',
  'src/canvas/canvas.c',
  'src/canvas/canvas_dispatch.c',
  'src/canvas/path.c',
  'src/canvas/paint.c',
  'src/canvas/geometry_stroke.c',
  'src/canvas/curve_flatten.c',
  'src/canvas/coverage_raster.c',
  'src/canvas/canvas_tile.c',
  'src/canvas/renderer.c',
  'src/canvas/record.c',
  'src/canvas/backend_vk.c',
  'src/canvas/backend_cpu.c',
  'src/canvas/dmabuf_acquire.c',
  'src/canvas/encoder.c',
  'src/compute/compute.c',
  'src/effect/effect.c',
)
if have_dmabuf
  gfx_sources += files('src/core/dmabuf.c')
else
  gfx_sources += files('src/core/dmabuf_stub.c')
endif

gfx_c_args = ['-DOPTICS_GFX_BUILDING=1']
gfx_public_defines = []
if have_dmabuf
  gfx_c_args += '-DOPTICS_GFX_HAVE_DMABUF=1'
  gfx_public_defines += '-DOPTICS_GFX_HAVE_DMABUF=1'
endif

# Observation-plane attribution (ADR-0129). Off by default so a release build
# carries no name/site machinery.
if get_option('observe_attribution')
  gfx_c_args += '-DOPTICS_GFX_OBSERVE_ATTRIBUTION=1'
endif

# ---------------------------------------------------------------------------
# Shaders (Slang -> SPIR-V via optics-sc, ADR-0156 / ADR-0197).
#
# One table, one rule: every row is one artifact. `optics-sc` owns the compiler
# flags, validates the module with spirv-val, reflects it against the installed
# contract, and emits a C header that embeds the bytecode. No .c file in this
# library writes `#embed` or a `sizeof(some_spv)` triple by hand any more, and
# therefore no `--embed-dir` is needed: a generated header embeds the `.spv`
# that sits beside it.
# ---------------------------------------------------------------------------
optics_sc = find_program('optics-sc', native : true)
slangc = find_program('slangc', required : true)
spirv_val = find_program('spirv-val', required : true)
gfx_contract = meson.current_source_dir() / 'include/optics/gfx/shaders/optics_gfx_abi.h'

gfx_shader_inc = [
  meson.current_source_dir() / 'src/canvas/shaders',
  meson.current_source_dir() / 'include',
  meson.current_source_dir() / 'include/optics/gfx/shaders',
]
# Shared snippets: editing any of them rebuilds every shader.
optics_gfx_shader_deps = files(
  'src/canvas/shaders/canvas_color.slang',
  'src/canvas/shaders/canvas_image_common.slang',
  'src/canvas/shaders/canvas_tile_common.slang',
  'include/optics/gfx/shaders/optics_gfx_bindless.slang',
  'include/optics/gfx/shaders/optics_gfx_sdf.slang',
  'include/optics/gfx/shaders/optics_gfx_vector_eval.slang',
)
optics_gfx_stage = {'vert' : 'vertex', 'frag' : 'fragment', 'comp' : 'compute'}

# [directory, source stem, stage, output stem, compile-time defines, per-shader push struct]
#
# `push_struct` is false for the draw pipelines that read the shared canvas push
# union (`optics_gfx_canvas_push` in src/canvas/internal.h): a per-shader struct
# would be a second, disagreeing description of one block. Their generated
# headers still state every reflected field offset, and renderer.c asserts the
# union's members against them (ADR-0199). The tile compute shaders and the
# effects each own their block, so they get a reflected struct that the host
# includes instead of transcribing.
optics_gfx_shaders = [
  ['canvas', 'canvas_solid',       'vert', 'canvas_solid',            [],                    false],
  ['canvas', 'canvas_solid',       'frag', 'canvas_solid',            [],                    false],
  ['canvas', 'canvas_gradient',    'frag', 'canvas_gradient',         [],                    false],
  ['canvas', 'canvas_image',       'frag', 'canvas_image',            [],                    false],
  ['canvas', 'canvas_glyph',       'frag', 'canvas_glyph',            [],                    false],
  ['canvas', 'canvas_sdf',         'vert', 'canvas_sdf',              [],                    false],
  ['canvas', 'canvas_sdf',         'frag', 'canvas_sdf',              [],                    false],
  ['canvas', 'canvas_output',      'vert', 'canvas_output',           [],                    false],
  ['canvas', 'canvas_output',      'frag', 'canvas_output',           [],                    false],
  ['canvas', 'canvas_tile_raster', 'comp', 'canvas_tile_raster',      [],                    true],
  ['canvas', 'canvas_tile_clear',  'comp', 'canvas_tile_clear',       [],                    true],
  ['canvas', 'canvas_tile_bin',    'comp', 'canvas_tile_bin_count',   [],                    true],
  ['canvas', 'canvas_tile_bin',    'comp', 'canvas_tile_bin_scatter', ['FOR_SCATTER=1'],     true],
  ['canvas', 'canvas_tile_scan',   'comp', 'canvas_tile_scan_offsets', [],                   true],
  ['canvas', 'canvas_tile_scan',   'comp', 'canvas_tile_scan_backdrop', ['FOR_BACKDROP=1'], true],
  ['canvas', 'canvas_vector',      'frag', 'canvas_vector',           [],                    false],
  ['effect', 'effect_blur',        'comp', 'effect_blur',             [],                    true],
  ['effect', 'effect_backdrop',    'comp', 'effect_backdrop',         [],                    true],
  ['effect', 'effect_shadow',      'comp', 'effect_shadow',           [],                    true],
  # ADR-0069: rgba16f storage variants for working-space (16F) content. The
  # suffix is an output stem only; the consumer selects a variant by format
  # from a table, never by file name (ADR-0197).
  ['effect', 'effect_blur',        'comp', 'effect_blur_16f',     ['EFFECT_STORAGE_RGBA16F'], true],
  ['effect', 'effect_backdrop',    'comp', 'effect_backdrop_16f', ['EFFECT_STORAGE_RGBA16F'], true],
  ['effect', 'effect_shadow',      'comp', 'effect_shadow_16f',   ['EFFECT_STORAGE_RGBA16F'], true],
]

optics_gfx_spv = {}
optics_gfx_extra_inputs = []
foreach s : optics_gfx_shaders
  out_stem = '@0@.@1@'.format(s[3], s[2])
  args = [optics_sc, 'build',
    '--slangc', slangc, '--spirv-val', spirv_val,
    # @INPUT@ (not a hand-built path): ninja runs with the build root as its
    # working directory, so only Meson's own substitution reaches the source.
    '--source', '@INPUT@',
    '--stage', optics_gfx_stage[s[2]], '--entry', 'main',
    '--contract', gfx_contract,
    '--name', out_stem,
    '--out-spv', '@OUTPUT0@', '--out-c', '@OUTPUT1@', '--out-json', '@OUTPUT2@',
  ]
  foreach dir : gfx_shader_inc
    args += ['--include', dir]
  endforeach
  foreach define : s[4]
    args += ['--define', define]
  endforeach
  if not s[5]
    args += '--no-push-struct'
  endif
  if get_option('buildtype') == 'debug'
    # Source lines and no optimisation, so a captured frame is debuggable.
    args += '--debug'
  endif

  ct = custom_target(out_stem.underscorify() + '_shader',
    input        : 'src/@0@/shaders/@1@.@2@.slang'.format(s[0], s[1], s[2]),
    # The shared snippets and the contract header are inputs: editing either
    # must invalidate the artifact, not leave a stale byproduct (ADR-0118).
    depend_files : optics_gfx_shader_deps + files('include/optics/gfx/shaders/optics_gfx_abi.h'),
    output       : [out_stem + '.spv', out_stem + '.shader.h', out_stem + '.shader.json'],
    command      : args,
  )
  optics_gfx_spv += {out_stem + '.spv' : ct}
  optics_gfx_extra_inputs += ct
endforeach
# Consumed by the tile-raster integration tests.
canvas_tile_raster_comp_spv = optics_gfx_spv['canvas_tile_raster.comp.spv']

# SONAME policy: `optics_soname` is derived once in the top-level meson.build
# (full version pre-1.0, major.minor after); `version` is always X.Y.Z.
# Development-only shader reload helper (ADR-0197). Compiled into the library
# only when the option is on, and never installed: an ordinary build carries no
# file I/O, and `liboptics_gfx` keeps its "no runtime shader handling" contract.
# It is compiled *in* rather than as a second archive because it needs the
# library's internal ownership constructor for staged bytecode — a separate
# archive would either duplicate the module implementation or link against hidden
# symbols. Exported only in a build that asked for it.
if get_option('dev_shader_reload')
  gfx_sources += files('src/dev/reload.c')
  gfx_c_args += '-DOPTICS_GFX_DEV_RELOAD=1'
endif

gfx_lib = library('optics_gfx',
  gfx_sources,
  optics_gfx_extra_inputs,
  include_directories   : gfx_inc,
  c_args                : gfx_c_args,
  dependencies          : [vulkan_dep, threads_dep, m_dep, tracy_dep],
  gnu_symbol_visibility : 'hidden',
  soversion             : optics_soname,
  version               : meson.project_version(),
  install               : true,
)

install_headers('include/optics/gfx.h', subdir : 'optics')
install_headers(
  'include/optics/gfx/core.h',
  'include/optics/gfx/math.h',
  'include/optics/gfx/curve.h',
  'include/optics/gfx/sdf.h',
  'include/optics/gfx/vulkan.h',
  'include/optics/gfx/observe.h',
  'include/optics/gfx/shader.h',
  'include/optics/gfx/observe_sites.h',
  'include/optics/gfx/profile.h',
  'include/optics/gfx/dmabuf.h',
  'include/optics/gfx/canvas.h',
  'include/optics/gfx/canvas_helpers.h',
  'include/optics/gfx/canvas_cpu.h',
  'include/optics/gfx/compute.h',
  'include/optics/gfx/effect.h',
  subdir : 'optics/gfx',
)

# The analytic distance field and curve evaluation kernels are installed for
# external Slang shader consumers too (ADR-0118, ADR-0156). The bindless
# descriptor contract is installed for the same reason: a custom effect
# shader includes it instead of restating the binding numbers (ADR-0182).
#
# optics_gfx_abi.h is the machine-readable half: preprocessor-only numbers that
# both C and Slang include, so the three spellings of one binding cannot
# disagree (ADR-0197). optics-sc reads this installed file, not its own copy.
install_headers('include/optics/gfx/shaders/optics_gfx_abi.h',
                'include/optics/gfx/shaders/optics_gfx_sdf.slang',
                'include/optics/gfx/shaders/optics_gfx_vector_eval.slang',
                'include/optics/gfx/shaders/optics_gfx_bindless.slang',
                subdir : 'optics/gfx/shaders')

gfx_dep = declare_dependency(
  link_with             : gfx_lib,
  include_directories   : gfx_inc,
  compile_args          : gfx_public_defines,
  dependencies          : [vulkan_dep, tracy_dep],
)

pkg.generate(
  libraries   : gfx_lib,
  name        : 'optics-gfx',
  filebase    : 'optics-gfx',
  description  : 'C23 Vulkan-first 2D graphics library (RHI, canvas, compute, effect)',
  version      : meson.project_version(),
  extra_cflags : gfx_public_defines,
)

# The shader-visible contract as its own pkg-config module (ADR-0197). It links
# nothing: its consumers are a Slang compiler (via `-I $(pkg-config --variable
# =shaderdir optics-gfx-shaders)`) and optics-sc, neither of which links a C
# library. Publishing it as a library would put an empty node on the dependency
# graph ADR-0170/0177 make authoritative.
#
# `shader_abi` must equal OPTICS_GFX_SHADER_ABI in optics_gfx_abi.h;
# tools/check_versions.py cross-checks the two, because Meson cannot read a
# header and a comment asking developers to keep them in sync is not a gate.
optics_gfx_shader_abi = '1'
pkg.generate(
  name        : 'optics-gfx-shaders',
  filebase    : 'optics-gfx-shaders',
  description   : 'Shader-visible contract for optics-gfx: ABI constant, bindless layout, shared Slang snippets',
  version       : meson.project_version(),
  subdirs       : ['optics/gfx/shaders'],
  variables     : {
    # Absolute, so `pkg-config --variable=shaderdir` is directly usable as an
    # -I path by a build system that does not expand ${prefix} itself.
    'shaderdir'            : join_paths(get_option('prefix'), get_option('includedir'),
                                        'optics/gfx/shaders'),
    'shader_abi'           : optics_gfx_shader_abi,
    'push_constant_bytes'  : '160',
    'optics_sc'            : join_paths(get_option('prefix'), get_option('bindir'),
                                        'optics-sc'),
  },
  # Meson only copies `variables` into the installed .pc; a dev tree needs its
  # own, or `pkg-config --variable=shaderdir` is empty for a Cargo/CMake build
  # pointed at a meson build directory.
  uninstalled_variables : {
    'shaderdir'            : join_paths(meson.current_source_dir(),
                                        'include/optics/gfx/shaders'),
    'shader_abi'           : optics_gfx_shader_abi,
    'push_constant_bytes'  : '160',
    'optics_sc'            : optics_sc.full_path(),
  },
)
