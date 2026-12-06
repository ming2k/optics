# tests/gfx — gfx-specific shader products and suite forwarding.
#
# Assertions and Vulkan fixtures live in tests/support. This file owns only
# what is specific to gfx tests: the SPIR-V custom targets the tests embed.
# The suite directories (unit/, integration/, bench/, fuzz/) consume
# optics_gfx_test_support_dep from this scope.
gfx_test_inc = include_directories('.')
# --- shared shader artifacts (used by integration tests) ---

# Shaders are compiled by `optics-sc`, never by a hand-written slangc command
# line (ADR-0197). The tool owns the flags, validates the module with spirv-val
# and writes a sidecar the `check` tests below re-validate against the installed
# contract.
optics_sc = find_program('optics-sc', native : true)
slangc = find_program('slangc', required : true)
spirv_val = find_program('spirv-val', required : true)
gfx_contract = meson.project_source_root() / 'libs/gfx/include/optics/gfx/shaders/optics_gfx_abi.h'

# The single source of truth for the SDF field and its derivative: the same
# header the shipped materials include. Declared as a dependency of every
# target that compiles it, so editing it invalidates the SPIR-V rather than
# leaving a stale byproduct (the ccache trap ADR-0118 records).
gfx_sdf_slang = files(meson.project_source_root() / 'libs/gfx/include/optics/gfx/shaders/optics_gfx_sdf.slang')
gfx_sdf_inc = '-I' + meson.project_source_root() / 'libs/gfx/include/optics/gfx/shaders'

# libdl for the fault-injection test's dlsym(RTLD_NEXT); on glibc >= 2.34
# this resolves to libc, which is fine.
dl_dep = cc.find_library('dl', required : false)

# [output stem, source stem, stage]
test_shaders = [
  ['triangle.vert', 'shaders/triangle.vert', 'vertex'],
  ['triangle.frag', 'shaders/triangle.frag', 'fragment'],
  ['triangle_attr.vert', 'shaders/triangle_attr.vert', 'vertex'],
  ['triangle_attr4.vert', 'shaders/triangle_attr4.vert', 'vertex'],
  ['fill_pattern.comp', 'shaders/fill_pattern.comp', 'compute'],
]

test_shader_spv = []
foreach s : test_shaders
  # Each fixture gets the same treatment as a library shader: optics-sc
  # compiles it, validates it, reflects it, and emits the header the test
  # includes instead of writing `#embed` by hand (ADR-0197).
  spv = custom_target('test_@0@_shader'.format(s[0].underscorify()),
    input        : s[1] + '.slang',
    output       : [s[0] + '.spv', s[0] + '.shader.h', s[0] + '.shader.json'],
    depend_files : gfx_contract,
    command      : [optics_sc, 'build',
                    '--slangc', slangc, '--spirv-val', spirv_val,
                    '--source', '@INPUT@', '--stage', s[2], '--entry', 'main',
                    '--contract', gfx_contract,
                    '--out-spv', '@OUTPUT0@', '--out-c', '@OUTPUT1@',
                    '--out-json', '@OUTPUT2@'],
  )
  test_shader_spv += spv
  # The artifact is re-checked against the *installed* contract, so a shader
  # compiled against an older ABI, or a push block that outgrew the budget,
  # fails here rather than at pipeline creation (ADR-0197).
  test('shader_artifact_' + s[0].underscorify(), optics_sc,
    args    : ['check',
               '--contract', gfx_contract,
               '--spirv-val', spirv_val,
               '--spv', spv[0], '--json', spv[2]],
    # Not a layer: this asserts a build-tool contract, not library behaviour
    # (docs/dev/testing.md — tree-level contract scans are `lint`/`tooling`).
    suite   : 'tooling',
  )
endforeach

triangle_vert_spv = test_shader_spv[0]
triangle_frag_spv = test_shader_spv[1]
triangle_attr_vert_spv = test_shader_spv[2]
triangle_attr4_vert_spv = test_shader_spv[3]
fill_pattern_spv = test_shader_spv[4]

# The `shader_window` starter's own shader pair (ADR-0200), compiled here so the
# integration suite can assert its pixels even when examples are disabled
# (-Dexamples=false). Same sources, same tool, same flags as the example's own
# target: the artifact the test exercises is byte-for-byte the one it ships.
#
# The fragment stage owns the push block (`optics-sc` emits the struct and its
# offset assertions); the vertex stage only mirrors the extent, so it is compiled
# with `--no-push-struct` and contributes `_PUSH_BYTES` alone.
sw_shader_spv = []
foreach s : [['shader_window.vert', 'vertex', ['--no-push-struct']],
             ['shader_window.frag', 'fragment', []]]
  sw_shader_spv += custom_target('test_@0@_shader'.format(s[0].underscorify()),
    input        : meson.project_source_root() / 'examples/getting_started/shaders' / (s[0] + '.slang'),
    output       : [s[0] + '.spv', s[0] + '.shader.h'],
    depend_files : gfx_contract,
    command      : [optics_sc, 'build',
                    '--slangc', slangc, '--spirv-val', spirv_val,
                    '--source', '@INPUT@', '--stage', s[1], '--entry', 'main',
                    '--contract', gfx_contract,
                    '--out-spv', '@OUTPUT0@', '--out-c', '@OUTPUT1@'] + s[2],
  )
endforeach

# Every generated artifact header embeds its own .spv, so no --embed-dir is
# needed anywhere (ADR-0197). What a test needs instead is the *include* path of
# each build directory whose header it includes: this one (shared fixtures),
# integration/ (per-test shaders), and libs/gfx (the shipped tile-raster kernel
# exercised directly).
tests_shader_inc = include_directories(
  '.',
  'integration',
  '../../libs/gfx',
)

# Every consumer of the helpers (unit + integration suites) carries an
# order-only dependency on the shared shader artifacts, so a test that includes
# one never compiles before it exists.
#
# Assertions come from optics_test_dep; Vulkan fixtures from gfx_test_dep.
# Keeping the two dependencies separate is what lets a CPU-only test link
# without Vulkan.
optics_gfx_test_support_dep = declare_dependency(
  sources             : [triangle_vert_spv, triangle_frag_spv,
                         triangle_attr_vert_spv, triangle_attr4_vert_spv,
                         fill_pattern_spv] + sw_shader_spv,
  include_directories : [gfx_test_inc, tests_shader_inc],
  dependencies        : [gfx_test_dep, optics_test_dep],
)

# CPU-only unit tests use this dependency. It deliberately does not link the
# Vulkan fixture library or add the shader-header targets: a unit test that
# needs either belongs in integration.
optics_gfx_unit_support_dep = declare_dependency(
  dependencies : [gfx_dep, m_dep, optics_test_dep],
)

# Coverage acceptance harness (ADR-0119 S0): the independent ground truth every
# coverage backend is measured against. Deliberately NOT part of liboptics_gfx — a
# backend must not be able to validate itself against its own algorithm.
coverage_harness_lib = static_library('coverage_harness',
  'coverage_harness.c',
  dependencies : [gfx_dep, m_dep],
  install      : false,
)
coverage_harness_dep = declare_dependency(
  link_with           : [coverage_harness_lib],
  sources             : ['coverage_harness.h'],
  include_directories : gfx_test_inc,
  dependencies        : [optics_gfx_unit_support_dep],
)

# --- sub-suites ---
subdir('unit')
subdir('integration')
if get_option('fuzz')
  subdir('fuzz')
endif

subdir('bench')
