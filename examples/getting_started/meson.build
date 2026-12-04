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
#
# The shader is compiled by `optics-sc`, never by a hand-written slangc command
# line (ADR-0197). The tool owns the flags, the SPIR-V validation and the
# reflection; this file names the source, the stage and the outputs.
gs_sc = find_program('optics-sc', native : true)
gs_slangc = find_program('slangc', required : true)
gs_spirv_val = find_program('spirv-val', required : true)
# The contract header is the installed one; an in-tree example reads it from the
# source tree, an out-of-tree project gets it from `pkg-config --variable
# =shaderdir optics-gfx-shaders`.
gs_contract = meson.project_source_root() / 'libs/gfx/include/optics/gfx/shaders/optics_gfx_abi.h'
gs_shader_inc = meson.project_source_root() / 'libs/gfx/include/optics/gfx/shaders'

gs_shader = custom_target('gs_custom_effect_shader',
  input        : 'shaders/custom_effect.comp.slang',
  output       : ['custom_effect.comp.spv', 'custom_effect.comp.shader.h'],
  depend_files : files('shaders/custom_effect.comp.slang', gs_contract),
  command      : [gs_sc, 'build',
                  '--slangc', gs_slangc, '--spirv-val', gs_spirv_val,
                  '--source', '@INPUT@', '--stage', 'compute', '--entry', 'main',
                  '--contract', gs_contract,
                  '--out-spv', '@OUTPUT0@', '--out-c', '@OUTPUT1@',
                  '--include', gs_shader_inc],
)

# The generated header carries the reflected push-block struct, the word count
# and the contract assertion, so the C side re-types no layout (ADR-0197).
executable('custom_effect',
  ['custom_effect.c', gs_shader],
  dependencies : [gfx_dep, vulkan_dep, m_dep],
  install      : false,
)
