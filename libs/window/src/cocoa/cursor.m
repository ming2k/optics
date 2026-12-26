/* AppKit cursor images and view-scoped cursor selection. */
#include "cocoa/internal.h"

/* Map the public cursor enum to the AppKit stock cursor. OPTICS_WINDOW_CURSOR_BUSY
 * has no public AppKit equivalent (the spinning beach ball is not
 * settable); fall back to the arrow, as documented here. */
static NSCursor *cursor_for(optics_window_cursor c) {
    switch (c) {
    case OPTICS_WINDOW_CURSOR_TEXT:
        return [NSCursor IBeamCursor];
    case OPTICS_WINDOW_CURSOR_POINTER:
        return [NSCursor pointingHandCursor];
    case OPTICS_WINDOW_CURSOR_BUSY:
        return [NSCursor arrowCursor]; /* documented fallback — no public busy cursor */
    case OPTICS_WINDOW_CURSOR_CROSSHAIR:
        return [NSCursor crosshairCursor];
    case OPTICS_WINDOW_CURSOR_NOT_ALLOWED:
        return [NSCursor operationNotAllowedCursor];
    case OPTICS_WINDOW_CURSOR_RESIZE_EW:
        return [NSCursor columnResizeCursor];
    case OPTICS_WINDOW_CURSOR_RESIZE_NS:
        return [NSCursor rowResizeCursor];
    case OPTICS_WINDOW_CURSOR_GRAB:
        return [NSCursor openHandCursor];
    case OPTICS_WINDOW_CURSOR_GRABBING:
        return [NSCursor closedHandCursor];
    case OPTICS_WINDOW_CURSOR_RESIZE_NWSE:
        return [NSCursor frameResizeCursorFromPosition:NSCursorFrameResizePositionTopLeft
                                          inDirections:NSCursorFrameResizeDirectionsAll];
    case OPTICS_WINDOW_CURSOR_RESIZE_NESW:
        return [NSCursor frameResizeCursorFromPosition:NSCursorFrameResizePositionTopRight
                                          inDirections:NSCursorFrameResizeDirectionsAll];
    case OPTICS_WINDOW_CURSOR_MOVE:
        return [NSCursor closedHandCursor];
    case OPTICS_WINDOW_CURSOR_COPY:
        return [NSCursor dragCopyCursor];
    case OPTICS_WINDOW_CURSOR_ZOOM_IN:
        return [NSCursor zoomInCursor];
    case OPTICS_WINDOW_CURSOR_ZOOM_OUT:
        return [NSCursor zoomOutCursor];
    case OPTICS_WINDOW_CURSOR_HIDDEN:
        return cocoa_active_platform()->transparent_cursor;
    case OPTICS_WINDOW_CURSOR_DEFAULT:
    default:
        return [NSCursor arrowCursor];
    }
}

static cursor_resource *cocoa_create_cursor(const optics_window_cursor_image_opts *opts,
                                            int32_t bytes) {
    (void)bytes;
    NSSize logical = NSMakeSize(opts->width, opts->height);
    NSImage *image = [[NSImage alloc] initWithSize:logical];
    if (!image)
        return nullptr;
    for (uint32_t i = 0; i < opts->count; ++i) {
        NSInteger w = opts->width * (i + 1), h = opts->height * (i + 1);
        NSBitmapImageRep *rep = [[NSBitmapImageRep alloc]
            initWithBitmapDataPlanes:nullptr
                          pixelsWide:w
                          pixelsHigh:h
                       bitsPerSample:8
                     samplesPerPixel:4
                            hasAlpha:YES
                            isPlanar:NO
                      colorSpaceName:NSDeviceRGBColorSpace
                        bitmapFormat:NSBitmapFormatAlphaFirst |
                                     NSBitmapFormatThirtyTwoBitLittleEndian
                         bytesPerRow:4 * w
                        bitsPerPixel:32];
        if (!rep.bitmapData)
            return nullptr;
        memcpy(rep.bitmapData, opts->variants[i], opts->byte_counts[i]);
        rep.size = logical;
        [image addRepresentation:rep];
    }
    NSCursor *cursor =
        [[NSCursor alloc] initWithImage:image
                                hotSpot:NSMakePoint(opts->hotspot_x, opts->hotspot_y)];
    return (__bridge_retained cursor_resource *)cursor;
}

static void cocoa_destroy_cursor(cursor_resource *image) {
    NSCursor *cursor = (__bridge_transfer NSCursor *)image;
    if ([NSCursor currentCursor] == cursor)
        [[NSCursor arrowCursor] set];
}

void cocoa_apply_cursor(cursor_selection selected) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->cursor_inside)
        return;
    NSCursor *cursor =
        selected.image ? (__bridge NSCursor *)selected.image : cursor_for(selected.shape);
    [cursor set];
}

void cocoa_cursor_begin(OpticsWindowPlatform *pl) {
    /* Avoid the process-wide hide/unhide stack. Scope invisibility to this view. */
    const uint8_t blank[4] = {};
    pl->transparent_cursor = (__bridge_transfer NSCursor *)cocoa_create_cursor(
        &(optics_window_cursor_image_opts){.width = 1,
                                           .height = 1,
                                           .count = 1,
                                           .variants = {blank},
                                           .byte_counts = {sizeof blank}},
        sizeof blank);
    optics_window_cursor_begin(
        (cursor_backend){cocoa_create_cursor, cocoa_destroy_cursor, cocoa_apply_cursor});
}
