project('optics', ['c'],
  version : '0.0.128',
  license : 'MIT',
  meson_version : '>=1.8.0',
  default_options : [
    'c_std=c23',
    'warning_level=3',
    'default_library=both',
    'b_ndebug=if-release',
  ],
)

optics_wasi = host_machine.system() == 'wasi'
if optics_wasi
  if host_machine.cpu_family() != 'wasm32' or get_option('default_library') != 'static'
    error('WASI requires wasm32 and -Ddefault_library=static (see tools/wasm/wasip1.ini)')
  endif
  if get_option('examples') or get_option('tests') or get_option('fuzz') or get_option('tracy')
    error('WASI builds only optics-gfx. Build the desktop tools and tests separately.')
  endif
elif get_option('webgpu')
  error('-Dwebgpu=true requires a WASI target')
endif

cc = meson.get_compiler('c')
m_dep = cc.find_library('m', required : false)

# Desktop shaders are baked into the libraries with C23 #embed. There is no generated
# header fallback. Reject a toolchain without it here, with a message, instead
# of at the first shader translation unit (GCC >= 15, Clang >= 19).
if not cc.compiles('''
#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 202311L || !defined(__has_embed)
#error "C23 with #embed required"
#endif
''', args : '-std=c23', name : 'C23 #embed')
  error('Optics needs a C23 compiler with #embed (GCC >= 15 or Clang >= 19); ' + cc.get_id() + ' ' + cc.version() + ' lacks it.')
endif
pkg = import('pkgconfig')

# Keep --embed-dir relative to the build root. Ninja must see the same
# path in compiler depfiles and shader outputs to rebuild C consumers in
# the same invocation that regenerates a shader.
fs = import('fs')
if optics_wasi
  # Keep diagnostics stable across installations and independent of the
  # scratch directory depth used by tools/wasm/build.sh.
  source_path = fs.relative_to(meson.project_source_root(), meson.global_build_root())
  add_project_arguments('-ffile-prefix-map=' + source_path + '=.', language : 'c')
endif

# Soname policy shared by every library in this tree (see
# docs/reference/api.md).
#
# Pre-1.0 there is no ABI promise: this tree has repeatedly appended fields to
# tagged descriptor structs and changed behavior in *patch* releases
# (`0.0.74 -> 0.0.75` added the Canvas damage scope). A SONAME of
# `major.minor` collapses every `0.0.x` release onto `liboptics_gfx.so.0.0`, so a
# binary built against one release silently loads another and reads a struct
# whose layout it does not share. The pre-1.0 compatibility boundary is
# therefore the full version string. From 1.0 on it is `major.minor`, while the
# real-name suffix continues to carry the full X.Y.Z.
optics_version_parts = meson.project_version().split('.')
if optics_version_parts[0].to_int() == 0
  optics_soname = meson.project_version()
else
  optics_soname = '@0@.@1@'.format(optics_version_parts[0], optics_version_parts[1])
endif

# _GNU_SOURCE is a glibc feature-test macro; defining it on Windows /
# macOS toolchains is at best meaningless and at worst an error.
if host_machine.system() == 'linux'
  add_project_arguments('-D_GNU_SOURCE', language : 'c')
endif

# Metal 4 command submission requires the macOS 26 SDK and runtime.
optics_macos_min = '26.0'
if host_machine.system() == 'darwin'
  add_languages('objc', native : false, required : true)
  foreach lang : ['c', 'objc']
    add_project_arguments('-mmacosx-version-min=' + optics_macos_min, language : lang)
    add_project_link_arguments('-mmacosx-version-min=' + optics_macos_min, language : lang)
  endforeach
  add_project_arguments('-Werror=unguarded-availability-new', language : 'objc')
endif
add_project_arguments(
  cc.get_supported_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers'),
  language : 'c',
)

opt_tracy = get_option('tracy')
if opt_tracy
  add_languages('cpp', required : true, native : false)
  tracy_dep = dependency('tracy', fallback : ['tracy', 'tracy_dep'], required : true)
  add_project_arguments('-DOPTICS_PROFILER_TRACY=1', language : 'c')
else
  tracy_dep = declare_dependency()
endif

# Runtime DevTools compile-time gate (ADR-0195).
# auto = enabled when debug is true, compiled out in release builds.
opt_devtools = get_option('devtools').enable_auto_if(get_option('debug')).enabled()
devtools_cflag = '-DOPTICS_DEVTOOLS_ENABLED=' + (opt_devtools ? '1' : '0')
add_project_arguments(devtools_cflag, language : 'c')

# Component packages and the umbrella must agree on the exact ABI.
optics_pkg_version = ' = ' + meson.project_version()

# Windows archives and their consumers must reference symbols directly.
optics_static_args = []
if host_machine.system() == 'windows'
  foreach mod : ['GFX', 'WINDOW', 'TEXT', 'UI', 'APP']
    optics_static_args += '-DOPTICS_' + mod + '_STATIC=1'
  endforeach
endif

subdir('libs/gfx')

# The embedding application owns the browser event loop and scheduling.
# Do not advertise the desktop umbrella or probe its platform dependencies.
if optics_wasi
  subdir_done()
endif

subdir('libs/window')

# Text, UI and app ship together. Disabled libraries have no dependency object.
opt_text = get_option('text')
opt_ui = opt_text
if opt_text
  subdir('libs/text')
  subdir('libs/ui')
  subdir('libs/app')
endif

# ====================================================================
# Optics Umbrella Facade & Dependencies (ADR-0160)
# ====================================================================
optics_inc = include_directories('include')

optics_deps = [gfx_dep, window_dep]
optics_requires = ['optics-gfx' + optics_pkg_version, 'optics-window' + optics_pkg_version]
optics_compile_args = []

if opt_text
  optics_deps += [text_dep, ui_dep, app_dep]
  optics_requires += [
    'optics-text' + optics_pkg_version,
    'optics-ui' + optics_pkg_version,
    'optics-app' + optics_pkg_version,
  ]
  optics_compile_args = ['-DOPTICS_HAVE_TEXT=1', '-DOPTICS_HAVE_UI=1', '-DOPTICS_HAVE_APP=1']
endif

install_headers('include/optics/optics.h', subdir : 'optics')

optics_dep = declare_dependency(
  include_directories : optics_inc,
  dependencies        : optics_deps,
  compile_args        : optics_compile_args,
)

pkg.generate(
  libraries    : optics_dep,
  name         : 'optics',
  filebase     : 'optics',
  description  : 'High-performance C23 graphics and UI stack (umbrella facade)',
  version      : meson.project_version(),
  requires     : optics_requires,
  extra_cflags : optics_compile_args,
)

if get_option('examples')
  subdir('examples/getting_started')
  subdir('examples/showcase')
  subdir('tools/probes')
endif

if get_option('fuzz')
  # Single point of truth for libFuzzer availability. The engine needs
  # its runtime linked; the -fsanitize=fuzzer compile flag alone is not
  # enough (a binary that links without -fsanitize=fuzzer aborts at
  # startup). Both mainline clang and Apple clang provide the runtime;
  # GCC does not (its -fsanitize=fuzzer is not implemented).
  #
  # The probe is what the fuzz executables actually are: a complete program
  # with main() (libFuzzer's driver ships one) that references
  # LLVMFuzzerTestOneInput, linked with -fsanitize=fuzzer. cc.links() builds
  # it inside meson's private scratch directory.
  libfuzzer_c_args = []
  libfuzzer_link_args = []
  libfuzzer_enabled = false
  if cc.get_id() == 'clang'
    probe_ok = cc.links('''
#include <stddef.h>
#include <stdint.h>
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t s);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t s) { (void)d; (void)s; return 0; }
''', args : '-fsanitize=fuzzer', name : 'libFuzzer runtime')
    if probe_ok
      libfuzzer_enabled = true
      libfuzzer_c_args = ['-fsanitize=fuzzer-no-link']
      libfuzzer_link_args = ['-fsanitize=fuzzer']
    endif
  endif
  if libfuzzer_enabled
    message('libFuzzer runtime: OK — fuzz executables link the engine')
  else
    message('libFuzzer unavailable (needs clang with its fuzzer runtime) — standalone harnesses')
  endif
endif

# Default test setup contract (FIRST + Silent):
# `meson test -C build` runs only the fast, headless correctness layers and
# tree gates (unit, integration, e2e, lint, tooling). Slow benchmarks, fuzz
# harnesses, and real-window compositor conformance tests are excluded by
# default and run only when explicitly requested via `--suite <name>`.
# When any sanitizer is enabled, the same exclusions are combined with the
# sanitizer environment (LSan suppressions, abort-on-error, 4x timeout).
default_excluded_suites = ['bench', 'fuzz', 'conformance']

san_opts = get_option('b_sanitize')
if san_opts != 'none' and san_opts != ''
  san_env = environment()

  if 'address' in san_opts or 'leak' in san_opts
    san_env.append('LSAN_OPTIONS', 'suppressions=' + meson.project_source_root() / 'tools' / 'config' / 'lsan.supp', 'exitcode=23', separator : ':')
  endif

  if 'address' in san_opts
    san_env.append('ASAN_OPTIONS', 'abort_on_error=1:halt_on_error=1', separator : ':')
    if host_machine.system() == 'linux'
      san_env.append('ASAN_OPTIONS', 'detect_leaks=1', separator : ':')
    endif
  endif

  if 'undefined' in san_opts
    san_env.append('UBSAN_OPTIONS', 'print_stacktrace=1:halt_on_error=1', separator : ':')
  endif

  if 'thread' in san_opts
    san_env.prepend('TSAN_OPTIONS', 'abort_on_error=1:halt_on_error=1', separator : ':')
  endif

  if 'memory' in san_opts
    san_env.prepend('MSAN_OPTIONS', 'abort_on_error=1:halt_on_error=1', separator : ':')
  endif

  add_test_setup(
    'sanitizer',
    env : san_env,
    exclude_suites : default_excluded_suites,
    timeout_multiplier : 4,
    is_default : true,
  )
else
  add_test_setup(
    'default',
    exclude_suites : default_excluded_suites,
    is_default : true,
  )
endif

if get_option('tests')
  # One orchestrator owns the test topology and the shared support layer.
  subdir('tests')
endif

if get_option('bundle_shaders')
  meson.add_dist_script(import('python').find_installation(), files('libs/gfx/shaders.py'),
                        'dist', meson.project_version())
endif
