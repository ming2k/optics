# Use the same embedded SPIR-V in host and Android GPU tests.
slangc = find_program('slangc', native : true)
test_shader_command = [slangc, '@INPUT@', '-target', 'spirv', '-profile', 'spirv_1_6',
                       '-Wno-41012', '-entry', 'main', '-stage']
test_shader_fixtures = []
foreach name, stage : {
  'triangle.vert': 'vertex',
  'triangle.frag': 'fragment',
  'triangle_attr.vert': 'vertex',
  'triangle_attr4.vert': 'vertex',
  'fill_pattern.comp': 'compute',
}
  spv = custom_target('test_' + name.underscorify() + '_spv',
    input : name + '.slang',
    output : name + '.spv',
    command : test_shader_command + [stage, '-o', '@OUTPUT@'],
  )
  test_shader_fixtures += spv
  if not optics_android
    test('spirv_val_test_' + name.underscorify(), spirv_val,
      args : ['--target-env', 'vulkan1.3', spv],
      suite : 'tooling',
    )
  endif
endforeach
foreach name, defines : {'indexed_probe': [], 'indexed_projection': ['-DPROJECTION=1']}
  spv = custom_target('test_' + name + '_spv',
    input : 'indexed_probe.frag.slang',
    output : name + '.frag.spv',
    command : [slangc, '@INPUT@', '-target', 'spirv', '-profile', 'spirv_1_6',
               '-entry', 'shade', '-stage', 'fragment', '-fvk-use-entrypoint-name',
               '-o', '@OUTPUT@'] + defines,
  )
  test_shader_fixtures += spv
  if not optics_android
    test('spirv_val_test_' + name, spirv_val,
      args : ['--target-env', 'vulkan1.3', spv],
      suite : 'tooling',
    )
  endif
endforeach
test_shader_dep = declare_dependency(
  sources : test_shader_fixtures,
  compile_args : ['--embed-dir=' + fs.relative_to(meson.current_build_dir(), meson.global_build_root())],
)
