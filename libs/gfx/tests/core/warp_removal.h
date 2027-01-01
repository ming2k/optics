/* Only for isolated tests in a disposable WARP process. */
#pragma once
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define INITGUID
#include "optics_test.h"
#include <d3d12.h>
#include <dxgi1_6.h>

static void remove_test_warp_device(void) {
    const char *warp = getenv("OPTICS_GFX_D3D12_WARP");
    OT_REQUIRE(warp && strcmp(warp, "1") == 0);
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
    ID3D12Device5_Release(warp_device);
    IDXGIAdapter1_Release(adapter);
    IDXGIFactory6_Release(factory);
}
