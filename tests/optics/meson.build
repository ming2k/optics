# Umbrella façade, version lockstep, and essential tree-level lint checks.
py = import('python').find_installation('python3')

# One versioning scheme across every library and the umbrella facade. The
# runtime accessors are exercised here; the tree-level script below also checks
# Meson and the Cargo workspace, which a C binary cannot see.
version_parts = meson.project_version().split('.')
version_args = [
  '-DOPTICS_PROJECT_VERSION_MAJOR=' + version_parts[0],
  '-DOPTICS_PROJECT_VERSION_MINOR=' + version_parts[1],
  '-DOPTICS_PROJECT_VERSION_PATCH=' + version_parts[2],
]
test_version_lockstep = executable('test_version_lockstep',
  'test_version_lockstep.c',
  dependencies : [optics_dep, optics_test_dep],
  c_args : version_args,
)
test('version_lockstep', test_version_lockstep, suite : 'integration')

# Wayland listener slot contract (ADR-0145): libwayland aborts if any
# dispatched event hits a NULL slot, and C compilers do not warn on omitted
# fields in designated initializers.
test(
  'wayland_listeners',
  py,
  args : [files('../../tools/check_listeners.py')],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 30,
)

# Version lockstep across Meson, the C headers, the umbrella header, and the
# Cargo workspace.
test(
  'version_lockstep_tree',
  py,
  args : [files('../../tools/check_versions.py')],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 30,
)

# Shared libraries never write to stdout; gfx never references branded OS
# surface materials. `--self-test` pins the matchers against every spelling
# the boundary claims to reject, so the gate cannot silently become a
# declaration without teeth (ADR-0183).
test(
  'library_purity',
  py,
  args : [files('../../tools/check_library_purity.py')],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 30,
)

test(
  'library_purity_selftest',
  py,
  args : [files('../../tools/check_library_purity.py'), '--self-test'],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 30,
)

# Verify docs/reference/symbols.md stays in sync with public headers.
test(
  'symbol_reference',
  py,
  args : [files('../../tools/gen_symbols.py'), '--check'],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 30,
)

# Umbrella Facade and Integrated Dependencies (ADR-0160). The facade test
# exercises ui/window through the umbrella, so it is meaningless when
# the selected distribution omits ui.
if opt_ui
  test_optics_facade_bin = executable(
    'test_optics_facade',
    files('test_optics_facade.c'),
    dependencies : [optics_dep, optics_test_dep],
  )

  test(
    'optics_facade',
    test_optics_facade_bin,
    suite : 'integration',
  )
endif

# C++23 strict consumer gate: proves the umbrella header and inline helpers
# compile cleanly under C++23 with -Wall -Wextra -Werror and link via extern "C".
if add_languages('cpp', required : false, native : false)
  cpp = meson.get_compiler('cpp')
  if cpp.has_argument('-std=c++23')
    test_optics_cpp23_bin = executable(
      'test_optics_cpp23',
      files('test_optics_cpp23.cpp'),
      dependencies : [optics_dep],
      override_options : ['cpp_std=c++23', 'warning_level=0'],
      cpp_args : ['-Wall', '-Wextra', '-Werror'],
    )
    test(
      'optics_cpp23',
      test_optics_cpp23_bin,
      suite : 'integration',
    )
  endif
endif
