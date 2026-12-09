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
  args : [files('../../tools/check_leaks.py'), '--self-test'],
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

# Exercise the consumer through the configured build's pkg-config metadata.
# The same script also runs against the staged install in release CI (ADR-0197).
shader_consumer_compiler = cc.cmd_array()
shader_consumer_sanitizers = ','.join(san_opts)
if shader_consumer_sanitizers != '' and shader_consumer_sanitizers != 'none'
  shader_consumer_compiler += ['-fsanitize=' + shader_consumer_sanitizers]
endif

test(
  'shader_external_consumer',
  find_program('bash'),
  args : [files('../../tests/gfx/integration/test_external_consumer.sh'), '--uninstalled'],
  env : {
    'OPTICS_BUILD_DIR' : meson.project_build_root(),
    'CC' : ' '.join(shader_consumer_compiler),
  },
  workdir : meson.project_build_root(),
  suite : 'tooling',
  timeout : 180,
)

# The driver's refusal paths are contract too: a vec3 push field, an oversized
# block, two colour outputs, an integer vertex input, a stale ABI, and the
# removed validation escape hatch all have to name their reason (ADR-0199).
test(
  'shader_tool_rejects',
  find_program('bash'),
  args : [
    files('../../tests/gfx/integration/test_shader_tool_rejects.sh'),
    find_program('optics-sc', native : true),
    find_program('slangc', required : true),
    find_program('spirv-val', required : true),
    meson.project_source_root() / 'libs/gfx/include/optics/gfx/shaders/optics_gfx_abi.h',
  ],
  workdir : meson.project_build_root(),
  suite : 'tooling',
  timeout : 120,
)

# `--out-rs` is a published artifact, not an untested branch: include the
# generated module the way a build script does and compile it (ADR-0199).
rustc = find_program('rustc', required : false)
if rustc.found()
  test(
    'shader_rust_artifact',
    find_program('bash'),
    args : [
      files('../../tests/gfx/integration/test_rust_shader_artifact.sh'),
      rustc,
      find_program('optics-sc', native : true),
      find_program('slangc', required : true),
      find_program('spirv-val', required : true),
      meson.project_source_root() / 'libs/gfx/include/optics/gfx/shaders/optics_gfx_abi.h',
      meson.project_source_root() / 'tests/gfx/shaders/triangle.frag.slang',
    ],
    workdir : meson.project_build_root(),
    suite : 'tooling',
    timeout : 120,
  )
endif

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
