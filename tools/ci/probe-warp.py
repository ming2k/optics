"""Compare WARP resource binding and compiler options in a disposable source tree."""
from pathlib import Path
import subprocess
import sys

def bounded(driver):
    def replace(s, a, b, body):
        i = s.index(a)
        return s[:i] + body + s[s.index(b, i):]
    s = driver.replace("    ID3D12Resource *upload, *pixels", "    ID3D12DescriptorHeap *heap;\n    ID3D12Resource *upload, *pixels")
    s = s.replace("    DROP(s->list);", "    DROP(s->heap);\n    DROP(s->list);")
    s = s.replace("    IDXGISwapChain1 *swap = nullptr;", """    IDXGISwapChain1 *swap = nullptr;
    D3D12_DESCRIPTOR_HEAP_DESC heap = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                       .NumDescriptors = 2,
                                       .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    TRY(ID3D12Device_CreateDescriptorHeap(d->device, &heap, &IID_ID3D12DescriptorHeap,
                                          (void **)&s->heap));""")
    s = replace(s, "    D3D12_ROOT_PARAMETER params[2]", "    TRY(D3D12SerializeRootSignature", """
    D3D12_DESCRIPTOR_RANGE ranges[] = {
        {.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV, .NumDescriptors = 1},
        {.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV, .NumDescriptors = 1,
         .OffsetInDescriptorsFromTableStart = 1}};
    D3D12_ROOT_PARAMETER param = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
        .DescriptorTable = {.NumDescriptorRanges = 2, .pDescriptorRanges = ranges}};
    D3D12_ROOT_SIGNATURE_DESC root = {.NumParameters = 1, .pParameters = &param};
""")
    return replace(s, "    ID3D12GraphicsCommandList7_SetComputeRootShaderResourceView(", "    ID3D12GraphicsCommandList7_Dispatch", """
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(s->heap);
    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {.Format = DXGI_FORMAT_R32_TYPELESS,
        .ViewDimension = D3D12_SRV_DIMENSION_BUFFER,
        .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
        .Buffer = {.NumElements = (UINT)(bytes/4), .Flags = D3D12_BUFFER_SRV_FLAG_RAW}};
    ID3D12Device_CreateShaderResourceView(d->device, s->upload, &srv, cpu);
    cpu.ptr += ID3D12Device_GetDescriptorHandleIncrementSize(d->device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav = {.Format = DXGI_FORMAT_R32_TYPELESS,
        .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
        .Buffer = {.NumElements = (UINT)(n/4), .Flags = D3D12_BUFFER_UAV_FLAG_RAW}};
    ID3D12Device_CreateUnorderedAccessView(d->device,s->pixels,nullptr,&uav,cpu);
    ID3D12GraphicsCommandList7_SetDescriptorHeaps(l, 1, &s->heap);
    ID3D12GraphicsCommandList7_SetComputeRootDescriptorTable(
        l, 0, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(s->heap));
""")

def main():
    native = Path("libs/gfx/src/native")
    driver = native / "d3d12.c"
    original = driver.read_text()
    shader = native / "composite.slang"
    for name,code,opts in [
        ("original", original, []),
        ("bounded", bounded(original), []),
        ("precise", original, ["-fp-mode", "precise"]),
        ("O0", original, ["-O0"]),
        ("O1", original, ["-O1"]),
        ("O3", original, ["-O3"]),
        ("bounded-precise", bounded(original), ["-fp-mode", "precise"]),
    ]:
        print("Probing",name,flush=True)
        if sys.argv[1:] == ["--compile-only"]:
            continue
        if not Path(".isolated-probe").exists():
            raise RuntimeError("Run only in the disposable source copy")
        # Build once, then give the private copy of the driver its own
        # independently compiled shader. The main build stays untouched.
        subprocess.run(["slangc", str(shader), "-entry", "opticsComposite", "-stage", "compute",
                        "-profile", "sm_6_6", "-target", "dxil", *opts,
                        "-o", str(native / "probe.dxil")], check=True, timeout=45)
        driver.write_text(code.replace('#embed "composite.dxil"', '#embed "probe.dxil"'))
        subprocess.run(["meson", "compile", "-C", "probe-build", "test_offscreen_composite"], check=True, timeout=240)
        result = subprocess.run(["meson", "test", "-C", "probe-build", "--no-rebuild", "-j", "1",
                                 "offscreen_clear", "offscreen_image", "offscreen_rounded"],timeout=160)
        print(f"Probe {name} status {result.returncode}",flush=True)

if __name__ == "__main__":
    main()
