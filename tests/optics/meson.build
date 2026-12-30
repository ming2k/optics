# The compiler checks the C header versions. Runtime accessors are also
# exercised for each enabled link mode.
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
version_tests = []
foreach name, dep : version_deps
  is_static = name == 'version_lockstep_static' or get_option('default_library') == 'static'
  version_test = executable('test_' + name,
    'test_version_lockstep.c',
    dependencies : [dep, optics_test_dep],
    c_args : version_args + (is_static ? optics_static_args : []),
  )
  test(name, version_test, suite : 'integration')
  version_tests += version_test
endforeach

if add_languages('cpp', required : false, native : false)
  cpp = meson.get_compiler('cpp')
  if cpp.has_argument('-std=c++23')
    exe = executable('test_optics_cpp23', 'test_optics_cpp23.cpp',
      dependencies : optics_dep,
      override_options : ['cpp_std=c++23', 'warning_level=0'],
      cpp_args : ['-Wall', '-Wextra', '-Wundef', '-Werror'],
    )
    test('optics_cpp23', exe, suite : 'integration')
  endif
endif
