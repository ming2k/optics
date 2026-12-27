# Run benchmarks serially to avoid competing for CPU or GPU time.

foreach name, objects : {
  'bench_math': [],
  'bench_arena': [],
  'bench_flatten': gfx_flatten_objects,
  'bench_path': [],
  'bench_coverage': [gfx_coverage_object],
}
  exe = executable(name, name + '.c',
    objects : objects,
    dependencies : optics_gfx_unit_support_dep,
  )
  test(name, exe, suite : 'bench', is_parallel : false)
endforeach

foreach name : ['bench_frame_loop', 'bench_damage']
  exe = executable(name, name + '.c',
    dependencies : gfx_test_dep,
  )
  test(name, exe, suite : 'bench', is_parallel : false)
endforeach
