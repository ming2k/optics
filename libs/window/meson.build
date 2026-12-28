# liboptics_window: the platform shell — native window, event pump, frame
# cadence, clipboard, IME, dialogs and the accessibility bridge.
#
# window depends on gfx and nothing above it. optics_window_run drives a
# windowed event loop and presents host canvas content plus an optional UI
# layer that plugs in through <optics/window/host.h>; `app` binds ui to that
# seam (ADR-0166). Native accessibility uses UI Automation, NSAccessibility or
# AT-SPI. Linux builds without libsystemd link the stub bridge.
#
# Backend selection is compile-time (ADR-0044): exactly one of the per-OS
# branches below adds its backend sources and defines
# OPTICS_WINDOW_BACKEND_{WAYLAND,WIN32,COCOA,ANDROID}, which src/app.c dispatches on.
# Platforms without a backend get OPTICS_WINDOW_BUILD_NO_BACKEND: a linkable
# library whose run entry point fails, for platform-less CI and bindgen
# builds. The public headers are identical on every platform.

window_inc = include_directories('include')

# Cross-platform sources (compiled on every platform).
window_sources = files(
  'src/version.c',
  'src/time.c',
  'src/app.c',
  'src/app_headless.c',
  'src/capability.c',
  'src/uri.c',
  'src/platform_wakeup.c',
  'src/a11y/a11y_util.c',
  'src/input/cursor.c',
  'src/input/event.c',
  'src/input/platform_input.c',
  'src/input/platform_text.c',
  # Native key code -> optics key id for every backend (ADR-0202): the
  # mapping is policy, so it lives here, tested headlessly, not in a backend.
  'src/input/platform_keymap.c',
  # The frame-cadence state machine (ADR-0122). Platform-neutral and pure:
  # each backend feeds it its own VSync source (wl_surface.frame, the macOS
  # display link, the Win32 waitable swapchain) and it returns the poll
  # budget plus the paint/skip/quiesce decision. Keeping it out of the
  # backend files is what makes the no-spin guarantee testable headlessly.
  'src/frame/display_pacer.c',
  # The lockless triple-buffered snapshot exchange mailbox (ADR-0124).
  # Decouples the UI thread from the compositor presentation thread.
  'src/frame/frame_mailbox.c',
  # Developer frame capture (OPTICS_WINDOW_CAPTURE): presented-frame
  # readback to a PPM for compositors without a screen-capture protocol.
  'src/frame/frame_capture.c',
)

window_c_args = ['-DOPTICS_WINDOW_BUILDING=1']
window_objc_args = []
window_extra_deps = []

host_system = host_machine.system()
window_backend = 'none'

if host_system == 'linux'
  # ---- Linux: Wayland backend + portal/sd-bus system integration --------
  #
  # Theme query (gsettings), the portal file dialog, the
  # cross-thread wakeup queue, and (with libsystemd) the live theme watcher
  # + AT-SPI bridge are the Linux implementations of the platform-neutral
  # public APIs. The watcher and bridge pump sd-bus: the watcher on its
  # own thread (delivering via the wakeup seam), the bridge through the
  # backend's poll set (src/a11y/a11y_internal.h integration point).
  window_sources += files(
    'src/linux/theme.c',
    'src/linux/file_dialog_portal.c',
  )
  window_extra_deps += dependency('threads')

  # Portal dialogs, live theme watching and AT-SPI via sd-bus. Optional: when absent,
  # stubs report the features as unavailable and callers fall back to the
  # startup-only query / no a11y transport.
  sd_dep = dependency('libsystemd', required : false)
  if sd_dep.found()
    window_extra_deps += sd_dep
    window_c_args += ['-DOPTICS_WINDOW_HAVE_PORTAL_WATCH=1', '-DOPTICS_WINDOW_HAVE_ATSPI=1']
    window_sources += files('src/linux/theme_watch_portal.c', 'src/linux/a11y_atspi.c')
  else
    window_sources += files('src/theme_watch_stub.c', 'src/a11y/a11y_stub.c', 'src/a11y/a11y_prefs_stub.c')
    message('libsystemd not found; portal dialogs, live theme watching and AT-SPI disabled')
  endif
  # Queries Linux accessibility preferences via the XDG Settings portal when
  # libsystemd is available, and compiles cleanly to a safe fallback otherwise.
  window_sources += files('src/linux/a11y_prefs.c')

  wl_client_dep = dependency('wayland-client', required : false)
  xkb_dep       = dependency('xkbcommon',      required : false)

  wl_cursor_dep = dependency('wayland-cursor', required : false)
  if wl_client_dep.found() and wl_cursor_dep.found() and xkb_dep.found()
    window_backend = 'wayland'
    window_sources += files(
      'src/wayland/run.c',
      'src/wayland/display.c',
      'src/wayland/state.c',
      'src/wayland/toplevel.c',
      'src/wayland/seat.c',
      'src/wayland/ime.c',
      'src/wayland/cursor.c',
      'src/wayland/data.c',
      'src/wayland/tablet.c',
      'src/wayland/presenter.c',
      'src/wayland/pace_trace.c',
    )
    window_extra_deps += [wl_client_dep, wl_cursor_dep, xkb_dep]
    window_c_args += '-DOPTICS_WINDOW_BACKEND_WAYLAND=1'

    # Generate wayland protocol glue at build time. cursor-shape-v1
    # (wayland-protocols >= 1.32) lets the compositor draw the cursor from the
    # user's own theme, for the pointer and for tablet tools; compositors
    # without it use libwayland-cursor for themed client-side images.
    # Its get_tablet_tool_v2 request references the tablet protocol scanned
    # below, so the two are generated together.
    #
    # text-input-unstable-v3.xml is vendored: the listener fills every
    # v2/v3 event slot (libwayland aborts on a NULL slot), while older host
    # protocol packages — including Ubuntu 24.04's — predate `preedit_hint`,
    # `action`, and `language`. Pinning the XML keeps the generated listener
    # and wayland/ime.c's slot contract in lockstep.
    wl = import('wayland')
    window_protocols = [
      wl.find_protocol('xdg-shell'),
      wl.find_protocol('xdg-decoration', state : 'unstable', version : 1),
      wl.find_protocol('xdg-foreign', state : 'unstable', version : 2),
      files('protocol/text-input-unstable-v3.xml'),
      wl.find_protocol('fractional-scale', state : 'staging', version : 1),
      wl.find_protocol('viewporter'),
      wl.find_protocol('primary-selection', state : 'unstable', version : 1),
      wl.find_protocol('xdg-activation', state : 'staging', version : 1),
      # presentation-time (stable): the compositor's own report of when a
      # frame actually reached the display, plus the real refresh interval.
      # This is one of the two clocks ADR-0122 paces from (the other being
      # wl_surface.frame); it is what lets window learn 120/144 Hz instead of
      # assuming 60 Hz.
      wl.find_protocol('presentation-time'),
      # Pen/tablet input (wayland/tablet.c): pressure, eraser end, barrel
      # buttons. Compositors without tablets simply don't advertise the
      # global; the bridge stays inert.
      wl.find_protocol('tablet', state : 'unstable', version : 2),
      wl.find_protocol('cursor-shape', state : 'staging', version : 1),
    ]
    optics_window_proto_src = wl.scan_xml(window_protocols)
    window_sources += optics_window_proto_src
  else
    warning('Wayland backend skipped: wayland-client / wayland-cursor / xkbcommon not found')
    window_c_args += '-DOPTICS_WINDOW_BUILD_NO_BACKEND=1'
  endif

elif host_system == 'android'
  window_backend = 'android'
  # The application supplies the NDK's native_app_glue entry point.
  android_glue_dir = meson.get_external_property('android_ndk') / 'sources/android/native_app_glue'
  window_c_args += ['-DOPTICS_WINDOW_BACKEND_ANDROID=1', '-isystem', android_glue_dir]
  window_extra_deps += [cc.find_library('android'), cc.find_library('log')]
  window_sources += files(
    'src/android/run.c',
    'src/android/presenter.c',
    'src/android/keyboard.c',
    'src/android/clipboard.c',
    'src/android/ime.c',
    'src/android/accessibility.c',
    'src/linux/file_dialog_portal.c',
    'src/linux/a11y_prefs.c',
    'src/theme_watch_stub.c',
    'src/a11y/a11y_prefs_stub.c',
  )
  install_subdir('android/java', install_dir : get_option('datadir') / 'optics/android')
  install_data('android/consumer-rules.pro', install_dir : get_option('datadir') / 'optics/android')
  install_headers('include/optics/window/android.h', subdir : 'optics/window')

elif host_system == 'windows'
  window_backend = 'win32'
  # ---- Windows: Win32 backend -------------------------------------------
  # The contract these files implement is src/platform_internal.h (plus the
  # Win32 notes in src/platform_wakeup.h). a11y is a UI Automation provider
  # (src/win32/a11y.c); its entry point is WM_GETOBJECT, answered by the WndProc.
  window_sources += files(
    'src/win32/run.c',
    'src/win32/events.c',
    'src/win32/state.c',
    'src/win32/dnd.c',
    'src/win32/cursor.c',
    'src/win32/presenter.c',
    'src/win32/theme.c',
    'src/win32/file_dialog.c',
    'src/win32/a11y.c',
    'src/win32/a11y_prefs.c',
  )
  window_c_args += '-DOPTICS_WINDOW_BACKEND_WIN32=1'
  # System libraries: windowing (user32/gdi32), IME (imm32), COM file
  # dialogs (ole32/shell32/uuid), registry theme query (advapi32).
  cc = meson.get_compiler('c')
  foreach winlib : ['user32', 'gdi32', 'imm32', 'ole32', 'shell32', 'uuid', 'advapi32', 'dwmapi',
                    'uiautomationcore']

    window_extra_deps += cc.find_library(winlib, required : true)
  endforeach

elif host_system == 'darwin'
  window_backend = 'cocoa'
  # ---- macOS: Cocoa backend ----------------------------------------------
  # The presentation surface is a CAMetalLayer handed to gfx via
  # OPTICS_GFX_NATIVE_SURFACE_COCOA (ADR-0212).
  # a11y is an NSAccessibility element graph (src/cocoa/a11y.m).
  # Objective-C and its deployment-target flags are enabled in the root
  # meson.build (optics_macos_min).
  window_sources += files(
    'src/cocoa/run.m',
    'src/cocoa/view.m',
    'src/cocoa/state.m',
    'src/cocoa/cursor.m',
    'src/cocoa/presenter.m',
    'src/cocoa/theme.m',
    'src/cocoa/file_dialog.m',
    'src/cocoa/a11y.m',
    'src/cocoa/a11y_prefs.m',
  )
  window_c_args += '-DOPTICS_WINDOW_BACKEND_COCOA=1'
  window_objc_args += ['-fobjc-arc']
  # AppKit (window/events/IME), QuartzCore (CAMetalLayer for the native
  # surface), Foundation comes in via Cocoa.
  window_extra_deps += dependency('appleframeworks',
                                modules : ['Cocoa', 'QuartzCore', 'CoreFoundation'])

else
  # ---- Anything else: linkable shell, no backend -------------------------
  # linux/theme.c and linux/file_dialog_portal.c are internally platform-gated
  # (safe defaults / portal-disabled stubs) and compile anywhere; the watch
  # and a11y seams get their stubs.
  window_c_args += '-DOPTICS_WINDOW_BUILD_NO_BACKEND=1'
  window_sources += files(
    'src/linux/theme.c',
    'src/linux/file_dialog_portal.c',
    'src/theme_watch_stub.c',
    'src/a11y/a11y_stub.c',
    'src/linux/a11y_prefs.c',
    'src/a11y/a11y_prefs_stub.c',
  )
endif

window_lib = library('optics_window',
  window_sources,
  include_directories   : [window_inc, include_directories('src')],
  c_static_args         : optics_static_args,
  c_args                : window_c_args,
  objc_args             : window_objc_args,
  dependencies          : [gfx_dep, m_dep] + window_extra_deps,
  gnu_symbol_visibility : 'hidden',
  soversion             : optics_soname,
  version               : meson.project_version(),
  install               : true,
)
install_headers('include/optics/window.h', subdir : 'optics')
install_headers(
  'include/optics/window/loop.h',
  'include/optics/window/capability.h',
  'include/optics/window/cursor.h',
  'include/optics/window/dnd.h',
  'include/optics/window/event.h',
  'include/optics/window/headless.h',
  'include/optics/window/host.h',
  'include/optics/window/theme.h',
  'include/optics/window/file_dialog.h',
  'include/optics/window/a11y.h',
  'include/optics/window/a11y_prefs.h',
  'include/optics/window/state.h',
  subdir : 'optics/window',
)

window_dep = declare_dependency(
  link_with           : window_lib,
  include_directories : window_inc,
  dependencies        : [gfx_dep],
)

pkg.generate(
  libraries   : window_lib,
  name        : 'optics-window',
  filebase    : 'optics-window',
  description : 'Platform shell: native window, event pump and frame cadence over gfx',
  version     : meson.project_version(),
  requires    : ['optics-gfx' + optics_pkg_version],
)
