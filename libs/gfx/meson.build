# Exactly one GPU implementation per target. No loader or fallback on other hosts.
gfx_system = host_machine.system()
gfx_vulkan = gfx_system == 'linux'
gfx_platform_deps = []
gfx_public_deps = []
gfx_objc_args = []
if gfx_vulkan
  vulkan_dep = dependency('vulkan', version : '>=1.3')
  gfx_public_deps += vulkan_dep
elif gfx_system == 'windows'
  gfx_platform_deps += [cc.find_library('d3d12'), cc.find_library('dxgi')]
elif gfx_system == 'darwin'
  gfx_platform_deps += dependency('appleframeworks', modules : ['Foundation', 'QuartzCore', 'Metal'])
else
  error('No native graphics backend for ' + gfx_system)
endif
threads_dep = dependency('threads')

gfx_inc = [include_directories('include'), include_directories('.')]

# dma-buf (fd-based external memory import/export + sync_file fences) is
# Linux-only. Elsewhere src/core/dmabuf_stub.c answers every public entry point
# with OPTICS_GFX_ERROR_UNSUPPORTED, so call sites need no #ifdef (ADR-0052).
have_dmabuf = host_machine.system() == 'linux'

gfx_sources = files(
  'src/core/damage_history.c',
  'src/core/damage_scope.c',
  'src/core/render_plan.c',
  'src/core/result.c',
  'src/core/host_alloc.c',
  'src/core/target_common.c',
  'src/canvas/draw.c',
  'src/core/version.c',
  'src/core/log.c',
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
  'src/canvas/canvas.c',
  'src/canvas/canvas_dispatch.c',
  'src/canvas/path.c',
  'src/canvas/paint.c',
  'src/canvas/geometry_stroke.c',
  'src/canvas/curve_flatten.c',
  'src/canvas/coverage_raster.c',
  'src/canvas/record.c',
  'src/canvas/backend_cpu.c',
  'src/canvas/encoder.c',
)
if gfx_vulkan
  gfx_sources += files(
    'src/core/device.c',
    'src/core/surface.c',
    'src/core/memory.c',
    'src/core/oneshot.c',
    'src/core/frame.c',
    'src/core/plan.c',
    'src/core/format.c',
    'src/core/sampler.c',
    'src/core/buffer.c',
    'src/core/target.c',
    'src/core/graphics_pipeline.c',
    'src/core/vk_allocator.c',
    'src/canvas/image.c',
    'src/canvas/canvas_tile.c',
    'src/canvas/renderer.c',
    'src/canvas/backend_vk.c',
    'src/canvas/dmabuf_acquire.c',
    'src/compute/compute.c',
    'src/effect/effect.c',
  )
else
  gfx_sources += files('src/native/runtime.c', 'src/native/resources.c', 'src/native/canvas.c')
  if gfx_system == 'windows'
    gfx_sources += files('src/native/d3d12.c')
  else
    gfx_sources += files('src/native/metal.m')
  endif
endif
if have_dmabuf
  gfx_sources += files('src/core/dmabuf.c')
else
  gfx_sources += files('src/core/dmabuf_stub.c')
endif

gfx_shader_dir = fs.relative_to(meson.current_build_dir(), meson.global_build_root())
gfx_c_args = ['-DOPTICS_GFX_BUILDING=1', '--embed-dir=' + gfx_shader_dir]
gfx_public_defines = []
if not gfx_vulkan
  gfx_public_defines += '-DOPTICS_GFX_NATIVE=1'
  gfx_c_args += gfx_public_defines
  if gfx_system == 'darwin'
    gfx_objc_args = gfx_c_args + ['-std=gnu23', '-fobjc-arc', '-fblocks']
  endif
endif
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
# Internal Shaders (Slang -> SPIR-V, DXIL or MSL via C23 #embed).
#
# Slang is strictly an internal build-time implementation detail of
# liboptics_gfx. Neither .slang files nor any shader compiler tool are
# installed or exposed in the public ABI.
# ---------------------------------------------------------------------------
slangc = find_program('slangc', required : true)

gfx_shader_inc = [
  meson.current_source_dir() / 'src/canvas/shaders',
  meson.current_source_dir() / 'src/shaders',
  meson.current_source_dir() / 'include',
]
# Shared internal snippets: editing any of them rebuilds every shader.
optics_gfx_shader_deps = files(
  'src/canvas/shaders/canvas_color.slang',
  'src/canvas/shaders/canvas_image_common.slang',
  'src/canvas/shaders/canvas_image_flags.h',
  'src/canvas/shaders/canvas_tile_common.slang',
  'src/shaders/optics_gfx_bindless.slang',
  'src/shaders/optics_gfx_sdf.slang',
  'src/shaders/optics_gfx_vector_eval.slang',
  'include/optics/gfx/shader_abi.h',
)
optics_gfx_stage = {'vert' : 'vertex', 'frag' : 'fragment', 'comp' : 'compute'}

# [directory, source stem, stage, output stem, compile-time defines]
optics_gfx_shaders = [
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
  ['effect', 'effect_blur',        'comp', 'effect_blur_16f',         ['EFFECT_STORAGE_RGBA16F']],
  ['effect', 'effect_backdrop',    'comp', 'effect_backdrop_16f',     ['EFFECT_STORAGE_RGBA16F']],
  ['effect', 'effect_shadow',      'comp', 'effect_shadow_16f',       ['EFFECT_STORAGE_RGBA16F']],
]

optics_gfx_spv = {}
optics_gfx_extra_inputs = []
if gfx_vulkan
  foreach s : optics_gfx_shaders
    out_stem = '@0@.@1@'.format(s[3], s[2])
    args = [slangc,
      '@INPUT@',
      '-target', 'spirv',
      '-profile', 'spirv_1_6',
      '-Wno-41012',
      '-entry', 'main',
      '-stage', optics_gfx_stage[s[2]],
      '-o', '@OUTPUT@',
    ]
    foreach dir : gfx_shader_inc
      args += ['-I', dir]
    endforeach
    foreach define : s[4]
      args += ['-D' + define]
    endforeach
    if get_option('buildtype') == 'debug'
      args += ['-g', '-O0']
    endif

    ct = custom_target(out_stem.underscorify() + '_spv',
      input        : 'src/@0@/shaders/@1@.@2@.slang'.format(s[0], s[1], s[2]),
      depend_files : optics_gfx_shader_deps,
      output       : out_stem + '.spv',
      command      : args,
    )
    optics_gfx_spv += {out_stem + '.spv' : ct}
    optics_gfx_extra_inputs += ct
  endforeach
  # Consumed by the tile-raster integration tests.
  canvas_tile_raster_comp_spv = optics_gfx_spv['canvas_tile_raster.comp.spv']

else
  native_target = gfx_system == 'windows' ? 'dxil' : 'metal'
  native_args = native_target == 'dxil' ? ['-profile', 'sm_6_6'] : []
  gfx_extra_shader = custom_target('native_composite',
    input : 'src/native/composite.slang',
    output : 'composite.' + native_target,
    depend_files : files('src/native/stream.h', 'src/canvas/shaders/canvas_color.slang',
                         'src/shaders/optics_gfx_sdf.slang'),
    command : [slangc, '@INPUT@', '-entry', 'opticsComposite', '-stage', 'compute',
               '-target', native_target] + native_args + ['-o', '@OUTPUT@'],
  )
  optics_gfx_extra_inputs += gfx_extra_shader
endif

# SONAME policy: `optics_soname` is derived once in the top-level meson.build
# (full version pre-1.0, major.minor after); `version` is always X.Y.Z.
gfx_lib = library('optics_gfx',
  gfx_sources,
  optics_gfx_extra_inputs,
  include_directories   : gfx_inc,
  c_args                : gfx_c_args,
  objc_args             : gfx_objc_args,
  dependencies          : [threads_dep, m_dep, tracy_dep] + gfx_public_deps + gfx_platform_deps,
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
  'include/optics/gfx/observe.h',
  'include/optics/gfx/shader_abi.h',
  'include/optics/gfx/observe_sites.h',
  'include/optics/gfx/profile.h',
  'include/optics/gfx/dmabuf.h',
  'include/optics/gfx/canvas.h',
  'include/optics/gfx/canvas_helpers.h',
  'include/optics/gfx/canvas_cpu.h',
  subdir : 'optics/gfx',
)

if gfx_vulkan
  install_headers('include/optics/gfx/vulkan.h', 'include/optics/gfx/compute.h',
                  'include/optics/gfx/effect.h', subdir : 'optics/gfx')
endif

gfx_dep = declare_dependency(
  link_with             : gfx_lib,
  include_directories   : gfx_inc,
  compile_args          : gfx_public_defines,
  dependencies          : [tracy_dep] + gfx_public_deps,
)

pkg.generate(
  libraries   : gfx_lib,
  name        : 'optics-gfx',
  filebase    : 'optics-gfx',
  description  : 'C23 native 2D graphics library',
  version      : meson.project_version(),
  extra_cflags : gfx_public_defines,
)
