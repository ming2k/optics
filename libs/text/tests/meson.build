text_test_deps = [text_dep, gfx_dep, m_dep, optics_test_dep]

foreach name : [
  'canvas_cpu_text',
  'canvas_text_atlas',
  'text_lifecycle',
  'text_layout_contracts',
  'text_paragraph',
  'text_spans',
]
  exe = executable('test_' + name, 'test_' + name + '.c', dependencies : text_test_deps)
  test(name, exe, suite : 'unit')
endforeach

# These helpers link gfx for attribution and run without a font backend.
exe = executable('test_glyph_cache', 'test_glyph_cache.c',
  dependencies : [gfx_dep, m_dep, optics_test_dep],
)
test('glyph_cache', exe, suite : 'unit')

exe = executable('test_uax14', 'test_uax14.c', '../src/uax14.c',
  include_directories : include_directories('../src'),
  dependencies : [gfx_dep, m_dep, optics_test_dep],
)
test('uax14', exe, suite : 'unit')

exe = executable('test_text_caret', 'test_text_caret.c', dependencies : text_test_deps)
test('text_caret', exe, suite : 'integration')

exe = executable('test_text_render_pipeline', 'test_text_render_pipeline.c',
  dependencies : [gfx_test_dep, text_dep] + text_backend_headers,
)
test('text_render_pipeline', exe, suite : 'integration')

if gfx_vulkan
  test_text_atlas_leak = executable('test_text_atlas_leak', 'test_text_atlas_leak.c',
    dependencies : [gfx_test_dep, text_dep],
  )
  test('text_atlas_leak', test_text_atlas_leak, suite : 'integration', is_parallel : false)
endif

font_test_deps = text_test_deps + text_backend_deps
exe = executable('test_text_subpixel_outlines', 'test_text_subpixel_outlines.c',
  dependencies : font_test_deps,
)
test('text_subpixel_outlines', exe, suite : 'integration')

# Exercise eviction even on hosts where the CJK workload skips.
if host_machine.system() == 'linux'
  exe = executable('test_text_soak', 'test_text_soak.c', dependencies : font_test_deps)
  test('text_soak', exe, suite : 'integration', timeout : 120)
  test('text_soak_latin', exe, args : ['--latin'], suite : 'integration', timeout : 120)
endif

exe = executable('test_text_paragraph_cache', 'test_text_paragraph_cache.c',
  dependencies : [text_dep, optics_test_dep, m_dep],
)
test('text_paragraph_cache', exe, suite : 'e2e')
lifecycle_tests += exe

if get_option('fuzz')
  subdir('fuzz')
endif
