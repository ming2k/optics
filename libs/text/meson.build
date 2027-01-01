# liboptics_text — HarfBuzz shaping and dynamic glyph atlas runtime (ADR-0016, ADR-0106, ADR-0170).
#
# A separate shared library that links liboptics_gfx and feeds the
# optics_gfx_canvas_draw_glyph_run primitive. It owns FreeType + HarfBuzz +
# Fontconfig + FriBidi, the glyph atlas, BiDi itemisation, and caret/selection
# mapping.

# An Android SDK consumer packages the Optics DSOs. Keep private font
# dependencies inside liboptics_text even when the SDK itself is shared.
font_options = optics_android ? ['default_library=static'] : []
ft_dep = dependency('freetype2', required : true, default_options : font_options)
hb_dep = dependency('harfbuzz', required : true, default_options : font_options)
# Only the library is embedded. The standalone CLI vendors a pre-C23 getopt.
fb_dep = dependency('fribidi', required : true,
  default_options : font_options + ['bin=false', 'docs=false', 'tests=false'])
text_backend_deps = [ft_dep, hb_dep, fb_dep]
# Fault-injection tests inspect the atlas without linking private font libraries.
text_backend_headers = []
foreach dep : text_backend_deps
  text_backend_headers += dep.partial_dependency(compile_args : true, includes : true)
endforeach

text_host_system = host_machine.system()
text_discovery = get_option('text_font_discovery')
if text_discovery == 'none' or (text_discovery == 'auto' and text_host_system == 'wasi')
  text_platform_sources = files('src/txt_platform_font_memory.c')
elif text_host_system == 'linux'
  fc_dep = dependency('fontconfig', required : true)
  text_backend_deps += fc_dep
  text_platform_sources = files('src/txt_platform_font_fontconfig.c')
elif text_host_system == 'android'
  text_backend_deps += declare_dependency(link_args : '-landroid')
  text_platform_sources = files('src/txt_platform_font_android.c')
elif text_host_system == 'windows'
  text_cc = meson.get_compiler('c')
  dwrite_dep = text_cc.find_library('dwrite', required : true)
  uuid_dep = text_cc.find_library('uuid', required : true)
  dxguid_dep = text_cc.find_library('dxguid', required : true)
  text_backend_deps += [dwrite_dep, uuid_dep, dxguid_dep]
  text_platform_sources = files('src/txt_platform_font_directwrite.c')
elif text_host_system == 'darwin'
  apple_dep = dependency('appleframeworks',
                         modules : ['CoreText', 'CoreFoundation'],
                         required : true)
  text_backend_deps += apple_dep
  text_platform_sources = files('src/txt_platform_font_coretext.c')
else
  error('optics-text: no font-discovery backend for host system "@0@"'.format(text_host_system))
endif

text_inc = include_directories('include')

text_sources = files(
  'src/version.c',
  'src/mono_stub.c',
  'src/face.c',
  'src/glyph_cache.c',
  'src/atlas.c',
  'src/itemize.c',
  'src/layout.c',
  'src/uax14.c',
  'src/paragraph.c',
  'src/paragraph_cache.c',
) + text_platform_sources

text_options = {
  'include_directories'   : text_inc,
  'c_args'                : ['-DOPTICS_TEXT_BUILDING=1'],
  'dependencies'          : [gfx_dep, m_dep] + text_backend_deps,
  'link_args'             : optics_android ? ['-Wl,--exclude-libs,ALL'] : [],
  'gnu_symbol_visibility' : 'hidden',
  'soversion'             : optics_soname,
  'version'               : meson.project_version(),
  'install'               : true,
}

# A shared-only target tells pkgconfig.generate that the embedded font
# archives are not SDK requirements. Preserve static dependency metadata
# for consumers building Optics archives.
if optics_android and get_option('default_library') == 'shared'
  text_lib = shared_library('optics_text', text_sources, kwargs : text_options)
else
  text_lib = library('optics_text', text_sources,
    c_static_args : optics_static_args,
    kwargs : text_options,
  )
endif

install_headers('include/optics/text.h', subdir : 'optics')

text_dep = declare_dependency(
  link_with           : text_lib,
  include_directories : text_inc,
  dependencies        : [gfx_dep],
)

pkg.generate(
  libraries    : text_lib,
  name         : 'optics-text',
  filebase     : 'optics-text',
  description  : 'Text shaping, layout and glyph rendering for Optics',
  version      : meson.project_version(),
  requires     : ['optics-gfx' + optics_pkg_version],
)
