# CPU and GPU benchmarks. Registered under the
# 'bench' suite so `meson test --suite bench` runs only these.
#
# Each benchmark is a standalone executable that prints timing results
# to stdout. Timings never determine success or failure. CI may
# retain the output for performance comparisons.

bench_helpers_inc = include_directories('.')

bench_math = executable('bench_math',
  'bench_math.c',
  include_directories : bench_helpers_inc,
  dependencies : [optics_gfx_unit_support_dep],
)
test('bench_math', bench_math, suite : 'bench', is_parallel : false)

bench_arena = executable('bench_arena',
  'bench_arena.c',
  include_directories : bench_helpers_inc,
  dependencies : [optics_gfx_unit_support_dep],
)
test('bench_arena', bench_arena, suite : 'bench', is_parallel : false)

bench_flatten = executable('bench_flatten',
  'bench_flatten.c',
  '../../../libs/gfx/src/canvas/curve_flatten.c',
  include_directories : bench_helpers_inc,
  dependencies : [optics_gfx_unit_support_dep],
)
test('bench_flatten', bench_flatten, suite : 'bench', is_parallel : false)

bench_path = executable('bench_path',
  'bench_path.c',
  include_directories : bench_helpers_inc,
  dependencies : [optics_gfx_unit_support_dep],
)
test('bench_path', bench_path, suite : 'bench', is_parallel : false)

bench_coverage = executable('bench_coverage',
  'bench_coverage.c',
  '../../../libs/gfx/src/canvas/coverage_raster.c',
  include_directories : bench_helpers_inc,
  dependencies : [optics_gfx_unit_support_dep],
)
test('bench_coverage', bench_coverage, suite : 'bench', is_parallel : false)

# GPU compositor-shaped frame loop: one surface pass + two render-target
# captures per frame, timed end to end.
bench_frame_loop = executable('bench_frame_loop',
  'bench_frame_loop.c',
  include_directories : bench_helpers_inc,
  dependencies : [optics_gfx_test_support_dep],
)
test('bench_frame_loop', bench_frame_loop, suite : 'bench', is_parallel : false)

bench_damage = executable('bench_damage',
  'bench_damage.c',
  include_directories : bench_helpers_inc,
  dependencies : [optics_gfx_test_support_dep],
)
test('bench_damage', bench_damage, suite : 'bench', is_parallel : false)

if opt_ui
  bench_suite = executable('bench_suite',
    'bench_suite.c',
    include_directories : bench_helpers_inc,
    dependencies : [optics_dep, optics_gfx_test_support_dep, m_dep],
  )
  test('bench_suite', bench_suite, suite : 'bench', is_parallel : false)
  test('bench_suite_selftest', bench_suite, args : ['--self-test'], suite : 'unit')
endif
