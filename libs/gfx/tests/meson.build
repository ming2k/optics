test('gpu_object_ledger', py, args : ['-B', files('vulkan/test_gpu_object_ledger.py')], suite : 'lint')
test('shader_target_selection', py, args : ['-B', files('shaders/test_shader_targets.py')], suite : 'tooling')
# Source Vulkan builds already validate the embedded SPIR-V below.
if not gfx_vulkan or bundled
  test('shader_native', py,
    args : ['-B', shader_recipes, 'check', '--target', shader_target],
    suite : 'lint', timeout : 60,
  )
endif

# Shared fixtures and the shader artifacts embedded by GPU tests.
if gfx_vulkan
  slangc = find_program('slangc')
  spirv_val = find_program('spirv-val')
  test_shader_command = [slangc, '@INPUT@', '-target', 'spirv', '-profile', 'spirv_1_6',
                         '-Wno-41012', '-entry', 'main', '-stage']

  # Validate the exact artifacts embedded by gfx, once across both suites.
  foreach name, spv_target : optics_gfx_spv
    test('spirv_val_' + name.underscorify(), spirv_val,
      args  : ['--target-env', 'vulkan1.3', spv_target],
      suite : ['tooling', 'lint'],
    )
  endforeach

  test_shader_spv = []
  foreach name, stage : {
    'triangle.vert': 'vertex',
    'triangle.frag': 'fragment',
    'triangle_attr.vert': 'vertex',
    'triangle_attr4.vert': 'vertex',
    'fill_pattern.comp': 'compute',
  }
    spv = custom_target('test_' + name.underscorify() + '_spv',
      input : 'shaders/' + name + '.slang',
      output : name + '.spv',
      command : test_shader_command + [stage, '-o', '@OUTPUT@'],
    )
    test_shader_spv += spv
    test('spirv_val_test_' + name.underscorify(), spirv_val,
      args : ['--target-env', 'vulkan1.3', spv],
      suite : 'tooling',
    )
  endforeach

  # Exercise the starter's own shaders even with examples disabled (ADR-0200).
  starter_dir = meson.project_source_root() / 'examples/getting_started/shaders'
  foreach name, stage : {'shader_window.vert': 'vertex', 'shader_window.frag': 'fragment'}
    test_shader_spv += custom_target('test_' + name.underscorify() + '_spv',
      input : starter_dir / (name + '.slang'),
      output : name + '.spv',
      command : test_shader_command + [stage, '-o', '@OUTPUT@'],
    )
  endforeach

  # Only gfx tests need the test shaders and C23 #embed search paths.
  test_shader_dir = fs.relative_to(meson.current_build_dir(), meson.global_build_root())
  optics_gfx_test_support_dep = declare_dependency(
    sources : test_shader_spv,
    include_directories : include_directories('.', '..'),
    compile_args : [
      '--embed-dir=' + test_shader_dir,
      '--embed-dir=' + gfx_shader_dir,
    ],
    dependencies : gfx_test_dep,
  )
else
  optics_gfx_test_support_dep = gfx_test_dep
endif

# CPU-only tests need neither Vulkan fixtures nor shaders.
optics_gfx_unit_support_dep = declare_dependency(
  dependencies : [gfx_dep, m_dep, optics_test_dep],
)

foreach area, names : {
  'core': ['smoke', 'profile', 'public_contracts', 'math', 'curve', 'sdf'],
  'color': ['colorspace', 'icc'],
}
  foreach name : names
    exe = executable('test_' + name, area / ('test_' + name + '.c'),
      dependencies : optics_gfx_unit_support_dep,
    )
    test(name, exe, suite : 'unit')
    if name == 'icc'
      lifecycle_tests += exe
    endif
  endforeach
endforeach

# Reuse the library's private error sink in tests that call hidden helpers.
gfx_result_object = gfx_lib.extract_objects('src/core/result.c')
gfx_flatten_objects = [gfx_lib.extract_objects('src/canvas/curve_flatten.c'), gfx_result_object]
gfx_coverage_object = gfx_lib.extract_objects('src/canvas/coverage_raster.c')

test_error_info = executable('test_error_info', 'core/test_error_info.c',
  objects : gfx_result_object,
  dependencies : optics_gfx_unit_support_dep,
  c_args : ['-DOPTICS_GFX_STATIC=1'],
)
test('error_info', test_error_info, suite : 'unit')

foreach name, deps : {
  'render_plan': [optics_gfx_unit_support_dep],
  'damage_history': [gfx_dep, optics_test_dep],
}
  exe = executable('test_' + name, 'core/test_' + name + '.c',
    '../src/core/' + name + '.c',
    include_directories : include_directories('../src/core'),
    dependencies : deps,
  )
  test(name, exe, suite : 'unit')
endforeach

subdir('canvas')
if get_option('fuzz')
  subdir('fuzz')
endif

resource_leak_source = files('core/test_resource_leak.c')
if not gfx_vulkan
  lifecycle_unbuilt += resource_leak_source
  subdir_done()
endif

foreach area, names : {
  'core': ['observe', 'render_plan_frame', 'plan_effect_order', 'plan_prune',
           'frame_target_info', 'frame_damage'],
  'color': ['color_management'],
  'effect': ['blur_filter_current', 'effect_blur', 'effect_pool', 'effect_shadow'],
  'shaders': ['shader_window_pixels'],
}
  foreach name : names
    exe = executable('test_' + name, area / ('test_' + name + '.c'),
      dependencies : optics_gfx_test_support_dep,
    )
    test(name, exe, suite : 'integration')
  endforeach
endforeach

resource_leak_test = executable('test_resource_leak', resource_leak_source,
  dependencies : optics_gfx_test_support_dep,
)
test('resource_leak', resource_leak_test, suite : 'integration')
lifecycle_tests += resource_leak_test

test_soak = executable('test_soak', 'core/test_soak.c', dependencies : optics_gfx_test_support_dep)
test('soak', test_soak, suite : 'integration', timeout : 60)

if get_option('examples') and not meson.is_cross_build()
  test('custom_effect_smoke', find_program('python3', native : true),
    args : [files('effect/test_custom_effect.py'), custom_effect_exe],
    suite : 'integration',
    timeout : 60,
  )
endif

# SDF parity uses the internal implementation. The bindless contract must
# compile with public headers alone (ADR-0210).
gfx_internal_shader_dir = meson.project_source_root() / 'libs/gfx/src/shaders'
gfx_public_inc_dir = meson.project_source_root() / 'libs/gfx/include'
shader_abi = files(gfx_public_inc_dir / 'optics/gfx/shader_abi.h')
sdf_parity_spv = custom_target('test_sdf_parity_spv',
  input : 'shaders/sdf_parity.comp.slang',
  depend_files : [files(gfx_internal_shader_dir / 'optics_gfx_sdf.slang'),
                  files(gfx_internal_shader_dir / 'optics_gfx_bindless.slang'), shader_abi],
  output : 'sdf_parity.comp.spv',
  command : test_shader_command + ['compute', '-I', gfx_internal_shader_dir,
                                   '-I', gfx_public_inc_dir, '-o', '@OUTPUT@'],
)
bindless_contract_spv = custom_target('test_bindless_contract_spv',
  input : 'shaders/bindless_contract.comp.slang',
  depend_files : shader_abi,
  output : 'bindless_contract.comp.spv',
  command : test_shader_command + ['compute', '-I', gfx_public_inc_dir, '-o', '@OUTPUT@'],
)

foreach name, shader : {'sdf_parity': sdf_parity_spv, 'bindless_contract': bindless_contract_spv}
  exe = executable('test_' + name, 'shaders/test_' + name + '.c', shader,
    dependencies : optics_gfx_test_support_dep,
  )
  test(name, exe, suite : 'integration')
endforeach

subdir('vulkan')
subdir('bench')
