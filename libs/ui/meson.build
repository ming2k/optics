# liboptics_ui depends on liboptics_gfx (rendering) and liboptics_text (shaping) — both
# are siblings in this monorepo (ADR-0023). The gfx_dep / text_dep
# variables are declared by libs/gfx/meson.build when it is subdir()'d
# earlier from the root meson.build.

ui_inc = include_directories('include')

ui_sources = files(
  'src/core/alloc.c',
  'src/core/context.c',
  'src/core/frame.c',
  'src/core/id.c',
  'src/core/borrow.c',
  'src/core/memo.c',
  'src/store/store.c',
  'src/store/node.c',
  'src/layout/tree.c',
  'src/layout/solve.c',
  'src/layout/flex.c',
  'src/layout/grid.c',
  'src/input/input.c',
  'src/input/focus.c',
  'src/input/feedback.c',
  'src/input/clipboard.c',
  'src/input/dnd.c',
  'src/render/drawlist.c',
  'src/render/damage.c',
  'src/render/commands.c',
  'src/render/replay.c',
  'src/render/snapshot.c',
  'src/render/ghost.c',
  'src/render/icon_mask.c',
  'src/render/icon_registry.c',
  'src/style/style.c',
  'src/skin/skin.c',
  'src/skin/button.c',
  'src/skin/selectable.c',
  'src/skin/checkbox.c',
  'src/skin/slider.c',
  'src/skin/label.c',
  'src/skin/separator.c',
  'src/skin/icon.c',
  'src/skin/image.c',
  'src/skin/textedit.c',
  'src/skin/scrollbar.c',
  'src/widgets/button.c',
  'src/widgets/selectable.c',
  'src/widgets/label.c',
  'src/widgets/checkbox.c',
  'src/widgets/slider.c',
  'src/widgets/textedit/widget.c',
  'src/widgets/textedit/model.c',
  'src/widgets/textedit/input.c',
  'src/widgets/textedit/view.c',
  'src/widgets/scroll.c',
  'src/widgets/separator.c',
  'src/widgets/icon.c',
  'src/widgets/image.c',
  'src/widgets/viewport.c',
  'src/patterns/segmented.c',
  'src/patterns/virtual.c',
  'src/patterns/tab_strip.c',
  'src/patterns/split_pane.c',
  'src/patterns/datagrid.c',
  'src/patterns/tree_view.c',
  'src/patterns/menu.c',
  'src/patterns/nav.c',
  'src/patterns/combobox.c',
  'src/patterns/toast.c',
  'src/patterns/palette.c',
  'src/patterns/progress.c',
  'src/patterns/badge.c',
  'src/a11y/semantics.c',
  'src/a11y/announce.c',
  'src/place/place.c',
  'src/theme/theme.c',
  'src/text/seam.c',
)

if opt_devtools
  ui_sources += files(
    'src/devtools/devtools.c',
    'src/devtools/elements.c',
    'src/devtools/metrics.c',
    'src/devtools/input.c',
    'src/devtools/overlay.c',
  )
endif

ui_lib = library('optics_ui',
  ui_sources,
  include_directories   : ui_inc,
  # OPTICS_UI_DEBUG_BORROWS (ADR-0084): the borrowed-string registry is always
  # on in the shipped library — its cost is one bounded array walk per
  # label (nanoseconds) and its abort-on-violation catches the single
  # most common ui misuse (stack temporaries) in debug AND release
  # alike. Builds that must not abort can define OPTICS_UI_NO_BORROW_CHECK.
  c_static_args         : optics_static_args,
  c_args                : ['-DOPTICS_UI_BUILDING=1', '-DOPTICS_UI_DEBUG_BORROWS=1'],
  dependencies          : [gfx_dep, text_dep, m_dep],
  gnu_symbol_visibility : 'hidden',
  soversion             : optics_soname,
  version               : meson.project_version(),
  install               : true,
)

install_headers('include/optics/ui.h', subdir : 'optics')
install_headers(
  'include/optics/ui/patterns.h',
  'include/optics/ui/icon.h',
  'include/optics/ui/motion.h',
  'include/optics/ui/export.h',
  'include/optics/ui/devtools.h',
  subdir : 'optics/ui',
)

ui_dep = declare_dependency(
  link_with           : ui_lib,
  include_directories : ui_inc,
  dependencies        : [gfx_dep, text_dep, m_dep],
  compile_args        : [devtools_cflag],
)

pkg.generate(
  libraries    : [ui_lib, m_dep],
  name         : 'optics-ui',
  filebase     : 'optics-ui',
  description  : 'Immediate-mode UI over a retained core, built on gfx',
  version      : meson.project_version(),
  requires     : ['optics-gfx' + optics_pkg_version, 'optics-text' + optics_pkg_version],
  extra_cflags : [devtools_cflag],
)

