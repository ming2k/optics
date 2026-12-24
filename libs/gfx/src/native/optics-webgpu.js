// Browser side of the Optics native command stream. All asynchronous setup
// completes before C can open a device. One bridge belongs to one instance.
const OK = 0, INVALID = 1, RANGE = 3, STATE = 4, BACKEND = 6, LOST = 7, BUSY = 10;
// A canvas has a single GPU context. Another bridge must not reconfigure it
// while the first still owns it, or its teardown would detach the new surface.
const registered = new WeakSet();

export async function createWebGPU({ adapter } = {}) {
    const response = await fetch(new URL("./@SHADER_NAME@", import.meta.url));
    if (!response.ok) throw new Error("Cannot load Optics composite shader");
    const shader = await response.text();
    adapter ??= await navigator.gpu?.requestAdapter();
    if (!adapter) throw new Error("WebGPU adapter unavailable");
    const format = navigator.gpu.getPreferredCanvasFormat();
    const isRGBA = format === "rgba8unorm";
    const device = await adapter.requestDevice();
    let status = OK;
    let error;
    let notify;
    // An idle scene may never submit another frame. Always notify its host
    // of a terminal error, even if no synchronous operation observes it.
    const failure = new Promise(resolve => { notify = resolve; });
    function fail(code, cause) {
        if (status === OK) {
            status = code;
            error = cause;
            notify(cause);
        }
        return status;
    }
    device.lost.then(info => fail(LOST, new Error(info.message || "WebGPU device lost")));
    const onError = event => fail(BACKEND, event.error);
    device.addEventListener("uncapturederror", onError);
    let pipeline;
    try {
        const module = device.createShaderModule({ code: shader });
        pipeline = await device.createComputePipelineAsync({
            layout: "auto", compute: { module, entryPoint: "opticsComposite" },
        });
        check();
    } catch (cause) {
        device.removeEventListener("uncapturederror", onError);
        device.destroy();
        throw cause;
    }

    const { queue, limits } = device;
    const maxBytes = Math.min(limits.maxStorageBufferBindingSize, limits.maxBufferSize);
    const surfaces = new Map();
    let memory;
    let serial = 0;
    let closed = false;

    function check() {
        if (status !== OK) throw error ?? new Error("WebGPU bridge closed");
    }

    function register(canvas) {
        check();
        if (typeof canvas?.getContext !== "function") throw new TypeError("Expected a canvas");
        if (registered.has(canvas)) throw new Error("Canvas already registered");
        if (serial >= 0x7fffffff) throw new RangeError("Canvas token space exhausted");
        registered.add(canvas);
        surfaces.set(++serial, { canvas });
        return serial;
    }

    function release(surface) {
        surface.commands?.destroy();
        surface.pixels?.destroy();
        surface.context?.unconfigure();
        surface.commands = surface.pixels = surface.context = surface.group = null;
        surface.submitted = false;
    }

    function configure(surface, width, height) {
        const pitch = Math.ceil(width / 64) * 256;
        const size = pitch * height;
        if (width <= 0 || height <= 0 || Math.max(width, height) > limits.maxTextureDimension2D ||
            size > maxBytes) return RANGE;
        const context = surface.canvas.getContext("webgpu");
        if (!context) return BACKEND;
        const pixels = device.createBuffer({
            size, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC,
        });
        try {
            surface.canvas.width = width;
            surface.canvas.height = height;
            context.configure({
                device, format, alphaMode: "premultiplied",
                usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_DST,
            });
        } catch (cause) {
            pixels.destroy();
            throw cause;
        }
        surface.pixels?.destroy();
        Object.assign(surface, { context, width, height, pixels, pitch, group: null, submitted: false });
        return OK;
    }

    function submit(s, pointer, bytes) {
        if (!memory || bytes < 20 || bytes > maxBytes || pointer + bytes > memory.buffer.byteLength) return RANGE;
        if (!s.commands || s.commands.size < bytes) {
            const size = Math.min(maxBytes, 2 ** Math.ceil(Math.log2(bytes)));
            const commands = device.createBuffer({
                size, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST,
            });
            s.commands?.destroy();
            s.commands = commands;
            s.group = null;
        }
        s.group ??= device.createBindGroup({
            layout: pipeline.getBindGroupLayout(0),
            entries: [
                { binding: 0, resource: { buffer: s.commands } },
                { binding: 1, resource: { buffer: s.pixels } },
            ],
        });
        // writeBuffer snapshots the bytes before C releases frame references.
        queue.writeBuffer(s.commands, 0, memory.buffer, pointer, bytes);
        const encoder = device.createCommandEncoder();
        const pass = encoder.beginComputePass();
        pass.setPipeline(pipeline);
        pass.setBindGroup(0, s.group);
        // Each listed 16x16 tile takes four 8x8 workgroups.
        const active = new DataView(memory.buffer, pointer, bytes).getUint32(16, true);
        if (active) pass.dispatchWorkgroups(2, 2, active);
        else pass.dispatchWorkgroups(Math.ceil(s.width / 8), Math.ceil(s.height / 8));
        pass.end();
        queue.submit([encoder.finish()]);
        s.submitted = true;
        return OK;
    }

    function present(s) {
        if (!s.submitted || s.canvas.width !== s.width || s.canvas.height !== s.height) return STATE;
        const encoder = device.createCommandEncoder();
        encoder.copyBufferToTexture({ buffer: s.pixels, bytesPerRow: s.pitch },
            { texture: s.context.getCurrentTexture() }, [s.width, s.height]);
        queue.submit([encoder.finish()]);
        return OK;
    }

    // Capture a separate staging buffer per request. A resize or the next
    // frame cannot change the dimensions or contents of this queued copy.
    async function readPixels(token) {
        check();
        const s = surfaces.get(token);
        if (!s?.submitted || !s.pixels) throw new Error("No submitted frame");
        const { width, height, pitch, pixels } = s;
        const size = pitch * height;
        const staging = device.createBuffer({
            size, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST,
        });
        try {
            const encoder = device.createCommandEncoder();
            encoder.copyBufferToBuffer(pixels, 0, staging, 0, size);
            queue.submit([encoder.finish()]);
            await staging.mapAsync(GPUMapMode.READ);
            check();
            const source = new Uint8Array(staging.getMappedRange());
            const rgba = new Uint8Array(width * height * 4);
            for (let y = 0, dst = 0; y < height; ++y) {
                if (isRGBA) {
                    rgba.set(source.subarray(y * pitch, y * pitch + width * 4), dst);
                    dst += width * 4;
                    continue;
                }
                for (let x = 0, src = y * pitch; x < width; ++x, src += 4, dst += 4) {
                    rgba[dst] = source[src + 2];
                    rgba[dst + 1] = source[src + 1];
                    rgba[dst + 2] = source[src];
                    rgba[dst + 3] = source[src + 3];
                }
            }
            return rgba;
        } finally {
            staging.destroy();
        }
    }

    function invoke(token, active, fn) {
        if (status !== OK) return status;
        const s = surfaces.get(token);
        if (!s) return INVALID;
        if (active !== Boolean(s.pixels)) return active ? STATE : BUSY;
        try {
            return fn(s);
        } catch (cause) {
            return fail(BACKEND, cause);
        }
    }

    return {
        imports: { "@BRIDGE_MODULE@": {
            status: () => status !== OK || memory ? status : STATE,
            isRGBA: () => isRGBA,
            maxCanvasDimension: () => Math.min(16384, limits.maxTextureDimension2D),
            create: (id, w, h) => invoke(id, false, s => configure(s, w, h)),
            resize: (id, w, h) => invoke(id, true, s => configure(s, w, h)),
            submit: (id, ptr, bytes) => invoke(id, true, s => submit(s, ptr >>> 0, bytes >>> 0)),
            present: id => invoke(id, true, present),
            destroy(id) {
                const s = surfaces.get(id);
                if (s) release(s);
            },
        } },
        attach(value) {
            check();
            if (memory || !(value instanceof WebAssembly.Memory)) throw new Error("Invalid WASM memory");
            memory = value;
        },
        register,
        unregister(token) {
            const s = surfaces.get(token);
            if (!s) return;
            if (s.pixels) throw new Error("Release the surface first");
            registered.delete(s.canvas);
            surfaces.delete(token);
        },
        readPixels,
        failure,
        async idle() { check(); await queue.onSubmittedWorkDone(); check(); },
        destroy() {
            if (closed) return;
            closed = true;
            fail(LOST, new Error("WebGPU bridge closed"));
            device.removeEventListener("uncapturederror", onError);
            memory = undefined;
            for (const s of surfaces.values()) {
                release(s);
                registered.delete(s.canvas);
            }
            surfaces.clear();
            device.destroy();
        },
    };
}
