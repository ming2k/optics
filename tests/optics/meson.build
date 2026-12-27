# Umbrella façade, version lockstep, and essential tree-level lint checks.
py = import('python').find_installation('python3')

# One versioning scheme across every library and the umbrella facade. The
# runtime accessors are exercised here; the tree-level script below also checks
# Meson and the Cargo workspace, which a C binary cannot see.
version_args = [
  '-DOPTICS_PROJECT_VERSION_MAJOR=' + optics_version_parts[0],
  '-DOPTICS_PROJECT_VERSION_MINOR=' + optics_version_parts[1],
  '-DOPTICS_PROJECT_VERSION_PATCH=' + optics_version_parts[2],
]
# A shared test alone leaves stale archives in incremental 'both' builds.
if get_option('default_library') == 'both'
  version_deps = {
    'version_lockstep': optics_dep.as_shared(recursive : true),
    'version_lockstep_static': optics_dep.as_static(recursive : true),
  }
else
  version_deps = {'version_lockstep': optics_dep}
endif
foreach name, dep : version_deps
  is_static = name == 'version_lockstep_static' or get_option('default_library') == 'static'
  version_test = executable('test_' + name,
    'test_version_lockstep.c',
    dependencies : [dep, optics_test_dep],
    c_args : version_args + (is_static ? optics_static_args : []),
  )
  test(name, version_test, suite : 'integration')
endforeach

# Wayland listener slot contract (ADR-0145): libwayland aborts if any
# dispatched event hits a NULL slot, and C compilers do not warn on omitted
# fields in designated initializers.
if window_backend == 'wayland'
  test(
    'wayland_listeners',
    py,
    args : [files('../../tools/check_listeners.py')],
    workdir : meson.project_source_root(),
    suite : 'lint',
    timeout : 30,
  )
endif

# Version lockstep across Meson, the C headers, the umbrella header, and the
# Cargo workspace.
test(
  'version_lockstep_tree',
  py,
  args : [files('../../tools/check_versions.py'), '--build-dir', meson.project_build_root()],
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

test('header_install_plan', py,
  args : ['-B', files('test_install_plan.py'), meson.project_build_root()],
  suite : 'lint',
)
test('c_source_selftest', py,
  args : ['-B', files('test_c_source.py')],
  suite : 'tooling',
)

# ADR-0130: no public resource kind ships without a drain assertion. The gate
# derives its inventory from the headers, so a new `optics_*_create` fails the
# build until someone declares where its release is exercised, and its
# capability check reads the *build* to prove a debug-only capability did not
# ship in a release configuration.
test(
  'leak_coverage',
  py,
  args : [files('../../tools/check_leaks.py'), '--build-dir', meson.project_build_root()],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 60,
)
test(
  'leak_coverage_selftest',
  py,
  args : ['-B', files('test_leaks.py')],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 30,
)

# Every VkPipeline / VkPipelineLayout gfx owns must cross the accounting
# chokepoint, or a leak and an inline destroy are both invisible (ADR-0197 §6c).
# The pair of tests asserts both the tree and the gate itself.
test(
  'gpu_object_ledger',
  py,
  args : [files('../../tools/check_gpu_object_ledger.py')],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 30,
)
test(
  'gpu_object_ledger_selftest',
  py,
  args : [files('../../tools/check_gpu_object_ledger.py'), '--self-test'],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 30,
)

# The CPU canvas backend is the rendering oracle; every fragment pipeline must be
# witnessed by a parity scene or exempted with a live reference, so "the oracle
# checks the GPU" cannot quietly stop being true (ADR-0197).
test(
  'canvas_pipeline_parity',
  py,
  args : [files('../../tools/check_canvas_parity.py')],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 30,
)

test('wayland_listener_contract', py,
  args : ['-B', files('test_wayland_listeners.py')],
  suite : 'tooling',
)

test('shader_target_selection', py,
  args : ['-B', files('test_shader_targets.py')],
  suite : 'tooling',
)

# Check the tree independently of the isolated regression fixtures.
foreach topic : ['adrs', 'doc_links']
  test(topic, py,
    args : [files('../../tools/check_' + topic + '.py')],
    suite : 'lint',
  )
  test(topic + '_selftest', py,
    args : ['-B', files('test_' + topic + '.py')],
    suite : 'tooling',
  )
endforeach

# Use the target machine even when Python runs on a different build OS.
# Cross-target portability checks are opt-in (tools/check_shader_targets.py --target all).
test(
  'shader_native',
  py,
  args : [files('../../tools/check_shader_targets.py'), '--system', host_machine.system()],
  workdir : meson.project_source_root(),
  suite : 'lint',
  timeout : 60,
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
      cpp_args : ['-Wall', '-Wextra', '-Wundef', '-Werror'],
    )
    test(
      'optics_cpp23',
      test_optics_cpp23_bin,
      suite : 'integration',
    )
  endif
endif
