gfx_fuzz_deps = {
  'path_flatten': [gfx_dep, m_dep],
  'coverage_raster': [gfx_dep, m_dep],
  'display_list_deserialize': [gfx_dep],
}

foreach name, deps : gfx_fuzz_deps
  target = 'fuzz_' + name
  # Compile the private rasterizer with the harness's coverage instrumentation.
  extra = name == 'coverage_raster' ? ['../../src/canvas/coverage_raster.c'] : []
  exe = executable(target, target + '.c', extra,
    dependencies : [deps, fuzz_dep],
  )
  fuzz_corpora += {meson.current_source_dir() / 'corpus' / name: exe}
endforeach
