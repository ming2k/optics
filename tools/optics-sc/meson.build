# tools/optics-sc — the shader toolchain driver (ADR-0197).
#
# One native C23 executable is the whole toolchain surface: it wraps `slangc`,
# runs `spirv-val`, reflects the result and emits C/Rust artifacts. Written in C
# rather than a script so a downstream project needs exactly one toolchain — the
# C compiler it already uses to link the library (ADR-0197, negative knowledge 1).
#
# It is built for the *build* machine (native : true) because cross builds still
# compile shaders on the host.

optics_sc_inc = include_directories('.')

optics_sc = executable('optics-sc',
  [
    'main.c',
    'json.c',
    'proc.c',
    'contract.c',
    'artifact.c',
    'reflect.c',
    'emit.c',
  ],
  include_directories : optics_sc_inc,
  native              : true,
  install             : true,
  install_dir         : get_option('bindir'),
  # A build tool must not fail the tree on a warning class the libraries accept;
  # the library warning policy (warning_level=3) still applies here.
)

# Any subdir added after this one resolves find_program('optics-sc') to the
# binary we just defined, so `libs/gfx` and the examples call the tool that was
# built from this tree, never a stale system one.
meson.override_find_program('optics-sc', optics_sc)
