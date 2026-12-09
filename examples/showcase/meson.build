# examples/showcase — flagship Optics desktop applications (ADR-0171).

if opt_ui
  executable('widget_gallery',
    'widget_gallery/main.c',
    'widget_gallery/page_typography.c',
    'widget_gallery/page_controls.c',
    'widget_gallery/page_layout_data.c',
    'widget_gallery/page_overlays_dnd.c',
    'widget_gallery/page_motion.c',
    dependencies : [app_dep, window_dep, ui_dep, m_dep],
    install      : false,
  )

  executable('default_theme',
    'default_theme/main.c',
    dependencies : [app_dep, window_dep, ui_dep, m_dep],
    install      : false,
  )
endif
