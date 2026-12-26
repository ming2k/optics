/* AppKit window control, scheduling and drag source. */
#include "cocoa/internal.h"

void optics_window_request_animation_frame_cocoa(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (pl)
        pl->animation_frame_requested = true;
}

void optics_window_schedule_wake_ms_cocoa(uint32_t delay_ms) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl)
        return;
    pl->wake_deadline_ns =
        optics_window_wake_merge(pl->wake_deadline_ns, optics_window_now_ns(), delay_ms);
}

void optics_window_record_mark_static_cocoa(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (pl)
        pl->record_static = true;
}

void optics_window_request_frame_skip_render_cocoa(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (pl)
        pl->frame_skip_render = true;
}

/* All optics_window_* APIs operate on cocoa_active_platform() — the platform the active
 * optics_window_run call owns. They are documented as thread-affine to
 * optics_window_run and a no-op when no app is active. */

OPTICS_WINDOW_API void optics_window_minimize(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (pl && pl->window)
        [pl->window miniaturize:nil];
}

OPTICS_WINDOW_API void optics_window_maximize(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (pl && pl->window && ![pl->window isZoomed])
        [pl->window zoom:nil];
}

OPTICS_WINDOW_API void optics_window_unmaximize(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (pl && pl->window && [pl->window isZoomed])
        [pl->window zoom:nil];
}

OPTICS_WINDOW_API void optics_window_fullscreen(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->window)
        return;
    if (([pl->window styleMask] & NSWindowStyleMaskFullScreen) == 0)
        [pl->window toggleFullScreen:nil];
}

OPTICS_WINDOW_API void optics_window_unfullscreen(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->window)
        return;
    if (([pl->window styleMask] & NSWindowStyleMaskFullScreen) != 0)
        [pl->window toggleFullScreen:nil];
}

OPTICS_WINDOW_API void optics_window_restore(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->window)
        return;
    if ([pl->window isMiniaturized])
        [pl->window deminiaturize:nil];
    if (([pl->window styleMask] & NSWindowStyleMaskFullScreen) != 0)
        [pl->window toggleFullScreen:nil];
    if ([pl->window isZoomed])
        [pl->window zoom:nil];
}

OPTICS_WINDOW_API void optics_window_focus(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->window)
        return;
    [NSApp activateIgnoringOtherApps:YES];
    [pl->window makeKeyAndOrderFront:nil];
}

OPTICS_WINDOW_API void optics_window_close(void) {
    if (optics_window_headless__active()) {
        optics_window_headless__close();
        return;
    }
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (pl)
        pl->running = false;
}

OPTICS_WINDOW_API optics_window_state optics_window_get_state(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->window || optics_window_headless__active())
        return (optics_window_state){};
    return (optics_window_state){
        .decoration = OPTICS_WINDOW_DECORATION_NATIVE,
        .maximized = [pl->window isZoomed],
        .fullscreen = ([pl->window styleMask] & NSWindowStyleMaskFullScreen) != 0,
        .activated = [pl->window isKeyWindow],
        .can_minimize = true,
        .can_maximize = true,
    };
}

OPTICS_WINDOW_API void optics_window_start_move(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->window)
        return;
    NSEvent *current_event = [NSApp currentEvent];
    if (current_event)
        [pl->window performWindowDragWithEvent:current_event];
}

OPTICS_WINDOW_API void optics_window_set_title(const char *title) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->window || !title)
        return;
    NSString *ns = [NSString stringWithUTF8String:title];
    if (ns)
        [pl->window setTitle:ns];
}

OPTICS_WINDOW_API void optics_window_set_min_size(const optics_window_set_min_size_opts *opts) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->window || !opts)
        return;
    pl->min_w = opts->width;
    pl->min_h = opts->height;
    /* {0,0} is AppKit's "no minimum" sentinel, matching the 0-clears
     * convention of window/window.h. */
    [pl->window setContentMinSize:NSMakeSize(opts->width > 0 ? opts->width : 0,
                                             opts->height > 0 ? opts->height : 0)];
}

OPTICS_WINDOW_API void optics_window_set_max_size(const optics_window_set_max_size_opts *opts) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->window || !opts)
        return;
    pl->max_w = opts->width;
    pl->max_h = opts->height;
    /* AppKit has no "no maximum" sentinel; FLT_MAX is the de-facto one. */
    [pl->window setContentMaxSize:NSMakeSize(opts->width > 0 ? opts->width : FLT_MAX,
                                             opts->height > 0 ? opts->height : FLT_MAX)];
}

OPTICS_WINDOW_API bool optics_window_get_geometry(int32_t *out_width, int32_t *out_height) {
    if (optics_window_headless__active())
        return optics_window_headless__get_geometry(out_width, out_height);
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl)
        return false;
    if (out_width)
        *out_width = pl->width;
    if (out_height)
        *out_height = pl->height;
    return true;
}

OPTICS_WINDOW_API int optics_window_dnd_start(const optics_window_dnd_source *source) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (!pl || !pl->view || !source)
        return -1;

    pl->drag_source = *source;
    pl->drag_active = true;

    NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
    if (source->static_text && source->static_text_len) {
        NSString *str = [[NSString alloc] initWithBytes:source->static_text
                                                 length:source->static_text_len
                                               encoding:NSUTF8StringEncoding];
        if (str) {
            [item setString:str forType:NSPasteboardTypeString];
        }
    }

    NSDraggingItem *dragItem = [[NSDraggingItem alloc] initWithPasteboardWriter:item];
    NSRect frame = NSMakeRect(0, 0, 32, 32);
    [dragItem setDraggingFrame:frame contents:[[NSImage alloc] initWithSize:NSMakeSize(16, 16)]];

    NSEvent *event = [NSApp currentEvent];
    if (!event)
        return -1;

    [pl->view beginDraggingSessionWithItems:@[ dragItem ] event:event source:pl->view];
    return 0;
}

OPTICS_WINDOW_API bool optics_window_dnd_is_active(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    return pl && pl->drag_active;
}

OPTICS_WINDOW_API void optics_window_dnd_cancel(void) {
    OpticsWindowPlatform *pl = cocoa_active_platform();
    if (pl)
        pl->drag_active = false;
}
