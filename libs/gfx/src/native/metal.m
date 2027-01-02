#include "driver.h"
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

static const unsigned char kernel_source[] = {
#embed "composite.metal"
};

/* Keep Objective-C ownership inside this translation unit. The opaque handles
 * crossing the C boundary each carry one retained reference. */
@interface OpticsMetalDevice : NSObject {
  @public
    id<MTLDevice> gpu;
    id<MTL4CommandQueue> queue;
    id<MTLComputePipelineState> pipeline;
    bool lost;
}
@end
@implementation OpticsMetalDevice
@end

@interface OpticsMetalSurface : NSObject {
  @public
    OpticsMetalDevice *owner;
    CAMetalLayer *layer;
    id<CAMetalDrawable> drawable;
    id<MTL4CommandAllocator> allocator;
    id<MTL4CommandBuffer> commands;
    id<MTL4ArgumentTable> arguments;
    id<MTLResidencySet> residency;
    id<MTLBuffer> input, pixels;
    native_extent extent;
}
@end
@implementation OpticsMetalSurface
@end

optics_gfx_result native_open(const optics_gfx_device_desc *o, native_device **out) {
    @autoreleasepool {
        *out = nullptr;
        if (o->presentation && o->presentation != OPTICS_GFX_NATIVE_SURFACE_COCOA)
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        if (o->validation == OPTICS_GFX_VALIDATION_ON &&
            ![NSProcessInfo.processInfo.environment[@"MTL_DEBUG_LAYER"] boolValue])
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        OpticsMetalDevice *d = [OpticsMetalDevice new];
        d->gpu = MTLCreateSystemDefaultDevice();
        if (![d->gpu supportsFamily:MTLGPUFamilyMetal4])
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        d->queue = [d->gpu newMTL4CommandQueue];
        NSError *error = nil;
        id<MTL4Compiler> compiler = [d->gpu newCompilerWithDescriptor:[MTL4CompilerDescriptor new]
                                                                error:&error];
        MTL4LibraryDescriptor *source = [MTL4LibraryDescriptor new];
        MTLCompileOptions *compileOptions = [MTLCompileOptions new];
        compileOptions.languageVersion = MTLLanguageVersion4_0;
        source.options = compileOptions;
        source.source = [[NSString alloc] initWithBytes:kernel_source
                                                 length:sizeof kernel_source
                                               encoding:NSUTF8StringEncoding];
        id<MTLLibrary> library = [compiler newLibraryWithDescriptor:source error:&error];
        if (library) {
            MTL4LibraryFunctionDescriptor *fn = [MTL4LibraryFunctionDescriptor new];
            fn.library = library;
            fn.name = @"opticsComposite";
            MTL4ComputePipelineDescriptor *desc = [MTL4ComputePipelineDescriptor new];
            desc.computeFunctionDescriptor = fn;
            d->pipeline = [compiler newComputePipelineStateWithDescriptor:desc
                                                      compilerTaskOptions:nil
                                                                    error:&error];
        }
        if (!d->queue || !d->pipeline) {
            if (o->log && error)
                o->log(OPTICS_GFX_LOG_ERROR, "Metal", 0, "%s",
                       error.localizedDescription.UTF8String, o->log_user);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
        *out = (__bridge_retained native_device *)d;
        return OPTICS_GFX_OK;
    }
}
void native_close(native_device *d) {
    if (d)
        CFRelease((CFTypeRef)d);
}
optics_gfx_result native_resize(native_surface *surface, native_extent e) {
    OpticsMetalSurface *s = (__bridge OpticsMetalSurface *)surface;
    id<MTLBuffer> buffer = [s->owner->gpu newBufferWithLength:(NSUInteger)e.pitch * e.height
                                                      options:MTLResourceStorageModeShared];
    if (!buffer)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    s->drawable = nil;
    s->pixels = buffer;
    s->extent = e;
    s->layer.drawableSize = CGSizeMake(e.width, e.height);
    return OPTICS_GFX_OK;
}
optics_gfx_result native_create(native_device *device, const native_surface_config *config,
                                native_surface **out) {
    const optics_gfx_surface_native_desc *w = config->window;
    native_extent e = config->extent;
    @autoreleasepool {
        if (w && (w->kind != OPTICS_GFX_NATIVE_SURFACE_COCOA || !w->handle_a))
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        OpticsMetalDevice *d = (__bridge OpticsMetalDevice *)device;
        OpticsMetalSurface *s = [OpticsMetalSurface new];
        s->owner = d;
        if (w) {
            s->layer = (__bridge CAMetalLayer *)w->handle_a;
            s->layer.device = d->gpu;
            s->layer.displaySyncEnabled = config->vsync;
            s->layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
            s->layer.framebufferOnly = NO;
            s->layer.maximumDrawableCount = 2;
            s->layer.allowsNextDrawableTimeout = YES;
        }
        s->allocator = [d->gpu newCommandAllocator];
        s->commands = [d->gpu newCommandBuffer];
        MTL4ArgumentTableDescriptor *desc = [MTL4ArgumentTableDescriptor new];
        desc.maxBufferBindCount = 2;
        s->arguments = [d->gpu newArgumentTableWithDescriptor:desc error:nullptr];
        s->residency = [d->gpu newResidencySetWithDescriptor:[MTLResidencySetDescriptor new]
                                                       error:nullptr];
        if (!s->allocator || !s->commands || !s->arguments || !s->residency)
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        optics_gfx_result r = native_resize((__bridge native_surface *)s, e);
        if (r == OPTICS_GFX_OK)
            *out = (__bridge_retained native_surface *)s;
        return r;
    }
}
void native_destroy(native_surface *s) {
    if (s)
        CFRelease((CFTypeRef)s);
}
optics_gfx_result native_submit(native_surface *surface, uint32_t *data, size_t bytes, bool read) {
    (void)read;
    @autoreleasepool {
        OpticsMetalSurface *s = (__bridge OpticsMetalSurface *)surface;
        OpticsMetalDevice *d = s->owner;
        if (d->lost)
            return OPTICS_GFX_ERROR_DEVICE_LOST;
        if (s->input.length < bytes)
            s->input = [d->gpu newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        if (!s->input)
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        memcpy(s->input.contents, data, bytes);
        native_extent e = s->extent;
        s->drawable = nil;
        if (s->layer) {
            s->drawable = [s->layer nextDrawable];
            if (!s->drawable)
                return OPTICS_GFX_ERROR_TIMEOUT;
            if (s->drawable.texture.width != e.width || s->drawable.texture.height != e.height) {
                s->drawable = nil;
                return OPTICS_GFX_ERROR_SURFACE_LOST;
            }
        }
        [s->allocator reset];
        [s->residency removeAllAllocations];
        [s->residency addAllocation:s->input];
        [s->residency addAllocation:s->pixels];
        [s->residency commit];
        [s->arguments setAddress:s->input.gpuAddress atIndex:0];
        [s->arguments setAddress:s->pixels.gpuAddress atIndex:1];
        id<MTL4CommandBuffer> command = s->commands;
        [command beginCommandBufferWithAllocator:s->allocator];
        [command useResidencySet:s->residency];
        if (s->layer)
            [command useResidencySet:s->layer.residencySet];
        id<MTL4ComputeCommandEncoder> encoder = [command computeCommandEncoder];
        if (!encoder) {
            [command endCommandBuffer];
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
        [encoder setComputePipelineState:d->pipeline];
        [encoder setArgumentTable:s->arguments];
        [encoder dispatchThreads:MTLSizeMake(e.width, e.height, 1)
            threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
        if (s->drawable) {
            [encoder barrierAfterEncoderStages:MTLStageDispatch
                           beforeEncoderStages:MTLStageBlit
                             visibilityOptions:MTL4VisibilityOptionDevice];
            [encoder copyFromBuffer:s->pixels
                       sourceOffset:0
                  sourceBytesPerRow:e.pitch
                sourceBytesPerImage:e.pitch * e.height
                         sourceSize:MTLSizeMake(e.width, e.height, 1)
                          toTexture:s->drawable.texture
                   destinationSlice:0
                   destinationLevel:0
                  destinationOrigin:MTLOriginMake(0, 0, 0)];
        }
        [encoder endEncoding];
        [command endCommandBuffer];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block bool success = false;
        MTL4CommitOptions *options = [MTL4CommitOptions new];
        [options addFeedbackHandler:^(id<MTL4CommitFeedback> feedback) {
          success = feedback.error == nil;
          dispatch_semaphore_signal(done);
        }];
        if (s->drawable)
            [d->queue waitForDrawable:s->drawable];
        [d->queue commit:&command count:1 options:options];
        if (s->drawable)
            [d->queue signalDrawable:s->drawable];
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) ||
            !success) {
            d->lost = true;
            return OPTICS_GFX_ERROR_DEVICE_LOST;
        }
        return OPTICS_GFX_OK;
    }
}
optics_gfx_result native_present(native_surface *surface) {
    OpticsMetalSurface *s = (__bridge OpticsMetalSurface *)surface;
    if (!s->drawable)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    [s->drawable present];
    s->drawable = nil;
    return OPTICS_GFX_OK;
}
optics_gfx_result native_read(native_surface *surface, optics_gfx_readback_region r, void *out) {
    OpticsMetalSurface *s = (__bridge OpticsMetalSurface *)surface;
    native_unpack(s->pixels.contents, s->extent, r, out);
    return OPTICS_GFX_OK;
}

optics_gfx_result native_prepare_readback(native_surface *surface) {
    (void)surface;
    /* The persistent output is already in shared storage. */
    return OPTICS_GFX_OK;
}
optics_gfx_result native_allocate(native_device *device, const optics_gfx_buffer_desc *o,
                                  native_buffer *out) {
    OpticsMetalDevice *d = (__bridge OpticsMetalDevice *)device;
    bool host = o->location == OPTICS_GFX_BUFFER_HOST_VISIBLE ||
                o->location == OPTICS_GFX_BUFFER_HOST_CACHED;
    id<MTLBuffer> b = o->initial_data
                          ? [d->gpu newBufferWithBytes:o->initial_data
                                                length:o->size
                                               options:MTLResourceStorageModeShared]
                          : [d->gpu newBufferWithLength:o->size
                                                options:host ? MTLResourceStorageModeShared
                                                             : MTLResourceStorageModePrivate];
    if (!b)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    out->resource = (__bridge_retained void *)b;
    out->address = b.gpuAddress;
    if (host)
        out->mapped = b.contents;
    return OPTICS_GFX_OK;
}
void native_free(native_buffer *b) {
    CFRelease((CFTypeRef)b->resource);
}
