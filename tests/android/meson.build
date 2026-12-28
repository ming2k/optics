# Cross-compile the same tests and reference pixels as the desktop suites.
# The native runner stages only this test and its project DSOs. A missing
# phone, unsupported GPU or skipped executable is a failure in this suite.
android_runner = files('run.py')
android_libs = []
if get_option('default_library') != 'static'
  android_libs = [gfx_lib, window_lib]
endif
gfx_tests = '../../libs/gfx/tests'
win = '../../libs/window'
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
  'capability': [win / 'tests/test_capability.c'],
  'android_recovery': [win / 'tests/test_android_recovery.c'],
  'platform_input': [
    win / 'tests/input/test_platform_input.c', win / 'src/input/platform_input.c',
    win / 'src/input/platform_text.c', win / 'src/input/event.c',
  ],
  'a11y_util': [
    win / 'tests/test_a11y_util.c', win / 'src/a11y/a11y_util.c', win / 'src/input/platform_text.c',
  ],
}
  deps = [gfx_test_dep, vulkan_dep, threads_dep]
  if name == 'capability'
    deps += [window_dep]
  elif name in ['buffer_retire', 'compute_golden', 'graphics_pipeline']
    deps += [test_shader_dep]
  endif
  native_test = executable('test_' + name, sources,
    dependencies : deps,
    include_directories : [window_inc, include_directories(win / 'src')],
  )
  test(name, py,
    args : [android_runner, native_test] + android_libs,
    suite : 'android', is_parallel : false, timeout : 120,
  )
endforeach

if opt_ui
  if get_option('default_library') != 'static'
    android_libs += [text_lib, ui_lib, app_lib]
  endif
  text_tests = '../../libs/text/tests'
  ui_tests = '../../libs/ui/tests'
  app_tests = '../../libs/app/tests'
  foreach name, sources : {
    'text_caret': [text_tests / 'test_text_caret.c'],
    'text_layout_contracts': [text_tests / 'test_text_layout_contracts.c'],
    'text_render_pipeline': [text_tests / 'test_text_render_pipeline.c'],
    'text_atlas_leak': [text_tests / 'test_text_atlas_leak.c'],
    'textedit': [ui_tests / 'widgets/test_textedit.c'],
    'clipboard': [ui_tests / 'input/test_clipboard.c'],
    'a11y_activate': [ui_tests / 'a11y/test_a11y_activate.c'],
    'app_driver': [app_tests / 'test_app_driver.c', app_tests / 'ui_driver.c'],
    'app_headless_gpu': [app_tests / 'test_app_headless_gpu.c', app_tests / 'ui_driver.c'],
  }
    native_test = executable('test_' + name, sources,
      dependencies : [app_dep, ui_dep, text_dep, gfx_test_dep, threads_dep],
    )
    test(name, py,
      args : [android_runner, native_test] + android_libs,
      suite : 'android', is_parallel : false, timeout : 120,
    )
  endforeach
endif
