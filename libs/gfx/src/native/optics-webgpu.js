// Browser side of the Optics native command stream. All asynchronous setup
// completes before C can open a device. One bridge belongs to one instance.
const OK = 0, INVALID = 1, RANGE = 3, STATE = 4, BACKEND = 6, LOST = 7, BUSY = 10;
// A canvas has a single GPU context. Another bridge must not reconfigure it
// while the first still owns it, or its teardown would detach the new surface.
const registered = new WeakSet();

// Offsets are checked against the WASI ABI in indexed.c. The second vertex
// binding reads instance data directly out of the recorded draw packets.
const vertexStride = 68, drawStride = 192, textureOffset = 100, fragmentOffset = 184, flagsOffset = 188;
const CAST_DEPTH = 1, DEPTH_ONLY = 2, BLEND_ALPHA = 4, BLEND_ADDITIVE = 8, OVERLAY = 16;
const indexedShader = `
struct Input {
    @location(0) position: vec4f, @location(1) color: vec4f, @location(2) uv: vec2f,
    @location(3) normal: vec3f, @location(4) tangent: vec4f,
    @location(5) x: vec4f, @location(6) y: vec4f,
    @location(7) z: vec4f, @location(8) w: vec4f,
    @location(9) tint: vec4f, @location(10) rect: vec4f,
    @location(11) nx: vec4f, @location(12) ny: vec4f, @location(13) nz: vec4f,
    @location(14) p0: vec4f, @location(15) p1: vec4f,
}
struct Vertex {
    @builtin(position) position: vec4f,
    @location(0) color: vec4f,
    @location(1) uv: vec2f,
    @location(2) normal: vec3f,
    @location(3) tangent: vec4f,
    @location(4) p0: vec4f,
    @location(5) p1: vec4f,
    @location(6) projected: vec4f,
}
struct DepthVertex {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
}
@group(0) @binding(0) var image: texture_2d<f32>;
@group(0) @binding(1) var nearest: sampler;
@group(1) @binding(1) var<uniform> depthFromClip: mat4x4f;

fn clipPosition(v: Input) -> vec4f {
    return mat4x4f(v.x, v.y, v.z, v.w) * v.position;
}
fn mappedUV(v: Input) -> vec2f {
    return select(v.rect.xy + v.uv * v.rect.zw, v.uv, v.rect.z == 0.0);
}
const maxFloat = bitcast<f32>(0x7f7fffffu);
fn worldTangent(n: mat3x3f, t: vec4f) -> vec4f {
    // The cofactor of the normal matrix recovers the tangent direction up
    // to scale. Preserve handedness across mirrored instances.
    let cofactor = mat3x3f(cross(n[1], n[2]), cross(n[2], n[0]), cross(n[0], n[1]));
    let det = dot(n[0], cofactor[0]);
    if (!(abs(det) > 0.0 && abs(det) <= maxFloat)) { return vec4f(0.0); }
    let transformed = sign(det) * vec4f(cofactor * t.xyz, t.w);
    return select(vec4f(0.0), transformed, all(abs(transformed) <= vec4f(maxFloat)));
}
@vertex fn transform(v: Input) -> Vertex {
    let clip = clipPosition(v);
    let n = mat3x3f(v.nx.xyz, v.ny.xyz, v.nz.xyz);
    let normal = n * v.normal;
    let finiteNormal = select(vec3f(0.0), normal, all(abs(normal) <= vec3f(maxFloat)));
    return Vertex(clip, v.color * v.tint, mappedUV(v), finiteNormal, worldTangent(n, v.tangent),
                  v.p0, v.p1, depthFromClip * clip);
}
@vertex fn project(v: Input) -> DepthVertex {
    return DepthVertex(depthFromClip * clipPosition(v), mappedUV(v));
}
@fragment fn cutout(vertex: DepthVertex) {
    if (textureSample(image, nearest, vertex.uv).a < 0.5) { discard; }
}
@fragment fn shade(vertex: Vertex) -> @location(0) vec4f {
    let texel = textureSample(image, nearest, vertex.uv);
    if (texel.a < 0.5) { discard; }
    return vec4f(texel.rgb * vertex.color.rgb, 1.0);
}
@fragment fn shadeBlend(vertex: Vertex) -> @location(0) vec4f {
    let texel = textureSample(image, nearest, vertex.uv);
    let a = texel.a * vertex.color.a;
    return vec4f(texel.rgb * vertex.color.rgb * a, a);
}`;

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
    const geometries = new Map();
    const textures = new Map();
    const targets = new Map();
    const colorFormat = format + "-srgb";
    let textureLayout, indexedModule, uniformLayout, sampledLayout, depthPipeline;
    const samplers = new Array(4);
    const defaultPipelines = new Map();
    let memory;
    let serial = 0;
    let closed = false;

    function check() {
        if (status !== OK) throw error ?? new Error("WebGPU bridge closed");
    }

    function createGeometry(key, vertices, vertexCount, indices, indexCount) {
        if (status !== OK) return status;
        if (!memory || geometries.has(key)) return STATE;
        const vertexBytes = vertexCount * vertexStride, indexBytes = indexCount * 4;
        if (!vertexBytes || !indexBytes || Math.max(vertexBytes, indexBytes) > limits.maxBufferSize ||
            Math.max(vertices + vertexBytes, indices + indexBytes) > memory.buffer.byteLength) return RANGE;
        let vertex, index;
        try {
            vertex = device.createBuffer({
                size: vertexBytes, usage: GPUBufferUsage.VERTEX | GPUBufferUsage.COPY_DST,
            });
            index = device.createBuffer({
                size: indexBytes, usage: GPUBufferUsage.INDEX | GPUBufferUsage.COPY_DST,
            });
            queue.writeBuffer(vertex, 0, memory.buffer, vertices, vertexBytes);
            queue.writeBuffer(index, 0, memory.buffer, indices, indexBytes);
            geometries.set(key, { vertex, index, indexCount });
            return OK;
        } catch (cause) {
            vertex?.destroy();
            index?.destroy();
            return fail(BACKEND, cause);
        }
    }

    function releaseGeometry(key) {
        const geometry = geometries.get(key);
        geometry?.vertex.destroy();
        geometry?.index.destroy();
        geometries.delete(key);
    }

    // An explicit layout lets the same texture work with every fragment
    // module, including programs which do not sample the texture.
    function makeTexture(width, height, rgba, samplerFlags = 0) {
        textureLayout ??= device.createBindGroupLayout({ entries: [
            { binding: 0, visibility: GPUShaderStage.FRAGMENT, texture: { sampleType: "float" } },
            { binding: 1, visibility: GPUShaderStage.FRAGMENT, sampler: { type: "filtering" } },
        ] });
        const slot = samplerFlags & 3;
        if (!samplers[slot]) {
            const filter = (slot & 1) ? "linear" : "nearest";
            const address = (slot & 2) ? "repeat" : "clamp-to-edge";
            samplers[slot] = device.createSampler({
                addressModeU: address, addressModeV: address,
                minFilter: filter, magFilter: filter,
            });
        }
        const size = [width, height];
        const texture = device.createTexture({
            size, format: "rgba8unorm-srgb", usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST,
        });
        try {
            // writeTexture copies tightly packed rows directly from WASI memory.
            queue.writeTexture({ texture }, rgba, { bytesPerRow: width * 4 }, size);
            const group = device.createBindGroup({
                layout: textureLayout, entries: [
                    { binding: 0, resource: texture.createView() },
                    { binding: 1, resource: samplers[slot] },
                ],
            });
            return { texture, group };
        } catch (cause) {
            texture.destroy();
            throw cause;
        }
    }

    function createTexture(key, width, height, pointer, samplerFlags = 0) {
        if (status !== OK) return status;
        if (!memory || !key || textures.has(key)) return STATE;
        if (!width || !height || Math.max(width, height) > limits.maxTextureDimension2D ||
            pointer + width * height * 4 > memory.buffer.byteLength) return RANGE;
        try {
            const rgba = new Uint8Array(memory.buffer, pointer, width * height * 4);
            textures.set(key, makeTexture(width, height, rgba, samplerFlags));
            return OK;
        } catch (cause) {
            return fail(BACKEND, cause);
        }
    }

    function releaseTexture(key) {
        textures.get(key)?.texture.destroy();
        textures.delete(key);
    }

    function prepareIndexed(projected) {
        if (!textures.has(0)) textures.set(0, makeTexture(1, 1, new Uint8Array([255, 255, 255, 255])));
        indexedModule ??= device.createShaderModule({ code: indexedShader });
        const matrix = { binding: 1, visibility: GPUShaderStage.VERTEX, buffer: { minBindingSize: 64 } };
        uniformLayout ??= device.createBindGroupLayout({ entries: [matrix] });
        if (projected) {
            sampledLayout ??= device.createBindGroupLayout({ entries: [
                { binding: 0, visibility: GPUShaderStage.FRAGMENT, texture: { sampleType: "depth" } },
                matrix,
            ] });
            // The writable depth attachment must never be in this pass's bind groups.
            depthPipeline ??= makeIndexedPipeline(uniformLayout, indexedModule, true);
        }
        const layout = projected ? sampledLayout : uniformLayout;
        if (!defaultPipelines.has(layout))
            defaultPipelines.set(layout, [
                makeIndexedPipeline(layout, indexedModule, false, 0, true),
                makeIndexedPipeline(layout, indexedModule, false, 1, true),
                makeIndexedPipeline(layout, indexedModule, false, 2, true),
            ]);
        return layout;
    }

    function makeIndexedPipeline(layout, fragment, depthOnly = false, blendMode = 0, builtin = false) {
        const attributes = (first, count, offset) => Array.from({ length: count }, (_, i) => ({
            shaderLocation: first + i, offset: offset + i * 16, format: "float32x4",
        }));
        const vertices = [
            ...attributes(0, 2, 0),
            { shaderLocation: 2, offset: 32, format: "float32x2" },
            { shaderLocation: 3, offset: 40, format: "float32x3" },
            { shaderLocation: 4, offset: 52, format: "float32x4" },
        ];
        const instances = [...attributes(5, 6, 4), ...attributes(11, 5, 104)];
        const blend = blendMode === 1
            ? {
                color: { srcFactor: "one", dstFactor: "one-minus-src-alpha" },
                alpha: { srcFactor: "one", dstFactor: "one-minus-src-alpha" },
            }
            : blendMode === 2
                ? {
                    color: { srcFactor: "one", dstFactor: "one" },
                    alpha: { srcFactor: "one", dstFactor: "one" },
                }
                : undefined;
        const colorTarget = blend ? { format: colorFormat, blend } : { format: colorFormat };
        const entryPoint = depthOnly ? "cutout" : (builtin && blendMode > 0 ? "shadeBlend" : "shade");
        return device.createRenderPipeline({
            layout: device.createPipelineLayout({ bindGroupLayouts: [textureLayout, layout] }),
            vertex: {
                module: indexedModule, entryPoint: depthOnly ? "project" : "transform", buffers: [
                    { arrayStride: vertexStride, attributes: vertices },
                    { arrayStride: drawStride, stepMode: "instance", attributes: instances },
                ],
            },
            fragment: {
                module: fragment, entryPoint,
                targets: depthOnly ? [] : [colorTarget],
            },
            depthStencil: { format: "depth32float", depthWriteEnabled: blendMode === 0, depthCompare: "less" },
        });
    }

    function createIndexed(key, width, height, fragments, count, depthSize) {
        if (status !== OK) return status;
        if (!memory || targets.has(key)) return STATE;
        if (width <= 0 || height <= 0 || Math.max(width, height, depthSize) > limits.maxTextureDimension2D ||
            Math.ceil(width / 64) * 256 * height > maxBytes || fragments + count * 24 > memory.buffer.byteLength)
            return RANGE;
        const sources = [];
        if (count) {
            const descriptors = new DataView(memory.buffer, fragments, count * 24);
            const decoder = new TextDecoder("utf-8", { fatal: true });
            try {
                for (let i = 0; i < count; ++i) {
                    const source = descriptors.getUint32(i * 24 + 16, true);
                    const bytes = descriptors.getUint32(i * 24 + 20, true);
                    if (source + bytes > memory.buffer.byteLength) return RANGE;
                    sources.push(decoder.decode(new Uint8Array(memory.buffer, source, bytes)));
                }
            } catch {
                return INVALID;
            }
        }
        let color, depth, uniform, projected;
        try {
            const layout = prepareIndexed(depthSize > 0);
            const programs = [defaultPipelines.get(layout)];
            for (const code of sources) {
                const mod = device.createShaderModule({ code });
                programs.push([
                    makeIndexedPipeline(layout, mod, false, 0, false),
                    makeIndexedPipeline(layout, mod, false, 1, false),
                    makeIndexedPipeline(layout, mod, false, 2, false),
                ]);
            }
            uniform = device.createBuffer({ size: 64, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST });
            const matrix = { binding: 1, resource: { buffer: uniform } };
            const uniformGroup = device.createBindGroup({ layout: uniformLayout, entries: [matrix] });
            let colorGroup = uniformGroup, projectedView;
            if (depthSize) {
                projected = device.createTexture({
                    size: [depthSize, depthSize], format: "depth32float",
                    usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.TEXTURE_BINDING,
                });
                projectedView = projected.createView();
                colorGroup = device.createBindGroup({
                    layout, entries: [{ binding: 0, resource: projectedView }, matrix],
                });
            }
            const size = [width, height];
            color = device.createTexture({
                size, format: colorFormat, usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC,
            });
            depth = device.createTexture({
                size, format: "depth32float", usage: GPUTextureUsage.RENDER_ATTACHMENT,
            });
            targets.set(key, {
                programs, color, depth, colorView: color.createView(), depthView: depth.createView(),
                uniform, uniformGroup, colorGroup, projected, projectedView,
            });
            return OK;
        } catch (cause) {
            color?.destroy();
            depth?.destroy();
            uniform?.destroy();
            projected?.destroy();
            return fail(BACKEND, cause);
        }
    }

    function releaseIndexed(key) {
        const target = targets.get(key);
        target?.color.destroy();
        target?.depth.destroy();
        target?.uniform.destroy();
        target?.projected?.destroy();
        targets.delete(key);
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
            size, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST,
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

    function blendSlot(flags) {
        if (flags & BLEND_ALPHA) return 1;
        if (flags & BLEND_ADDITIVE) return 2;
        return 0;
    }

    function recordInstances(pass, commands, target, data, start, count, stage) {
        if (!count) return OK;
        const depthPass = stage === 0;
        const overlayPass = stage === 2;
        const mask = depthPass ? CAST_DEPTH : (DEPTH_ONLY | OVERLAY);
        const required = depthPass ? CAST_DEPTH : (overlayPass ? OVERLAY : 0);
        pass.setBindGroup(1, depthPass ? target.uniformGroup : target.colorGroup);
        pass.setVertexBuffer(1, commands, start, count * drawStride);
        let current;
        for (let first = 0; first < count;) {
            const offset = start + first * drawStride;
            const flags = data.getUint32(offset + flagsOffset, true);
            if ((flags & mask) !== required) {
                ++first;
                continue;
            }
            const key = data.getUint32(offset, true);
            const textureKey = data.getUint32(offset + textureOffset, true);
            const fragment = data.getUint32(offset + fragmentOffset, true);
            const blend = depthPass ? 0 : blendSlot(flags);
            const geometry = geometries.get(key);
            const texture = textures.get(textureKey);
            const program = depthPass ? depthPipeline : target.programs[fragment]?.[blend];
            if (!geometry || !texture || !program) return STATE;
            // Batch adjacent visible instances only. The depth pass uses a
            // single cutout program independent of the color fragment.
            let end = first + 1;
            while (end < count) {
                const next = start + end * drawStride;
                const nextFlags = data.getUint32(next + flagsOffset, true);
                if ((nextFlags & mask) !== required ||
                    data.getUint32(next, true) !== key ||
                    data.getUint32(next + textureOffset, true) !== textureKey ||
                    (!depthPass && (data.getUint32(next + fragmentOffset, true) !== fragment ||
                        blendSlot(nextFlags) !== blend))) break;
                ++end;
            }
            if (program !== current) {
                pass.setPipeline(program);
                current = program;
            }
            pass.setBindGroup(0, texture.group);
            pass.setVertexBuffer(0, geometry.vertex);
            pass.setIndexBuffer(geometry.index, "uint32");
            pass.drawIndexed(geometry.indexCount, end - first, 0, 0, first);
            first = end;
        }
        return OK;
    }

    // Native stream layout (stream.h, indexed.c) after the 5-word header and
    // tile table: target key, draw count, clear RGBA, depth-from-clip, draws.
    function drawIndexed(s, encoder, data) {
        const base = 20 + 8 * Math.ceil(s.width / 16) * Math.ceil(s.height / 16);
        const start = base + 88;
        if (start > data.byteLength) return RANGE;
        const target = targets.get(data.getUint32(base, true));
        if (!target || target.color.width !== s.width || target.color.height !== s.height) return STATE;
        const count = data.getUint32(base + 4, true);
        if (start + count * drawStride > data.byteLength) return RANGE;
        const clearValue = new Float32Array(data.buffer, data.byteOffset + base + 8, 4);
        if (count) encoder.copyBufferToBuffer(s.commands, base + 24, target.uniform, 0, 64);
        let hasOverlay = false;
        for (let i = 0; i < count; ++i) {
            if (data.getUint32(start + i * drawStride + flagsOffset, true) & OVERLAY) {
                hasOverlay = true;
                break;
            }
        }
        if (target.projectedView) {
            const projection = encoder.beginRenderPass({
                colorAttachments: [],
                depthStencilAttachment: {
                    view: target.projectedView, depthClearValue: 1, depthLoadOp: "clear", depthStoreOp: "store",
                },
            });
            const result = recordInstances(projection, s.commands, target, data, start, count, 0);
            projection.end();
            if (result !== OK) return result;
        }
        const pass = encoder.beginRenderPass({
            colorAttachments: [{ view: target.colorView, clearValue, loadOp: "clear", storeOp: "store" }],
            depthStencilAttachment: {
                view: target.depthView, depthClearValue: 1, depthLoadOp: "clear", depthStoreOp: "discard",
            },
        });
        let result = recordInstances(pass, s.commands, target, data, start, count, 1);
        pass.end();
        if (result !== OK) return result;
        if (hasOverlay) {
            const overlay = encoder.beginRenderPass({
                colorAttachments: [{ view: target.colorView, loadOp: "load", storeOp: "store" }],
                depthStencilAttachment: {
                    view: target.depthView, depthClearValue: 1, depthLoadOp: "clear", depthStoreOp: "discard",
                },
            });
            result = recordInstances(overlay, s.commands, target, data, start, count, 2);
            overlay.end();
            if (result !== OK) return result;
        }
        // The sRGB attachment encoded linear fragment colors and clears.
        // Canvas now decodes those bytes as its normal premultiplied background.
        encoder.copyTextureToBuffer({ texture: target.color },
            { buffer: s.pixels, bytesPerRow: s.pitch }, [s.width, s.height]);
        if (start + count * drawStride < data.byteLength) drawCanvas(s, encoder, data);
        return OK;
    }

    function drawCanvas(s, encoder, data) {
        s.group ??= device.createBindGroup({
            layout: pipeline.getBindGroupLayout(0),
            entries: [
                { binding: 0, resource: { buffer: s.commands } },
                { binding: 1, resource: { buffer: s.pixels } },
            ],
        });
        const pass = encoder.beginComputePass();
        pass.setPipeline(pipeline);
        pass.setBindGroup(0, s.group);
        // Each listed 16x16 tile takes four 8x8 workgroups.
        const active = data.getUint32(16, true);
        if (active) pass.dispatchWorkgroups(2, 2, active);
        else pass.dispatchWorkgroups(Math.ceil(s.width / 8), Math.ceil(s.height / 8));
        pass.end();
    }

    function submit(s, pointer, bytes) {
        if (!memory || bytes < 20 || bytes > maxBytes || pointer + bytes > memory.buffer.byteLength) return RANGE;
        if (!s.commands || s.commands.size < bytes) {
            const size = Math.min(maxBytes, 2 ** Math.ceil(Math.log2(bytes)));
            const commands = device.createBuffer({
                size, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST |
                    GPUBufferUsage.COPY_SRC | GPUBufferUsage.VERTEX,
            });
            s.commands?.destroy();
            s.commands = commands;
            s.group = null;
        }
        // writeBuffer snapshots the bytes before C releases frame references.
        queue.writeBuffer(s.commands, 0, memory.buffer, pointer, bytes);
        const encoder = device.createCommandEncoder();
        const data = new DataView(memory.buffer, pointer, bytes);
        if (data.getUint32(8, true) & 0x20000000) {
            const result = drawIndexed(s, encoder, data);
            if (result !== OK) return result;
        } else {
            drawCanvas(s, encoder, data);
        }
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
            createGeometry: (id, v, n, i, m) => createGeometry(id >>> 0, v >>> 0, n >>> 0, i >>> 0, m >>> 0),
            releaseGeometry: id => releaseGeometry(id >>> 0),
            createTexture: (id, w, h, ptr, flags) =>
                createTexture(id >>> 0, w >>> 0, h >>> 0, ptr >>> 0, flags >>> 0),
            releaseTexture: id => releaseTexture(id >>> 0),
            createIndexed: (id, w, h, ptr, count, depth) =>
                createIndexed(id >>> 0, w, h, ptr >>> 0, count >>> 0, depth >>> 0),
            releaseIndexed: id => releaseIndexed(id >>> 0),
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
            for (const key of targets.keys()) releaseIndexed(key);
            for (const key of geometries.keys()) releaseGeometry(key);
            for (const key of textures.keys()) releaseTexture(key);
            device.destroy();
        },
    };
}
