# Cross-compile the same tests and reference pixels as the desktop suites.
# The native runner stages only this test and its project DSOs. A missing
# phone, unsupported GPU or skipped executable is a failure in this suite.
android_runner = files('run.py')
shared = get_option('default_library') != 'static'
android_libs = shared ? [gfx_lib] : []
gfx_tests = '../../libs/gfx/tests'
foreach name, sources : {
  'format': [gfx_tests / 'vulkan/test_format.c'],
  'wsi': [gfx_tests / 'vulkan/test_wsi.c'],
  'device': [gfx_tests / 'vulkan/test_device.c'],
  'bindless': [gfx_tests / 'vulkan/test_bindless.c'],
  'buffer': [gfx_tests / 'vulkan/test_buffer.c'],
  'buffer_retire': [gfx_tests / 'vulkan/test_buffer_retire.c'],
  'sampler': [gfx_tests / 'vulkan/test_sampler.c'],
  'image_update': [gfx_tests / 'vulkan/test_image_update.c'],
  'image_update_strided': [gfx_tests / 'vulkan/test_image_update_strided.c'],
  'image_retire': [gfx_tests / 'vulkan/test_image_retire.c'],
  'upload_batch': [gfx_tests / 'vulkan/test_upload_batch.c'],
  'compute': [gfx_tests / 'vulkan/test_compute.c'],
  'compute_golden': [gfx_tests / 'vulkan/test_compute_golden.c'],
  'graphics_pipeline': [gfx_tests / 'vulkan/test_graphics_pipeline.c'],
  'canvas_render': [gfx_tests / 'canvas/test_canvas_render.c'],
  'canvas_consistency': [gfx_tests / 'canvas/test_canvas_consistency.c'],
  'canvas_damage_replay': [gfx_tests / 'canvas/test_canvas_damage_replay.c'],
}
  deps = [gfx_test_dep, vulkan_dep, threads_dep]
  if name in ['buffer_retire', 'compute_golden', 'graphics_pipeline']
    deps += [test_shader_dep]
  endif
  native_test = executable('test_' + name, sources, dependencies : deps)
  test(name, py,
    args : [android_runner, native_test] + android_libs,
    suite : 'android', is_parallel : false, timeout : 120,
  )
endforeach

if get_option('text')
  if shared
    android_libs += [text_lib]
  endif
  text_tests = '../../libs/text/tests'
  foreach name : ['text_caret', 'text_layout_contracts', 'text_render_pipeline', 'text_atlas_leak']
    deps = [text_dep, gfx_test_dep, threads_dep]
    if name == 'text_render_pipeline'
      deps += text_backend_headers
    endif
    native_test = executable('test_' + name, text_tests / ('test_' + name + '.c'),
      dependencies : deps,
    )
    test(name, py,
      args : [android_runner, native_test] + android_libs,
      suite : 'android', is_parallel : false, timeout : 120,
    )
  endforeach
endif
