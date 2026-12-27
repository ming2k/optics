foreach name, extra : {
  'ui_store': [],
  'ui_store_model': ['../../src/store/store.c'],
}
  target = 'fuzz_' + name
  exe = executable(target, target + '.c', extra,
    include_directories : include_directories('..'),
    dependencies : [ui_dep, fuzz_dep],
  )
  fuzz_corpora += {meson.current_source_dir() / 'corpus' / name: exe}
endforeach
