# tests/support — the single test infrastructure layer.
#
# optics_test: assertion accounting only. No Vulkan headers, no library
# dependencies, so every test layer can link it.
#
# optics_gfx_test: Vulkan device fixtures shared by every test that needs a
# device. It is separate on purpose: a CPU-only test must not inherit a Vulkan
# link line just to reach an assertion macro.

optics_test_lib = static_library(
  'optics_test',
  'optics_test.c',
  install : false,
)

optics_test_dep = declare_dependency(
  link_with           : optics_test_lib,
  include_directories : include_directories('.'),
)

gfx_test_lib = static_library(
  'gfx_test',
  gfx_vulkan ? 'gfx_test.c' : 'native_test.c',
  dependencies : [gfx_dep, m_dep],
  install      : false,
)

gfx_test_dep = declare_dependency(
  link_with           : gfx_test_lib,
  include_directories : include_directories('.'),
  dependencies        : [gfx_dep, m_dep],
)

if opt_ui
  ui_driver_lib = static_library(
    'optics_ui_driver',
    'ui_driver.c',
    dependencies : [optics_dep, m_dep],
    install      : false,
  )

  ui_driver_dep = declare_dependency(
    link_with           : ui_driver_lib,
    include_directories : include_directories('.'),
    dependencies        : [optics_dep, m_dep],
  )
endif
