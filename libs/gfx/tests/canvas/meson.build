# Keep the independent coverage reference outside liboptics_gfx (ADR-0119).
coverage_harness_lib = static_library('coverage_harness',
  'coverage_harness.c',
  dependencies : [gfx_dep, m_dep],
  install      : false,
)
coverage_harness_dep = declare_dependency(
  link_with           : [coverage_harness_lib],
  sources             : ['coverage_harness.h'],
  include_directories : include_directories('.'),
  dependencies        : [optics_gfx_unit_support_dep],
)

# CPU-only tests, including the device-free canvas.
foreach name : [
  'display_list',
  'rfc0094_contracts',
  'canvas_paint',
  'canvas_layer_bounds',
  'canvas_coverage',
  'canvas_record',
  'canvas_path',
  'canvas_stroke_degenerate',
  'canvas_stroke_pieces',
  'canvas_stroke_region',
  'canvas_squircle',
  'canvas_shapes',
]
  exe = executable('test_' + name, 'test_' + name + '.c',
    dependencies : optics_gfx_unit_support_dep,
  )
  test(name, exe, suite : 'unit')
  if name == 'canvas_path'
    lifecycle_tests += exe
  endif
endforeach

test_canvas_cpu = executable('test_canvas_cpu', 'test_canvas_cpu.c', 'test_canvas_headers.c',
  dependencies : optics_gfx_unit_support_dep,
)
test('canvas_cpu', test_canvas_cpu, suite : 'unit')

# Only ELF interposes qsort in the shared library. Windows and macOS already
# exercise an unstable sort in the regular CPU canvas test (ADR-0202).
if host_machine.system() == 'linux'
  test_canvas_cpu_unstable_sort = executable('test_canvas_cpu_unstable_sort',
    'test_canvas_cpu.c', 'unstable_qsort.c',
    c_args : ['-Doptics_test_unstable_qsort=qsort'],
    dependencies : optics_gfx_unit_support_dep,
  )
  test('canvas_cpu_unstable_sort', test_canvas_cpu_unstable_sort, suite : 'unit')
endif

# Link hidden implementations into their tests. The coverage reference
# remains independent of the rasterizer under test (ADR-0119).
test_cover_reference = executable('test_cover_reference', 'test_cover_reference.c',
  dependencies : coverage_harness_dep,
)
test('cover_reference', test_cover_reference, suite : 'unit')

test_coverage_raster = executable('test_coverage_raster', 'test_coverage_raster.c',
  objects : [gfx_coverage_object, gfx_flatten_objects],
  dependencies : coverage_harness_dep,
)
test('coverage_raster', test_coverage_raster, suite : 'unit')

test_canvas_flatten = executable('test_canvas_flatten', 'test_canvas_flatten.c',
  objects : gfx_flatten_objects,
  dependencies : optics_gfx_unit_support_dep,
)
test('canvas_flatten', test_canvas_flatten, suite : 'unit')

canvas_damage_replay = executable('test_canvas_damage_replay', 'test_canvas_damage_replay.c',
  dependencies : [gfx_dep, optics_test_dep, m_dep],
)
test('canvas_damage_replay', canvas_damage_replay, suite : 'e2e')
lifecycle_tests += canvas_damage_replay

# Canvas tests shared by all native backends.
offscreen_composite = executable('test_offscreen_composite', 'test_offscreen_composite.c',
  dependencies : optics_gfx_test_support_dep,
)
foreach scenario : ['clear', 'image', 'rounded']
  test('offscreen_' + scenario, offscreen_composite, args : [scenario], suite : 'integration')
endforeach

quad_ownership = executable('test_quad_ownership', 'test_quad_ownership.c',
  dependencies : optics_gfx_test_support_dep,
)
test('quad_ownership', quad_ownership, suite : 'integration')

test_canvas_render = executable('test_canvas_render', 'test_canvas_render.c',
  dependencies : [optics_gfx_test_support_dep, threads_dep],
)
test('canvas_render', test_canvas_render, suite : 'integration')

test_canvas_consistency = executable('test_canvas_consistency',
  'test_canvas_consistency.c',
  c_args : ['-Werror=switch', '-Werror=switch-enum'],
  dependencies : [optics_gfx_test_support_dep],
)
test('canvas_consistency', test_canvas_consistency, suite : 'integration')

if not gfx_vulkan
  native_pixels = executable('test_native_pixels', 'test_native_pixels.c',
    dependencies : [optics_gfx_test_support_dep])
  test('native_pixels', native_pixels, suite : 'integration')
  subdir_done()
endif

foreach name : [
  'offscreen',
  'partial_paint',
  'canvas_coverage_ceiling',
  'canvas_edge_quality',
  'canvas_target',
  'canvas_target_pool',
]
  exe = executable('test_' + name, 'test_' + name + '.c',
    dependencies : optics_gfx_test_support_dep,
  )
  test(name, exe, suite : 'integration')
endforeach

# Each tile phase exercises hidden implementation code directly (ADR-0120).
tile_object = gfx_lib.extract_objects('src/canvas/canvas_tile.c')
foreach name, extra : {
  'tile_b1_upload': gfx_flatten_objects,
  'tile_b2_coarse': [],
  'tile_b3_backdrop': [],
  'tile_b4_fine': [gfx_coverage_object],
  'tile_b5_renderplan': gfx_flatten_objects,
}
  exe = executable('test_' + name, 'test_' + name + '.c',
    objects : [tile_object, extra],
    dependencies : optics_gfx_test_support_dep,
  )
  test(name, exe, suite : 'integration')
endforeach

exe = executable('test_tile_gpu_compute', 'test_tile_gpu_compute.c', canvas_tile_raster_comp_spv,
  objects : tile_object,
  dependencies : optics_gfx_test_support_dep,
)
test('tile_gpu_compute', exe, suite : 'integration')
