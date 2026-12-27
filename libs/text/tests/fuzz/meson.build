exe = executable('fuzz_text_shape', 'fuzz_text_shape.c',
  dependencies : [text_dep, gfx_dep, m_dep, fuzz_dep],
)
fuzz_corpora += {meson.current_source_dir() / 'corpus/text_shape': exe}
