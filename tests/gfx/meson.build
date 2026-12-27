# tests/gfx — gfx-specific shader products and suite forwarding.
#
# Assertions and Vulkan fixtures live in tests/support. This file owns only
# what is specific to gfx tests: the SPIR-V custom targets the tests embed.
# The suite directories (unit/, integration/, bench/, fuzz/) consume
# optics_gfx_test_support_dep from this scope.
gfx_test_inc = include_directories('.')
if gfx_vulkan
  # --- shared shader artifacts (used by integration tests) ---
  slangc = find_program('slangc', required : true)
  spirv_val = find_program('spirv-val', required : true)

  gfx_internal_shader_dir = meson.project_source_root() / 'libs/gfx/src/shaders'
  gfx_public_inc_dir = meson.project_source_root() / 'libs/gfx/include'
  gfx_sdf_slang = files(gfx_internal_shader_dir / 'optics_gfx_sdf.slang')

  # libdl for the fault-injection test's dlsym(RTLD_NEXT); on glibc >= 2.34
  # this resolves to libc, which is fine.
  dl_dep = cc.find_library('dl', required : false)

  # Validate every built-in library SPIR-V artifact with spirv-val.
  foreach name, spv_target : optics_gfx_spv
    test('spirv_val_' + name.underscorify(), spirv_val,
      args  : ['--target-env', 'vulkan1.3', spv_target],
      suite : 'tooling',
    )
  endforeach

  # [output stem, source stem, stage]
  test_shaders = [
    ['triangle.vert', 'shaders/triangle.vert', 'vertex'],
    ['triangle.frag', 'shaders/triangle.frag', 'fragment'],
    ['triangle_attr.vert', 'shaders/triangle_attr.vert', 'vertex'],
    ['triangle_attr4.vert', 'shaders/triangle_attr4.vert', 'vertex'],
    ['fill_pattern.comp', 'shaders/fill_pattern.comp', 'compute'],
  ]

  test_shader_spv = []
  foreach s : test_shaders
    spv = custom_target('test_@0@_spv'.format(s[0].underscorify()),
      input   : s[1] + '.slang',
      output  : s[0] + '.spv',
      command : [slangc, '@INPUT@',
                 '-target', 'spirv', '-profile', 'spirv_1_6', '-Wno-41012',
                 '-entry', 'main', '-stage', s[2],
                 '-o', '@OUTPUT@'],
    )
    test_shader_spv += spv
    test('spirv_val_test_' + s[0].underscorify(), spirv_val,
      args  : ['--target-env', 'vulkan1.3', spv],
      suite : 'tooling',
    )
  endforeach

  triangle_vert_spv = test_shader_spv[0]
  triangle_frag_spv = test_shader_spv[1]
  triangle_attr_vert_spv = test_shader_spv[2]
  triangle_attr4_vert_spv = test_shader_spv[3]
  fill_pattern_spv = test_shader_spv[4]

  # The `shader_window` starter's own shader pair (ADR-0200), compiled here so the
  # integration suite can assert its pixels even when examples are disabled.
  sw_shader_spv = []
  foreach s : [['shader_window.vert', 'vertex'],
               ['shader_window.frag', 'fragment']]
    sw_shader_spv += custom_target('test_@0@_spv'.format(s[0].underscorify()),
      input   : meson.project_source_root() / 'examples/getting_started/shaders' / (s[0] + '.slang'),
      output  : s[0] + '.spv',
      command : [slangc, '@INPUT@',
                 '-target', 'spirv', '-profile', 'spirv_1_6', '-Wno-41012',
                 '-entry', 'main', '-stage', s[1],
                 '-o', '@OUTPUT@'],
    )
  endforeach

  # Include directories for C23 `#embed` of generated `.spv` files in the build tree.
  tests_shader_inc = include_directories(
    '.',
    'integration',
    '../../libs/gfx',
  )

  # Every consumer of the helpers (unit + integration suites) carries an
  # order-only dependency on the shared shader artifacts, so a test that includes
  # one never compiles before it exists.
  #
  # Assertions come from optics_test_dep; Vulkan fixtures from gfx_test_dep.
  # Keeping the two dependencies separate is what lets a CPU-only test link
  # without Vulkan.
  test_shader_dir = fs.relative_to(meson.current_build_dir(), meson.global_build_root())
  tests_shader_embed_args = [
    '--embed-dir=' + test_shader_dir,
    '--embed-dir=' + test_shader_dir / 'integration',
    '--embed-dir=' + gfx_shader_dir,
  ]

  optics_gfx_test_support_dep = declare_dependency(
    sources             : [triangle_vert_spv, triangle_frag_spv,
                           triangle_attr_vert_spv, triangle_attr4_vert_spv,
                           fill_pattern_spv] + sw_shader_spv,
    include_directories : [gfx_test_inc, tests_shader_inc],
    compile_args        : tests_shader_embed_args,
    dependencies        : [gfx_test_dep, optics_test_dep],
  )

else
  optics_gfx_test_support_dep = declare_dependency(
    dependencies : [gfx_test_dep, optics_test_dep, m_dep],
    include_directories : gfx_test_inc,
  )
endif

# CPU-only unit tests use this dependency. It deliberately does not link the
# Vulkan fixture library or add the shader-header targets: a unit test that
# needs either belongs in integration.
optics_gfx_unit_support_dep = declare_dependency(
  dependencies : [gfx_dep, m_dep, optics_test_dep],
)

# Coverage acceptance harness (ADR-0119 S0): the independent ground truth every
# coverage backend is measured against. Deliberately NOT part of liboptics_gfx — a
# backend must not be able to validate itself against its own algorithm.
coverage_harness_lib = static_library('coverage_harness',
  'coverage_harness.c',
  dependencies : [gfx_dep, m_dep],
  install      : false,
)
coverage_harness_dep = declare_dependency(
  link_with           : [coverage_harness_lib],
  sources             : ['coverage_harness.h'],
  include_directories : gfx_test_inc,
  dependencies        : [optics_gfx_unit_support_dep],
)

# --- sub-suites ---
subdir('unit')
if opt_text
  # Canvas feature matrix on the GPU: gradients, strokes, and the
  # hole-bridging fill (ADR-0011), asserted by read-back pixel.
  test_canvas_render = executable('test_canvas_render',
    'integration/test_canvas_render.c',
    dependencies : [optics_gfx_test_support_dep, text_dep, threads_dep],
  )
  test('canvas_render', test_canvas_render, suite : 'integration')
endif

test_canvas_consistency = executable('test_canvas_consistency',
  'integration/test_canvas_consistency.c',
  dependencies : [optics_gfx_test_support_dep],
)
test('canvas_consistency', test_canvas_consistency, suite : 'integration')

if not gfx_vulkan
  native_pixels = executable('test_native_pixels', 'test_native_pixels.c',
    dependencies : [optics_gfx_test_support_dep])
  test('native_pixels', native_pixels, suite : 'integration')
  subdir_done()
endif
subdir('integration')
if get_option('fuzz')
  subdir('fuzz')
endif

subdir('bench')
