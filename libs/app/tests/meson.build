# Compile app.c directly to exercise the hidden host binding without a compositor.
exe = executable('test_host_binding', 'test_host_binding.c', '../src/app.c',
  include_directories : [app_inc, include_directories('../src')],
  c_args : ['-DOPTICS_APP_STATIC=1'],
  dependencies : [window_dep, ui_dep, m_dep, optics_test_dep],
)
test('test_host_binding', exe, suite : 'unit')

ui_driver_dep = declare_dependency(sources : files('ui_driver.c'), dependencies : app_dep)

exe = executable('test_app_headless_gpu', 'test_app_headless_gpu.c',
  dependencies : [gfx_test_dep, ui_driver_dep],
)
test('test_app_headless_gpu', exe, suite : 'integration')

exe = executable('test_app_static_frame', 'test_static_frame.c',
  dependencies : [app_dep, optics_test_dep],
)
test('app_static_frame', exe, suite : 'e2e')
lifecycle_tests += exe

exe = executable('test_app_driver', 'test_app_driver.c',
  dependencies : [optics_test_dep, ui_driver_dep, threads_dep],
)
test('app_driver', exe, suite : 'e2e')
