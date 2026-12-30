/* Inject removal only on this process's disposable WARP device. */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define INITGUID
#include "optics_test.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <optics/gfx.h>

int main(void) {
    const char *warp = getenv("OPTICS_GFX_D3D12_WARP");
    OT_REQUIRE(warp && strcmp(warp, "1") == 0);
    optics_gfx_device_desc desc = OPTICS_GFX_DEVICE_DESC_INIT;
    desc.headless = true;
    optics_gfx_device *device = nullptr;
    OT_REQUIRE(optics_gfx_device_create(&desc, &device) == OPTICS_GFX_OK);
    /* Separate Optics objects observe the same removal independently. Keep
     * the first object's resize on the uncached driver failure path. */
    optics_gfx_device *observer = nullptr;
    OT_REQUIRE(optics_gfx_device_create(&desc, &observer) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_device_wait_idle(observer) == OPTICS_GFX_OK);
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = 64;
    sd.height = 48;
    optics_gfx_surface *surface = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_OK);

    /* D3D12 shares one device per adapter per process. Obtain the extended
     * interface without exposing a raw device through the public Optics API. */
    IDXGIFactory6 *factory = nullptr;
    IDXGIAdapter1 *adapter = nullptr;
    ID3D12Device5 *warp_device = nullptr;
    OT_REQUIRE(SUCCEEDED(CreateDXGIFactory2(0, &IID_IDXGIFactory6, (void **)&factory)));
    OT_REQUIRE(
        SUCCEEDED(IDXGIFactory6_EnumWarpAdapter(factory, &IID_IDXGIAdapter1, (void **)&adapter)));
    OT_REQUIRE(SUCCEEDED(D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_12_0,
                                           &IID_ID3D12Device5, (void **)&warp_device)));
    ID3D12Device5_RemoveDevice(warp_device);
    OT_EXPECT(FAILED(ID3D12Device5_GetDeviceRemovedReason(warp_device)));
    OT_EXPECT(optics_gfx_device_wait_idle(observer) == OPTICS_GFX_ERROR_DEVICE_LOST);
    OT_EXPECT(optics_gfx_surface_resize(surface, 96, 80) == OPTICS_GFX_ERROR_DEVICE_LOST);
    OT_EXPECT(optics_gfx_device_wait_idle(device) == OPTICS_GFX_ERROR_DEVICE_LOST);
    optics_gfx_surface_info info = {};
    optics_gfx_surface_get_info(surface, &info);
    OT_EXPECT(info.width == sd.width && info.height == sd.height);
    optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
    bd.size = 64;
    bd.usage = OPTICS_GFX_BUFFER_USAGE_UNIFORM;
    optics_gfx_buffer *buffer = nullptr;
    OT_EXPECT(optics_gfx_buffer_create(device, &bd, &buffer) == OPTICS_GFX_ERROR_DEVICE_LOST);
    OT_EXPECT(!buffer);
    optics_gfx_buffer_release(buffer);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(device);
    optics_gfx_device_release(observer);
    ID3D12Device5_Release(warp_device);
    IDXGIAdapter1_Release(adapter);
    IDXGIFactory6_Release(factory);
    return OT_REPORT();
}
