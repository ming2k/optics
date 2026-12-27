# Tests for liboptics_window.
#
# The unit part of this file runs without a Wayland compositor or GPU surface:
#   - test_version       optics_window_version_string / version macros
#   - test_app_api       optics_window_run / optics_window_pick_file argument validation
#   - test_theme         colour-scheme query (GTK_THEME branch; gsettings shadowed)
#   - test_uri           file:// URI → path decoding for dialog results
#   - test_clock         optics_window_now_ns monotonicity and scale
#   - test_a11y_util     AT-SPI role/state maps, value parser, tree diff
#   - test_platform_text UTF-8 boundary-aware truncation helpers
#   - test_platform_input pointer button mapping + scroll-channel policy
#   - test_platform_keymap native key code -> key id, all three backends
#
# The windowed path (optics_window_run) is exercised by the examples, not here — it
# owns an event loop and needs a live session. Nothing in this directory links
# ui: window depends on gfx only, and these tests are what keep it that way.
#
# The integration layer lives in integration/: it may take a real Vulkan device
# and skip when the host has none.

src_inc = include_directories('../../libs/window/src')

tests = ['test_version', 'test_app_api', 'test_uri', 'test_clock']

foreach t : tests
  exe = executable(t, t + '.c',
    dependencies        : [window_dep, m_dep, optics_test_dep],
    include_directories : [window_inc, src_inc],
  )
  test(t, exe, suite : 'unit')
endforeach

# ADR-0191: the a11y capability answer is the linked bridge's. Compile the test
# with the same libsystemd detection the library uses, so the assertion
# "no AT-SPI ⇒ CAP_A11Y == 0" holds in every configuration.
cap_c_args = []
if host_machine.system() == 'linux'
  if sd_dep.found()
    cap_c_args += ['-DOPTICS_WINDOW_HAVE_ATSPI=1', '-DOPTICS_WINDOW_HAVE_PORTAL_WATCH=1']
  endif
endif
exe_cap = executable('test_capability', 'test_capability.c',
  dependencies        : [window_dep, m_dep, optics_test_dep],
  include_directories : window_inc,
  c_args              : cap_c_args,
)
test('test_capability', exe_cap, suite : 'unit')

# test_a11y_util compiles a11y_util.c (+ its platform_text.c dependency)
# directly (the helpers are internal / hidden-visibility, so they are not
# exported from liboptics_window.so).
exe_a11y = executable('test_a11y_util',
  ['test_a11y_util.c', '../../libs/window/src/a11y/a11y_util.c', '../../libs/window/src/input/platform_text.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [gfx_dep, m_dep, optics_test_dep],
)
test('test_a11y_util', exe_a11y, suite : 'unit')

# test_theme pins the Linux linux/theme.c GTK_THEME/gsettings branch; the
# Cocoa and Win32 backends answer from the OS instead.
if host_machine.system() == 'linux'
  exe_theme = executable('test_theme', 'test_theme.c',
    dependencies : [window_dep, m_dep, optics_test_dep],
  )
  test('test_theme', exe_theme, suite : 'unit')
endif

if window_backend == 'wayland'
  exe_pace_trace = executable('test_wayland_pace_trace',
    ['test_wayland_pace_trace.c', '../../libs/window/src/wayland/pace_trace.c'],
    include_directories : src_inc,
    dependencies : optics_test_dep,
  )
  test('test_wayland_pace_trace', exe_pace_trace, suite : 'unit')

  py_win = import('python').find_installation('python3')
  test('wayland_pace_collector_selftest',
    py_win,
    args : ['-B', files('../../tools/probes/capture_wayland_pace.py'), '--self-test'],
    suite : 'tooling',
    timeout : 30,
  )
  test('wayland_pace_analyzer',
    py_win,
    args : ['-B', files('../../tools/probes/test_analyze_wayland_pace.py')],
    suite : 'tooling',
    timeout : 30,
  )
endif

# test_a11y_prefs: the public preference API against liboptics_window (query always
# links; watch may be the stub on libsystemd-less builds — both paths are
# contract-valid, the test pins both).
exe_prefs = executable('test_a11y_prefs',
  'test_a11y_prefs.c',
  include_directories : [window_inc, src_inc],
  dependencies        : [window_dep, m_dep, optics_test_dep],
)
test('test_a11y_prefs', exe_prefs, suite : 'unit')

# test_platform_text also pins the optics_window_input buffer sizes the backends
# stage into (text_utf8/preedit_utf8).
exe_ptext = executable('test_platform_text',
  ['test_platform_text.c', '../../libs/window/src/input/platform_text.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [gfx_dep, m_dep, optics_test_dep],
)
test('test_platform_text', exe_ptext, suite : 'unit')

# test_platform_input pins the shared pointer-button mapping and the
# scroll-channel classification, host-event folding and per-frame drain.
exe_pinput = executable('test_platform_input',
  ['test_platform_input.c', '../../libs/window/src/input/platform_input.c',
   '../../libs/window/src/input/platform_text.c', '../../libs/window/src/input/event.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [gfx_dep, m_dep, optics_test_dep],
)
test('test_platform_input', exe_pinput, suite : 'unit')

# test_platform_keymap pins the native-key -> key-id policy of all three
# backends at once (ADR-0202): closed vocabulary over every native code,
# cross-platform parity per physical key, and the past divergences.
exe_pkeymap = executable('test_platform_keymap',
  ['test_platform_keymap.c', '../../libs/window/src/input/platform_keymap.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [m_dep, optics_test_dep],
)
test('test_platform_keymap', exe_pkeymap, suite : 'unit')

# test_event pins the pre-fold event seam (ADR-0107): sequence stamping,
# PASS/DROP dispositions, host rewrites, and the undroppable rule. event.c
# is compiled directly because the seam helper has hidden visibility.
exe_event = executable('test_event',
  ['test_event.c', '../../libs/window/src/input/event.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [gfx_dep, m_dep, optics_test_dep],
)
test('test_event', exe_event, suite : 'unit')

# test_display_pacer pins the ADR-0122 cadence contract: display-driven
# pacing, no client-hardcoded period, and the INV-PACE-03 no-spin guarantee
# (a zero-render skip can never produce a non-positive poll budget).
# display_pacer.c is compiled directly: it is internal, with hidden
# visibility, and deliberately free of platform dependencies so the whole
# policy is testable headlessly.
exe_pacer = executable('test_display_pacer',
  ['test_display_pacer.c', '../../libs/window/src/frame/display_pacer.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [gfx_dep, m_dep, optics_test_dep],
)
test('test_display_pacer', exe_pacer, suite : 'unit')

# test_frame_mailbox pins the ADR-0124 lockless triple-buffered snapshot
# handoff contract: wait-free atomic exchange, monotonic sequence ordering,
# fast-producer superseding, and multithreaded producer-consumer integrity.
exe_mailbox = executable('test_frame_mailbox',
  ['test_frame_mailbox.c', '../../libs/window/src/frame/frame_mailbox.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [gfx_dep, m_dep, optics_test_dep, threads_dep],
)
test('test_frame_mailbox', exe_mailbox, suite : 'unit')

# test_surface_geometry pins the ADR-0178 rule that surface geometry (buffer
# scale / viewport destination / opaque region) always legally describes the
# buffer it is committed with — including after a swapchain recreation that
# did not land at the wanted extent. Header-only, no compositor.
exe_surface_geometry = executable('test_surface_geometry',
  'test_surface_geometry.c',
  include_directories : [window_inc, src_inc],
  dependencies        : [m_dep, optics_test_dep],
)
test('test_surface_geometry', exe_surface_geometry, suite : 'unit')

# test_platform_wakeup pins the cross-thread wakeup FIFO seam behind
# optics_window_post_to_main_thread: FIFO order, re-entrant posting, and
# multi-producer thread safety.
exe_wakeup = executable('test_platform_wakeup',
  ['test_platform_wakeup.c', '../../libs/window/src/platform_wakeup.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [gfx_dep, m_dep, optics_test_dep, threads_dep],
)
test('test_platform_wakeup', exe_wakeup, suite : 'unit')

# test_frame_pipeline_seam drives event + display_pacer + frame_mailbox +
# platform_wakeup together in a headless dual-thread frame loop simulation.
exe_pipeline_seam = executable('test_frame_pipeline_seam',
  ['test_frame_pipeline_seam.c',
   '../../libs/window/src/input/event.c',
   '../../libs/window/src/frame/display_pacer.c',
   '../../libs/window/src/frame/frame_mailbox.c',
   '../../libs/window/src/platform_wakeup.c'],
  include_directories : [window_inc, src_inc],
  dependencies        : [gfx_dep, m_dep, optics_test_dep, threads_dep],
)
test('test_frame_pipeline_seam', exe_pipeline_seam, suite : 'unit')

subdir('integration')

exe_cursor = executable('test_cursor',
  ['test_cursor.c', '../../libs/window/src/input/cursor.c'],
  include_directories : [window_inc, src_inc],
  c_args              : ['-DOPTICS_WINDOW_BUILDING=1'],
  dependencies        : [gfx_dep, optics_test_dep],
)
test('test_cursor', exe_cursor, suite : 'unit')
