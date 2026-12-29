window_src = '../src'
src_inc = include_directories(window_src)
window_test_inc = [window_inc, src_inc]
window_test_deps = [window_dep, m_dep, optics_test_dep]

foreach name : [
  'test_version',
  'test_app_api',
  'test_uri',
  'test_clock',
  'test_a11y_prefs',
  'test_android_recovery',
]
  exe = executable(name, name + '.c',
    dependencies : window_test_deps,
    include_directories : window_test_inc,
  )
  test(name, exe, suite : 'unit')
endforeach

# Match the library's detection of the AT-SPI and portal bridges (ADR-0191).
cap_c_args = []
if host_machine.system() == 'linux' and sd_dep.found()
  cap_c_args = ['-DOPTICS_WINDOW_HAVE_ATSPI=1', '-DOPTICS_WINDOW_HAVE_PORTAL_WATCH=1']
endif
exe = executable('test_capability', 'test_capability.c',
  dependencies : window_test_deps,
  include_directories : window_inc,
  c_args : cap_c_args,
)
test('test_capability', exe, suite : 'unit')

if host_machine.system() == 'linux'
  # The gsettings query is specific to the Linux backend.
  exe = executable('test_theme', 'test_theme.c', dependencies : window_test_deps)
  test('test_theme', exe, suite : 'unit')
endif

# Hidden helpers are compiled into their tests. Keep the threaded cases separate.
input_src = window_src / 'input'
frame_src = window_src / 'frame'

# Exercise the real JNI callbacks and the glue looper's wake queue without
# the Android SDK. The framework substitute is private to this executable.
android_services = executable('test_android_services',
  'android/test_android_services.c',
  window_src / 'android/accessibility.c', window_src / 'android/clipboard.c',
  window_src / 'android/ime.c', window_src / 'a11y/a11y_util.c',
  window_src / 'platform_wakeup.c', input_src / 'event.c', input_src / 'platform_input.c',
  input_src / 'platform_text.c',
  include_directories : [include_directories('android/fake'), window_test_inc],
  c_args : ['-DOPTICS_WINDOW_BUILDING=1'],
  dependencies : [gfx_dep.partial_dependency(compile_args : true, includes : true),
                  m_dep, optics_test_dep, threads_dep],
)
test('test_android_services', android_services, suite : 'unit')

foreach source, helpers : {
  'test_a11y_util.c': [window_src / 'a11y/a11y_util.c', input_src / 'platform_text.c'],
  'input/test_platform_text.c': [input_src / 'platform_text.c'],
  'input/test_platform_input.c': [
    input_src / 'platform_input.c', input_src / 'platform_text.c', input_src / 'event.c',
  ],
  'input/test_event.c': [input_src / 'event.c'],
  'frame/test_display_pacer.c': [frame_src / 'display_pacer.c'],
}
  name = fs.stem(source)
  exe = executable(name, source, helpers,
    include_directories : window_test_inc,
    dependencies : [gfx_dep, m_dep, optics_test_dep],
  )
  test(name, exe, suite : 'unit')
endforeach

foreach source, helpers : {
  'frame/test_frame_mailbox.c': [frame_src / 'frame_mailbox.c'],
  'test_platform_wakeup.c': [window_src / 'platform_wakeup.c'],
  'frame/test_frame_pipeline_seam.c': [
    input_src / 'event.c', frame_src / 'display_pacer.c',
    frame_src / 'frame_mailbox.c', window_src / 'platform_wakeup.c',
  ],
}
  name = fs.stem(source)
  exe = executable(name, source, helpers,
    include_directories : window_test_inc,
    dependencies : [gfx_dep, m_dep, optics_test_dep, threads_dep],
  )
  test(name, exe, suite : 'unit')
endforeach

foreach source, helpers : {
  'input/test_platform_keymap.c': [input_src / 'platform_keymap.c'],
  'frame/test_surface_geometry.c': [],
}
  name = fs.stem(source)
  exe = executable(name, source, helpers,
    include_directories : window_test_inc,
    dependencies : [m_dep, optics_test_dep],
  )
  test(name, exe, suite : 'unit')
endforeach

cursor_test = executable('test_cursor', 'input/test_cursor.c', input_src / 'cursor.c',
  include_directories : window_test_inc,
  c_args : ['-DOPTICS_WINDOW_BUILDING=1'],
  dependencies : [gfx_dep, optics_test_dep],
)
test('test_cursor', cursor_test, suite : 'unit')
lifecycle_tests += cursor_test

exe = executable('test_window_headless_lifecycle', 'test_window_headless_lifecycle.c',
  dependencies : [window_dep, optics_test_dep],
)
test('window_headless_lifecycle', exe, suite : 'e2e')
lifecycle_tests += exe

if host_machine.system() == 'linux' and sd_dep.found()
  dbus_session = find_program('dbus-run-session', required : false)
  if dbus_session.found()
    settings_test = executable('test_portal_settings', 'test_portal_settings.c',
      window_src / 'linux/portal_settings.c', window_src / 'linux/theme_watch_portal.c',
      window_src / 'linux/theme.c', window_src / 'linux/a11y_prefs.c', window_src / 'platform_wakeup.c',
      include_directories : window_test_inc,
      c_args : ['-DOPTICS_WINDOW_HAVE_PORTAL_WATCH=1'],
      dependencies : [gfx_dep, optics_test_dep, sd_dep, threads_dep],
    )
    test('portal_settings', dbus_session,
      args : ['--', settings_test, '--private-bus'],
      suite : 'integration', timeout : 15,
    )
    portal_test = executable('test_file_dialog_portal', 'test_file_dialog_portal.c',
      dependencies : [window_dep, optics_test_dep, sd_dep, threads_dep],
    )
    test('file_dialog_portal', dbus_session,
      args : ['--', portal_test, '--private-bus'],
      suite : 'integration',
      timeout : 15,
    )
    # Exercise the same private poll hooks used by the Wayland event loop.
    atspi_test = executable('test_a11y_atspi', 'test_a11y_atspi.c',
      window_src / 'version.c', window_src / 'linux/a11y_atspi.c', window_src / 'a11y/a11y_util.c',
      input_src / 'platform_text.c',
      include_directories : window_test_inc,
      c_args : ['-DOPTICS_WINDOW_HAVE_ATSPI=1'],
      dependencies : [gfx_dep, optics_test_dep, sd_dep, threads_dep],
    )
    test('a11y_atspi', dbus_session,
      args : ['--', atspi_test, '--private-bus'],
      suite : 'integration',
      timeout : 15,
    )
  endif
endif

# Hidden frame helpers are linked into the readback and damage scenarios.
exe_frame_capture = executable('test_frame_capture',
  'frame/test_frame_capture.c', frame_src / 'frame_capture.c',
  include_directories : window_test_inc,
  dependencies        : [window_dep, gfx_test_dep],
)
test('frame_capture', exe_frame_capture, suite : 'integration')

exe_present_damage = executable('test_present_damage',
  'frame/test_present_damage.c', frame_src / 'frame_mailbox.c',
  include_directories : window_test_inc,
  dependencies        : gfx_test_dep,
)
test('present_damage', exe_present_damage, suite : 'integration')

# Native window conformance (ADR-0202).
if window_backend != 'none'
  conformance_deps = [window_dep, optics_test_dep]
  if host_machine.system() != 'windows'
    conformance_deps += threads_dep
  endif
  conformance_sources = files('test_window_conformance.c')
  if window_backend == 'wayland'
    conformance_deps += wl_client_dep
    conformance_sources += files('wayland/wayland_test_pointer.c')
    conformance_sources += wl.scan_xml('wayland/wlr-virtual-pointer-unstable-v1.xml')
  endif
  exe_window_conformance = executable('test_window_conformance',
    conformance_sources,
    include_directories : [window_inc],
    dependencies        : conformance_deps,
  )
  test('window_conformance', exe_window_conformance,
    suite   : 'conformance',
    timeout : 30,
  )
endif

subdir('wayland')
