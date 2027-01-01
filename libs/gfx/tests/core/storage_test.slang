// Test a non-workgroup-aligned storage array and preserve the size header.
RWByteAddressBuffer data : register(u0);

[shader("compute")]
[numthreads(8, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= data.Load(0))
        return;
    uint address = (id.x + 1) * 4;
    data.Store(address, data.Load(address) * 3u + id.x);
}
