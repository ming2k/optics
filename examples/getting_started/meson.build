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
  depend_files : files(gs_contract, gs_shader_inc / 'optics_gfx_bindless.slang'),
  command      : [gs_sc, 'build',
                  '--slangc', gs_slangc, '--spirv-val', gs_spirv_val,
                  '--source', '@INPUT@', '--stage', 'compute', '--entry', 'main',
                  '--contract', gs_contract,
                  '--out-spv', '@OUTPUT0@', '--out-c', '@OUTPUT1@',
                  '--include', gs_shader_inc],
)

# The generated header carries the reflected push-block struct, the word count
# and the contract assertion, so the C side re-types no layout (ADR-0197).
custom_effect_exe = executable('custom_effect',
  ['custom_effect.c', gs_shader],
  dependencies : [gfx_dep, vulkan_dep, m_dep],
  install      : false,
)

# A fragment shader you can edit, drawn into a real window (ADR-0200).
#
# The missing starter between `canvas_window` (vectors, fixed pipeline) and
# `custom_effect` (compute, headless): a caller-owned graphics pipeline whose
# target format comes from `optics_gfx_frame_get_target_info` instead of a
# hard-coded container.
#
# The two stages are not symmetric. The fragment shader owns the push block: it
# is the stage that reads the fields, so `optics-sc` emits the struct
# (`shader_window_frag_push`) with a static_assert on every offset. The vertex
# stage only has to declare the same *extent* — a graphics pipeline has one
# layout for both — so it is compiled with `--no-push-struct` and contributes
# its `_PUSH_BYTES` alone. Two generated structs for one layout would be two
# things to keep in sync; this way there is exactly one.
sw_shaders = []
sw_stages = [
  ['shader_window.vert', 'vertex', ['--no-push-struct']],
  ['shader_window.frag', 'fragment', []],
]
foreach s : sw_stages
  sw_shaders += custom_target('sw_@0@_shader'.format(s[0].underscorify()),
    input        : 'shaders/' + s[0] + '.slang',
    output       : [s[0] + '.spv', s[0] + '.shader.h'],
    depend_files : files('shaders/' + s[0] + '.slang', gs_contract),
    command      : [gs_sc, 'build',
                    '--slangc', gs_slangc, '--spirv-val', gs_spirv_val,
                    '--source', '@INPUT@', '--stage', s[1], '--entry', 'main',
                    '--contract', gs_contract,
                    '--out-spv', '@OUTPUT0@', '--out-c', '@OUTPUT1@',
                    '--include', gs_shader_inc] + s[2],
  )
endforeach

executable('shader_window',
  ['shader_window.c', sw_shaders],
  dependencies : [window_dep, gfx_dep, vulkan_dep, m_dep],
  install      : false,
)
