# Select the platform driver at compile time. WASI defaults to CPU Canvas alone.
gfx_system = host_machine.system()
gfx_vulkan = gfx_system == 'linux' or optics_android
gfx_webgpu = get_option('webgpu')
gfx_headless = optics_wasi and not gfx_webgpu
gfx_platform_deps = []
gfx_public_deps = []
gfx_objc_args = []
if optics_android
  # Resolve NDK system libraries in the consumer's sysroot. find_library
  # can embed the build host's absolute .so path in pkg-config metadata.
  vulkan_dep = declare_dependency(link_args : '-lvulkan')
  gfx_public_deps += vulkan_dep
elif gfx_vulkan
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
  'src/core/indexed.c',
  'src/compute/storage.c',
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
    'src/vulkan/indexed.c',
    'src/vulkan/indexed_depth.c',
    'src/vulkan/indexed_texture.c',
    'src/vulkan/memory.c',
    'src/vulkan/objects.c',
    'src/vulkan/oneshot.c',
    'src/vulkan/plan.c',
    'src/vulkan/sampler.c',
    'src/vulkan/selection.c',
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
    'src/canvas/vulkan/pass.c',
    'src/canvas/vulkan/renderer.c',
    'src/canvas/vulkan/tile_compute.c',
  )
else
  gfx_sources += files('src/native/runtime.c', 'src/native/resources.c', 'src/native/indexed.c')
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
  gfx_sources += files('src/vulkan/dmabuf.c', 'src/vulkan/surface/dmabuf_export.c',
                       'src/canvas/vulkan/dmabuf_acquire.c')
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
optics_gfx_extra_inputs = []
optics_gfx_spv = {}
if not gfx_headless
  shader_target = {'linux' : 'spirv', 'android' : 'spirv', 'windows' : 'dxil', 'darwin' : 'metal', 'wasi' : 'wgsl'}[gfx_system]
  if gfx_webgpu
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

  py = import('python').find_installation()
  fs = import('fs')
  shader_recipes = files('shaders.py')
  mode = get_option('shader_mode')
  bundled = mode == 'precompiled' or (mode == 'auto' and fs.exists('generated'))
  # Each row names the output and relative input followed by Slang arguments.
  plan = run_command(py, shader_recipes, 'plan', shader_target, meson.project_version(),
                     check : true).stdout().strip().split('\n')
  if bundled
    deps = files(run_command(py, shader_recipes, 'inputs', check : true).stdout().strip().split('\n'))
    # File arguments make Meson recheck the bundle after an input changes.
    payload = files('generated/manifest.json')
    foreach line : plan
      payload += files('generated/' + line.split()[0])
    endforeach
    check = run_command(py, shader_recipes, 'verify', shader_target, meson.project_version(), deps, payload, check : false)
    if check.returncode() != 0
      error(check.stderr().strip())
    endif
    message('Using verified ' + shader_target + ' shaders from the source archive')
  else
    slangc = find_program('slangc', native : true, required : false)
    if not slangc.found()
      error('Source shaders require slangc. Install Slang or unpack the Optics release asset ' +
            'optics-' + meson.project_version() + '.tar.xz and use -Dshader_mode=precompiled.')
    endif
  endif

  foreach line : plan
    fields = line.split()
    name = fields[0]
    if bundled
      shader = fs.copyfile('generated/' + name, name,
        install : gfx_webgpu, install_dir : get_option('datadir') / 'optics')
    else
      args = [slangc, '@INPUT@']
      foreach i : range(2, fields.length())
        field = fields[i]
        if field.startswith('-I')
          args += ['-I', meson.current_source_dir() / field.substring(2)]
        else
          args += field
        endif
      endforeach
      if gfx_vulkan and get_option('buildtype') == 'debug'
        args += ['-g', '-O0']
      endif
      shader = custom_target(name.underscorify(),
        input : fields[1], output : name, depfile : name + '.d',
        command : args + ['-depfile', '@DEPFILE@', '-o', '@OUTPUT@'],
        install : gfx_webgpu, install_dir : get_option('datadir') / 'optics')
    endif
    if not gfx_webgpu
      optics_gfx_extra_inputs += shader
    endif
    if gfx_vulkan
      optics_gfx_spv += {name : shader}
    endif
  endforeach
  if gfx_vulkan
    canvas_tile_raster_comp_spv = optics_gfx_spv['canvas_tile_raster.comp.spv']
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
  'include/optics/gfx/indexed.h',
  'include/optics/gfx/storage_kernel.h',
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
  description  : 'Optics rendering devices, surfaces, indexed geometry and 2D Canvas',
  version      : meson.project_version(),
  extra_cflags : gfx_public_defines,
  variables    : gfx_pkg_variables,
)
