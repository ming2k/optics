# Select the platform driver at compile time. WASI defaults to CPU Canvas alone.
gfx_system = host_machine.system()
gfx_vulkan = gfx_system == 'linux'
gfx_webgpu = get_option('webgpu')
gfx_headless = optics_wasi and not gfx_webgpu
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
elif not optics_wasi
  error('No native graphics backend for ' + gfx_system)
endif
threads_dep = optics_wasi ? declare_dependency() : dependency('threads')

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
  'src/canvas/draw.c',
  'src/canvas/primitives.c',
  'src/canvas/canvas_dispatch.c',
  'src/canvas/path.c',
  'src/canvas/paint.c',
  'src/canvas/geometry_stroke.c',
  'src/canvas/curve_flatten.c',
  'src/canvas/coverage_raster.c',
  'src/canvas/record.c',
  'src/canvas/backend_cpu.c',
  'src/canvas/encoder.c',
  'src/canvas/display_list_codec.c',
)
if gfx_vulkan
  gfx_sources += files(
    'src/vulkan/bindless.c',
    'src/vulkan/bootstrap.c',
    'src/vulkan/buffer.c',
    'src/vulkan/device.c',
    'src/vulkan/format.c',
    'src/vulkan/frame.c',
    'src/vulkan/frame_commands.c',
    'src/vulkan/frame_resources.c',
    'src/vulkan/graphics_pipeline.c',
    'src/vulkan/image.c',
    'src/vulkan/memory.c',
    'src/vulkan/objects.c',
    'src/vulkan/oneshot.c',
    'src/vulkan/plan.c',
    'src/vulkan/sampler.c',
    'src/vulkan/target.c',
    'src/vulkan/upload.c',
    'src/vulkan/vk_allocator.c',
    'src/vulkan/surface/offscreen.c',
    'src/vulkan/surface/readback.c',
    'src/vulkan/surface/surface.c',
    'src/vulkan/surface/swapchain.c',
    'src/canvas/canvas_tile.c',
    'src/compute/compute.c',
    'src/effect/effect.c',
    'src/effect/pool.c',
    'src/effect/promote.c',
    'src/canvas/vulkan/backend.c',
    'src/canvas/vulkan/dmabuf_acquire.c',
    'src/canvas/vulkan/pass.c',
    'src/canvas/vulkan/renderer.c',
    'src/canvas/vulkan/tile_compute.c',
  )
else
  gfx_sources += files('src/native/runtime.c', 'src/native/resources.c')
  if gfx_headless
    gfx_sources += files('src/native/headless.c')
  else
    gfx_sources += files('src/native/canvas.c')
  endif
  if gfx_system == 'windows'
    gfx_sources += files('src/native/d3d12.c')
  elif gfx_system == 'darwin'
    gfx_sources += files('src/native/metal.m')
  elif gfx_webgpu
    gfx_sources += files('src/native/webgpu.c')
  endif
endif
if have_dmabuf
  gfx_sources += files('src/vulkan/dmabuf.c', 'src/vulkan/surface/dmabuf_export.c')
else
  gfx_sources += files('src/core/dmabuf_stub.c')
endif

gfx_shader_dir = fs.relative_to(meson.current_build_dir(), meson.global_build_root())
gfx_c_args = ['-DOPTICS_GFX_BUILDING=1', '--embed-dir=' + gfx_shader_dir]
gfx_public_defines = []
gfx_pkg_variables = {}
if not gfx_vulkan
  gfx_public_defines += '-DOPTICS_GFX_NATIVE=1'
  if optics_wasi
    gfx_public_defines += '-DOPTICS_GFX_STATIC=1'
    gfx_pkg_variables = {'backend' : gfx_webgpu ? 'webgpu' : 'cpu'}
    gfx_c_args += gfx_webgpu ? '-DOPTICS_GFX_WEBGPU=1' : '-DOPTICS_GFX_HEADLESS=1'
  endif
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
# Shaders (Slang -> SPIR-V, DXIL, MSL or WGSL).
#
# Native drivers embed their shaders via C23 #embed. WebGPU ships WGSL
# next to the JS host so the browser can prepare its pipeline asynchronously.
# ---------------------------------------------------------------------------
if not gfx_headless
  slangc = find_program('slangc', native : true)
endif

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

elif not gfx_headless
  native_target = {'windows' : 'dxil', 'darwin' : 'metal', 'wasi' : 'wgsl'}[gfx_system]
  native_args = native_target == 'dxil' ? ['-profile', 'sm_6_6'] : []
  shader_name = 'composite.' + native_target
  if gfx_webgpu
    # Reject a stale JS bridge at instantiation, before interpreting any commands.
    bridge_module = 'optics_webgpu_' + meson.project_version()
    shader_name = 'composite-' + meson.project_version() + '.wgsl'
    gfx_c_args += '-DOPTICS_WEBGPU_MODULE="' + bridge_module + '"'
    configure_file(
      input : 'src/native/optics-webgpu.js',
      output : 'optics-webgpu.js',
      configuration : {'BRIDGE_MODULE' : bridge_module, 'SHADER_NAME' : shader_name},
      install_dir : get_option('datadir') / 'optics',
    )
  endif
  gfx_extra_shader = custom_target('native_composite',
    input : 'src/native/composite.slang',
    output : shader_name,
    install : gfx_webgpu,
    install_dir : get_option('datadir') / 'optics',
    depend_files : files('src/native/stream.h', 'src/canvas/shaders/canvas_color.slang',
                         'src/shaders/optics_gfx_sdf.slang'),
    command : [slangc, '@INPUT@', '-entry', 'opticsComposite', '-stage', 'compute',
               '-target', native_target] + native_args + ['-o', '@OUTPUT@'],
  )
  if not gfx_webgpu
    optics_gfx_extra_inputs += gfx_extra_shader
  endif
endif

# SONAME policy: `optics_soname` is derived once in the top-level meson.build
# (full version pre-1.0, major.minor after); `version` is always X.Y.Z.
gfx_lib = library('optics_gfx',
  gfx_sources,
  optics_gfx_extra_inputs,
  include_directories   : gfx_inc,
  c_static_args         : optics_static_args,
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
  variables    : gfx_pkg_variables,
)
