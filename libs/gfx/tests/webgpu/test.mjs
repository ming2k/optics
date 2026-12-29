import { readFile } from "node:fs/promises";
import { createRequire } from "node:module";
import { join } from "node:path";

const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_CORE_PATH || "playwright-core");
const [, , version, assets, reactor, rust] = process.argv;
const shader = `composite-${version}.wgsl`;
const binary = await readFile(reactor);
const imports = WebAssembly.Module.imports(await WebAssembly.compile(binary));
const graphics = imports.filter(entry => entry.module !== "wasi_snapshot_preview1");
if (!graphics.length || graphics.some(entry => entry.module !== `optics_webgpu_${version}`))
    throw new Error("Unexpected WebGPU bridge ABI");
const files = new Map([
    ["/", ["text/html", "<!doctype html><canvas></canvas>"]],
    ["/scene.wasm", ["application/wasm", binary]],
    ["/optics-webgpu.js", ["text/javascript", await readFile(join(assets, "optics-webgpu.js"))]],
    ["/" + shader, ["text/plain", await readFile(join(assets, shader))]],
]);
if (rust) {
    files.set("/rust.wasm", ["application/wasm", await readFile(rust)]);
    files.set("/rust.mjs", ["text/javascript", await readFile(new URL("../wasm/rust.mjs", import.meta.url))]);
}

const browser = await chromium.launch({
    args: [
        "--enable-unsafe-webgpu", "--use-angle=swiftshader", "--enable-unsafe-swiftshader",
        "--use-vulkan=swiftshader", "--enable-features=Vulkan", "--disable-vulkan-surface",
        "--disable-gpu-compositing",
    ],
});
try {
    const page = await browser.newPage();
    // A secure origin for WebGPU. Playwright serves the installed assets in memory.
    await page.route("**/*", route => {
        const url = new URL(route.request().url());
        const file = url.origin === "http://localhost" && files.get(url.pathname);
        if (!file) return route.abort();
        return route.fulfill({ contentType: file[0], body: file[1] });
    });
    await page.goto("http://localhost/");
    const testFormat = async ({format, module}) => {
        Object.defineProperty(navigator.gpu, "getPreferredCanvasFormat", {
            configurable: true, value: () => format,
        });
        const { createWebGPU } = await import("/optics-webgpu.js");
        const canvas = document.querySelector("canvas");
        // Keep a handle only in this test so the underlying device can be
        // lost independently of a normal bridge shutdown.
        const adapter = await navigator.gpu.requestAdapter();
        const device = await adapter.requestDevice();
        const gpu = await createWebGPU({ adapter: { requestDevice: async () => device } });
        const token = gpu.register(canvas);
        const driver = gpu.imports[module];
        const submit = driver.submit;
        let reset, bytes, active, rejectOnce = false;
        driver.submit = (id, ptr, length) => {
            reset = new DataView(scene.memory.buffer).getInt32(ptr + 8, true) < 0;
            active = new DataView(scene.memory.buffer).getUint32(ptr + 16, true);
            bytes = length;
            if (rejectOnce) {
                rejectOnce = false;
                return 3; // OPTICS_GFX_ERROR_OUT_OF_RANGE
            }
            return submit(id, ptr, length);
        };
        const { instance } = await WebAssembly.instantiateStreaming(fetch("/scene.wasm"), {
            ...gpu.imports,
            wasi_snapshot_preview1: {
                poll_oneoff() { throw new Error("Unexpected blocking call on the browser thread"); },
            },
        });
        const scene = instance.exports;
        gpu.attach(scene.memory);
        scene._initialize();

        function check(line) {
            if (line) throw new Error("Failed at scene.c:" + line);
        }
        function indexedCounts(record) {
            const counts = [];
            const encoder = GPURenderPassEncoder.prototype;
            const original = encoder.drawIndexed;
            try {
                encoder.drawIndexed = function (...args) {
                    counts.push(args[1]);
                    return original.apply(this, args);
                };
                check(record());
            } finally {
                encoder.drawIndexed = original;
            }
            return counts;
        }
        async function expectFailure(label, operation) {
            try {
                await operation();
            } catch (cause) {
                return cause;
            }
            throw new Error(label + " unexpectedly succeeded");
        }
        function reference(width, height) {
            if (canvas.width !== width || canvas.height !== height)
                throw new Error("Incorrect canvas extent");
            const ptr = scene.reference();
            if (!ptr) throw new Error("Missing CPU reference");
            return new Uint8Array(scene.memory.buffer, ptr, width * height * 4).slice();
        }
        // Snapshot the canvas before the browser retires the current swap texture.
        // Exercise presentation independently from the async GPU buffer readback.
        async function displayed() {
            // Direct drawImage(WebGPU canvas) can be transparent on a software compositor.
            const { width, height } = canvas;
            const image = new Image();
            image.src = canvas.toDataURL();
            await image.decode();
            const copy = new OffscreenCanvas(width, height).getContext("2d");
            copy.drawImage(image, 0, 0);
            return copy.getImageData(0, 0, width, height).data;
        }
        function compare(label, pixels, cpu, width) {
            if (pixels.length !== cpu.length) throw new Error(label + ": incorrect byte count");
            for (let i = 0; i < cpu.length; ++i) {
                // Transfer functions can round differently in the final 8-bit conversion.
                if (Math.abs(cpu[i] - pixels[i]) > 1) {
                    const x = (i >> 2) % width;
                    const y = Math.floor((i >> 2) / width);
                    throw new Error(`${label} at (${x},${y}) ${"RGBA"[i % 4]}: ${pixels[i]} != ${cpu[i]}`);
                }
            }
        }

        try {
            await expectFailure("Duplicate attachment", () => gpu.attach(scene.memory));
            await expectFailure("Invalid canvas", () => gpu.register(null));
            await expectFailure("Duplicate registration", () => gpu.register(canvas));
            const other = await createWebGPU();
            const spare = new OffscreenCanvas(1, 1);
            try {
                await expectFailure("Cross-instance registration", () => other.register(canvas));
                other.register(spare);
            } finally {
                other.destroy();
            }
            gpu.unregister(gpu.register(spare));
            check(scene.open(token, 67, 41));
            if (Boolean(scene.is_rgba()) !== (format === "rgba8unorm"))
                throw new Error("Incorrect surface format");
            await expectFailure("Unregister live surface", () => gpu.unregister(token));
            await expectFailure("Read before submit", () => gpu.readPixels(token));

            check(scene.indexed(true, true, false));
            await expectFailure("Abandoned first frame", () => gpu.readPixels(token));
            check(scene.indexed(true, false, false));
            if (reset || active !== 1) throw new Error("Indexed background discarded by HUD");
            const mixed = await gpu.readPixels(token);
            function pixel(label, pixels, width, x, y, expected) {
                const offset = (y * width + x) * 4;
                compare(label, pixels.subarray(offset, offset + 4), expected, 1);
            }
            pixel("linear background", mixed, 67, 42, 35, [137, 0, 0, 255]);
            pixel("linear blend", mixed, 67, 1, 1, [99, 0, 188, 255]);
            pixel("translated +Y and depth", mixed, 67, 42, 8, [0, 188, 0, 255]);

            check(scene.textured(false, false));
            const textured = await gpu.readPixels(token);
            pixel("UV origin and sRGB tint", textured, 67, 2, 2, [92, 32, 0, 255]);
            pixel("nearest sampling", textured, 67, 32, 19, [92, 32, 0, 255]);
            pixel("alpha 127 leaves depth", textured, 67, 64, 2, [25, 60, 185, 255]);
            pixel("alpha 128 is opaque", textured, 67, 2, 38, [0, 0, 240, 255]);
            pixel("clamp UV", textured, 67, 64, 38, [184, 90, 30, 255]);
            check(scene.textured(true, false));
            const custom = await gpu.readPixels(token);
            pixel("custom channel swap", custom, 67, 2, 2, [0, 32, 128, 255]);
            pixel("custom alpha policy", custom, 67, 64, 2, [0, 255, 0, 255]);
            pixel("custom tint", custom, 67, 2, 38, [176, 0, 0, 255]);
            // The two atlas regions differ only in instance data. Check both
            // pixels and the number of actual WebGPU draw calls.
            const calls = indexedCounts(() => scene.textured(false, true));
            if (calls.length !== 1 || calls[0] !== 2) throw new Error("Expected one atlas batch of two");
            const atlas = await gpu.readPixels(token);
            pixel("top-left atlas region", atlas, 67, 30, 38, [92, 32, 0, 255]);
            pixel("bottom-right atlas region", atlas, 67, 36, 2, [184, 90, 30, 255]);
            const projectedCalls = indexedCounts(() => scene.projected());
            if (projectedCalls.join() !== "1,1,1,1,1")
                throw new Error("Expected two depth draws and three color programs");
            const projected = await gpu.readPixels(token);
            pixel("depth-only caster", projected, 67, 8, 10, [137, 188, 0, 255]);
            pixel("sheared projection", projected, 67, 25, 10, [255, 188, 0, 255]);
            pixel("depth cutout", projected, 67, 8, 31, [255, 188, 0, 255]);
            pixel("visible caster depth", projected, 67, 25, 31, [137, 188, 0, 255]);
            pixel("mirrored basis and parameters", projected, 67, 50, 10, [137, 188, 255, 255]);
            pixel("visible caster color", projected, 67, 50, 31, [255, 0, 0, 255]);
            pixel("HUD after projected depth", projected, 67, 1, 1, [0, 68, 255, 255]);
            check(scene.indexed(true, false, false));
            compare("default shader restored", await gpu.readPixels(token), mixed, 67);
            check(scene.indexed(false, true, true));
            compare("abandoned clear", await gpu.readPixels(token), mixed, 67);
            check(scene.indexed(false, false, true));
            pixel("zero draws", await gpu.readPixels(token), 67, 42, 8, [137, 0, 0, 255]);
            check(scene.resize(129, 49));
            check(scene.indexed(false, false, false));
            pixel("resized triangle", await gpu.readPixels(token), 129, 80, 10, [0, 188, 0, 255]);
            check(scene.resize(67, 41));
            check(scene.paint(false, false));
            const cpu = reference(67, 41);
            compare("presented", await displayed(), cpu, 67);
            const full = await gpu.readPixels(token);
            compare("full", full, cpu, 67);
            const channel = (x, y, c) => full[4 * (67 * y + x) + c];
            if (channel(0, 0, 2) !== 211 || channel(3, 3, 0) !== 241)
                throw new Error("Incorrect clear or solid color");
            if (Math.abs(channel(52, 5, 0) - 89) > 1 || channel(52, 5, 3) !== 255)
                throw new Error("Incorrect additive blend with accumulated alpha 2");
            if (channel(8, 7, 1) !== 17 || channel(9, 7, 1) <= 17 ||
                channel(4, 23, 0) >= channel(41, 23, 0) ||
                channel(26, 4, 1) <= 7 || channel(26, 4, 1) >= 220)
                throw new Error("Missing clip, alpha blend, gradient or antialiased corner");

            check(scene.paint(true, false));
            if (reset) throw new Error("Load discarded previous contents");
            const damaged = reference(67, 41);
            const visible = displayed();
            const pending = gpu.readPixels(token);
            // A queued copy must keep the old size and contents across a resize.
            check(scene.resize(129, 49));
            await expectFailure("Read before redraw", () => gpu.readPixels(token));
            check(scene.paint(false, false));
            const resizedCPU = reference(129, 49);
            const [before, partial, after] = await Promise.all([visible, pending, displayed()]);
            compare("resized presentation", after, resizedCPU, 129);
            compare("partial presentation", before, partial, 67);
            compare("damaged", partial, damaged, 67);
            const patch = [64, 232, 221, 255];
            for (let y = 0; y < 41; ++y) {
                for (let x = 0; x < 67; ++x) {
                    const inside = (x < 4 && y < 4) || (x >= 58 && x < 63 && y >= 29 && y < 36);
                    const index = 4 * (67 * y + x);
                    const expected = inside ? patch : full.subarray(index, index + 4);
                    if (expected.some((value, i) => value !== partial[index + i]))
                        throw new Error(`Bad damage scope at (${x},${y})`);
                }
            }
            const resized = await gpu.readPixels(token);
            compare("resized", resized, resizedCPU, 129);
            if (resized.at(-3) !== 207) throw new Error("Missing final pixel of resized target");

            const last = gpu.readPixels(token);
            scene.close();
            await expectFailure("Read released surface", () => gpu.readPixels(token));
            check(scene.open(token, 67, 41));
            check(scene.paint(false, false));
            compare("snapshot after release", await last, resizedCPU, 129);
            compare("reopened surface", await gpu.readPixels(token), cpu, 67);

            rejectOnce = true;
            check(scene.passes(true));
            if (reset || active !== 2) throw new Error("Expected only the two corner tiles");
            const corners = await gpu.readPixels(token);
            const red = [128, 0, 0, 128], mint = [188, 255, 188, 255];
            const expected = full.slice();
            expected.set(red);
            expected.set(red, expected.length - 4);
            function checkPasses(label, pixels) {
                for (const y of [1, 2])
                    for (const x of [1, 2]) expected.set(mint, 4 * (67 * y + x));
                compare(label, pixels, expected, 67);
            }
            checkPasses("disjoint clear and load", corners);

            check(scene.passes(false));
            // 15 tiles, two 8-word rectangles, one 48-word SDF, 15 clear links
            // and one link per clipped draw.
            if (!reset || active || bytes !== 4 * (5 + 15 * 2 + 2 * 8 + 48 + 17 * 2))
                throw new Error("Expected full overwrite and compact shape packets");
            const cleared = await gpu.readPixels(token);
            for (let i = 0; i < expected.length; i += 4) expected.set(red, i);
            checkPasses("translucent clear and load", cleared);

            await gpu.idle();
            device.destroy();
            const lost = await gpu.failure;
            if (!(lost instanceof Error)) throw new Error("Missing failure notification");
            if (await expectFailure("Idle after loss", () => gpu.idle()) !== lost ||
                await expectFailure("Read after loss", () => gpu.readPixels(token)) !== lost)
                throw new Error("Bridge did not propagate the original error");
            check(scene.paint(false, true));
            return "WebGPU passed CPU parity, damage, resize, resource lifetime and device loss";
        } finally {
            delete navigator.gpu.getPreferredCanvasFormat;
            scene.close();
            gpu.unregister(token);
            gpu.destroy();
        }
    };
    for (const format of ["bgra8unorm", "rgba8unorm"])
        console.log(format, await page.evaluate(testFormat, {format, module: graphics[0].module}));
    if (rust) {
        await page.evaluate(async () => (await import("/rust.mjs")).testRust());
        console.log("Rust WebGPU consumer passed");
    }
} finally {
    await browser.close();
}
