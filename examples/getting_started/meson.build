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

if not gfx_vulkan
  subdir_done()
endif

# The extension seam: a caller-owned image-domain effect registered as a
# deferred pass, built on the published bindless ABI (<optics/gfx/shader_abi.h>).
gs_shader_dir = fs.relative_to(meson.current_build_dir(), meson.global_build_root())
gs_slangc = find_program('slangc', required : false)
if not gs_slangc.found()
  subdir_done()
endif
gs_gfx_inc = meson.project_source_root() / 'libs/gfx/include'

gs_shader = custom_target('gs_custom_effect_spv',
  input        : 'shaders/custom_effect.comp.slang',
  output       : 'custom_effect.comp.spv',
  depend_files : files(gs_gfx_inc / 'optics/gfx/shader_abi.h'),
  command      : [gs_slangc, '@INPUT@',
                  '-target', 'spirv', '-profile', 'spirv_1_6', '-Wno-41012',
                  '-entry', 'main', '-stage', 'compute',
                  '-I', gs_gfx_inc, '-o', '@OUTPUT@'],
)

custom_effect_exe = executable('custom_effect',
  ['custom_effect.c', gs_shader],
  c_args       : ['--embed-dir=' + gs_shader_dir],
  dependencies : [gfx_dep, vulkan_dep, m_dep],
  install      : false,
)

# A fragment shader you can edit, drawn into a real window (ADR-0200).
sw_shaders = []
sw_stages = [
  ['shader_window.vert', 'vertex'],
  ['shader_window.frag', 'fragment'],
]
foreach s : sw_stages
  sw_shaders += custom_target('sw_@0@_spv'.format(s[0].underscorify()),
    input   : 'shaders/' + s[0] + '.slang',
    output  : s[0] + '.spv',
    command : [gs_slangc, '@INPUT@',
               '-target', 'spirv', '-profile', 'spirv_1_6', '-Wno-41012',
               '-entry', 'main', '-stage', s[1],
               '-o', '@OUTPUT@'],
  )
endforeach

executable('shader_window',
  ['shader_window.c', sw_shaders],
  c_args       : ['--embed-dir=' + gs_shader_dir],
  dependencies : [window_dep, gfx_dep, vulkan_dep, m_dep],
  install      : false,
)
