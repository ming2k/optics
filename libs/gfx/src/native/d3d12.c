#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define WIDL_C_INLINE_WRAPPERS
#define INITGUID
#include "driver.h"
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <float.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static const uint8_t shader[] = {
#embed "composite.dxil"
};
struct native_device {
    IDXGIFactory6 *factory;
    ID3D12Device *device;
    ID3D12CommandQueue *queue;
    ID3D12RootSignature *root;
    ID3D12PipelineState *pipeline;
    ID3D12Fence *fence;
    ID3D12RootSignature *bindless_root;
    ID3D12DescriptorHeap *bindless_heap;
    ID3D12DescriptorHeap *sampler_heap;
    ID3D12CommandAllocator *compute_alloc;
    ID3D12GraphicsCommandList7 *compute_list;
    UINT cbv_srv_uav_inc;
    UINT sampler_inc;
    uint64_t serial;
    atomic_bool lost;
};
struct native_surface {
    native_device *d;
    native_extent e;
    IDXGISwapChain3 *swap;
    UINT sync_interval;
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList7 *list;
    ID3D12Resource *upload, *pixels, *readback;
    size_t capacity;
};
#define DROP(obj)                                                                                  \
    do {                                                                                           \
        if (obj) {                                                                                 \
            IUnknown_Release((IUnknown *)(obj));                                                   \
            (obj) = nullptr;                                                                       \
        }                                                                                          \
    } while (0)
#define TRY(call)                                                                                  \
    do {                                                                                           \
        hr = (call);                                                                               \
        if (FAILED(hr))                                                                            \
            goto fail;                                                                             \
    } while (0)

/* Removal can occur even when no commands are pending. Check at idle as
 * well as on failed calls and preserve that terminal state across threads. */
optics_gfx_result native_device_status(native_device *d) {
    if (!d->lost && d->device && FAILED(ID3D12Device_GetDeviceRemovedReason(d->device)))
        d->lost = true;
    return d->lost ? OPTICS_GFX_ERROR_DEVICE_LOST : OPTICS_GFX_OK;
}

static optics_gfx_result failure(native_device *d, HRESULT hr, optics_gfx_result fallback) {
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
        hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR)
        d->lost = true;
    if (native_device_status(d) != OPTICS_GFX_OK)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    return hr == E_OUTOFMEMORY ? OPTICS_GFX_ERROR_OUT_OF_MEMORY : fallback;
}

void native_close(native_device *d) {
    if (!d)
        return;
    DROP(d->compute_list);
    DROP(d->compute_alloc);
    DROP(d->sampler_heap);
    DROP(d->bindless_heap);
    DROP(d->bindless_root);
    DROP(d->pipeline);
    DROP(d->root);
    DROP(d->queue);
    DROP(d->fence);
    DROP(d->device);
    DROP(d->factory);
    free(d);
}

/* S_FALSE skips an unsupported adapter. Driver errors and allocation
 * failures must reach the caller even when software fallback is enabled. */
static HRESULT select_adapter(native_device *d, IDXGIAdapter1 *a) {
    ID3D12Device *device = nullptr;
    HRESULT hr = D3D12CreateDevice((IUnknown *)a, D3D_FEATURE_LEVEL_12_0, &IID_ID3D12Device,
                                   (void **)&device);
    if (FAILED(hr))
        return hr == DXGI_ERROR_UNSUPPORTED ? S_FALSE : hr;
    D3D12_FEATURE_DATA_SHADER_MODEL sm = {.HighestShaderModel = D3D_SHADER_MODEL_6_6};
    D3D12_FEATURE_DATA_D3D12_OPTIONS12 opts = {};
    hr = ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_SHADER_MODEL, &sm, sizeof sm);
    if (SUCCEEDED(hr) && sm.HighestShaderModel >= D3D_SHADER_MODEL_6_6)
        hr = ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_D3D12_OPTIONS12, &opts,
                                              sizeof opts);
    if (FAILED(hr) || !opts.EnhancedBarriersSupported) {
        DROP(device);
        return FAILED(hr) ? hr : S_FALSE;
    }
    d->device = device;
    return S_OK;
}

static HRESULT select_device(native_device *d) {
    /* Read the process environment directly. A host using another runtime
     * can set its policy before opening a device. Unset means hardware only. */
    WCHAR policy[5];
    DWORD len = GetEnvironmentVariableW(L"OPTICS_GFX_D3D12_WARP", policy, ARRAYSIZE(policy));
    const bool force = len == 1 && policy[0] == L'1';
    const bool fallback = len == 4 && wcscmp(policy, L"auto") == 0;
    if (!force) {
        for (UINT i = 0;; ++i) {
            if (i == 128)
                return E_FAIL; /* Incomplete enumeration cannot authorize fallback. */
            IDXGIAdapter1 *a = nullptr;
            HRESULT hr = IDXGIFactory6_EnumAdapterByGpuPreference(
                d->factory, i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, &IID_IDXGIAdapter1,
                (void **)&a);
            if (hr == DXGI_ERROR_NOT_FOUND)
                break;
            if (FAILED(hr))
                return hr;
            DXGI_ADAPTER_DESC1 info = {};
            hr = IDXGIAdapter1_GetDesc1(a, &info);
            if (SUCCEEDED(hr) && !(info.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
                hr = select_adapter(d, a);
            DROP(a);
            if (FAILED(hr) || d->device)
                return hr;
        }
        if (!fallback)
            return S_FALSE;
    }
    IDXGIAdapter1 *warp = nullptr;
    HRESULT hr = IDXGIFactory6_EnumWarpAdapter(d->factory, &IID_IDXGIAdapter1, (void **)&warp);
    if (SUCCEEDED(hr))
        hr = select_adapter(d, warp);
    DROP(warp);
    return hr;
}

optics_gfx_result native_open(const optics_gfx_device_desc *o, native_device **out) {
    *out = nullptr;
    if (o->presentation && o->presentation != OPTICS_GFX_NATIVE_SURFACE_WIN32)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if (o->validation == OPTICS_GFX_VALIDATION_ON) {
        ID3D12Debug *debug = nullptr;
        if (FAILED(D3D12GetDebugInterface(&IID_ID3D12Debug, (void **)&debug)))
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        ID3D12Debug_EnableDebugLayer(debug);
        DROP(debug);
    }
    native_device *d = calloc(1, sizeof *d);
    if (!d)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&d->lost, false);
    HRESULT hr;
    ID3DBlob *blob = nullptr, *errors = nullptr;
    TRY(CreateDXGIFactory2(0, &IID_IDXGIFactory6, (void **)&d->factory));
    TRY(select_device(d));
    if (!d->device) {
        native_close(d);
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    D3D12_COMMAND_QUEUE_DESC q = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    TRY(ID3D12Device_CreateCommandQueue(d->device, &q, &IID_ID3D12CommandQueue,
                                        (void **)&d->queue));
    TRY(ID3D12Device_CreateFence(d->device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence,
                                 (void **)&d->fence));
    D3D12_ROOT_PARAMETER params[2] = {
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV, .Descriptor = {.ShaderRegister = 0}},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV, .Descriptor = {.ShaderRegister = 0}}};
    D3D12_ROOT_SIGNATURE_DESC root = {.NumParameters = 2, .pParameters = params};
    TRY(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors));
    TRY(ID3D12Device_CreateRootSignature(d->device, 0, ID3D10Blob_GetBufferPointer(blob),
                                         ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature,
                                         (void **)&d->root));
    D3D12_COMPUTE_PIPELINE_STATE_DESC ps = {.pRootSignature = d->root,
                                            .CS = {shader, sizeof shader}};
    TRY(ID3D12Device_CreateComputePipelineState(d->device, &ps, &IID_ID3D12PipelineState,
                                                (void **)&d->pipeline));
    DROP(blob);
    DROP(errors);
    *out = d;
    return OPTICS_GFX_OK;
fail:
    DROP(blob);
    DROP(errors);
    const optics_gfx_result result = failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
    native_close(d);
    return result;
}

static optics_gfx_result buffer(native_device *d, size_t bytes, D3D12_HEAP_TYPE heap,
                                ID3D12Resource **out) {
    if (d->lost)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    D3D12_HEAP_PROPERTIES props = {.Type = heap, .CreationNodeMask = 1, .VisibleNodeMask = 1};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER,
                                .Width = bytes,
                                .Height = 1,
                                .DepthOrArraySize = 1,
                                .MipLevels = 1,
                                .SampleDesc = {1, 0},
                                .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    if (heap == D3D12_HEAP_TYPE_UPLOAD)
        state = D3D12_RESOURCE_STATE_GENERIC_READ;
    if (heap == D3D12_HEAP_TYPE_READBACK)
        state = D3D12_RESOURCE_STATE_COPY_DEST;
    if (heap == D3D12_HEAP_TYPE_DEFAULT)
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ID3D12Resource *resource = nullptr;
    HRESULT hr =
        ID3D12Device_CreateCommittedResource(d->device, &props, D3D12_HEAP_FLAG_NONE, &desc, state,
                                             nullptr, &IID_ID3D12Resource, (void **)&resource);
    if (FAILED(hr))
        return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
    *out = resource;
    return OPTICS_GFX_OK;
}
void native_destroy(native_surface *s) {
    if (!s)
        return;
    DROP(s->list);
    DROP(s->allocator);
    DROP(s->upload);
    DROP(s->pixels);
    DROP(s->readback);
    DROP(s->swap);
    free(s);
}
optics_gfx_result native_resize(native_surface *s, native_extent e) {
    size_t n = e.pitch * e.height;
    ID3D12Resource *p = nullptr;
    const optics_gfx_result result = buffer(s->d, n, D3D12_HEAP_TYPE_DEFAULT, &p);
    if (result != OPTICS_GFX_OK)
        return result;
    if (s->swap) {
        HRESULT hr = IDXGISwapChain3_ResizeBuffers(s->swap, 2, e.width, e.height,
                                                   DXGI_FORMAT_B8G8R8A8_UNORM, 0);
        if (FAILED(hr)) {
            DROP(p);
            return failure(s->d, hr, OPTICS_GFX_ERROR_SURFACE_LOST);
        }
    }
    DROP(s->pixels);
    DROP(s->readback);
    s->pixels = p;
    s->e = e;
    return OPTICS_GFX_OK;
}
optics_gfx_result native_create(native_device *d, const native_surface_config *config,
                                native_surface **out) {
    if (d->lost)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    const optics_gfx_surface_native_desc *w = config->window;
    native_extent e = config->extent;
    if (w && (w->kind != OPTICS_GFX_NATIVE_SURFACE_WIN32 || !w->handle_b))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    native_surface *s = calloc(1, sizeof *s);
    if (!s)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    s->d = d;
    s->sync_interval = config->vsync ? 1 : 0;
    HRESULT hr;
    IDXGISwapChain1 *swap = nullptr;
    TRY(ID3D12Device_CreateCommandAllocator(d->device, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                            &IID_ID3D12CommandAllocator, (void **)&s->allocator));
    TRY(ID3D12Device_CreateCommandList(d->device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, s->allocator,
                                       d->pipeline, &IID_ID3D12GraphicsCommandList7,
                                       (void **)&s->list));
    TRY(ID3D12GraphicsCommandList7_Close(s->list));
    const optics_gfx_result result = native_resize(s, e);
    if (result != OPTICS_GFX_OK) {
        native_destroy(s);
        return result;
    }
    if (w) {
        DXGI_SWAP_CHAIN_DESC1 desc = {.Width = e.width,
                                      .Height = e.height,
                                      .Format = DXGI_FORMAT_B8G8R8A8_UNORM,
                                      .SampleDesc = {1, 0},
                                      .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
                                      .BufferCount = 2,
                                      .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
        TRY(IDXGIFactory6_CreateSwapChainForHwnd(
            d->factory, (IUnknown *)d->queue, (HWND)w->handle_b, &desc, nullptr, nullptr, &swap));
        TRY(IDXGISwapChain1_QueryInterface(swap, &IID_IDXGISwapChain3, (void **)&s->swap));
        DROP(swap);
    }
    *out = s;
    return OPTICS_GFX_OK;
fail:
    DROP(swap);
    native_destroy(s);
    return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
}
static void transition(native_surface *s, ID3D12Resource *back, bool copy) {
    D3D12_TEXTURE_BARRIER b = {
        .SyncBefore = copy ? D3D12_BARRIER_SYNC_NONE : D3D12_BARRIER_SYNC_COPY,
        .SyncAfter = copy ? D3D12_BARRIER_SYNC_COPY : D3D12_BARRIER_SYNC_NONE,
        .AccessBefore = copy ? D3D12_BARRIER_ACCESS_NO_ACCESS : D3D12_BARRIER_ACCESS_COPY_DEST,
        .AccessAfter = copy ? D3D12_BARRIER_ACCESS_COPY_DEST : D3D12_BARRIER_ACCESS_NO_ACCESS,
        .LayoutBefore = copy ? D3D12_BARRIER_LAYOUT_PRESENT : D3D12_BARRIER_LAYOUT_COPY_DEST,
        .LayoutAfter = copy ? D3D12_BARRIER_LAYOUT_COPY_DEST : D3D12_BARRIER_LAYOUT_PRESENT,
        .pResource = back,
        .Subresources = {.IndexOrFirstMipLevel = UINT32_MAX}};
    D3D12_BARRIER_GROUP group = {
        .Type = D3D12_BARRIER_TYPE_TEXTURE, .NumBarriers = 1, .pTextureBarriers = &b};
    ID3D12GraphicsCommandList7_Barrier(s->list, 1, &group);
}
/* The device mutex spans each recording, submission and completion. */
static optics_gfx_result execute(native_device *d, ID3D12GraphicsCommandList7 *l) {
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(d->queue, 1, lists);
    uint64_t serial = ++d->serial;
    /* The list has already been submitted. A transient allocation failure
     * cannot retire its resources, even across sleep and resume. */
    HRESULT signal;
    while ((signal = ID3D12CommandQueue_Signal(d->queue, d->fence, serial)) == E_OUTOFMEMORY) {
        if (native_device_status(d) != OPTICS_GFX_OK)
            return OPTICS_GFX_ERROR_DEVICE_LOST;
        Sleep(1);
    }
    if (FAILED(signal)) {
        d->lost = true;
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    }
    /* The null event normally waits synchronously. On registration failure
     * (e.g. kernel memory pressure), the fence itself is still authoritative.
     * Never treat a slow GPU or a suspended process as device removal. */
    if (FAILED(ID3D12Fence_SetEventOnCompletion(d->fence, serial, nullptr))) {
        while (ID3D12Fence_GetCompletedValue(d->fence) < serial) {
            if (native_device_status(d) != OPTICS_GFX_OK)
                return OPTICS_GFX_ERROR_DEVICE_LOST;
            Sleep(1);
        }
    }
    if (ID3D12Fence_GetCompletedValue(d->fence) == UINT64_MAX)
        d->lost = true;
    return native_device_status(d);
}
static void storage_barrier(ID3D12GraphicsCommandList7 *l, ID3D12Resource *storage,
                            bool to_compute) {
    D3D12_BUFFER_BARRIER b = {
        .SyncBefore = to_compute ? D3D12_BARRIER_SYNC_COPY : D3D12_BARRIER_SYNC_COMPUTE_SHADING,
        .SyncAfter = to_compute ? D3D12_BARRIER_SYNC_COMPUTE_SHADING : D3D12_BARRIER_SYNC_COPY,
        .AccessBefore =
            to_compute ? D3D12_BARRIER_ACCESS_COPY_DEST : D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
        .AccessAfter =
            to_compute ? D3D12_BARRIER_ACCESS_UNORDERED_ACCESS : D3D12_BARRIER_ACCESS_COPY_SOURCE,
        .pResource = storage,
        .Size = UINT64_MAX};
    D3D12_BARRIER_GROUP group = {
        .Type = D3D12_BARRIER_TYPE_BUFFER, .NumBarriers = 1, .pBufferBarriers = &b};
    ID3D12GraphicsCommandList7_Barrier(l, 1, &group);
}

optics_gfx_result native_submit(native_surface *s, uint32_t *data, size_t bytes, bool read) {
    native_device *d = s->d;
    if (d->lost)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    HRESULT hr;
    ID3D12GraphicsCommandList7 *l = s->list;
    ID3D12Resource *back = nullptr;
    size_t n = s->e.pitch * s->e.height;
    if (read && !s->readback)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    if (bytes > s->capacity) {
        ID3D12Resource *up = nullptr;
        const optics_gfx_result result = buffer(d, bytes, D3D12_HEAP_TYPE_UPLOAD, &up);
        if (result != OPTICS_GFX_OK)
            return result;
        DROP(s->upload);
        s->upload = up;
        s->capacity = bytes;
    }
    void *p = nullptr;
    D3D12_RANGE empty = {};
    TRY(ID3D12Resource_Map(s->upload, 0, &empty, &p));
    memcpy(p, data, bytes);
    ID3D12Resource_Unmap(s->upload, 0, nullptr);
    if (s->swap)
        TRY(IDXGISwapChain3_GetBuffer(s->swap, IDXGISwapChain3_GetCurrentBackBufferIndex(s->swap),
                                      &IID_ID3D12Resource, (void **)&back));
    TRY(ID3D12CommandAllocator_Reset(s->allocator));
    TRY(ID3D12GraphicsCommandList7_Reset(l, s->allocator, d->pipeline));
    ID3D12GraphicsCommandList7_SetComputeRootSignature(l, d->root);
    ID3D12GraphicsCommandList7_SetComputeRootShaderResourceView(
        l, 0, ID3D12Resource_GetGPUVirtualAddress(s->upload));
    ID3D12GraphicsCommandList7_SetComputeRootUnorderedAccessView(
        l, 1, ID3D12Resource_GetGPUVirtualAddress(s->pixels));
    ID3D12GraphicsCommandList7_Dispatch(l, (s->e.width + 7) / 8, (s->e.height + 7) / 8, 1);
    storage_barrier(l, s->pixels, false);
    if (back) {
        transition(s, back, true);
        D3D12_TEXTURE_COPY_LOCATION dst = {.pResource = back,
                                           .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_TEXTURE_COPY_LOCATION src = {
            .pResource = s->pixels,
            .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
            .PlacedFootprint = {
                .Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, s->e.width, s->e.height, 1, s->e.pitch}}};
        ID3D12GraphicsCommandList7_CopyTextureRegion(l, &dst, 0, 0, 0, &src, nullptr);
        transition(s, back, false);
    }
    if (read)
        ID3D12GraphicsCommandList7_CopyBufferRegion(l, s->readback, 0, s->pixels, 0, n);
    TRY(ID3D12GraphicsCommandList7_Close(l));
    const optics_gfx_result result = execute(d, l);
    DROP(back);
    return result;
fail:
    DROP(back);
    return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
}
optics_gfx_result native_present(native_surface *s) {
    if (s->d->lost)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    HRESULT hr = IDXGISwapChain3_Present(s->swap, s->sync_interval, 0);
    return FAILED(hr) ? failure(s->d, hr, OPTICS_GFX_ERROR_SURFACE_LOST) : OPTICS_GFX_OK;
}
optics_gfx_result native_read(native_surface *s, optics_gfx_readback_region r, void *out) {
    if (s->d->lost)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    if (!s->readback)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    void *p = nullptr;
    HRESULT hr = ID3D12Resource_Map(s->readback, 0, nullptr, &p);
    if (FAILED(hr))
        return failure(s->d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
    native_unpack(p, s->e, r, out);
    D3D12_RANGE empty = {};
    ID3D12Resource_Unmap(s->readback, 0, &empty);
    return OPTICS_GFX_OK;
}

optics_gfx_result native_prepare_readback(native_surface *s) {
    if (s->d->lost)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    if (s->readback)
        return OPTICS_GFX_OK;
    return buffer(s->d, (size_t)s->e.pitch * s->e.height, D3D12_HEAP_TYPE_READBACK, &s->readback);
}
optics_gfx_result native_allocate(native_device *d, const optics_gfx_buffer_desc *o,
                                  native_buffer *out) {
    out->readback = false;
    if (o->location == OPTICS_GFX_BUFFER_HOST_CACHED) {
        if (o->initial_data)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        ID3D12Resource *b = nullptr;
        const optics_gfx_result result = buffer(d, o->size, D3D12_HEAP_TYPE_READBACK, &b);
        if (result != OPTICS_GFX_OK)
            return result;
        void *ptr = nullptr;
        HRESULT hr = ID3D12Resource_Map(b, 0, nullptr, &ptr);
        if (FAILED(hr)) {
            DROP(b);
            return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
        }
        out->resource = b;
        out->mapped = ptr;
        out->address = ID3D12Resource_GetGPUVirtualAddress(b);
        out->readback = true;
        return OPTICS_GFX_OK;
    }
    bool host = o->location == OPTICS_GFX_BUFFER_HOST_VISIBLE;
    /* An initialized read-only resource can stay on an upload heap. */
    bool upload = host || o->initial_data;
    ID3D12Resource *b = nullptr;
    const optics_gfx_result result =
        buffer(d, o->size, upload ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT, &b);
    if (result != OPTICS_GFX_OK)
        return result;
    if (upload) {
        D3D12_RANGE empty = {};
        void *ptr = nullptr;
        HRESULT hr = ID3D12Resource_Map(b, 0, &empty, &ptr);
        if (FAILED(hr)) {
            DROP(b);
            return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
        }
        if (o->initial_data)
            memcpy(ptr, o->initial_data, o->size);
        if (host)
            out->mapped = ptr;
        else
            ID3D12Resource_Unmap(b, 0, nullptr);
    }
    out->resource = b;
    out->address = ID3D12Resource_GetGPUVirtualAddress(b);
    return OPTICS_GFX_OK;
}
void native_free(native_buffer *b) {
    ID3D12Resource *r = b->resource;
    if (b->mapped) {
        D3D12_RANGE empty = {};
        ID3D12Resource_Unmap(r, 0, b->readback ? &empty : nullptr);
    }
    DROP(r);
}

/* Isolated from the compositor's t0/u0 root descriptors. A heap UAV
 * describes the exact extent visible to the kernel, including the tail of
 * non-workgroup-aligned buffers. */
struct native_kernel {
    native_device *device;
    size_t bytes;
    ID3D12RootSignature *root;
    ID3D12PipelineState *pipeline;
    ID3D12DescriptorHeap *heap;
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList7 *list;
    ID3D12Resource *upload, *storage, *readback;
};

void native_kernel_destroy(native_kernel *k) {
    if (!k)
        return;
    DROP(k->list);
    DROP(k->allocator);
    DROP(k->pipeline);
    DROP(k->root);
    DROP(k->heap);
    DROP(k->upload);
    DROP(k->storage);
    DROP(k->readback);
    free(k);
}

optics_gfx_result native_kernel_create(native_device *d, const uint8_t *code, size_t code_bytes,
                                       size_t bytes, native_kernel **out) {
    *out = nullptr;
    native_kernel *k = calloc(1, sizeof *k);
    if (!k)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    k->device = d;
    k->bytes = bytes;
    HRESULT hr = S_OK;
    ID3DBlob *blob = nullptr;
    optics_gfx_result result = OPTICS_GFX_OK;
    const D3D12_DESCRIPTOR_RANGE range = {.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
                                          .NumDescriptors = 1};
    const D3D12_ROOT_PARAMETER param = {
        .ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
        .DescriptorTable = {.NumDescriptorRanges = 1, .pDescriptorRanges = &range}};
    const D3D12_ROOT_SIGNATURE_DESC root = {.NumParameters = 1, .pParameters = &param};
    TRY(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr));
    TRY(ID3D12Device_CreateRootSignature(d->device, 0, ID3D10Blob_GetBufferPointer(blob),
                                         ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature,
                                         (void **)&k->root));
    DROP(blob);
    const D3D12_COMPUTE_PIPELINE_STATE_DESC ps = {.pRootSignature = k->root,
                                                  .CS = {code, code_bytes}};
    TRY(ID3D12Device_CreateComputePipelineState(d->device, &ps, &IID_ID3D12PipelineState,
                                                (void **)&k->pipeline));
    TRY(ID3D12Device_CreateCommandAllocator(d->device, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                            &IID_ID3D12CommandAllocator, (void **)&k->allocator));
    TRY(ID3D12Device_CreateCommandList(d->device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, k->allocator,
                                       k->pipeline, &IID_ID3D12GraphicsCommandList7,
                                       (void **)&k->list));
    TRY(ID3D12GraphicsCommandList7_Close(k->list));
    result = buffer(d, bytes, D3D12_HEAP_TYPE_DEFAULT, &k->storage);
    if (result == OPTICS_GFX_OK)
        result = buffer(d, bytes, D3D12_HEAP_TYPE_UPLOAD, &k->upload);
    if (result == OPTICS_GFX_OK)
        result = buffer(d, bytes, D3D12_HEAP_TYPE_READBACK, &k->readback);
    if (result != OPTICS_GFX_OK)
        goto fail;
    const D3D12_DESCRIPTOR_HEAP_DESC heap = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                             .NumDescriptors = 1,
                                             .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    TRY(ID3D12Device_CreateDescriptorHeap(d->device, &heap, &IID_ID3D12DescriptorHeap,
                                          (void **)&k->heap));
    const D3D12_UNORDERED_ACCESS_VIEW_DESC view = {
        .Format = DXGI_FORMAT_R32_TYPELESS,
        .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
        .Buffer = {.NumElements = (UINT)(bytes / sizeof(uint32_t)),
                   .Flags = D3D12_BUFFER_UAV_FLAG_RAW}};
    ID3D12Device_CreateUnorderedAccessView(
        d->device, k->storage, nullptr, &view,
        ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(k->heap));
    /* Descriptor writes have no HRESULT. A device removed during setup
     * must not publish a partially initialized kernel. */
    result = native_device_status(d);
    if (result != OPTICS_GFX_OK)
        goto fail;
    *out = k;
    return OPTICS_GFX_OK;
fail:
    DROP(blob);
    native_kernel_destroy(k);
    if (result != OPTICS_GFX_OK)
        return result;
    return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
}

optics_gfx_result native_kernel_dispatch(native_kernel *k, uint32_t *words,
                                         const uint32_t groups[3]) {
    native_device *d = k->device;
    if (native_device_status(d) != OPTICS_GFX_OK)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    HRESULT hr;
    ID3D12GraphicsCommandList7 *l = k->list;
    void *p = nullptr;
    const D3D12_RANGE empty = {};
    TRY(ID3D12Resource_Map(k->upload, 0, &empty, &p));
    memcpy(p, words, k->bytes);
    ID3D12Resource_Unmap(k->upload, 0, nullptr);
    TRY(ID3D12CommandAllocator_Reset(k->allocator));
    TRY(ID3D12GraphicsCommandList7_Reset(l, k->allocator, k->pipeline));
    ID3D12GraphicsCommandList7_CopyBufferRegion(l, k->storage, 0, k->upload, 0, k->bytes);
    storage_barrier(l, k->storage, true);
    ID3D12GraphicsCommandList7_SetComputeRootSignature(l, k->root);
    ID3D12GraphicsCommandList7_SetDescriptorHeaps(l, 1, &k->heap);
    ID3D12GraphicsCommandList7_SetComputeRootDescriptorTable(
        l, 0, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(k->heap));
    ID3D12GraphicsCommandList7_Dispatch(l, groups[0], groups[1], groups[2]);
    storage_barrier(l, k->storage, false);
    ID3D12GraphicsCommandList7_CopyBufferRegion(l, k->readback, 0, k->storage, 0, k->bytes);
    TRY(ID3D12GraphicsCommandList7_Close(l));
    const optics_gfx_result result = execute(d, l);
    if (result != OPTICS_GFX_OK)
        return result;
    TRY(ID3D12Resource_Map(k->readback, 0, nullptr, &p));
    memcpy(words, p, k->bytes);
    ID3D12Resource_Unmap(k->readback, 0, &empty);
    return OPTICS_GFX_OK;
fail:
    return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
}

/* ================================================================== */
/*  Direct3D 12 SM 6.6 bindless compute engine (ADR-0243)             */
/* ================================================================== */

constexpr UINT BINDLESS_SAMPLED_BASE = 0;
constexpr UINT BINDLESS_SAMPLED_CAP = 4096;
constexpr UINT BINDLESS_STORAGE_IMG_BASE = BINDLESS_SAMPLED_BASE + BINDLESS_SAMPLED_CAP;
constexpr UINT BINDLESS_STORAGE_IMG_CAP = 1024;
constexpr UINT BINDLESS_STORAGE_BUF_BASE = BINDLESS_STORAGE_IMG_BASE + BINDLESS_STORAGE_IMG_CAP;
constexpr UINT BINDLESS_STORAGE_BUF_CAP = 1024;
constexpr UINT BINDLESS_HEAP_TOTAL = BINDLESS_STORAGE_BUF_BASE + BINDLESS_STORAGE_BUF_CAP;
constexpr UINT BINDLESS_SAMPLER_COUNT = 32;

static D3D12_TEXTURE_ADDRESS_MODE d3d12_address_mode(uint32_t mode) {
    switch (mode) {
    case OPTICS_GFX_ADDRESS_REPEAT:
        return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    case OPTICS_GFX_ADDRESS_MIRRORED_REPEAT:
        return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
    case OPTICS_GFX_ADDRESS_CLAMP_TO_BORDER:
        return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    default:
        return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    }
}

static DXGI_FORMAT d3d12_dxgi_format(optics_gfx_format fmt) {
    switch (fmt) {
    case OPTICS_GFX_FORMAT_R8_UNORM:
        return DXGI_FORMAT_R8_UNORM;
    case OPTICS_GFX_FORMAT_RGBA8_UNORM:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    case OPTICS_GFX_FORMAT_BGRA8_UNORM:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    case OPTICS_GFX_FORMAT_RGBA8_SRGB:
        return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    case OPTICS_GFX_FORMAT_BGRA8_SRGB:
        return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    case OPTICS_GFX_FORMAT_RGBA16_SFLOAT:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case OPTICS_GFX_FORMAT_RGBA32_SFLOAT:
        return DXGI_FORMAT_R32G32B32A32_FLOAT;
    default:
        return DXGI_FORMAT_UNKNOWN;
    }
}

static D3D12_CPU_DESCRIPTOR_HANDLE heap_cpu_at(ID3D12DescriptorHeap *heap, UINT inc, UINT index) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    h.ptr += (SIZE_T)index * inc;
    return h;
}

static D3D12_GPU_DESCRIPTOR_HANDLE heap_gpu_at(ID3D12DescriptorHeap *heap, UINT inc, UINT index) {
    D3D12_GPU_DESCRIPTOR_HANDLE h = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(heap);
    h.ptr += (UINT64)index * inc;
    return h;
}

static void global_barrier(ID3D12GraphicsCommandList7 *l, D3D12_BARRIER_SYNC sync_before,
                           D3D12_BARRIER_SYNC sync_after, D3D12_BARRIER_ACCESS access_before,
                           D3D12_BARRIER_ACCESS access_after) {
    D3D12_GLOBAL_BARRIER gb = {
        .SyncBefore = sync_before,
        .SyncAfter = sync_after,
        .AccessBefore = access_before,
        .AccessAfter = access_after,
    };
    D3D12_BARRIER_GROUP group = {
        .Type = D3D12_BARRIER_TYPE_GLOBAL,
        .NumBarriers = 1,
        .pGlobalBarriers = &gb,
    };
    ID3D12GraphicsCommandList7_Barrier(l, 1, &group);
}

static optics_gfx_result ensure_bindless(native_device *d) {
    if (native_device_status(d) != OPTICS_GFX_OK)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    if (d->bindless_root)
        return OPTICS_GFX_OK;
    HRESULT hr = S_OK;
    ID3DBlob *blob = nullptr;
    ID3DBlob *errors = nullptr;
    /* Matches libs/gfx/src/shaders/optics_gfx_bindless.slang (ADR-0212 / ADR-0243):
     *   param 0: b0 space0 root constants (40 DWORDs = 160 bytes)
     *   param 1: t0[] space1 sampled Texture2D
     *   param 2: u0[] space2 storage RWTexture2D
     *   param 3: u0[] space4 storage RWByteAddressBuffer
     *   param 4: s0[] space3 SamplerState */
    const D3D12_DESCRIPTOR_RANGE r_sampled = {
        .RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV,
        .NumDescriptors = UINT32_MAX,
        .BaseShaderRegister = 0,
        .RegisterSpace = 1,
        .OffsetInDescriptorsFromTableStart = 0,
    };
    const D3D12_DESCRIPTOR_RANGE r_storage_img = {
        .RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
        .NumDescriptors = UINT32_MAX,
        .BaseShaderRegister = 0,
        .RegisterSpace = 2,
        .OffsetInDescriptorsFromTableStart = 0,
    };
    const D3D12_DESCRIPTOR_RANGE r_storage_buf = {
        .RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
        .NumDescriptors = UINT32_MAX,
        .BaseShaderRegister = 0,
        .RegisterSpace = 4,
        .OffsetInDescriptorsFromTableStart = 0,
    };
    const D3D12_DESCRIPTOR_RANGE r_samplers = {
        .RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,
        .NumDescriptors = UINT32_MAX,
        .BaseShaderRegister = 0,
        .RegisterSpace = 3,
        .OffsetInDescriptorsFromTableStart = 0,
    };
    const D3D12_ROOT_PARAMETER params[5] = {
        {
            .ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS,
            .Constants = {.ShaderRegister = 0,
                          .RegisterSpace = 0,
                          .Num32BitValues = OPTICS_GFX_PUSH_CONSTANT_BYTES / 4},
        },
        {
            .ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
            .DescriptorTable = {.NumDescriptorRanges = 1, .pDescriptorRanges = &r_sampled},
        },
        {
            .ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
            .DescriptorTable = {.NumDescriptorRanges = 1, .pDescriptorRanges = &r_storage_img},
        },
        {
            .ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
            .DescriptorTable = {.NumDescriptorRanges = 1, .pDescriptorRanges = &r_storage_buf},
        },
        {
            .ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
            .DescriptorTable = {.NumDescriptorRanges = 1, .pDescriptorRanges = &r_samplers},
        },
    };
    const D3D12_ROOT_SIGNATURE_DESC root = {.NumParameters = 5, .pParameters = params};
    TRY(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors));
    TRY(ID3D12Device_CreateRootSignature(d->device, 0, ID3D10Blob_GetBufferPointer(blob),
                                         ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature,
                                         (void **)&d->bindless_root));
    DROP(blob);
    DROP(errors);

    const D3D12_DESCRIPTOR_HEAP_DESC main_heap = {
        .Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
        .NumDescriptors = BINDLESS_HEAP_TOTAL,
        .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,
    };
    TRY(ID3D12Device_CreateDescriptorHeap(d->device, &main_heap, &IID_ID3D12DescriptorHeap,
                                          (void **)&d->bindless_heap));
    d->cbv_srv_uav_inc = ID3D12Device_GetDescriptorHandleIncrementSize(
        d->device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    const D3D12_DESCRIPTOR_HEAP_DESC samp_heap = {
        .Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,
        .NumDescriptors = BINDLESS_SAMPLER_COUNT,
        .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,
    };
    TRY(ID3D12Device_CreateDescriptorHeap(d->device, &samp_heap, &IID_ID3D12DescriptorHeap,
                                          (void **)&d->sampler_heap));
    d->sampler_inc = ID3D12Device_GetDescriptorHandleIncrementSize(
        d->device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);

    for (UINT slot = 0; slot < BINDLESS_SAMPLER_COUNT; ++slot) {
        const bool linear = (slot & 1u) != 0;
        const uint32_t u = (slot >> 1) & 3u;
        const uint32_t v = (slot >> 3) & 3u;
        const D3D12_SAMPLER_DESC sd = {
            .Filter = linear ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT,
            .AddressU = d3d12_address_mode(u),
            .AddressV = d3d12_address_mode(v),
            .AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
            .MaxAnisotropy = 1,
            .ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER,
            .MinLOD = 0.0f,
            .MaxLOD = FLT_MAX,
        };
        ID3D12Device_CreateSampler(d->device, &sd,
                                   heap_cpu_at(d->sampler_heap, d->sampler_inc, slot));
    }

    TRY(ID3D12Device_CreateCommandAllocator(d->device, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                            &IID_ID3D12CommandAllocator,
                                            (void **)&d->compute_alloc));
    TRY(ID3D12Device_CreateCommandList(d->device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                       d->compute_alloc, nullptr, &IID_ID3D12GraphicsCommandList7,
                                       (void **)&d->compute_list));
    TRY(ID3D12GraphicsCommandList7_Close(d->compute_list));
    return native_device_status(d);
fail:
    DROP(blob);
    DROP(errors);
    DROP(d->compute_list);
    DROP(d->compute_alloc);
    DROP(d->sampler_heap);
    DROP(d->bindless_heap);
    DROP(d->bindless_root);
    return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
}

struct native_bindless_pipeline {
    ID3D12PipelineState *pso;
};

bool native_bindless_supported(native_device *d, optics_gfx_compute_bytecode_format format) {
    return d && format == OPTICS_GFX_COMPUTE_BYTECODE_DXIL &&
           native_device_status(d) == OPTICS_GFX_OK;
}

optics_gfx_result native_bindless_pipeline_create(native_device *d, const uint8_t *code,
                                                  size_t code_bytes,
                                                  native_bindless_pipeline **out) {
    *out = nullptr;
    optics_gfx_result r = ensure_bindless(d);
    if (r != OPTICS_GFX_OK)
        return r;
    native_bindless_pipeline *p = calloc(1, sizeof *p);
    if (!p)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    const D3D12_COMPUTE_PIPELINE_STATE_DESC ps = {
        .pRootSignature = d->bindless_root,
        .CS = {code, code_bytes},
    };
    HRESULT hr = ID3D12Device_CreateComputePipelineState(d->device, &ps, &IID_ID3D12PipelineState,
                                                         (void **)&p->pso);
    if (FAILED(hr)) {
        free(p);
        return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
    }
    *out = p;
    return OPTICS_GFX_OK;
}

void native_bindless_pipeline_destroy(native_bindless_pipeline *p) {
    if (!p)
        return;
    DROP(p->pso);
    free(p);
}

optics_gfx_result native_bindless_buffer_register(native_device *d, void *resource, size_t size,
                                                  optics_gfx_buffer_location location,
                                                  uint64_t offset, uint64_t range, uint32_t slot,
                                                  void **out_mirror) {
    *out_mirror = nullptr;
    if (slot == 0 || slot >= BINDLESS_STORAGE_BUF_CAP)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    if (location == OPTICS_GFX_BUFFER_HOST_CACHED)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    optics_gfx_result r = ensure_bindless(d);
    if (r != OPTICS_GFX_OK)
        return r;
    ID3D12Resource *uav_res = (ID3D12Resource *)resource;
    if (location == OPTICS_GFX_BUFFER_HOST_VISIBLE) {
        ID3D12Resource *mirror = nullptr;
        r = buffer(d, size, D3D12_HEAP_TYPE_DEFAULT, &mirror);
        if (r != OPTICS_GFX_OK)
            return r;
        uav_res = mirror;
        *out_mirror = mirror;
    }
    const D3D12_UNORDERED_ACCESS_VIEW_DESC uav = {
        .Format = DXGI_FORMAT_R32_TYPELESS,
        .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
        .Buffer =
            {
                .FirstElement = offset / sizeof(uint32_t),
                .NumElements = (UINT)(range / sizeof(uint32_t)),
                .Flags = D3D12_BUFFER_UAV_FLAG_RAW,
            },
    };
    ID3D12Device_CreateUnorderedAccessView(
        d->device, uav_res, nullptr, &uav,
        heap_cpu_at(d->bindless_heap, d->cbv_srv_uav_inc, BINDLESS_STORAGE_BUF_BASE + slot));
    return native_device_status(d);
}

void native_bindless_buffer_free_mirror(void *mirror) {
    ID3D12Resource *r = (ID3D12Resource *)mirror;
    DROP(r);
}

optics_gfx_result native_bindless_buffer_copy_sync(native_device *d, void *dst_res, void *src_res,
                                                   size_t bytes) {
    optics_gfx_result r = ensure_bindless(d);
    if (r != OPTICS_GFX_OK)
        return r;
    HRESULT hr = S_OK;
    ID3D12GraphicsCommandList7 *l = d->compute_list;
    TRY(ID3D12CommandAllocator_Reset(d->compute_alloc));
    TRY(ID3D12GraphicsCommandList7_Reset(l, d->compute_alloc, nullptr));
    ID3D12GraphicsCommandList7_CopyBufferRegion(l, (ID3D12Resource *)dst_res, 0,
                                                (ID3D12Resource *)src_res, 0, bytes);
    TRY(ID3D12GraphicsCommandList7_Close(l));
    return execute(d, l);
fail:
    return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
}

void native_bindless_texture_destroy(native_texture *tex) {
    if (!tex)
        return;
    ID3D12Resource *r = (ID3D12Resource *)tex->resource;
    DROP(r);
    tex->resource = nullptr;
}

static optics_gfx_result ensure_texture_resource(native_device *d,
                                                 const native_bindless_image_desc *img) {
    if (img->tex->resource)
        return OPTICS_GFX_OK;
    const DXGI_FORMAT fmt = d3d12_dxgi_format(img->format);
    if (fmt == DXGI_FORMAT_UNKNOWN)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    D3D12_HEAP_PROPERTIES props = {
        .Type = D3D12_HEAP_TYPE_DEFAULT,
        .CreationNodeMask = 1,
        .VisibleNodeMask = 1,
    };
    D3D12_RESOURCE_DESC desc = {
        .Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D,
        .Width = img->width,
        .Height = img->height,
        .DepthOrArraySize = 1,
        .MipLevels = 1,
        .Format = fmt,
        .SampleDesc = {1, 0},
        .Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN,
        .Flags = img->compute_writable ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
                                       : D3D12_RESOURCE_FLAG_NONE,
    };
    ID3D12Resource *res = nullptr;
    HRESULT hr = ID3D12Device_CreateCommittedResource(d->device, &props, D3D12_HEAP_FLAG_NONE,
                                                      &desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                      &IID_ID3D12Resource, (void **)&res);
    if (FAILED(hr))
        return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
    const D3D12_SHADER_RESOURCE_VIEW_DESC srv = {
        .Format = fmt,
        .ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D,
        .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
        .Texture2D = {.MipLevels = 1},
    };
    ID3D12Device_CreateShaderResourceView(d->device, res, &srv,
                                          heap_cpu_at(d->bindless_heap, d->cbv_srv_uav_inc,
                                                      BINDLESS_SAMPLED_BASE + img->sampled_slot));
    if (img->compute_writable && img->storage_slot > 0) {
        const D3D12_UNORDERED_ACCESS_VIEW_DESC uav = {
            .Format = fmt,
            .ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D,
            .Texture2D = {.MipSlice = 0},
        };
        ID3D12Device_CreateUnorderedAccessView(
            d->device, res, nullptr, &uav,
            heap_cpu_at(d->bindless_heap, d->cbv_srv_uav_inc,
                        BINDLESS_STORAGE_IMG_BASE + img->storage_slot));
    }
    img->tex->resource = res;
    return OPTICS_GFX_OK;
}

optics_gfx_result native_bindless_image_readback(native_device *d, const native_texture *tex,
                                                 uint32_t width, uint32_t height, uint32_t bpp,
                                                 optics_gfx_format format, void *out_pixels) {
    if (!tex || !tex->resource || !out_pixels)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const DXGI_FORMAT fmt = d3d12_dxgi_format(format);
    if (fmt == DXGI_FORMAT_UNKNOWN)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    optics_gfx_result r = ensure_bindless(d);
    if (r != OPTICS_GFX_OK)
        return r;
    const uint32_t row_bytes = width * bpp;
    const uint32_t pitch = (row_bytes + 255u) & ~255u;
    const size_t total = (size_t)pitch * height;
    ID3D12Resource *rb = nullptr;
    r = buffer(d, total, D3D12_HEAP_TYPE_READBACK, &rb);
    if (r != OPTICS_GFX_OK)
        return r;
    HRESULT hr = S_OK;
    ID3D12GraphicsCommandList7 *l = d->compute_list;
    TRY(ID3D12CommandAllocator_Reset(d->compute_alloc));
    TRY(ID3D12GraphicsCommandList7_Reset(l, d->compute_alloc, nullptr));
    D3D12_TEXTURE_COPY_LOCATION dst = {
        .pResource = rb,
        .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
        .PlacedFootprint = {.Footprint = {fmt, width, height, 1, pitch}},
    };
    D3D12_TEXTURE_COPY_LOCATION src = {
        .pResource = (ID3D12Resource *)tex->resource,
        .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX,
    };
    ID3D12GraphicsCommandList7_CopyTextureRegion(l, &dst, 0, 0, 0, &src, nullptr);
    TRY(ID3D12GraphicsCommandList7_Close(l));
    r = execute(d, l);
    if (r != OPTICS_GFX_OK) {
        DROP(rb);
        return r;
    }
    void *mapped = nullptr;
    TRY(ID3D12Resource_Map(rb, 0, nullptr, &mapped));
    for (uint32_t y = 0; y < height; ++y) {
        memcpy((uint8_t *)out_pixels + (size_t)y * row_bytes,
               (const uint8_t *)mapped + (size_t)y * pitch, row_bytes);
    }
    D3D12_RANGE empty = {};
    ID3D12Resource_Unmap(rb, 0, &empty);
    DROP(rb);
    return OPTICS_GFX_OK;
fail:
    DROP(rb);
    return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
}

optics_gfx_result native_bindless_submit(native_device *d, const native_bindless_image_desc *images,
                                         size_t image_count,
                                         const native_bindless_upload_buf *uploads,
                                         size_t upload_count,
                                         const native_bindless_dispatch *dispatches,
                                         size_t dispatch_count) {
    optics_gfx_result r = ensure_bindless(d);
    if (r != OPTICS_GFX_OK)
        return r;
    ID3D12Resource **staging =
        image_count ? calloc(image_count, sizeof(ID3D12Resource *)) : nullptr;
    if (image_count && !staging)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    HRESULT hr = S_OK;
    ID3D12GraphicsCommandList7 *l = d->compute_list;
    TRY(ID3D12CommandAllocator_Reset(d->compute_alloc));
    TRY(ID3D12GraphicsCommandList7_Reset(l, d->compute_alloc, nullptr));

    bool did_copy = false;
    for (size_t i = 0; i < image_count; ++i) {
        r = ensure_texture_resource(d, &images[i]);
        if (r != OPTICS_GFX_OK)
            goto fail_result;
        if (images[i].cpu_dirty && images[i].pixels) {
            const DXGI_FORMAT fmt = d3d12_dxgi_format(images[i].format);
            const uint32_t row_bytes = images[i].width * images[i].bpp;
            const uint32_t pitch = (row_bytes + 255u) & ~255u;
            const size_t total = (size_t)pitch * images[i].height;
            r = buffer(d, total, D3D12_HEAP_TYPE_UPLOAD, &staging[i]);
            if (r != OPTICS_GFX_OK)
                goto fail_result;
            void *ptr = nullptr;
            D3D12_RANGE empty = {};
            TRY(ID3D12Resource_Map(staging[i], 0, &empty, &ptr));
            for (uint32_t y = 0; y < images[i].height; ++y) {
                memcpy((uint8_t *)ptr + (size_t)y * pitch,
                       (const uint8_t *)images[i].pixels + (size_t)y * row_bytes, row_bytes);
            }
            ID3D12Resource_Unmap(staging[i], 0, nullptr);
            D3D12_TEXTURE_COPY_LOCATION dst = {
                .pResource = (ID3D12Resource *)images[i].tex->resource,
                .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX,
            };
            D3D12_TEXTURE_COPY_LOCATION src = {
                .pResource = staging[i],
                .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                .PlacedFootprint = {.Footprint = {fmt, images[i].width, images[i].height, 1,
                                                  pitch}},
            };
            ID3D12GraphicsCommandList7_CopyTextureRegion(l, &dst, 0, 0, 0, &src, nullptr);
            did_copy = true;
        }
    }
    for (size_t i = 0; i < upload_count; ++i) {
        ID3D12GraphicsCommandList7_CopyBufferRegion(l, (ID3D12Resource *)uploads[i].gpu_mirror, 0,
                                                    (ID3D12Resource *)uploads[i].upload_resource, 0,
                                                    uploads[i].size);
        did_copy = true;
    }
    if (did_copy) {
        global_barrier(l, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                       D3D12_BARRIER_ACCESS_COPY_DEST,
                       D3D12_BARRIER_ACCESS_SHADER_RESOURCE |
                           D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
    }

    ID3D12DescriptorHeap *heaps[2] = {d->bindless_heap, d->sampler_heap};
    ID3D12GraphicsCommandList7_SetComputeRootSignature(l, d->bindless_root);
    ID3D12GraphicsCommandList7_SetDescriptorHeaps(l, 2, heaps);
    ID3D12GraphicsCommandList7_SetComputeRootDescriptorTable(
        l, 1, heap_gpu_at(d->bindless_heap, d->cbv_srv_uav_inc, BINDLESS_SAMPLED_BASE));
    ID3D12GraphicsCommandList7_SetComputeRootDescriptorTable(
        l, 2, heap_gpu_at(d->bindless_heap, d->cbv_srv_uav_inc, BINDLESS_STORAGE_IMG_BASE));
    ID3D12GraphicsCommandList7_SetComputeRootDescriptorTable(
        l, 3, heap_gpu_at(d->bindless_heap, d->cbv_srv_uav_inc, BINDLESS_STORAGE_BUF_BASE));
    ID3D12GraphicsCommandList7_SetComputeRootDescriptorTable(
        l, 4, heap_gpu_at(d->sampler_heap, d->sampler_inc, 0));

    for (size_t i = 0; i < dispatch_count; ++i) {
        if (i > 0) {
            global_barrier(
                l, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
                D3D12_BARRIER_ACCESS_SHADER_RESOURCE | D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
        }
        ID3D12GraphicsCommandList7_SetPipelineState(l, dispatches[i].pipeline->pso);
        if (dispatches[i].push_bytes > 0) {
            ID3D12GraphicsCommandList7_SetComputeRoot32BitConstants(
                l, 0, dispatches[i].push_bytes / 4, dispatches[i].push_constants, 0);
        }
        ID3D12GraphicsCommandList7_Dispatch(l, dispatches[i].group_x, dispatches[i].group_y,
                                            dispatches[i].group_z);
    }
    global_barrier(l, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
                   D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE);
    TRY(ID3D12GraphicsCommandList7_Close(l));
    r = execute(d, l);
    goto cleanup;
fail_result:
    ID3D12GraphicsCommandList7_Close(l);
cleanup:
    if (staging) {
        for (size_t i = 0; i < image_count; ++i)
            DROP(staging[i]);
        free(staging);
    }
    return r;
fail:
    ID3D12GraphicsCommandList7_Close(l);
    if (staging) {
        for (size_t i = 0; i < image_count; ++i)
            DROP(staging[i]);
        free(staging);
    }
    return failure(d, hr, OPTICS_GFX_ERROR_BACKEND_FAILURE);
}
