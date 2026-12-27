import { createWebGPU } from "./optics-webgpu.js";

// The test reactor needs no environment, clock, or I/O. Rust still links
// imports for diagnostics and panic paths, which should fail this test.
function unexpectedWasiCall() {
    throw new Error("Unexpected WASI call from the Rust browser consumer");
}

export async function testRust() {
    const gpu = await createWebGPU();
    try {
        const { instance } = await WebAssembly.instantiateStreaming(fetch("/rust.wasm"), {
            ...gpu.imports,
            wasi_snapshot_preview1: {
                environ_get: unexpectedWasiCall,
                environ_sizes_get: unexpectedWasiCall,
                clock_time_get: unexpectedWasiCall,
                fd_write: unexpectedWasiCall,
                proc_exit: unexpectedWasiCall,
            },
        });
        const app = instance.exports;
        gpu.attach(app.memory);
        app._initialize();
        const token = gpu.register(document.createElement("canvas"));
        // A second render with the same token checks that Rust released
        // every reference to the old surface and its browser resources.
        for (let i = 0; i < 2; i++) {
            const result = app.render(token);
            if (result) throw new Error("Rust render failed with gfx result " + result);
            try {
                const pixels = await gpu.readPixels(token);
                if (pixels.length !== 13 * 9 * 4 ||
                    pixels.slice(0, 4).join() !== "255,0,0,255" ||
                    pixels.slice(-4).join() !== "0,0,255,255")
                    throw new Error("Incorrect Rust framebuffer");
            } finally {
                app.release();
            }
        }
        gpu.unregister(token);
    } finally {
        gpu.destroy();
    }
}
