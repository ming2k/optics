# NativeActivity loads this entry point from the APK.
demo_deps = [window_dep, gfx_dep, cc.find_library('android'), cc.find_library('log'), m_dep]
demo_args = ['-isystem', android_glue_dir]
if opt_ui
  demo_deps += [app_dep, ui_dep]
  demo_args += '-DOPTICS_HAVE_APP=1'
endif
# Keep diagnostics specific to the external NDK source out of the example.
glue = static_library('native_app_glue', android_glue_dir / 'android_native_app_glue.c',
  c_args : ['-Wno-format-pedantic'],
  install : false,
)
demo_sources = files('main.c')
demo_link_args = []
if opt_ui and get_option('buildtype') == 'debugoptimized' and get_option('default_library') == 'static'
  demo_sources += files('tests/recovery.c')
  foreach api : ['device_create', 'surface_create', 'frame_present']
    demo_link_args += ['-Wl,--wrap=optics_gfx_' + api]
  endforeach
endif
shared_library('optics_demo',
  demo_sources,
  link_args : demo_link_args,
  link_whole : glue,
  c_args : demo_args,
  dependencies : demo_deps,
  gnu_symbol_visibility : 'hidden',
  install : false,
)
