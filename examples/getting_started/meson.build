# examples/getting_started — minimal, single-concept starters (ADR-0171).

if opt_ui
  executable('hello_app',
    'hello_app.c',
    dependencies : [app_dep, window_dep, ui_dep],
    install      : false,
  )
endif

executable('canvas_window',
  'canvas_window.c',
  dependencies : [window_dep, gfx_dep, m_dep],
  install      : false,
)

# The extension seam: a caller-owned image-domain effect registered as a
# deferred pass, built on the published bindless contract (ADR-0182).
gs_slangc = find_program('slangc', required : true)
gs_slang_flags = ['-target', 'spirv', '-profile', 'spirv_1_6', '-Wno-41012']
gs_embed_args = ['--embed-dir=' + meson.current_build_dir()]
# The engine headers are installed for out-of-tree shader consumers too; an
# in-tree example includes them the same way an outside project does.
gs_shader_inc = [
  '-I' + meson.project_source_root() / 'libs/gfx/include',
  '-I' + meson.project_source_root() / 'libs/gfx/include/optics/gfx/shaders',
]
gs_bindless_slang = files(
  meson.project_source_root() / 'libs/gfx/include/optics/gfx/shaders/optics_gfx_bindless.slang',
)

custom_effect_spv = custom_target('gs_custom_effect.comp.spv',
  input        : 'shaders/custom_effect.comp.slang',
  depend_files : gs_bindless_slang,
  output       : 'custom_effect.comp.spv',
  command      : [gs_slangc, gs_slang_flags, gs_shader_inc, '-entry', 'main', '-stage', 'compute',
                  '@INPUT@', '-o', '@OUTPUT@'],
)

executable('custom_effect',
  ['custom_effect.c', custom_effect_spv],
  c_args       : gs_embed_args,
  dependencies : [gfx_dep, vulkan_dep, m_dep],
  install      : false,
)
