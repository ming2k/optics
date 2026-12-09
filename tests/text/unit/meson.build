# glyph_cache compiles its source file directly: the cache is a pure data
# structure with no Vulkan/FreeType/Fontconfig calls on these paths, so this
# lane runs on every build host. It still links gfx for allocation
# attribution (ADR-0135).
test_glyph_cache = executable('test_glyph_cache',
  'test_glyph_cache.c',
  dependencies : [gfx_dep, m_dep, optics_test_dep],
)
test('glyph_cache', test_glyph_cache, suite : 'unit')

# Version, refcount, scale/family policy, compaction and the null-tolerant
# public surface. No font shaping required.
test_text_lifecycle = executable('test_text_lifecycle',
  'test_text_lifecycle.c',
  dependencies : [text_test_dep],
)
test('text_lifecycle', test_text_lifecycle, suite : 'unit')

# Layout/stats/malformed-UTF8/style-variation/display-list-record contracts.
test_text_layout_contracts = executable('test_text_layout_contracts',
  'test_text_layout_contracts.c',
  dependencies : [text_test_dep],
)
test('text_layout_contracts', test_text_layout_contracts, suite : 'unit')

# UAX#14 break classes & pair rules (ADR-0186). Compiles the internal TU
# directly so the pin is testable without a font backend.
test_uax14 = executable('test_uax14',
  ['test_uax14.c', '../../../libs/text/src/uax14.c'],
  include_directories : include_directories('../../../libs/text/src'),
  dependencies : [gfx_dep, m_dep, optics_test_dep],
)
test('uax14', test_uax14, suite : 'unit')

# Paragraph layout: mandatory breaks, soft wrap, CJK, alignment, max_lines +
# ellipsis, line-aware caret mapping, cache and compaction (ADR-0186).
test_text_paragraph = executable('test_text_paragraph',
  'test_text_paragraph.c',
  dependencies : [text_test_dep],
)
test('text_paragraph', test_text_paragraph, suite : 'unit')

test_text_spans = executable('test_text_spans',
  'test_text_spans.c',
  dependencies : [text_test_dep],
)
test('text_spans', test_text_spans, suite : 'unit')
