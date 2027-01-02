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
  spirv_val = find_program('spirv-val')
  subdir('shaders')

  # Validate the exact artifacts embedded by gfx, once across both suites.
  foreach name, spv_target : optics_gfx_spv
    test('spirv_val_' + name.underscorify(), spirv_val,
      args  : ['--target-env', 'vulkan1.3', spv_target],
      suite : ['tooling', 'lint'],
    )
  endforeach

  # Only gfx tests need the test shaders and C23 #embed search paths.
  test_shader_dir = fs.relative_to(meson.current_build_dir(), meson.global_build_root())
  optics_gfx_test_support_dep = declare_dependency(
    include_directories : include_directories('.', '..'),
    compile_args : [
      '--embed-dir=' + test_shader_dir,
      '--embed-dir=' + gfx_shader_dir,
    ],
    dependencies : [gfx_test_dep, test_shader_dep],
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

if (gfx_vulkan or gfx_system == 'windows') and not bundled
  bc_target = gfx_vulkan ? 'spirv' : 'dxil'
  bc_ext = gfx_vulkan ? 'spv' : 'dxil'
  bc_flags = gfx_vulkan ? ['-profile', 'spirv_1_6', '-Wno-41012'] : ['-profile', 'sm_6_6', '-DOPTICS_GFX_TARGET_DXIL=1']
  bc_shader = custom_target('bindless_compute_test_' + bc_ext,
    input : 'core/bindless_compute_test.slang',
    output : 'bindless_compute_test.' + bc_ext,
    command : [slangc, '@INPUT@', '-entry', 'main', '-stage', 'compute',
               '-target', bc_target] + bc_flags +
              ['-I' + (meson.current_source_dir() / '../src/shaders'),
               '-I' + (meson.current_source_dir() / '../include'),
               '-o', '@OUTPUT@'],
  )
  bc_exe = executable('test_bindless_compute', 'core/test_bindless_compute.c', bc_shader,
    dependencies : [gfx_dep, m_dep, optics_test_dep],
    c_args : ['--embed-dir=' + fs.relative_to(meson.current_build_dir(), meson.global_build_root())],
  )
  bc_env = gfx_system == 'windows' ? ['OPTICS_GFX_D3D12_WARP=1'] : []
  test('bindless_compute', bc_exe, suite : 'integration', env : bc_env)
  lifecycle_tests += bc_exe
else
  lifecycle_unbuilt += files('core/test_bindless_compute.c')
endif

if gfx_system == 'windows' and not bundled
  kernel_shader = custom_target('storage_test_dxil',
    input : 'core/storage_test.slang', output : 'storage_test.dxil',
    command : [slangc, '@INPUT@', '-entry', 'main', '-stage', 'compute',
               '-target', 'dxil', '-profile', 'sm_6_6', '-o', '@OUTPUT@'],
  )
  storage = executable('test_d3d12_storage', 'core/test_d3d12_storage.c', kernel_shader,
    dependencies : [gfx_dep, optics_test_dep] + gfx_platform_deps,
    c_args : ['--embed-dir=' + fs.relative_to(meson.current_build_dir(), meson.global_build_root())],
  )
  test('d3d12_storage', storage, suite : 'integration', env : ['OPTICS_GFX_D3D12_WARP=1'])
  lifecycle_tests += storage
else
  lifecycle_unbuilt += files('core/test_d3d12_storage.c')
endif

if gfx_system == 'windows'
  removal = executable('test_d3d12_removal', 'core/test_d3d12_removal.c',
    dependencies : [gfx_dep, optics_test_dep] + gfx_platform_deps,
  )
  test('d3d12_removal', removal, suite : 'integration', env : ['OPTICS_GFX_D3D12_WARP=1'])
  swapchain = executable('test_d3d12_swapchain', 'core/test_d3d12_swapchain.c',
    dependencies : [gfx_dep, optics_test_dep, cc.find_library('user32')],
  )
  test('d3d12_swapchain', swapchain, suite : 'integration', env : ['OPTICS_GFX_D3D12_WARP=1'])
  test('d3d12_swapchain_auto', swapchain, suite : 'integration', env : ['OPTICS_GFX_D3D12_WARP=auto'])
endif

subdir('canvas')
if get_option('fuzz')
  subdir('fuzz')
endif

resource_leak_source = files('core/test_resource_leak.c')
if not gfx_vulkan
  lifecycle_unbuilt += resource_leak_source + files('vulkan/test_indexed.c')
  subdir_done()
endif

foreach area, names : {
  'core': ['observe', 'render_plan_frame', 'plan_effect_order', 'plan_prune',
           'frame_target_info', 'frame_damage'],
  'color': ['color_management'],
  'effect': ['blur_filter_current', 'effect_blur', 'effect_pool', 'effect_shadow'],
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
