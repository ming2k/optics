# The pinned listener contract is independent of the local protocol versions.
listeners = files('test_wayland_listeners.py')
test('wayland_listeners', py, args : ['-B', listeners], suite : 'lint')

if window_backend != 'wayland'
  subdir_done()
endif

# Regenerate only on request, using exactly the inputs to wl.scan_xml.
wl_data = wl_client_dep.get_variable(pkgconfig : 'pkgdatadir', internal : 'pkgdatadir', default_value : '')
if wl_data != ''
  protocol_version = dependency('wayland-protocols').version()
  run_target('update-wayland-listeners',
    command : [py, '-B', listeners, '--update', protocol_version, wl_data / 'wayland.xml', window_protocols],
  )
endif

wl_src = '../../src/wayland'
exe = executable('test_wayland_pace_trace',
  'test_wayland_pace_trace.c', wl_src / 'pace_trace.c',
  include_directories : src_inc,
  dependencies : optics_test_dep,
)
test('test_wayland_pace_trace', exe, suite : 'unit')

test('wayland_pace_collector_selftest', py,
  args : ['-B', files('test_wayland_pace.py'), 'Capture'],
  suite : 'tooling',
)
test('wayland_pace_analyzer', py,
  args : ['-B', files('test_wayland_pace.py'), 'Analyze'],
  suite : 'tooling',
)

test('wayland_client_frame', exe_window_conformance,
  args        : ['--client-frame'],
  suite       : 'conformance',
  timeout     : 30,
  is_parallel : false,
)
exe_wayland_configure_order = executable('test_wayland_configure_order',
  'test_wayland_configure_order.c',
  dependencies : [window_dep, optics_test_dep, threads_dep],
)
test('wayland_configure_order', py,
  args        : ['-B', files('check_wayland_configure_order.py'), exe_wayland_configure_order],
  suite       : 'conformance',
  timeout     : 25,
  is_parallel : false,
)
# A static link also pulls in the real frame object. Redirect the window
# library's calls at link time so the fault injector has its own symbol.
static_link = get_option('default_library') == 'static'
begin_frame = 'optics_gfx_surface_begin_frame'
exe_wayland_frame_failure = executable('test_wayland_frame_failure',
  'test_wayland_frame_failure.c',
  dependencies   : [window_dep, optics_test_dep],
  c_args         : static_link ? ['-D' + begin_frame + '=__wrap_' + begin_frame] : [],
  link_args      : static_link ? ['-Wl,--wrap=' + begin_frame] : [],
  export_dynamic : not static_link,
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
  # Exercise each protocol over a private Wayland server.
  wayland_inc = window_test_inc + [include_directories('../..')]
  wayland_args = ['-DOPTICS_WINDOW_BACKEND_WAYLAND=1']
  wayland_deps = [gfx_dep, optics_test_dep, wl_server, wl_client_dep]
  input_src = '../../src/input'
  foreach name, sources : {
    'wayland_toplevel': [
      wl_src / 'toplevel.c', wl_src / 'seat.c', wl_src / 'tablet.c', wl_src / 'ime.c',
      input_src / 'event.c', input_src / 'platform_input.c', input_src / 'platform_keymap.c',
      input_src / 'platform_text.c',
    ],
    'wayland_ime': [
      wl_src / 'ime.c', input_src / 'platform_input.c', input_src / 'platform_text.c',
      input_src / 'event.c',
    ],
  }
    exe = executable('test_' + name, 'test_' + name + '.c', sources, optics_window_proto_src,
      include_directories : wayland_inc,
      c_args : wayland_args,
      dependencies : wayland_deps + [xkb_dep],
    )
    test(name, exe, suite : 'integration', timeout : 10)
  endforeach

  exe = executable('test_wayland_cursor', 'test_wayland_cursor.c',
    input_src / 'cursor.c', wl_src / 'cursor.c', wl_src / 'tablet.c',
    input_src / 'event.c', optics_window_proto_src,
    include_directories : wayland_inc,
    c_args : wayland_args,
    dependencies : wayland_deps + [wl_cursor_dep, xkb_dep],
  )
  test('wayland_cursor', exe, suite : 'integration', timeout : 10,
    env : ['XCURSOR_THEME=default', 'XCURSOR_SIZE=24'],
  )
endif
