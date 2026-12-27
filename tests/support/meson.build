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
  dependencies        : [gfx_dep, m_dep, optics_test_dep],
)

if get_option('fuzz')
  # Check the link, including the runtime that provides main().
  libfuzzer_enabled = cc.get_id() == 'clang' and cc.links('''
#include <stddef.h>
#include <stdint.h>
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t s) { (void)d; (void)s; return 0; }
''', args : '-fsanitize=fuzzer', name : 'libFuzzer runtime')
  if libfuzzer_enabled
    fuzz_dep = declare_dependency(
      compile_args : '-fsanitize=fuzzer-no-link',
      link_args : '-fsanitize=fuzzer',
    )
  else
    fuzz_dep = declare_dependency(sources : files('fuzz_main.c'))
  endif
endif
