test_format = executable('test_format', 'test_format.c',
  dependencies : [gfx_dep, vulkan_dep, m_dep, optics_test_dep],
)
test('format', test_format, suite : 'unit')

test_wsi = executable('test_wsi', 'test_wsi.c',
  dependencies : [gfx_dep, vulkan_dep, optics_test_dep],
)
test('wsi', test_wsi, suite : 'unit')

# Compile against Vulkan headers and deterministic stubs without the loader.
vk_unit_includes = [
  include_directories('../../include'),
  include_directories('../../src/vulkan'),
]
vk_unit_deps = [
  vulkan_dep.partial_dependency(compile_args : true, includes : true),
  threads_dep,
  optics_test_dep,
]
foreach dma : [true, false]
  selection_name = dma ? 'vulkan_selection' : 'vulkan_selection_no_dmabuf'
  test_vulkan_selection = executable('test_' + selection_name,
    'test_vulkan_selection.c', '../../src/vulkan/selection.c',
    '../../src/core/log.c',
    c_args : dma ? ['-DOPTICS_GFX_HAVE_DMABUF=1'] : [],
    objects : gfx_result_object,
    include_directories : vk_unit_includes,
    dependencies : vk_unit_deps,
  )
  test(selection_name, test_vulkan_selection, suite : 'unit')
endforeach

test_dmabuf_unwind = executable('test_dmabuf_unwind',
  'test_dmabuf_unwind.c', '../../src/vulkan/dmabuf.c',
  objects : gfx_result_object,
  include_directories : vk_unit_includes,
  dependencies : vk_unit_deps,
)
test('dmabuf_unwind', test_dmabuf_unwind, suite : 'unit')

# Vulkan tests inherit the shared shaders from optics_gfx_test_support_dep.
# A missing device or driver reports a Meson skip (exit 77).
foreach name : [
  'device',
  'device_hardware',
  'buffer',
  'buffer_retire',
  'bindless',
  'sampler',
  'image_update',
  'image_update_strided',
  'image_retire',
  'upload_batch',
  'allocator',
  'memory_budget',
  'compute',
  'compute_golden',
  'graphics_pipeline',
  'indexed',
  'pipeline_swap',
  'pass_labels',
]
  exe = executable('test_' + name, 'test_' + name + '.c',
    dependencies : optics_gfx_test_support_dep,
  )
  test(name, exe, suite : 'integration')
  if name == 'indexed'
    lifecycle_tests += exe
  endif
endforeach

test_retire_backpressure = executable('test_retire_backpressure', 'test_retire_backpressure.c',
  dependencies : optics_gfx_test_support_dep,
)
test('retire_backpressure', test_retire_backpressure, suite : 'integration', is_parallel : false)

if host_machine.system() == 'linux'
  foreach name : ['dmabuf', 'dmabuf_ring']
    exe = executable('test_' + name, 'test_' + name + '.c',
      dependencies : optics_gfx_test_support_dep,
    )
    test(name, exe, suite : 'integration')
  endforeach

  test_dmabuf_ycbcr = executable('test_dmabuf_ycbcr', 'test_dmabuf_ycbcr.c',
    dependencies : optics_gfx_test_support_dep,
  )
  test('dmabuf_ycbcr_contracts', test_dmabuf_ycbcr, args : ['--contracts'], suite : 'integration')
  test('dmabuf_ycbcr', test_dmabuf_ycbcr, suite : 'integration')
  test('dmabuf_producer_cli', py,
    args : ['-B', files('test_dmabuf_producer_cli.py'), test_dmabuf_ycbcr],
    suite : 'integration',
  )

  # The fault injector interposes Vulkan calls with RTLD_NEXT.
  dl_dep = cc.find_library('dl', required : false)
  test_alloc_fault = executable('test_alloc_fault', 'test_alloc_fault.c',
    dependencies : [optics_gfx_test_support_dep, dl_dep],
  )
  test('alloc_fault', test_alloc_fault, suite : 'integration')
endif

test_validation = executable('test_validation', 'test_validation.c',
  bindless_contract_spv,
  optics_gfx_spv['effect_backdrop.comp.spv'],
  optics_gfx_spv['effect_backdrop_16f.comp.spv'],
  optics_gfx_spv['effect_blur.comp.spv'],
  optics_gfx_spv['effect_blur_16f.comp.spv'],
  optics_gfx_spv['effect_shadow.comp.spv'],
  optics_gfx_spv['effect_shadow_16f.comp.spv'],
  dependencies : optics_gfx_test_support_dep,
)
test('validation', test_validation, suite : 'integration', timeout : 30)
