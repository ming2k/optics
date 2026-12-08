# Integration tests for liboptics_window: the layer that needs a real
# boundary. Everything here may skip (exit 77) when the host cannot supply
# one; nothing here runs in the unit suite.

# test_frame_capture pins the OPTICS_WINDOW_CAPTURE developer hook end to end:
# a real readback through a headless device into a PPM on disk, including the
# throttle, the atomic replace, and the "no frame, no file" path.
# frame_capture.c is compiled directly because the hook is internal, with
# hidden visibility (same reason as test_event and test_display_pacer).
exe_frame_capture = executable('test_frame_capture',
  ['test_frame_capture.c', '../../../libs/window/src/frame_capture.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [window_dep, gfx_test_dep, optics_test_dep],
)
test('frame_capture', exe_frame_capture, suite : 'integration')

# ADR-0202 Conforms tier gate: opens a real OS window, verifies presented pixels
# via OPTICS_WINDOW_CAPTURE, injects native input (Win32) / cross-thread wake
# (POSIX), and verifies clean shutdown.
conformance_deps = [window_dep, optics_test_dep]
if host_machine.system() != 'windows'
  conformance_deps += dependency('threads')
endif
exe_window_conformance = executable('test_window_conformance',
  'test_window_conformance.c',
  include_directories : [window_inc],
  dependencies        : conformance_deps,
)
test('window_conformance', exe_window_conformance,
  suite   : 'conformance',
  timeout : 30,
)
