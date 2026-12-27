ui_test_deps = [ui_dep, m_dep, optics_test_dep]

foreach source : [
  'test_audit_fixes.c',
  'test_context.c',
  'test_devtools.c',
  'test_id.c',
  'test_memo.c',
  'test_motion.c',
  'test_validation.c',
  'test_zero_alloc.c',

  'a11y/test_a11y.c',
  'a11y/test_a11y_activate.c',
  'a11y/test_announce.c',
  'a11y/test_reduced_motion.c',

  'input/test_clipboard.c',
  'input/test_dnd.c',
  'input/test_feedback.c',
  'input/test_input.c',
  'input/test_input_extended.c',

  'layout/test_layout.c',
  'layout/test_place.c',
  'layout/test_place_bands.c',
  'layout/test_place_occlusion.c',
  'layout/test_scroll_hit_clip.c',

  'patterns/test_badge.c',
  'patterns/test_combobox.c',
  'patterns/test_datagrid.c',
  'patterns/test_menu.c',
  'patterns/test_nav.c',
  'patterns/test_palette.c',
  'patterns/test_progress.c',
  'patterns/test_split_handle.c',
  'patterns/test_tab_strip.c',
  'patterns/test_toast.c',
  'patterns/test_tree_view.c',

  'render/test_clip_scope.c',
  'render/test_compositional_cmds.c',
  'render/test_ghost.c',
  'render/test_icon_info.c',
  'render/test_icon_runtime.c',
  'render/test_opacity.c',
  'render/test_record_replay.c',
  'render/test_render_null.c',
  'render/test_repaint.c',
  'render/test_shadow_render.c',
  'render/test_static_damage.c',
  'render/test_text_containment.c',

  'store/test_reconcile.c',
  'store/test_store.c',
  'store/test_store_spike.c',
  'store/test_stress.c',

  'style/test_font_fallback.c',
  'style/test_skin.c',
  'style/test_skin_userdata.c',

  'widgets/test_button.c',
  'widgets/test_button_centering.c',
  'widgets/test_checkbox.c',
  'widgets/test_disabled.c',
  'widgets/test_label_centering.c',
  'widgets/test_label_justify.c',
  'widgets/test_pressable.c',
  'widgets/test_radio.c',
  'widgets/test_scroll.c',
  'widgets/test_selectable.c',
  'widgets/test_slider.c',
  'widgets/test_textedit.c',
  'widgets/test_tooltip.c',
  'widgets/test_user_widget_kind.c',
  'widgets/test_widgets.c',
]
  name = fs.stem(source)
  exe = executable(name, source,
    dependencies : ui_test_deps,
    include_directories : ui_inc,
  )
  test(name, exe, suite : 'unit')
endforeach

# The edit model has no UI, text or graphics dependencies.
exe = executable('test_textedit_model', 'widgets/test_textedit_model.c',
  '../src/widgets/textedit/model.c',
  dependencies : [optics_test_dep, m_dep],
)
test('textedit_model', exe, suite : 'unit')

# Compile the hidden draw list and style helpers directly.
exe = executable('test_drawlist_hash', 'render/test_drawlist_hash.c',
  '../src/render/drawlist.c',
  dependencies : ui_test_deps,
  include_directories : ui_inc,
)
test('drawlist_hash', exe, suite : 'unit')

foreach name : ['state_style', 'text_scale', 'style_cascade', 'rich_label']
  exe = executable('test_' + name, 'style/test_' + name + '.c', '../src/style/style.c',
    dependencies : ui_test_deps,
    include_directories : ui_inc,
  )
  test(name, exe, suite : 'unit')
endforeach

# The violation case re-execs /proc/self/exe and expects SIGABRT (ADR-0084).
if host_machine.system() == 'linux'
  exe = executable('test_borrow_check', 'test_borrow_check.c', '../src/core/borrow.c',
    dependencies : ui_test_deps,
    include_directories : ui_inc,
    c_args : ['-DOPTICS_UI_DEBUG_BORROWS=1'],
  )
  test('borrow_check', exe, suite : 'unit')
endif

exe = executable('test_icon_mask', 'render/test_icon_mask.c',
  '../src/core/alloc.c', '../src/render/icon_mask.c', '../src/render/icon_registry.c',
  dependencies : ui_test_deps,
  include_directories : [ui_inc, gfx_inc],
  c_args : ['-DOPTICS_UI_STATIC=1'],
)
test('icon_mask', exe, suite : 'unit')

exe = executable('test_icon_mask_render', 'render/test_icon_mask_render.c',
  dependencies : ui_test_deps,
  include_directories : ui_inc,
)
test('icon_mask_render', exe, suite : 'integration')

exe = executable('test_contracts', 'test_contracts.c', dependencies : ui_test_deps)
test('ui_contracts', exe, suite : 'unit')

foreach name, seconds : {'store_fault': 30, 'store_model': 120}
  exe = executable('test_' + name, 'store/test_' + name + '.c', '../src/store/store.c',
    dependencies : ui_test_deps,
  )
  test('ui_' + name, exe, suite : 'unit', timeout : seconds)
endforeach

exe = executable('test_snapshot', 'render/test_snapshot.c', dependencies : ui_test_deps)
test('ui_snapshot', exe, suite : 'integration')

exe = executable('test_ui_gpu_render', 'render/test_ui_gpu_render.c',
  dependencies : [gfx_test_dep, ui_dep],
)
test('ui_gpu_render', exe, suite : 'integration')

exe = executable('test_ui_steady_damage', 'render/test_steady_damage.c',
  dependencies : [ui_dep, optics_test_dep],
)
test('ui_steady_damage', exe, suite : 'e2e')
lifecycle_tests += exe

foreach name : ['interaction_session', 'motion_session']
  exe = executable('test_' + name, 'test_' + name + '.c',
    dependencies : [ui_dep, optics_test_dep],
  )
  test(name, exe, suite : 'e2e')
endforeach

if get_option('fuzz')
  subdir('fuzz')
endif
