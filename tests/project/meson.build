# Build-dependent checks use this configuration's introspection data.
build_dir = meson.project_build_root()
test('version_lockstep_tree', py,
  args : ['-B', files('test_workspace.py'), meson.project_version()],
  depends : version_tests,
  suite : 'lint',
)
test('header_install_plan', py,
  args : ['-B', files('test_install_plan.py'), build_dir],
  suite : 'lint',
)
# The lifecycle tests and both forms of observe.c must exist even on a
# fresh build when only lint was requested.
observe_targets = [gfx_lib]
if get_option('default_library') == 'both'
  observe_targets += gfx_lib.get_static_lib()
endif
test('leak_coverage', py,
  depends : lifecycle_tests + observe_targets,
  args : ['-B', files('test_leaks.py'), build_dir] + lifecycle_unbuilt,
  suite : 'lint', timeout : 60,
)

purity = files('../../tools/check_library_purity.py')
test('library_purity', py, args : ['-B', purity], suite : 'lint')
test('library_purity_selftest', py, args : ['-B', purity, '--self-test'], suite : 'lint')
test('adrs', py, args : ['-B', files('../../tools/check_adrs.py')], suite : 'lint')
test('adrs_selftest', py, args : ['-B', files('test_adrs.py')], suite : 'tooling')
doc_links = files('test_doc_links.py')
test('doc_links', py, args : ['-B', doc_links, 'RepositoryLinks'], suite : 'lint')
test('doc_links_selftest', py, args : ['-B', doc_links, 'LinkChecker'], suite : 'tooling')

test('symbol_reference', py, args : ['-B', files('../../tools/gen_symbols.py'), '--check'], suite : 'lint')
test('c_source_selftest', py, args : ['-B', files('test_c_source.py')], suite : 'tooling')
test('android_tooling', py,
  args : ['-B', '-m', 'unittest', 'discover', '-s', meson.project_source_root() / 'tools/android'],
  suite : 'tooling', timeout : 60,
)
