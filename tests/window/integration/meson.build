# Integration tests for liboptics_window: the layer that needs a real
# boundary. Everything here may skip (exit 77) when the host cannot supply
# one; nothing here runs in the unit suite.

if host_machine.system() == 'linux' and sd_dep.found()
  dbus_session = find_program('dbus-run-session', required : false)
  if dbus_session.found()
    portal_test = executable('test_file_dialog_portal', 'test_file_dialog_portal.c',
      dependencies : [window_dep, optics_test_dep, sd_dep, dependency('threads')],
    )
    test('file_dialog_portal', dbus_session,
      args : ['--', portal_test, '--private-bus'],
      suite : 'integration',
      timeout : 15,
    )
  endif
endif

# test_frame_capture pins the OPTICS_WINDOW_CAPTURE developer hook end to end:
# a real readback through a headless device into a PPM on disk, including the
# throttle, the atomic replace, and the "no frame, no file" path.
# frame_capture.c is compiled directly because the hook is internal, with
# hidden visibility (same reason as test_event and test_display_pacer).
exe_frame_capture = executable('test_frame_capture',
  ['test_frame_capture.c', '../../../libs/window/src/frame/frame_capture.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [window_dep, gfx_test_dep, optics_test_dep],
)
test('frame_capture', exe_frame_capture, suite : 'integration')

# test_present_damage pins ADR-0205 end to end on a headless device: a window
# presenter's damage is recorded in the surface's ledger at begin, the canvas
# pass is scoped from it, and the scanout damage the swapchain present reports
# to the compositor is exactly that damage, never the whole surface.
exe_present_damage = executable('test_present_damage',
  ['test_present_damage.c', '../../../libs/window/src/frame/frame_mailbox.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [optics_gfx_test_support_dep, m_dep],
)
test('present_damage', exe_present_damage, suite : 'integration')

# ADR-0202 Conforms tier gate: opens a real OS window, verifies presented pixels
# via OPTICS_WINDOW_CAPTURE, injects native input (Win32) / cross-thread wake
# (POSIX), and verifies clean shutdown.
if window_backend != 'none'
  conformance_deps = [window_dep, optics_test_dep]
  if host_machine.system() != 'windows'
    conformance_deps += dependency('threads')
  endif
  conformance_sources = files('test_window_conformance.c')
  if window_backend == 'wayland'
    conformance_deps += wl_client_dep
    conformance_sources += files('wayland_test_pointer.c')
    conformance_sources += wl.scan_xml('wlr-virtual-pointer-unstable-v1.xml')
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

if window_backend == 'wayland'
  test('wayland_client_frame', exe_window_conformance,
    args        : ['--client-frame'],
    suite       : 'conformance',
    timeout     : 30,
    is_parallel : false,
  )
  exe_wayland_configure_order = executable('test_wayland_configure_order',
    'test_wayland_configure_order.c',
    dependencies : [window_dep, optics_test_dep, dependency('threads')],
  )
  test('wayland_configure_order', py_win,
    args        : ['-B', files('check_wayland_configure_order.py'), exe_wayland_configure_order],
    suite       : 'conformance',
    timeout     : 25,
    is_parallel : false,
  )
  exe_wayland_frame_failure = executable('test_wayland_frame_failure',
    'test_wayland_frame_failure.c',
    dependencies   : [window_dep, optics_test_dep],
    export_dynamic : true,
  )
  foreach mode : ['inline', 'presenter']
    test('wayland_frame_failure_' + mode, exe_wayland_frame_failure,
      args        : [mode],
      suite       : 'conformance',
      timeout     : 15,
      is_parallel : false,
    )
  endforeach

  wl_server = dependency('wayland-server', required : false)
  if wl_server.found()
    exe_toplevel_protocol = executable('test_wayland_toplevel',
      ['test_wayland_toplevel.c', '../../../libs/window/src/wayland/toplevel.c',
       '../../../libs/window/src/wayland/seat.c', '../../../libs/window/src/wayland/tablet.c',
       '../../../libs/window/src/wayland/ime.c', '../../../libs/window/src/input/event.c',
       '../../../libs/window/src/input/platform_input.c', '../../../libs/window/src/input/platform_keymap.c',
       '../../../libs/window/src/input/platform_text.c', optics_window_proto_src],
      include_directories : [window_inc, src_inc, include_directories('../../../libs/window')],
      c_args              : ['-DOPTICS_WINDOW_BACKEND_WAYLAND=1'],
      dependencies        : [gfx_dep, optics_test_dep, wl_server, wl_client_dep, xkb_dep],
    )
    test('wayland_toplevel', exe_toplevel_protocol, suite : 'integration', timeout : 10)
    exe_ime_protocol = executable('test_wayland_ime',
      ['test_wayland_ime.c', '../../../libs/window/src/wayland/ime.c',
       '../../../libs/window/src/input/platform_input.c', '../../../libs/window/src/input/platform_text.c',
       '../../../libs/window/src/input/event.c', optics_window_proto_src],
      include_directories : [window_inc, src_inc, include_directories('../../../libs/window')],
      c_args              : ['-DOPTICS_WINDOW_BACKEND_WAYLAND=1'],
      dependencies        : [gfx_dep, optics_test_dep, wl_server, wl_client_dep, xkb_dep],
    )
    test('wayland_ime', exe_ime_protocol, suite : 'integration', timeout : 10)
    exe_cursor_protocol = executable('test_wayland_cursor',
      ['test_wayland_cursor.c', '../../../libs/window/src/input/cursor.c',
       '../../../libs/window/src/wayland/cursor.c', '../../../libs/window/src/wayland/tablet.c',
       '../../../libs/window/src/input/event.c', optics_window_proto_src],
      include_directories : [window_inc, src_inc, include_directories('../../../libs/window')],
      c_args              : ['-DOPTICS_WINDOW_BACKEND_WAYLAND=1'],
      dependencies        : [gfx_dep, optics_test_dep, wl_server, wl_client_dep,
                             wl_cursor_dep, xkb_dep],
    )
    test('wayland_cursor', exe_cursor_protocol, suite : 'integration', timeout : 10,
         env : ['XCURSOR_THEME=default', 'XCURSOR_SIZE=24'])
  endif
endif
