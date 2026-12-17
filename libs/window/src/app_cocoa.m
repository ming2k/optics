/* app_cocoa.m — native macOS Cocoa window + Vulkan (Metal, via gfx) +
 * optics_window_input. Mirrors app_wayland.c section-for-section:
 *
 *   connection → window → pointer → keyboard → IME → clipboard → frame
 *   pacing → run/teardown.
 *
 * Pure AppKit: a hand-rolled NSApplication loop (no NSApplicationMain) so the
 * frame-pacing policy stays identical to the other backends (ADR-0044). The
 * view is layer-backed by a CAMetalLayer and the Vulkan surface is created
 * with VK_EXT_metal_surface (MoltenVK). Pointer and keyboard events are
 * folded into one optics_window_input per frame (ADR-0029).
 *
 * Compiled with ARC (see the darwin branch in libs/window/meson.build).
 *
 * ============================================================================
 *  UNVERIFIED ASSUMPTIONS (written on Linux without an Apple SDK; each needs
 *  on-hardware confirmation — see the task report):
 * ============================================================================
 *  1. nextEventMatchingMask:untilDate:inMode:dequeue: in NSDefaultRunLoopMode
 *     is our only wait primitive. Cross-thread wakeups use a posted
 *     NSEventTypeApplicationDefined event (postEvent:atStart: is documented
 *     by Apple as safe to call from any thread) instead of the
 *     CFRunLoopPerformBlock recipe in platform_wakeup.h: a PerformBlock
 *     scheduled on the main run loop would run during the wait but would NOT
 *     make nextEventMatchingMask return, so in the fully-idle state
 *     (distantFuture deadline) the frame loop would never wake to apply the
 *     posted change. The posted event both wakes the wait and gives the
 *     dispatch site a place to call optics_window_platform_wakeup_drain(). Semantics
 *     match the header contract (kick wakes the loop; drain runs queued
 *     callbacks on the loop thread).
 *  2. NSTextInputContext.handleEvent: drives the IME synchronously: it
 *     invokes our NSTextInputClient callbacks (insertText: / setMarkedText:…)
 *     before returning. keyDown: always forwards the ui key event unless a
 *     composition was active (the IME owns the key stream then), and skips
 *     manual text generation only when insertText: already delivered the
 *     text for that key — so a plain letter is both a ui key event and
 *     ui text, exactly like the Wayland backend.
 *  3. A layer-backed (wantsLayer=YES + makeBackingLayer) flipped view gets
 *     correct MoltenVK presentation orientation (AppKit marks the backing
 *     layer's contents as flipped; MoltenVK is expected to honour that). If
 *     the frame presents upside down on hardware, drop isFlipped and flip
 *     input Y coordinates manually instead.
 *  4. Key ids come from the shared keymap (platform_keymap.h, ADR-0202):
 *     named keys by hardware key code (kVK_*), every other key by
 *     charactersByApplyingModifiers:0 — the unmodified character, the same
 *     input Wayland's level-0 keysym and Win32's MAPVK_VK_TO_CHAR supply.
 *  5. firstRectForCharacterRange:actualRange: returns screen coordinates via
 *     convertRect:toView:nil + convertRectToScreen:, which already account
 *     for the flipped view — no manual screen-height flip is applied.
 *  6. activateIgnoringOtherApps: (deprecated in macOS 14) still works; the
 *     14+ replacement (activateWithOptions:) would need an SDK-conditional
 *     call site. No menu bar is created: without an .app bundle the app is
 *     usable but Cmd+Q / Cmd+W key equivalents do nothing.
 *  7. Minimum supported runtime is macOS 10.15 (charactersByApplyingModifiers:;
 *     NSApplication.effectiveAppearance, NSTextInputClient as used here,
 *     clock_gettime).
 *  8. During a live window resize AppKit runs its own modal tracking loop;
 *     our frame loop stalls and the existing CAMetalLayer drawable is
 *     stretched until the drag ends (windowDidResize: re-fits the
 *     swapchain). This matches the simplest GLFW-style behaviour.
 *  9. cfg->app_id is unused on macOS (the bundle owns the app identity).
 */

#import <Carbon/Carbon.h> /* kVK_* key codes only: pins the shared keymap */
#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

#include "a11y_prefs_internal.h"
#include "display_pacer.h"
#include "frame_capture.h"
#include "frame_mailbox.h"
#include "platform_input.h"
#include "platform_internal.h"
#include "platform_keymap.h"
#include "platform_text.h"
#include "platform_wakeup.h"
#include "theme_watch_internal.h"
#include "ui_host.h"

#include <optics/window/a11y.h>
#include <optics/window/a11y_prefs.h>
#include <optics/window/cursor.h>
#include <optics/window/dnd.h>
#include <optics/window/state.h>
#include <optics/window/theme.h>

#include <optics/gfx.h>
#include <optics/gfx/vulkan.h>

#include <vulkan/vulkan.h>
#include <vulkan/vulkan_metal.h> /* vkCreateMetalSurfaceEXT (MoltenVK) */

#include <dispatch/dispatch.h>
#include <float.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* ApplicationDefined event subtypes (NSEvent.subtype is a short — keep the
 * constants small positive integers). */
static const NSInteger kIrisEventSubtypeWakeup = 0x4952; /* 'IR' — wakeup seam */
static const NSInteger kIrisEventSubtypePaste = 0x4950;  /* 'IP' — clipboard   */

/* ------------------------------------------------------------------ */
/*  Accumulated input, drained into one optics_window_input per frame             */
/* ------------------------------------------------------------------ */

typedef struct cp_accum {
    double cx, cy;                            /* latest cursor, view-local (top-left) */
    bool down[OPTICS_WINDOW_BUTTON_COUNT];    /* held state (persists)                */
    bool pressed[OPTICS_WINDOW_BUTTON_COUNT]; /* edges this frame                     */
    bool released[OPTICS_WINDOW_BUTTON_COUNT];
    double scroll_x, scroll_y;               /* wheel steps this frame               */
    double scroll_px_x, scroll_px_y;         /* precise (trackpad) points this frame */
    uint32_t mods;                           /* level state (persists)               */
    char text[256];                          /* committed text this frame; must match
                                               optics_window_input.text_utf8 (static_assert below) */
    char preedit[OPTICS_WINDOW_PREEDIT_MAX]; /* IME preedit string (level state)     */
    uint32_t preedit_cursor;                 /* caret byte offset in preedit         */
    uint32_t preedit_sel_lo;                 /* selection byte range in preedit      */
    uint32_t preedit_sel_hi;
    optics_window_key_event keys[OPTICS_WINDOW_INPUT_MAX_KEYS];
    uint32_t key_count;
} cp_accum;

/* The staging buffers feed optics_window_input by whole-buffer memcpy in
 * drain_input; pin the sizes so a ui-side change fails at compile time
 * instead of over-reading the accumulator (the wayland backend carries
 * the same guards). */
static_assert(sizeof((cp_accum *)0)->text == sizeof((optics_window_input *)0)->text_utf8,
              "cp_accum.text must match optics_window_input.text_utf8");
static_assert(sizeof((cp_accum *)0)->preedit == sizeof((optics_window_input *)0)->preedit_utf8,
              "cp_accum.preedit must match optics_window_input.preedit_utf8");

/* ------------------------------------------------------------------ */
/*  Platform state                                                       */
/* ------------------------------------------------------------------ */

@class OpticsWindowView;

static int64_t cocoa_query_refresh_ns(NSWindow *window);

/* One ObjC object owns all per-app state. Using an NSObject (not a C struct
 * of ObjC pointers) keeps every NS reference ARC-managed; the C POD fields
 * live in @public ivars so the code stays shaped like app_wayland.c. */
@interface OpticsWindowPlatform : NSObject {
  @public
    NSWindow *window;
    OpticsWindowView *view;
    id win_delegate; /* OpticsWindowDelegate *, kept opaque to dodge the cycle */

    const optics_window_ui_host *ui; /* live UI host; null before start / after teardown */
    optics_window_ui_frame ui_frame; /* report of the most recent UI frame */

    int width, height;   /* window content size in *logical* pixels      */
    float scale;         /* current backing scale (device px per point)  */
    float pending_scale; /* last reported backingScaleFactor, 0 = none */

    int min_w, min_h; /* size hints last sent to the window            */
    int max_w, max_h; /* 0 = no limit                                   */

    bool running;
    bool resized;                   /* size or scale changed -> resize swap  */
    bool animation_frame_requested; /* host asked for active-rate follow-up */
    int64_t wake_deadline_ns;       /* earliest host-scheduled wake deadline; 0 = none */
    bool record_static;             /* host declared this frame's canvas static */
    bool frame_skip_render;         /* host asked to skip rendering but keep the active cadence */
    int64_t refresh_ns;             /* learned display period; 0 = unknown   */
    bool theme_watching;
    bool a11y_prefs_watching;
    bool a11y_running;

    optics_window_cursor host_cursor;      /* last explicit optics_window_set_cursor value    */
    optics_window_cursor effective_cursor; /* host override, else ui widget hint   */

    NSString *pending_paste; /* clipboard text awaiting async optics_ui_paste     */

    /* Drag-and-drop state (ADR-0086) */
    optics_window_dnd_source drag_source;
    bool drag_active;

    /* Decoupled Presentation Engine (ADR-0124) */
    optics_window_frame_mailbox mailbox;
    pthread_t present_thread;
    dispatch_semaphore_t present_sem;
    _Atomic(bool) presenter_running;
    bool has_presenter_thread;

    cp_accum acc;
}
@end

@implementation OpticsWindowPlatform
@end

/* Declared before the context-free helpers and drag/clipboard callbacks
 * that message the view; the implementation follows much later. */
@interface OpticsWindowView : NSView <NSTextInputClient, NSDraggingDestination, NSDraggingSource> {
  @public
    /* Owned by optics_window_run_cocoa for the whole view lifetime; the view is
     * torn down first, so a weak back-pointer is safe. */
    __unsafe_unretained OpticsWindowPlatform *_platform;
    NSString *_marked_text;         /* live IME composition, nil when none          */
    NSRange _selected_in_marked;    /* caret/selection inside _marked_text     */
    bool _ime_delivered_this_event; /* insertText/setMarkedText fired during
                                     * the current keyDown: dispatch         */
}
- (instancetype)initWithFrame:(NSRect)frame platform:(OpticsWindowPlatform *)pl;
- (void)irisUpdateMetalLayer;
@end

/* optics_window_set_cursor is a public, context-free API; it reaches the active
 * app's platform through this single static pointer. Set at the top of
 * optics_window_run_cocoa, cleared at exit. Documented as thread-affine:
 * callers must drive it from the same thread that runs optics_window_run. */
static OpticsWindowPlatform *g_active_pl = nil;

void optics_window_request_animation_frame_cocoa(void) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (pl)
        pl->animation_frame_requested = true;
}

void optics_window_schedule_wake_ms_cocoa(uint32_t delay_ms) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (!pl)
        return;
    pl->wake_deadline_ns =
        optics_window_wake_merge(pl->wake_deadline_ns, optics_window_now_ns(), delay_ms);
}

void optics_window_record_mark_static_cocoa(void) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (pl)
        pl->record_static = true;
}

void optics_window_request_frame_skip_render_cocoa(void) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (pl)
        pl->frame_skip_render = true;
}

/* ------------------------------------------------------------------ */
/*  Cursor (NSCursor)                                                  */
/* ------------------------------------------------------------------ */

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
        return [NSCursor resizeLeftRightCursor];
    case OPTICS_WINDOW_CURSOR_RESIZE_NS:
        return [NSCursor resizeUpDownCursor];
    case OPTICS_WINDOW_CURSOR_GRAB:
        return [NSCursor openHandCursor];
    case OPTICS_WINDOW_CURSOR_GRABBING:
        return [NSCursor closedHandCursor];
    case OPTICS_WINDOW_CURSOR_DEFAULT:
    default:
        return [NSCursor arrowCursor];
    }
}

/* Apply the effective cursor immediately. AppKit only honours -[NSCursor set]
 * while the pointer is over one of our windows during event processing; we
 * call this from the cursorUpdate:/mouseEntered: tracking events, from
 * optics_window_set_cursor, and from the per-frame hint follow-up, so the effective
 * change lands on the next pointer event at the latest. */
static void cursor_apply(OpticsWindowPlatform *pl) {
    [cursor_for(pl->effective_cursor) set];
}

/* Effective cursor: an explicit host optics_window_set_cursor wins; while it is
 * DEFAULT, follow the semantic hint of the ui widget under the pointer
 * (I-beam over text fields, hand over clickable elements, …). Same policy
 * as the Win32 backend. Returns true when the effective cursor changed. */
static bool cursor_follow_hint(OpticsWindowPlatform *pl) {
    optics_window_cursor eff = pl->host_cursor;
    if (eff == OPTICS_WINDOW_CURSOR_DEFAULT && pl->ui)
        eff = pl->ui_frame.cursor;
    if (eff == pl->effective_cursor)
        return false;
    pl->effective_cursor = eff;
    return true;
}

/* Public API. No-op before optics_window_run starts or after it exits. */
OPTICS_WINDOW_API void optics_window_set_cursor(optics_window_cursor cursor) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (!pl)
        return;
    if (cursor < OPTICS_WINDOW_CURSOR_DEFAULT)
        cursor = OPTICS_WINDOW_CURSOR_DEFAULT;
    if (cursor == pl->host_cursor)
        return;
    pl->host_cursor = cursor;
    if (cursor_follow_hint(pl))
        cursor_apply(pl);
}

/* ------------------------------------------------------------------ */
/*  Window state (window/window.h)                                       */
/* ------------------------------------------------------------------ */

/* All optics_window_* APIs operate on g_active_pl — the platform the active
 * optics_window_run call owns. They are documented as thread-affine to
 * optics_window_run and a no-op when no app is active. */

OPTICS_WINDOW_API void optics_window_minimize(void) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (pl && pl->window)
        [pl->window miniaturize:nil];
}

OPTICS_WINDOW_API void optics_window_maximize(void) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (pl && pl->window && ![pl->window isZoomed])
        [pl->window zoom:nil];
}

OPTICS_WINDOW_API void optics_window_unmaximize(void) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (pl && pl->window && [pl->window isZoomed])
        [pl->window zoom:nil];
}

OPTICS_WINDOW_API void optics_window_fullscreen(void) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (!pl || !pl->window)
        return;
    if (([pl->window styleMask] & NSWindowStyleMaskFullScreen) == 0)
        [pl->window toggleFullScreen:nil];
}

OPTICS_WINDOW_API void optics_window_unfullscreen(void) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (!pl || !pl->window)
        return;
    if (([pl->window styleMask] & NSWindowStyleMaskFullScreen) != 0)
        [pl->window toggleFullScreen:nil];
}

OPTICS_WINDOW_API void optics_window_restore(void) {
    OpticsWindowPlatform *pl = g_active_pl;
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
    OpticsWindowPlatform *pl = g_active_pl;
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
    OpticsWindowPlatform *pl = g_active_pl;
    if (pl)
        pl->running = false;
}

OPTICS_WINDOW_API void optics_window_start_move(void) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (!pl || !pl->window)
        return;
    NSEvent *current_event = [NSApp currentEvent];
    if (current_event)
        [pl->window performWindowDragWithEvent:current_event];
}

OPTICS_WINDOW_API void optics_window_set_title(const char *title) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (!pl || !pl->window || !title)
        return;
    NSString *ns = [NSString stringWithUTF8String:title];
    if (ns)
        [pl->window setTitle:ns];
}

OPTICS_WINDOW_API void optics_window_set_min_size(const optics_window_set_min_size_opts *opts) {
    OpticsWindowPlatform *pl = g_active_pl;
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
    OpticsWindowPlatform *pl = g_active_pl;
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
    OpticsWindowPlatform *pl = g_active_pl;
    if (!pl)
        return false;
    if (out_width)
        *out_width = pl->width;
    if (out_height)
        *out_height = pl->height;
    return true;
}

OPTICS_WINDOW_API int
optics_window_create_activation_token(const optics_window_create_activation_token_opts *opts) {
    (void)opts;
    return -1;
}

OPTICS_WINDOW_API int optics_window_dnd_start(const optics_window_dnd_source *source) {
    OpticsWindowPlatform *pl = g_active_pl;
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
    OpticsWindowPlatform *pl = g_active_pl;
    return pl && pl->drag_active;
}

OPTICS_WINDOW_API void optics_window_dnd_cancel(void) {
    OpticsWindowPlatform *pl = g_active_pl;
    if (pl)
        pl->drag_active = false;
}

/* ------------------------------------------------------------------ */
/*  Pointer                                                            */
/* ------------------------------------------------------------------ */

/* NSEvent buttonNumber (0 = left, 1 = right, 2 = middle) → ui mouse
 * index, via the shared optics_window_pointer_button layer (platform_input.h).
 * Buttons ≥ 3 (X1/X2/…) return -1 and the event is dropped, as
 * app_wayland.c does for unknown evdev codes. */
static int mouse_index_from_event(NSEvent *event) {
    optics_window_pointer_button b;
    switch ([event buttonNumber]) {
    case 0:
        b = OPTICS_WINDOW_POINTER_BUTTON_LEFT;
        break;
    case 1:
        b = OPTICS_WINDOW_POINTER_BUTTON_RIGHT;
        break;
    case 2:
        b = OPTICS_WINDOW_POINTER_BUTTON_MIDDLE;
        break;
    default:
        b = OPTICS_WINDOW_POINTER_BUTTON_UNKNOWN;
        break;
    }
    return optics_window_pointer_button_index(b);
}

/* ------------------------------------------------------------------ */
/*  Pre-fold event seam helpers (ADR-0107) — mirror app_win32.c        */
/* ------------------------------------------------------------------ */
/* Reify → run the host seam (event_internal.h) → apply the surviving,
 * possibly host-rewritten event to the accumulator. */

static bool cocoa_emit_pointer(OpticsWindowPlatform *pl, optics_window_event_type type, double x,
                               double y) {
    optics_window_event ev = {.type = type, .pointer = {.x = (float)x, .y = (float)y}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    pl->acc.cx = ev.pointer.x;
    pl->acc.cy = ev.pointer.y;
    return true;
}

static bool cocoa_emit_button(OpticsWindowPlatform *pl, double x, double y, int button_index,
                              bool down) {
    optics_window_event ev = {
        .type = OPTICS_WINDOW_EVENT_POINTER_BUTTON,
        .button = {.x = (float)x, .y = (float)y, .button = button_index, .pressed = down}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    int i = ev.button.button;
    if (i < 0 || i >= OPTICS_WINDOW_BUTTON_COUNT)
        return false;
    pl->acc.cx = ev.button.x;
    pl->acc.cy = ev.button.y;
    bool d = ev.button.pressed;
    if (d && !pl->acc.down[i])
        pl->acc.pressed[i] = true;
    if (!d && pl->acc.down[i])
        pl->acc.released[i] = true;
    pl->acc.down[i] = d;
    return true;
}

static bool cocoa_emit_scroll(OpticsWindowPlatform *pl, double dx, double dy, bool continuous) {
    optics_window_event ev = {
        .type = OPTICS_WINDOW_EVENT_SCROLL,
        .scroll = {.dx = (float)dx, .dy = (float)dy, .continuous = continuous}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    if (ev.scroll.dx != 0.0f)
        optics_window_scroll_accum_delta(&pl->acc.scroll_y, &pl->acc.scroll_px_y, &pl->acc.scroll_x,
                                         &pl->acc.scroll_px_x, 1, (double)ev.scroll.dx,
                                         ev.scroll.continuous);
    if (ev.scroll.dy != 0.0f)
        optics_window_scroll_accum_delta(&pl->acc.scroll_y, &pl->acc.scroll_px_y, &pl->acc.scroll_x,
                                         &pl->acc.scroll_px_x, 0, (double)ev.scroll.dy,
                                         ev.scroll.continuous);
    return true;
}

static bool cocoa_emit_key(OpticsWindowPlatform *pl, int key, bool pressed, bool repeat,
                           uint32_t mods) {
    optics_window_event ev = {
        .type = OPTICS_WINDOW_EVENT_KEY,
        .keyboard = {.key = key, .pressed = pressed, .repeat = repeat, .mods = mods}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    if (ev.keyboard.key != 0 && pl->acc.key_count < OPTICS_WINDOW_INPUT_MAX_KEYS)
        pl->acc.keys[pl->acc.key_count++] = (optics_window_key_event){
            .key = ev.keyboard.key, .pressed = ev.keyboard.pressed, .repeat = ev.keyboard.repeat};
    return true;
}

static bool cocoa_emit_modifiers(OpticsWindowPlatform *pl, uint32_t mods) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_MODIFIERS, .modifiers = {.mods = mods}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    pl->acc.mods = ev.modifiers.mods;
    return true;
}

static bool cocoa_emit_text(OpticsWindowPlatform *pl, const char *utf8, size_t n) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_TEXT_COMMIT,
                              .text = {.utf8 = utf8, .len = n}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    if (ev.text.utf8 && ev.text.len)
        optics_window_utf8_append(pl->acc.text, sizeof pl->acc.text, ev.text.utf8, ev.text.len);
    return true;
}

static bool cocoa_emit_preedit(OpticsWindowPlatform *pl, const char *utf8, uint32_t cursor,
                               uint32_t sel_lo, uint32_t sel_hi) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_PREEDIT,
                              .preedit = {.utf8 = utf8,
                                          .len = utf8 ? strlen(utf8) : 0,
                                          .cursor = cursor,
                                          .sel_lo = sel_lo,
                                          .sel_hi = sel_hi}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    if (ev.preedit.utf8 && ev.preedit.utf8[0]) {
        optics_window_utf8_copy(pl->acc.preedit, sizeof pl->acc.preedit, ev.preedit.utf8);
        uint32_t alen = (uint32_t)strlen(pl->acc.preedit);
        pl->acc.preedit_cursor = ev.preedit.cursor > alen ? alen : ev.preedit.cursor;
        pl->acc.preedit_sel_lo = ev.preedit.sel_lo > alen ? alen : ev.preedit.sel_lo;
        pl->acc.preedit_sel_hi = ev.preedit.sel_hi > alen ? alen : ev.preedit.sel_hi;
    } else {
        pl->acc.preedit[0] = '\0';
        pl->acc.preedit_cursor = 0;
        pl->acc.preedit_sel_lo = pl->acc.preedit_sel_hi = 0;
    }
    return true;
}

/* Lifecycle events are observe-only (undroppable). */
static void cocoa_emit_resize(uint32_t w, uint32_t h) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_RESIZE,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE,
                              .resize = {.width = w, .height = h}};
    (void)optics_window__event_seam_emit(&ev);
}
static void cocoa_emit_scale(float scale) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_SCALE,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE,
                              .scale = {.scale = scale}};
    (void)optics_window__event_seam_emit(&ev);
}
static void cocoa_emit_focus(bool focused) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_FOCUS,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE,
                              .focus = {.focused = focused}};
    (void)optics_window__event_seam_emit(&ev);
}
static void cocoa_emit_close(void) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_CLOSE,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE};
    (void)optics_window__event_seam_emit(&ev);
}

static void update_cursor_pos(OpticsWindowPlatform *pl, NSEvent *event) {
    if (!pl->view)
        return;
    /* The view is flipped (isFlipped == YES), so the converted point is
     * already in ui's top-left-origin UI space — no Y inversion. */
    NSPoint p = [pl->view convertPoint:[event locationInWindow] fromView:nil];
    (void)cocoa_emit_pointer(pl, OPTICS_WINDOW_EVENT_POINTER_MOVE, p.x, p.y);
}

static void mouse_button(OpticsWindowPlatform *pl, NSEvent *event, bool down) {
    int i = mouse_index_from_event(event);
    if (i < 0)
        return;
    (void)cocoa_emit_button(pl, pl->acc.cx, pl->acc.cy, i, down);
}

/* ------------------------------------------------------------------ */
/*  Keyboard (NSEvent → key id, ADR-0202)                              */
/* ------------------------------------------------------------------ */

/* The shared keymap's key codes are HIToolbox's. */
static_assert(OPTICS_WINDOW_MAC_RETURN == kVK_Return, "kVK_Return");
static_assert(OPTICS_WINDOW_MAC_TAB == kVK_Tab, "kVK_Tab");
static_assert(OPTICS_WINDOW_MAC_DELETE == kVK_Delete, "kVK_Delete");
static_assert(OPTICS_WINDOW_MAC_ESCAPE == kVK_Escape, "kVK_Escape");
static_assert(OPTICS_WINDOW_MAC_KEYPAD_ENTER == kVK_ANSI_KeypadEnter, "kVK_ANSI_KeypadEnter");
static_assert(OPTICS_WINDOW_MAC_HOME == kVK_Home, "kVK_Home");
static_assert(OPTICS_WINDOW_MAC_FORWARD_DELETE == kVK_ForwardDelete, "kVK_ForwardDelete");
static_assert(OPTICS_WINDOW_MAC_END == kVK_End, "kVK_End");
static_assert(OPTICS_WINDOW_MAC_LEFT == kVK_LeftArrow, "kVK_LeftArrow");
static_assert(OPTICS_WINDOW_MAC_RIGHT == kVK_RightArrow, "kVK_RightArrow");
static_assert(OPTICS_WINDOW_MAC_DOWN == kVK_DownArrow, "kVK_DownArrow");
static_assert(OPTICS_WINDOW_MAC_UP == kVK_UpArrow, "kVK_UpArrow");
static_assert(OPTICS_WINDOW_MAC_F1 == kVK_F1, "kVK_F1");
static_assert(OPTICS_WINDOW_MAC_F2 == kVK_F2, "kVK_F2");
static_assert(OPTICS_WINDOW_MAC_F3 == kVK_F3, "kVK_F3");
static_assert(OPTICS_WINDOW_MAC_F4 == kVK_F4, "kVK_F4");
static_assert(OPTICS_WINDOW_MAC_F5 == kVK_F5, "kVK_F5");
static_assert(OPTICS_WINDOW_MAC_F6 == kVK_F6, "kVK_F6");
static_assert(OPTICS_WINDOW_MAC_F7 == kVK_F7, "kVK_F7");
static_assert(OPTICS_WINDOW_MAC_F8 == kVK_F8, "kVK_F8");
static_assert(OPTICS_WINDOW_MAC_F9 == kVK_F9, "kVK_F9");
static_assert(OPTICS_WINDOW_MAC_F10 == kVK_F10, "kVK_F10");
static_assert(OPTICS_WINDOW_MAC_F11 == kVK_F11, "kVK_F11");
static_assert(OPTICS_WINDOW_MAC_F12 == kVK_F12, "kVK_F12");

/* The key id of `event`: the shared keymap decides from the hardware key code
 * and the key's character with no modifiers at all in the active layout.
 * charactersIgnoringModifiers is not that — it keeps Shift, so Shift+A would
 * read as 'A' on press and, if Shift is released first, 'a' on release. */
static int key_id(NSEvent *event) {
    NSString *chars = [event charactersByApplyingModifiers:0];
    uint32_t c = ([chars length] == 1) ? (uint32_t)[chars characterAtIndex:0] : 0;
    return optics_window_key_from_mac((uint32_t)[event keyCode], c);
}

/* ------------------------------------------------------------------ */
/*  View — input, IME (NSTextInputClient), CAMetalLayer backing         */
/* ------------------------------------------------------------------ */

@implementation OpticsWindowView

- (instancetype)initWithFrame:(NSRect)frame platform:(OpticsWindowPlatform *)pl {
    self = [super initWithFrame:frame];
    if (self) {
        _platform = pl;
        _selected_in_marked = NSMakeRange(NSNotFound, 0);
        /* Layer-backed by CAMetalLayer (makeBackingLayer below). */
        [self setWantsLayer:YES];
        [self registerForDraggedTypes:@[ NSPasteboardTypeString, NSPasteboardTypeFileURL ]];
        NSTrackingAreaOptions opts = NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved |
                                     NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect |
                                     NSTrackingCursorUpdate;
        [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect
                                                           options:opts
                                                             owner:self
                                                          userInfo:nil]];
    }
    return self;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    (void)sender;
    return NSDragOperationCopy | NSDragOperationMove;
}

- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender {
    (void)sender;
    return NSDragOperationCopy | NSDragOperationMove;
}

- (void)draggingExited:(id<NSDraggingInfo>)sender {
    (void)sender;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSPasteboard *pboard = [sender draggingPasteboard];
    NSPoint loc = [self convertPoint:[sender draggingLocation] fromView:nil];
    optics_gfx_point drop_pos = (optics_gfx_point){(float)loc.x, (float)loc.y};

    if ([[pboard types] containsObject:NSPasteboardTypeString]) {
        NSString *str = [pboard stringForType:NSPasteboardTypeString];
        if (str) {
            const char *utf8 = [str UTF8String];
            if (utf8 && _platform && _platform->ui) {
                optics_window__ui_paste(_platform->ui, utf8, strlen(utf8));
                optics_window__ui_drop(_platform->ui, utf8, strlen(utf8), drop_pos);
                return YES;
            }
        }
    }

    if ([[pboard types] containsObject:NSPasteboardTypeFileURL]) {
        NSURL *fileURL = [NSURL URLFromPasteboard:pboard];
        if (fileURL) {
            NSString *path = [fileURL path];
            if (path) {
                const char *utf8 = [path UTF8String];
                if (utf8 && _platform && _platform->ui) {
                    optics_window__ui_paste(_platform->ui, utf8, strlen(utf8));
                    optics_window__ui_drop(_platform->ui, utf8, strlen(utf8), drop_pos);
                    return YES;
                }
            }
        }
    }
    return NO;
}

- (NSDragOperation)draggingSession:(NSDraggingSession *)session
    sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
    (void)session;
    (void)context;
    return NSDragOperationCopy | NSDragOperationMove;
}

- (void)draggingSession:(NSDraggingSession *)session
           endedAtPoint:(NSPoint)screenPoint
              operation:(NSDragOperation)operation {
    (void)session;
    (void)screenPoint;
    if (_platform) {
        _platform->drag_active = false;
        if (_platform->drag_source.callbacks.finished && operation != NSDragOperationNone) {
            _platform->drag_source.callbacks.finished(OPTICS_WINDOW_DND_ACTION_COPY,
                                                      _platform->drag_source.callbacks.user);
        } else if (_platform->drag_source.callbacks.cancelled && operation == NSDragOperationNone) {
            _platform->drag_source.callbacks.cancelled(_platform->drag_source.callbacks.user);
        }
    }
}

- (BOOL)isFlipped {
    /* ui's UI space is top-left-origin; flipping the view keeps input
     * coordinates and optics_ui_caret_rect in the same space as view bounds. */
    return YES;
}

- (BOOL)acceptsFirstResponder {
    return YES;
}

- (CALayer *)makeBackingLayer {
    return [CAMetalLayer layer];
}

/* contentsScale + drawableSize in *device* pixels; the Vulkan swapchain is
 * sized to match drawableSize. Safe to call before the view has a window. */
- (void)irisUpdateMetalLayer {
    CALayer *layer = [self layer];
    if (![layer isKindOfClass:[CAMetalLayer class]])
        return;
    CAMetalLayer *metal = (CAMetalLayer *)layer;
    NSRect backing = [self convertRectToBacking:[self bounds]];
    if (backing.size.width < 1 || backing.size.height < 1)
        return;
    CGFloat factor = [self window] ? [[self window] backingScaleFactor] : 1.0;
    if (factor <= 0.0)
        factor = 1.0;
    [metal setContentsScale:factor];
    [metal setDrawableSize:backing.size];
}

/* --- Tracking / pointer ------------------------------------------- */

- (void)cursorUpdate:(NSEvent *)event {
    (void)event;
    if (_platform)
        cursor_apply(_platform);
}

- (void)mouseEntered:(NSEvent *)event {
    if (!_platform)
        return;
    update_cursor_pos(_platform, event);
    cursor_apply(_platform);
}

- (void)mouseExited:(NSEvent *)event {
    (void)event;
    if (!_platform)
        return;
    (void)cocoa_emit_pointer(_platform, OPTICS_WINDOW_EVENT_POINTER_LEAVE, -100000.0, -100000.0);
}

- (void)mouseMoved:(NSEvent *)event {
    if (_platform)
        update_cursor_pos(_platform, event);
}
- (void)mouseDragged:(NSEvent *)event {
    if (_platform)
        update_cursor_pos(_platform, event);
}
- (void)rightMouseDragged:(NSEvent *)event {
    if (_platform)
        update_cursor_pos(_platform, event);
}
- (void)otherMouseDragged:(NSEvent *)event {
    if (_platform)
        update_cursor_pos(_platform, event);
}

- (void)mouseDown:(NSEvent *)event {
    if (_platform) {
        update_cursor_pos(_platform, event);
        mouse_button(_platform, event, true);
    }
}
- (void)mouseUp:(NSEvent *)event {
    if (_platform) {
        update_cursor_pos(_platform, event);
        mouse_button(_platform, event, false);
    }
}
- (void)rightMouseDown:(NSEvent *)event {
    if (_platform) {
        update_cursor_pos(_platform, event);
        mouse_button(_platform, event, true);
    }
}
- (void)rightMouseUp:(NSEvent *)event {
    if (_platform) {
        update_cursor_pos(_platform, event);
        mouse_button(_platform, event, false);
    }
}
- (void)otherMouseDown:(NSEvent *)event {
    if (_platform) {
        update_cursor_pos(_platform, event);
        mouse_button(_platform, event, true);
    }
}
- (void)otherMouseUp:(NSEvent *)event {
    if (_platform) {
        update_cursor_pos(_platform, event);
        mouse_button(_platform, event, false);
    }
}

/* Scroll: two distinct channels. Trackpads (and Magic Mice) deliver precise
 * deltas in points — those land in optics_window_input.scroll_pixels_* so widgets do
 * not multiply finger motion by a line factor. Classic wheel mice deliver
 * line-step deltas — those land in scroll_x/y. Both follow the same sign
 * convention ui uses on Wayland (wheel-down / content-down is negative);
 * NSEvent deltas already honour the user's natural-scrolling preference, so
 * they are passed through un-inverted. Momentum phases arrive as precise
 * deltas and are passed through like any other trackpad motion. */
- (void)scrollWheel:(NSEvent *)event {
    if (!_platform)
        return;
    if ([event hasPreciseScrollingDeltas]) {
        (void)cocoa_emit_scroll(_platform, [event scrollingDeltaX], [event scrollingDeltaY], true);
    } else {
        (void)cocoa_emit_scroll(_platform, [event deltaX], [event deltaY], false);
    }
    (void)[event momentumPhase]; /* momentum is precise-delta traffic; handled above */
}

/* --- Keyboard ------------------------------------------------------ */

/* Manual key processing for events the IME is not composing over: the key id
 * from the shared keymap (key_id), and plain text from characters. skipText is set when the
 * input context already delivered this key's text via insertText: — the key
 * event still goes to ui (Wayland parity: a plain letter is both a key
 * event AND text), but the text must not be appended twice. */
- (void)irisHandleKey:(NSEvent *)event skipText:(BOOL)skipText {
    OpticsWindowPlatform *pl = _platform;
    if (!pl)
        return;

    int fk = key_id(event);
    if (fk)
        (void)cocoa_emit_key(pl, fk, true, [event isARepeat], pl->acc.mods);

    /* Committed text, only when the input context did not already deliver
     * it and no Command / Control chord is down (otherwise Cmd+C would
     * insert "c"). Control characters (Return "\r", Tab "\t", DEL 0x7f)
     * are not text — the shared optics_window_cp_is_text predicate, so all three
     * backends agree. */
    NSEventModifierFlags mods = [event modifierFlags];
    if (skipText || (mods & (NSEventModifierFlagCommand | NSEventModifierFlagControl)))
        return;
    NSString *chars = [event characters];
    if ([chars length] > 0) {
        unichar c0 = [chars characterAtIndex:0];
        if (optics_window_cp_is_text(c0)) {
            const char *utf8 = [chars UTF8String];
            if (utf8)
                (void)cocoa_emit_text(pl, utf8, strlen(utf8));
        }
    }
}

- (void)keyDown:(NSEvent *)event {
    OpticsWindowPlatform *pl = _platform;
    if (!pl)
        return;
    _ime_delivered_this_event = false;
    BOOL was_composing = [self hasMarkedText];
    /* Route through the input context so IMEs can start/update a
     * composition; the NSTextInputClient callbacks below fire synchronously
     * from inside this call. While a composition is active (running, or
     * just started/committed by this very key) the IME owns the key stream
     * — candidate-window navigation keys must not reach ui. */
    [[self inputContext] handleEvent:event];
    if (was_composing || [self hasMarkedText])
        return;
    [self irisHandleKey:event skipText:_ime_delivered_this_event];
}

- (void)keyUp:(NSEvent *)event {
    /* The input context sees the release first — some IMEs track key-up
     * state. Then report the release edge to ui: the keyboard contract
     * (platform_internal.h) requires both edges for every reported key,
     * with the same id the press had (key_id reads no modifier state).
     * Repeat is always false on release. */
    [[self inputContext] handleEvent:event];
    OpticsWindowPlatform *pl = _platform;
    if (!pl)
        return;
    int fk = key_id(event);
    if (fk)
        (void)cocoa_emit_key(pl, fk, false, false, pl->acc.mods);
}

- (void)flagsChanged:(NSEvent *)event {
    OpticsWindowPlatform *pl = _platform;
    if (!pl)
        return;
    NSEventModifierFlags f = [event modifierFlags];
    uint32_t m = 0;
    if (f & NSEventModifierFlagShift)
        m |= OPTICS_WINDOW_MOD_SHIFT;
    if (f & NSEventModifierFlagControl)
        m |= OPTICS_WINDOW_MOD_CTRL;
    if (f & NSEventModifierFlagOption)
        m |= OPTICS_WINDOW_MOD_ALT;
    if (f & NSEventModifierFlagCommand)
        m |= OPTICS_WINDOW_MOD_SUPER;
    (void)cocoa_emit_modifiers(pl, m);
}

/* --- NSTextInputClient (IME) --------------------------------------- */

/* Byte offset of character index `loc` in `s` (UTF-8), for preedit_cursor /
 * preedit_sel_*. */
static uint32_t utf8_byte_offset(NSString *s, NSUInteger loc) {
    if (loc > [s length])
        loc = [s length];
    return (uint32_t)[[s substringToIndex:loc] lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
}

- (void)irisUnmark {
    _marked_text = nil;
    _selected_in_marked = NSMakeRange(NSNotFound, 0);
    if (_platform)
        (void)cocoa_emit_preedit(_platform, "", 0, 0, 0);
}

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
    (void)replacementRange; /* ui textfields own the buffer; the IME commit
                             * is plain inserted text from our side          */
    OpticsWindowPlatform *pl = _platform;
    if (!pl)
        return;
    NSString *s = [string isKindOfClass:[NSAttributedString class]] ? [string string] : string;
    if (![s isKindOfClass:[NSString class]] || [s length] == 0)
        return;
    /* A commit ends any in-flight composition. */
    [self irisUnmark];
    const char *utf8 = [s UTF8String];
    if (utf8)
        (void)cocoa_emit_text(pl, utf8, strlen(utf8));
    _ime_delivered_this_event = true;
}

- (void)setMarkedText:(id)string
        selectedRange:(NSRange)selectedRange
     replacementRange:(NSRange)replacementRange {
    (void)replacementRange;
    OpticsWindowPlatform *pl = _platform;
    if (!pl)
        return;
    NSString *s = [string isKindOfClass:[NSAttributedString class]] ? [string string] : string;
    if (![s isKindOfClass:[NSString class]] || [s length] == 0) {
        [self irisUnmark];
        _ime_delivered_this_event = true;
        return;
    }
    _marked_text = [s copy];

    char pre[OPTICS_WINDOW_PREEDIT_MAX];
    const char *utf8 = [_marked_text UTF8String];
    if (utf8) {
        /* boundary-aware copy: a raw byte cap could split a multi-byte
         * sequence at OPTICS_WINDOW_PREEDIT_MAX and hand ui invalid UTF-8. */
        optics_window_utf8_copy(pre, sizeof pre, utf8);
    } else {
        pre[0] = '\0';
    }

    NSUInteger loc = selectedRange.location;
    NSUInteger len = selectedRange.length;
    if (loc == NSNotFound || loc > [_marked_text length]) {
        loc = [_marked_text length];
        len = 0;
    }
    if (len > [_marked_text length] - loc)
        len = [_marked_text length] - loc;
    _selected_in_marked = NSMakeRange(loc, len);
    /* The preedit buffer caps at OPTICS_WINDOW_PREEDIT_MAX - 1 bytes; cocoa_emit_preedit
     * truncates on a code-point boundary and clamps the offsets to match. */
    (void)cocoa_emit_preedit(pl, pre, utf8_byte_offset(_marked_text, loc),
                             utf8_byte_offset(_marked_text, loc),
                             utf8_byte_offset(_marked_text, loc + len));
    _ime_delivered_this_event = true;
}

- (void)unmarkText {
    [self irisUnmark];
}

- (BOOL)hasMarkedText {
    return [_marked_text length] > 0;
}

- (NSRange)markedRange {
    if ([_marked_text length] > 0)
        return NSMakeRange(0, [_marked_text length]);
    return NSMakeRange(NSNotFound, 0);
}

- (NSRange)selectedRange {
    if ([_marked_text length] > 0)
        return _selected_in_marked;
    /* ui exposes no app-level selection through this seam. */
    return NSMakeRange(NSNotFound, 0);
}

- (NSArray *)validAttributesForMarkedText {
    return @[];
}

- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)range
                                                actualRange:(NSRangePointer)actualRange {
    /* ui owns the text buffer; we cannot hand out attributed substrings.
     * Returning nil is documented ("could not extract") and IMEs cope. */
    (void)range;
    if (actualRange)
        *actualRange = NSMakeRange(NSNotFound, 0);
    return nil;
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    /* ui has no point→text-index seam; 0 is a safe, in-range answer. */
    (void)point;
    return 0;
}

/* IME candidate-window anchor. optics_ui_caret_rect is in view (UI) coordinates
 * — the view is flipped, so no Y inversion. convertRectToScreen: returns
 * global screen coordinates (bottom-left origin), which is exactly the
 * coordinate system this method must answer in; the flip is subsumed by the
 * conversion chain. */
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actualRange {
    if (actualRange)
        *actualRange = range;
    OpticsWindowPlatform *pl = _platform;
    if (!pl || !pl->ui || ![self window])
        return NSZeroRect;
    optics_gfx_rect caret = pl->ui_frame.text.caret;
    if (caret.w <= 0.0f)
        return NSZeroRect;
    NSRect r = NSMakeRect(caret.x, caret.y, caret.w, caret.h);
    r = [self convertRect:r toView:nil];
    r = [[self window] convertRectToScreen:r];
    return r;
}

/* Swallow unhandled action selectors (moveLeft:, deleteBackward:, …) so
 * AppKit does not beep for keys ui already consumed through optics_window_input. */
- (void)doCommandBySelector:(SEL)selector {
    (void)selector;
}

@end

/* ------------------------------------------------------------------ */
/*  Window delegate                                                    */
/* ------------------------------------------------------------------ */

@interface OpticsWindowDelegate : NSObject <NSWindowDelegate> {
  @public
    __unsafe_unretained OpticsWindowPlatform *_platform;
}
- (instancetype)initWithPlatform:(OpticsWindowPlatform *)pl;
@end

@implementation OpticsWindowDelegate

- (instancetype)initWithPlatform:(OpticsWindowPlatform *)pl {
    self = [super init];
    if (self)
        _platform = pl;
    return self;
}

- (BOOL)windowShouldClose:(NSWindow *)sender {
    (void)sender;
    if (_platform) {
        cocoa_emit_close();
        _platform->running = false;
    }
    return NO; /* teardown happens on the optics_window_run_cocoa exit path */
}

- (void)windowDidResize:(NSNotification *)notification {
    (void)notification;
    OpticsWindowPlatform *pl = _platform;
    if (!pl || !pl->view)
        return;
    NSSize s = [pl->view bounds].size;
    int w = (int)s.width;
    int h = (int)s.height;
    if (w > 0 && h > 0 && (w != pl->width || h != pl->height)) {
        pl->width = w;
        pl->height = h;
        pl->resized = true;
        cocoa_emit_resize((uint32_t)w, (uint32_t)h);
    }
    [pl->view irisUpdateMetalLayer];
}

- (void)windowDidBecomeKey:(NSNotification *)notification {
    (void)notification;
    cocoa_emit_focus(true);
}

- (void)windowDidResignKey:(NSNotification *)notification {
    (void)notification;
    cocoa_emit_focus(false);
}

- (void)windowDidChangeScreen:(NSNotification *)notification {
    (void)notification;
    OpticsWindowPlatform *pl = _platform;
    if (!pl || !pl->window)
        return;
    pl->refresh_ns = cocoa_query_refresh_ns(pl->window);
    CGFloat f = [pl->window backingScaleFactor];
    if (f > 0.0)
        pl->pending_scale = (float)f;
    [pl->view irisUpdateMetalLayer];
}

- (void)windowDidChangeBackingProperties:(NSNotification *)notification {
    (void)notification;
    OpticsWindowPlatform *pl = _platform;
    if (!pl || !pl->window)
        return;
    pl->refresh_ns = cocoa_query_refresh_ns(pl->window);
    CGFloat f = [pl->window backingScaleFactor];
    if (f > 0.0)
        pl->pending_scale = (float)f;
    [pl->view irisUpdateMetalLayer];
}

@end

/* ------------------------------------------------------------------ */
/*  Clipboard (NSPasteboard) — bridges optics_ui_clipboard to the pasteboard  */
/* ------------------------------------------------------------------ */

/* optics_ui_clipboard.set_text — replace the general pasteboard's string. */
static void clip_set_text(const char *utf8, size_t len, void *user) {
    (void)user;
    @autoreleasepool {
        if (!utf8)
            return;
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        [pb clearContents];
        NSString *s = [[NSString alloc] initWithBytes:utf8
                                               length:len
                                             encoding:NSUTF8StringEncoding];
        if (s)
            [pb setString:s forType:NSPasteboardTypeString];
    }
}

static void post_app_defined(NSInteger subtype) {
    if (!NSApp)
        return;
    /* +otherEventWithType:… with a nil context is the documented way to
     * synthesize an ApplicationDefined event; windowNumber 0 is fine — we
     * intercept the event in the loop before sendEvent: would route it. */
    NSEvent *ev = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                     location:NSZeroPoint
                                modifierFlags:0
                                    timestamp:0
                                 windowNumber:0
                                      context:nil
                                      subtype:subtype
                                        data1:0
                                        data2:0];
    if (ev)
        [NSApp postEvent:ev atStart:NO];
}

/* optics_ui_clipboard.request_text — snapshot the pasteboard now, deliver later.
 * The ui contract is asynchronous ("answered later by the host calling
 * optics_ui_paste"): ui calls request_text from inside a build callback, and
 * optics_ui_paste must not re-enter ui mid-build, so the text is delivered
 * through a posted ApplicationDefined event handled at the top of the next
 * loop iteration, outside any optics_ui_begin/end pair. */
static void clip_request_text(void *user) {
    OpticsWindowPlatform *pl = (__bridge OpticsWindowPlatform *)user;
    @autoreleasepool {
        NSString *s = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
        if (!s)
            return;
        pl->pending_paste = s;
        post_app_defined(kIrisEventSubtypePaste);
    }
}

static void deliver_paste(OpticsWindowPlatform *pl) {
    if (!pl->pending_paste)
        return;
    NSString *s = pl->pending_paste;
    pl->pending_paste = nil;
    if (!pl->ui)
        return;
    const char *utf8 = [s UTF8String];
    if (utf8)
        optics_window__ui_paste(pl->ui, utf8, strlen(utf8));
}

/* ------------------------------------------------------------------ */
/*  Build one optics_window_input from the accumulated state                     */
/* ------------------------------------------------------------------ */

static void drain_input(OpticsWindowPlatform *pl, optics_window_input *in, float dt) {
    memset(in, 0, sizeof *in);
    in->cursor = (optics_gfx_point){(float)pl->acc.cx, (float)pl->acc.cy};
    in->display_size = (optics_gfx_point){(float)pl->width, (float)pl->height};
    in->dt_seconds = dt;
    in->mods = pl->acc.mods;
    in->scroll_x = (float)pl->acc.scroll_x;
    in->scroll_y = (float)pl->acc.scroll_y;
    in->scroll_pixels_x = (float)pl->acc.scroll_px_x;
    in->scroll_pixels_y = (float)pl->acc.scroll_px_y;
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++) {
        in->mouse_down[i] = pl->acc.down[i];
        in->mouse_pressed[i] = pl->acc.pressed[i];
        in->mouse_released[i] = pl->acc.released[i];
    }
    memcpy(in->text_utf8, pl->acc.text, sizeof in->text_utf8);
    memcpy(in->preedit_utf8, pl->acc.preedit, sizeof in->preedit_utf8);
    in->preedit_cursor = pl->acc.preedit_cursor;
    in->preedit_sel_lo = pl->acc.preedit_sel_lo;
    in->preedit_sel_hi = pl->acc.preedit_sel_hi;
    in->key_count = pl->acc.key_count;
    for (uint32_t i = 0; i < pl->acc.key_count; i++)
        in->keys[i] = pl->acc.keys[i];
    /* ime_delete_before/after: NSTextInputClient carries no
     * delete-surrounding request, so both stay 0 (memset above). */

    /* clear per-frame edges; keep level state (down/cursor/mods/preedit) */
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++)
        pl->acc.pressed[i] = pl->acc.released[i] = false;
    pl->acc.scroll_x = pl->acc.scroll_y = 0.0;
    pl->acc.scroll_px_x = pl->acc.scroll_px_y = 0.0;
    pl->acc.key_count = 0;
    pl->acc.text[0] = '\0';
}

/* Diagnostics go to stderr, never stdout: a consumer's stdout may be an
 * IPC wire (see optics_gfx_console_logger). */
static void log_raw(const optics_window_input *in) {
    static const char *names[OPTICS_WINDOW_BUTTON_COUNT] = {"left", "right", "middle"};
    for (int b = 0; b < OPTICS_WINDOW_BUTTON_COUNT; b++) {
        if (in->mouse_pressed[b])
            fprintf(stderr, "[raw] mouse press   %s\n", names[b]);
        if (in->mouse_released[b])
            fprintf(stderr, "[raw] mouse release %s\n", names[b]);
    }
    if (in->scroll_x != 0.0f || in->scroll_y != 0.0f)
        fprintf(stderr, "[raw] scroll dx=%.2f dy=%.2f\n", in->scroll_x, in->scroll_y);
    for (uint32_t k = 0; k < in->key_count; k++)
        fprintf(stderr, "[raw] key %d %s%s\n", in->keys[k].key,
                in->keys[k].pressed ? "down" : "up  ", in->keys[k].repeat ? " (repeat)" : "");
}

/* Query display refresh rate via Cocoa / CoreGraphics / ProMotion (ADR-0122). */
static int64_t cocoa_query_refresh_ns(NSWindow *window) {
    NSScreen *screen = window ? [window screen] : [NSScreen mainScreen];
    if (!screen)
        screen = [NSScreen mainScreen];
    if (screen) {
        /* ProMotion / 120 Hz displays report through maximumFramesPerSecond on
         * macOS 12+. @available, not respondsToSelector:, so the compiler's
         * availability check (-Werror=unguarded-availability-new) sees the
         * guard; older systems fall through to the display mode below. */
        if (@available(macOS 12.0, *)) {
            NSInteger max_fps = [screen maximumFramesPerSecond];
            if (max_fps > 1)
                return 1000000000LL / (int64_t)max_fps;
        }
        NSDictionary *desc = [screen deviceDescription];
        NSNumber *screen_num = [desc objectForKey:@"NSScreenNumber"];
        if (screen_num) {
            CGDirectDisplayID display_id = (CGDirectDisplayID)[screen_num unsignedIntValue];
            CGDisplayModeRef mode = CGDisplayCopyDisplayMode(display_id);
            if (mode) {
                double hz = CGDisplayModeGetRefreshRate(mode);
                CGDisplayModeRelease(mode);
                if (hz > 1.0)
                    return 1000000000LL / (int64_t)(hz + 0.5);
            }
        }
    }
    return OPTICS_WINDOW_PACE_DEFAULT_REFRESH_NS;
}

/* True if the input accumulator holds genuine user activity (pointer motion,
 * buttons, scroll, keys, or text/IME) since the last check. Same contract as
 * app_wayland.c's acc_has_user_input; `*pcx`/`*pcy` are updated in place. */
static bool acc_has_user_input(OpticsWindowPlatform *pl, double *pcx, double *pcy) {
    bool moved = (pl->acc.cx != *pcx) || (pl->acc.cy != *pcy);
    *pcx = pl->acc.cx;
    *pcy = pl->acc.cy;
    bool edge = pl->acc.key_count != 0 || pl->acc.text[0] != '\0' || pl->acc.preedit[0] != '\0' ||
                pl->acc.scroll_x != 0.0 || pl->acc.scroll_y != 0.0 || pl->acc.scroll_px_x != 0.0 ||
                pl->acc.scroll_px_y != 0.0;
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++)
        edge = edge || pl->acc.pressed[i] || pl->acc.released[i] || pl->acc.down[i];
    return moved || edge;
}

/* ------------------------------------------------------------------ */
/*  Cross-thread wakeup seam (platform_wakeup.h)                        */
/* ------------------------------------------------------------------ */

/* Kick for the wakeup seam: safe to call from any thread (posting NSEvents
 * from secondary threads is documented), never blocks, and makes the
 * loop's nextEventMatchingMask: wait return the posted ApplicationDefined
 * event; the dispatch site then runs optics_window_platform_wakeup_drain() on the
 * loop thread. The header's literal CFRunLoopPerformBlock recipe is not
 * used — see the header comment at the top of this file for the rationale. */
static void optics_window_cocoa_wakeup_kick(void *user) {
    (void)user;
    @autoreleasepool {
        post_app_defined(kIrisEventSubtypeWakeup);
    }
}

/* ------------------------------------------------------------------ */
/*  Theme watcher callback (window/theme.h live watching)                 */
/* ------------------------------------------------------------------ */

/* Invoked on the window main thread (KVO on NSApp.effectiveAppearance fires
 * on the main thread; theme_cocoa.m guarantees main-thread delivery). */
static void on_color_scheme_changed(optics_window_color_scheme scheme, void *user) {
    OpticsWindowPlatform *pl = (__bridge OpticsWindowPlatform *)user;
    if (!pl || !pl->ui)
        return;
    optics_window__ui_set_color_scheme(pl->ui, scheme);
    pl->animation_frame_requested = true;
}

/* Accessibility-preference watcher callback (ADR-0075): delivered on the
 * window main thread by the NSWorkspace accessibility-display-options
 * notification (a11y_prefs_cocoa.m). Applies the OS accessibility
 * preferences to ui directly (ui is headless and cannot see them). */
static void on_a11y_prefs(const optics_window_a11y_prefs *prefs, void *user) {
    OpticsWindowPlatform *pl = (__bridge OpticsWindowPlatform *)user;
    if (!pl || !pl->ui)
        return;
    optics_window__ui_set_a11y_prefs(pl->ui, prefs);
    /* Force a frame so the new preferences reach the screen even while the
     * loop is idle-parked. */
    pl->animation_frame_requested = true;
}

/* ------------------------------------------------------------------ */
/*  Vulkan surface helpers (platform-specific)                         */
/* ------------------------------------------------------------------ */

static VkSurfaceKHR create_vk_surface(const optics_gfx_device *device, CALayer *layer) {
    VkMetalSurfaceCreateInfoEXT msci = {
        .sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT,
        .pLayer = (const CAMetalLayer *)layer,
    };
    VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
    if (vkCreateMetalSurfaceEXT(optics_gfx_device_vk_instance(device), &msci, nullptr,
                                &vk_surface) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    return vk_surface;
}

static void destroy_vk_surface(const optics_gfx_device *device, VkSurfaceKHR vk_surface) {
    if (vk_surface && device)
        vkDestroySurfaceKHR(optics_gfx_device_vk_instance(device), vk_surface, nullptr);
}

/* Drawable size in *device* pixels: view bounds × backing scale. */
static void view_physical_size(OpticsWindowPlatform *pl, uint32_t *out_w, uint32_t *out_h) {
    NSRect backing = [pl->view convertRectToBacking:[pl->view bounds]];
    uint32_t w = backing.size.width > 1.0 ? (uint32_t)backing.size.width : 1;
    uint32_t h = backing.size.height > 1.0 ? (uint32_t)backing.size.height : 1;
    *out_w = w;
    *out_h = h;
}

/* ------------------------------------------------------------------ */
/*  Run                                                                */
/* ------------------------------------------------------------------ */

typedef struct cocoa_present_context {
    OpticsWindowPlatform *pl;
    optics_gfx_surface *surface;
    optics_gfx_canvas *canvas;
    const optics_window_opts *cfg;
} cocoa_present_context;

static void *cocoa_presenter_thread_main(void *arg) {
    cocoa_present_context *ctx = (cocoa_present_context *)arg;
    OpticsWindowPlatform *pl = ctx->pl;

    (void)pthread_setname_np("window-presenter");

    optics_window_present_state present_state = {};

    while (atomic_load_explicit(&pl->presenter_running, memory_order_acquire)) {
        int64_t wait_timeout_ns =
            (pl->refresh_ns > 0) ? (int64_t)(pl->refresh_ns * 1.5) : 40000000LL;
        if (wait_timeout_ns < 10000000LL)
            wait_timeout_ns = 10000000LL;
        if (wait_timeout_ns > 50000000LL)
            wait_timeout_ns = 50000000LL;

        dispatch_time_t timeout = dispatch_time(DISPATCH_TIME_NOW, wait_timeout_ns);
        (void)dispatch_semaphore_wait(pl->present_sem, timeout);

        if (!atomic_load_explicit(&pl->presenter_running, memory_order_acquire))
            break;

        optics_window_frame_packet *pkt = optics_window_mailbox_claim(&pl->mailbox);
        if (!pkt)
            continue;

        if (pkt->snapshot || pkt->host_list) {
            uint32_t target_w = (uint32_t)ceilf(pkt->width * pkt->scale);
            uint32_t target_h = (uint32_t)ceilf(pkt->height * pkt->scale);
            optics_gfx_surface_info sinfo;
            optics_gfx_surface_get_info(ctx->surface, &sinfo);
            if (target_w > 0 && target_h > 0 &&
                (sinfo.width != target_w || sinfo.height != target_h)) {
                (void)optics_gfx_surface_resize(ctx->surface, target_w, target_h);
                present_state = (optics_window_present_state){};
            }

            /* The packet's damage is recorded in the surface's ledger at begin
             * (ADR-0205). CoreAnimation composites layers, so only the regions
             * the drawable missed need to reach it; gfx's present-time content
             * copy writes exactly those. */
            optics_window_frame_damage dmg = optics_window_present_damage(&present_state, pkt);
            optics_gfx_frame *frame = nullptr;
            optics_gfx_result r = optics_window_frame_begin(ctx->surface, &dmg, &frame);
            if (r == OPTICS_GFX_ERROR_SURFACE_LOST && target_w > 0 && target_h > 0) {
                if (optics_gfx_surface_resize(ctx->surface, target_w, target_h) == OPTICS_GFX_OK) {
                    present_state = (optics_window_present_state){};
                    dmg = optics_window_present_damage(&present_state, pkt);
                    r = optics_window_frame_begin(ctx->surface, &dmg, &frame);
                }
            }
            if (r == OPTICS_GFX_OK) {
                optics_gfx_color theme_clear = pkt->clear_color;
                optics_gfx_color *pass_clear = pkt->has_clear ? &theme_clear : nullptr;

                /* The set travels to the pass as a set (ADR-0149). */
                const optics_window_pass_scope scope = optics_window_frame_pass_scope(frame);
                optics_gfx_canvas_pass_desc pass_desc = {
                    .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                    .frame = frame,
                    .clear_color = pass_clear,
                    .damage = {.rects = scope.rects, .count = scope.count},
                    .clear_extent = scope.full,
                };

                bool drew = false;
                if (optics_gfx_canvas_begin(ctx->canvas, &pass_desc) == OPTICS_GFX_OK) {
                    if (pkt->host_list) {
                        (void)optics_gfx_canvas_submit_display_list(
                            ctx->canvas,
                            &(optics_gfx_canvas_submit_display_list_opts){.list = pkt->host_list});
                        drew = true;
                    }
                    if (pkt->snapshot) {
                        drew = (optics_window__ui_snapshot_submit(ctx->cfg->ui, pkt->snapshot,
                                                                  ctx->canvas) == OPTICS_GFX_OK) ||
                               drew;
                    }
                    (void)optics_gfx_canvas_end(ctx->canvas);
                }

                optics_window__capture_job capture_job = {};
                if (drew)
                    optics_window__capture_arm(ctx->surface, frame, &capture_job);
                if (drew && optics_gfx_frame_submit(frame) == OPTICS_GFX_OK) {
                    optics_gfx_result pr = optics_gfx_frame_present(frame);
                    if (pr == OPTICS_GFX_OK) {
                        optics_window__capture_write(ctx->surface, &capture_job);
                        optics_window_present_record(&present_state, pkt);
                    } else if (pr == OPTICS_GFX_ERROR_SURFACE_LOST && target_w > 0 &&
                               target_h > 0) {
                        (void)optics_gfx_surface_resize(ctx->surface, target_w, target_h);
                        present_state = (optics_window_present_state){};
                    }
                }
            }
        }
    }
    return nullptr;
}

static int cocoa_start_drag(const char *text, size_t len, uint32_t actions, void *user) {
    (void)user;
    optics_window_dnd_source src = {
        .actions = actions,
        .static_text = text,
        .static_text_len = len,
    };
    return optics_window_dnd_start(&src);
}

int optics_window_run_cocoa(const optics_window_opts *cfg) {
    /* All resources declared up front (and every ObjC strong local nil-
     * initialized) so a single `fail:` cleanup block runs on every exit
     * path; under ARC a goto may not jump over a declaration with an
     * initializer, hence the declaration block here. */
    optics_gfx_device *device = nullptr;
    VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
    optics_gfx_surface *surface = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    const optics_window_ui_host *ui = nullptr; /* set once the UI host started */
    bool ui_started = false;
    bool host_started = false;
    bool wakeup_registered = false;
    int rc = 1; /* pessimistic; set to 0 only on success */

    OpticsWindowPlatform *pl = nil;
    NSWindow *window = nil;
    OpticsWindowView *view = nil;
    OpticsWindowDelegate *win_delegate = nil;
    cocoa_present_context pctx = {0};

    @autoreleasepool {
        pl = [OpticsWindowPlatform new];
        pl->running = true;
        pl->width = cfg->width > 0 ? cfg->width : 960;
        pl->height = cfg->height > 0 ? cfg->height : 720;
        pl->scale = 1.0f;
        pl->pending_scale = 0.0f;
        pl->host_cursor = OPTICS_WINDOW_CURSOR_DEFAULT;
        pl->effective_cursor = OPTICS_WINDOW_CURSOR_DEFAULT;
        pl->acc.cx = pl->acc.cy = -100000.0;

        /* Publish `pl` as the active app instance so the context-free
         * optics_window_set_cursor() can reach it. Cleared on the way out (success
         * or fail). */
        g_active_pl = pl;

        /* --- NSApplication + window --------------------------------- */
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        /* finishLaunching is once-per-process; guard so a second
         * optics_window_run in the same process does not re-post it. */
        static bool did_finish_launching = false;
        if (!did_finish_launching) {
            [NSApp finishLaunching];
            did_finish_launching = true;
        }

        /* Cross-thread wakeup seam: register the kick before anything
         * (the theme watcher) can post through it; unregistered on the
         * teardown path. The kick posts an ApplicationDefined event —
         * see the header comment for why not CFRunLoopPerformBlock. */
        optics_window_platform_wakeup_set_kick(optics_window_cocoa_wakeup_kick,
                                               (__bridge void *)pl);
        wakeup_registered = true;

        window = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, pl->width, pl->height)
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        if (!window) {
            fprintf(stderr, "NSWindow creation failed\n");
            goto fail;
        }
        [window setReleasedWhenClosed:NO]; /* ARC owns the lifetime */
        [window setTitle:cfg->title ? [NSString stringWithUTF8String:cfg->title] : @"window"];
        /* cfg->app_id is unused on macOS — the bundle owns the identity. */

        view = [[OpticsWindowView alloc] initWithFrame:NSMakeRect(0, 0, pl->width, pl->height)
                                              platform:pl];
        if (!view) {
            fprintf(stderr, "OpticsWindowView creation failed\n");
            goto fail;
        }
        [window setContentView:view];
        win_delegate = [[OpticsWindowDelegate alloc] initWithPlatform:pl];
        [window setDelegate:win_delegate];

        pl->window = window;
        pl->view = view;
        pl->win_delegate = win_delegate;

        [window makeKeyAndOrderFront:nil];
        [window makeFirstResponder:view];
        [NSApp activateIgnoringOtherApps:YES];

        CGFloat factor = [window backingScaleFactor];
        pl->scale = factor > 0.0 ? (float)factor : 1.0f;
        pl->pending_scale = pl->scale;
        cocoa_emit_scale(pl->scale);
        [view irisUpdateMetalLayer];

        /* --- Vulkan instance via gfx (Metal WSI extensions) -------- */
        const char *inst_exts[] = {
            VK_KHR_SURFACE_EXTENSION_NAME,
            VK_EXT_METAL_SURFACE_EXTENSION_NAME,
        };
        const char *dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        optics_gfx_device_desc ddesc = {
            .type = OPTICS_GFX_TYPE_DEVICE_DESC,
            .log = optics_gfx_console_logger,
            .validation = OPTICS_GFX_VALIDATION_AUTO,
            .required_instance_extensions = inst_exts,
            .required_instance_extension_count = sizeof inst_exts / sizeof *inst_exts,
            .required_device_extensions = dev_exts,
            .required_device_extension_count = sizeof dev_exts / sizeof *dev_exts,
            .frames_in_flight = 2,
        };
        /* MoltenVK's VK_KHR_portability_enumeration / _subset are handled
         * inside optics_gfx_device_create (it auto-enables both when advertised). */
        if (optics_gfx_device_create(&ddesc, &device) != OPTICS_GFX_OK) {
            fprintf(stderr, "optics_gfx_device_create failed (is MoltenVK installed?)\n");
            goto fail;
        }

        /* --- Metal surface + gfx surface/canvas -------------------- */
        if (![view.layer isKindOfClass:[CAMetalLayer class]]) {
            fprintf(stderr, "view backing layer is not CAMetalLayer\n");
            goto fail;
        }
        vk_surface = create_vk_surface(device, view.layer);
        if (!vk_surface) {
            fprintf(stderr, "vkCreateMetalSurfaceEXT failed\n");
            goto fail;
        }

        uint32_t phys_w, phys_h;
        view_physical_size(pl, &phys_w, &phys_h);

        optics_gfx_surface_desc sdesc = {
            .type = OPTICS_GFX_TYPE_SURFACE_DESC,
            .vk_surface_khr = vk_surface,
            .width = phys_w,
            .height = phys_h,
            /* Non-blocking present — same rationale as the Wayland backend:
             * a FIFO/vsync present would block the main thread and freeze
             * input handling; the frame loop paces itself instead. */
            .vsync = false,
        };
        if (optics_gfx_surface_create(device, &sdesc, &surface) != OPTICS_GFX_OK) {
            fprintf(stderr, "optics_gfx_surface_create failed\n");
            goto fail;
        }

        if (optics_gfx_canvas_create(
                &(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC, .surface = surface},
                &canvas) != OPTICS_GFX_OK) {
            fprintf(stderr, "optics_gfx_canvas_create failed\n");
            goto fail;
        }

        if (!optics_window__ui_start(cfg->ui,
                                     &(optics_window_ui_start_info){
                                         .device = device,
                                         .scale = pl->scale,
                                         .dark = cfg->dark || optics_window_system_prefers_dark(),
                                         .services = {.clipboard_set_text = clip_set_text,
                                                      .clipboard_request_text = clip_request_text,
                                                      .start_drag = cocoa_start_drag,
                                                      .user = (__bridge void *)pl},
                                     })) {
            fprintf(stderr, "window UI host start failed\n");
            goto fail;
        }
        ui = cfg->ui;
        ui_started = true;

        if (cfg->start && !cfg->start(device, cfg->user)) {
            fprintf(stderr, "window host start callback failed\n");
            goto fail;
        }
        host_started = true;

        pctx.pl = pl;
        pctx.surface = surface;
        pctx.canvas = canvas;
        pctx.cfg = cfg;

        /* Decoupled Presentation Engine (ADR-0124): launch the dedicated
         * presentation worker thread for every host that does not need a
         * main-thread prepare pass. Recorded host content travels through the
         * mailbox as an immutable display list. */
        if (!cfg->prepare) {
            optics_window_mailbox_init(&pl->mailbox, cfg->ui);
            pl->present_sem = dispatch_semaphore_create(0);
            atomic_init(&pl->presenter_running, true);
            if (pthread_create(&pl->present_thread, nullptr, cocoa_presenter_thread_main, &pctx) ==
                0)
                pl->has_presenter_thread = true;
            else
                optics_window_mailbox_destroy(&pl->mailbox);
        }

        /* --- Frame loop ----------------------------------------------
         * Presentation is paced by the display pacer (display_pacer.h, ADR-0122),
         * not by ad-hoc client timer arithmetic.
         *
         * The surface presents non-blocking (Mailbox / Immediate) so acquiring an
         * image never freezes input handling. The cadence state machine
         * (optics_window_pacer) owns the whole decision: paint, skip, or quiesce — plus
         * the poll budget:
         *
         *   - The display refresh rate is queried dynamically from Cocoa /
         *     NSScreen (cocoa_query_refresh_ns), unlocking 120 Hz ProMotion
         *     displays rather than clamping to 60 Hz (INV-PACE-02).
         *   - Zero-render skips (optics_window_request_frame_skip_render) advance the
         *     scheduling baseline cleanly, eliminating the 100% CPU spin bug
         *     (INV-PACE-03).
         *   - Time-based UI advances on the simulation clock rather than render
         *     timestamps (INV-PACE-04).
         *
         * A ui-only host reaches full quiescence (quiesced = true, blocking in
         * nextEventMatchingMask with distantFuture); a host with cfg->record keeps
         * the low idle tick alive so its cfg->build can observe state changes. */
        optics_window_pacer pacer;
        optics_window_pacer_init(&pacer);
        pl->refresh_ns = cocoa_query_refresh_ns(pl->window);
        optics_window_pacer_set_refresh(&pacer, pl->refresh_ns);

        int frame_no = 0;
        /* Sticky until a frame containing the latest ui build is actually
         * presented — see app_wayland.c for the full rationale. */
        bool surface_needs_paint = true;
        bool has_presented_clear = false;
        optics_gfx_color last_presented_clear = {};
        bool quiesced = false;
        long long wait_ns = 0;
        long long last_sim_ns = 0;
        double prev_cx = pl->acc.cx, prev_cy = pl->acc.cy;
        const bool has_host_content = (cfg->prepare != nullptr || cfg->record != nullptr);

        pl->ui = ui;

        /* Live colour-scheme watching: only when not forcing dark. The KVO
         * callback fires on this thread and updates the ui theme in place
         * — the next frame renders with the new palette. -1 means the
         * watcher could not register — degrade to the startup-only query.
         * The backend registers on its reserved internal slot
         * (theme_watch_internal.h), never the host's public watch slot. */
        pl->theme_watching = false;
        if (!cfg->dark)
            pl->theme_watching = (optics_window_theme__watch_backend(on_color_scheme_changed,
                                                                     (__bridge void *)pl) == 0);

        /* Accessibility preferences (ADR-0075): apply the OS's
         * reduced-motion / high-contrast / text-scale preferences to ui
         * at startup, then watch via NSWorkspace's accessibility-display
         * options notification (backend slot, a11y_prefs_internal.h).
         * Applied unconditionally — accessibility is not opt-in. */
        {
            optics_window_a11y_prefs prefs = optics_window_a11y_prefs_query();
            optics_window__ui_set_a11y_prefs(ui, &prefs);
        }
        pl->a11y_prefs_watching =
            (optics_window_a11y_prefs__watch_backend(on_a11y_prefs, (__bridge void *)pl) == 0);

        /* Accessibility bridge: the darwin build ships a11y_stub.c, so this
         * is inert today; the call sites stay so a future NSAccessibility
         * bridge drops in without backend changes. Fail-soft. */
        pl->a11y_running = (optics_window_a11y_init() == 0);

        while (pl->running) {
            @autoreleasepool {
                /* Wait until the next frame deadline, or wake immediately on incoming
                 * events. The poll budget is governed by optics_window_pacer (ADR-0122) and is
                 * `>= 1 ns` whenever active, preventing busy polling. */
                /* -1 = wait indefinitely (quiesced), 0 = overdue, else ns. */
                const int64_t base_wait_ns = quiesced ? -1 : (wait_ns <= 0 ? 0 : wait_ns);
                const int64_t until_ns = optics_window_wake_clamp(
                    pl->wake_deadline_ns, optics_window_now_ns(), base_wait_ns);
                NSDate *until;
                if (until_ns < 0)
                    until = [NSDate distantFuture];
                else if (until_ns == 0)
                    until = nil; /* overdue: poll without blocking */
                else
                    until = [NSDate dateWithTimeIntervalSinceNow:(double)until_ns * 1e-9];

                NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                    untilDate:until
                                                       inMode:NSDefaultRunLoopMode
                                                      dequeue:YES];
                bool woke_on_event = (event != nil);

                /* Drain the event burst without blocking so one frame folds
                 * all pending input (same shape as dispatch_pending on
                 * Wayland). Our own ApplicationDefined events are consumed
                 * here; everything else goes through the normal AppKit
                 * dispatch. */
                while (event) {
                    if ([event type] == NSEventTypeApplicationDefined &&
                        [event subtype] == kIrisEventSubtypeWakeup) {
                        optics_window_platform_wakeup_drain();
                    } else if ([event type] == NSEventTypeApplicationDefined &&
                               [event subtype] == kIrisEventSubtypePaste) {
                        deliver_paste(pl);
                    } else {
                        [NSApp sendEvent:event];
                    }
                    event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                               untilDate:nil
                                                  inMode:NSDefaultRunLoopMode
                                                 dequeue:YES];
                }
                [NSApp updateWindows];

                long long now = optics_window_now_ns();
                const bool host_wake_due = optics_window_wake_take_due(&pl->wake_deadline_ns, now);
                bool input_active = acc_has_user_input(pl, &prev_cx, &prev_cy);

                /* Quiescent fast-path: when completely idle with no pending events or
                 * input, evaluate idle pacer tick and sleep until external event. */
                if (quiesced && !input_active && !woke_on_event && !host_wake_due &&
                    !pl->animation_frame_requested) {
                    optics_window_pace_inputs idle_in = {
                        .now_ns = now,
                        .refresh_ns = pl->refresh_ns,
                        .have_pulse_source = false,
                        .time_source = OPTICS_WINDOW_TIME_WALL,
                        .has_host_content = has_host_content,
                    };
                    optics_window_pace_decision idle_d = optics_window_pacer_tick(&pacer, &idle_in);
                    quiesced = (idle_d.action == OPTICS_WINDOW_PACE_QUIESCE);
                    wait_ns = idle_d.wait_timeout_ns;
                    continue;
                }

                bool host_animating = pl->animation_frame_requested;
                pl->animation_frame_requested = false;

                /* Backing-scale change (window dragged across Retina /
                 * non-Retina displays): tell ui so its replay transform
                 * matches, then re-fit the swapchain below. */
                bool resized_this_frame = false;
                if (pl->pending_scale > 0.0f && pl->pending_scale != pl->scale) {
                    pl->scale = pl->pending_scale;
                    cocoa_emit_scale(pl->scale);
                    optics_window__ui_set_scale(ui, pl->scale);
                    pl->resized = true;
                }
                if (pl->resized) {
                    if (!pl->has_presenter_thread) {
                        view_physical_size(pl, &phys_w, &phys_h);
                        (void)optics_gfx_surface_resize(surface, phys_w, phys_h);
                    }
                    pl->resized = false;
                    resized_this_frame = true;
                }

                /* Simulation clock (INV-PACE-04): evaluate animation and physics on
                 * predictable display refresh intervals rather than execution noise. */
                long long sim_ns = now;
                float dt =
                    (float)((double)(pl->refresh_ns > 0 ? pl->refresh_ns
                                                        : OPTICS_WINDOW_PACE_DEFAULT_REFRESH_NS) *
                            1e-9);
                if (last_sim_ns > 0 && sim_ns > last_sim_ns) {
                    dt = (float)((double)(sim_ns - last_sim_ns) * 1e-9);
                    if (dt > 0.25f)
                        dt = 0.25f;
                }
                last_sim_ns = sim_ns;

                optics_window_input in;
                drain_input(pl, &in, dt);
                if (cfg->log_raw)
                    log_raw(&in);

                optics_window__ui_frame(ui, &in, &pl->ui_frame);

                /* Inert with a11y_stub.c; kept for a future NSAccessibility
                 * bridge. */
                if (pl->a11y_running && ui)
                    (void)optics_window_a11y_update(ui);

                /* Cursor: follow the hovered widget's semantic hint unless
                 * the host pinned a cursor with optics_window_set_cursor. */
                if (cursor_follow_hint(pl))
                    cursor_apply(pl);

                /* Cadence evaluation via optics_window_pacer (ADR-0122). */
                bool chrome_damaged = pl->ui_frame.damaged;
                bool surface_forced = resized_this_frame || surface_needs_paint;

                /* Include any request_animation_frame() raised inside build() so the
                 * pacer never quiesces on the very frame the host asked to stay active. */
                if (pl->animation_frame_requested) {
                    host_animating = true;
                    pl->animation_frame_requested = false;
                }

                optics_window_pace_inputs pace_in = {
                    .now_ns = now,
                    .refresh_ns = pl->refresh_ns,
                    .have_pulse_source = false,
                    .time_source = OPTICS_WINDOW_TIME_WALL,
                    .input_active = input_active,
                    .host_animating = host_animating,
                    .host_skip_render = pl->frame_skip_render,
                    .host_static = pl->record_static,
                    .has_host_content = has_host_content,
                    .chrome_damaged = chrome_damaged,
                    .caret_ticking = pl->ui_frame.caret_ticking,
                    .surface_needs_paint = surface_forced,
                    .ui_animating = pl->ui_frame.animating,
                };
                pl->frame_skip_render = false;
                pl->record_static = false;

                optics_window_pace_decision d = optics_window_pacer_tick(&pacer, &pace_in);
                quiesced = (d.action == OPTICS_WINDOW_PACE_QUIESCE);
                wait_ns = d.wait_timeout_ns;

                if (d.action == OPTICS_WINDOW_PACE_PAINT) {
                    surface_needs_paint = true;

                    if (pl->has_presenter_thread) {
                        /* Decoupled Presentation Engine (ADR-0124 & ADR-0127): hand off immutable
                         * snapshot and optional host recorded display list to dedicated
                         * presentation worker thread. */
                        optics_gfx_display_list *host_list =
                            optics_window_record_host_canvas(cfg, pl->scale);

                        optics_window_ui_snapshot *snapshot = nullptr;
                        if (optics_window__ui_snapshot_create(ui, &snapshot) == OPTICS_GFX_OK ||
                            host_list != nullptr) {
                            optics_window_frame_packet *pkt =
                                optics_window_mailbox_acquire(&pl->mailbox);
                            if (pkt) {
                                pkt->snapshot = snapshot;
                                pkt->host_list = host_list;
                                /* Resolve the frame's damage set on the UI
                                 * thread: the presentation thread must not
                                 * re-query ui, and the set has to travel with
                                 * the snapshot it describes. Hosts with opaque
                                 * canvas content cannot be localised by ui's
                                 * damage set alone. */
                                pkt->force_paint = surface_forced || has_host_content;
                                pkt->damage_count =
                                    pkt->force_paint
                                        ? 0
                                        : optics_window__ui_damage_rects(
                                              ui, pkt->damage, OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY);
                                pkt->clear_color = pl->ui_frame.clear_color;
                                pkt->has_clear = !cfg->no_clear;
                                pkt->scale = pl->scale;
                                pkt->width = pl->width;
                                pkt->height = pl->height;
                                optics_window_mailbox_publish(&pl->mailbox, pkt);
                                dispatch_semaphore_signal(pl->present_sem);
                                /* Without a UI layer there is nothing to activate:
                                 * the published host content is the whole frame. */
                                if (!ui || optics_window__ui_snapshot_activate(ui, snapshot) ==
                                               OPTICS_GFX_OK) {
                                    surface_needs_paint = false;
                                }
                                if (++frame_no == 1) {
                                    fprintf(stderr,
                                            "first frame presented: %dx%d logical, %ux%u device "
                                            "(scale=%.2f)\n",
                                            pl->width, pl->height,
                                            (uint32_t)lroundf((float)pl->width * pl->scale),
                                            (uint32_t)lroundf((float)pl->height * pl->scale),
                                            pl->scale);
                                }
                            }
                            optics_window__ui_snapshot_release(ui, snapshot);
                            if (host_list) {
                                optics_gfx_display_list_release(host_list);
                            }
                        }
                        continue;
                    }

                    optics_gfx_surface_info info;
                    optics_gfx_surface_get_info(surface, &info);

                    /* Clear to the current theme's body background. */
                    optics_gfx_color clear = pl->ui_frame.clear_color;
                    optics_gfx_color *pass_clear = cfg->no_clear ? nullptr : &clear;

                    /* Damage for this frame, recorded in the surface's ledger at
                     * begin (ADR-0205). A host with opaque canvas content (or a
                     * forced repaint) records the full extent — its content is
                     * not ui-localisable. */
                    optics_window_frame_damage dmg = {.full = true};
                    const bool clear_changed =
                        !cfg->no_clear && (!has_presented_clear || clear != last_presented_clear);
                    if (!surface_forced && !has_host_content && !clear_changed)
                        dmg = optics_window_frame_ui_damage(ui, pl->scale, (int32_t)info.width,
                                                            (int32_t)info.height,
                                                            /*force_full=*/false);

                    optics_gfx_frame *frame = nullptr;
                    optics_gfx_result r = optics_window_frame_begin(surface, &dmg, &frame);
                    if (r == OPTICS_GFX_ERROR_SURFACE_LOST) {
                        view_physical_size(pl, &phys_w, &phys_h);
                        (void)optics_gfx_surface_resize(surface, phys_w, phys_h);
                        continue;
                    }
                    if (r == OPTICS_GFX_ERROR_INVALID_STATE)
                        continue;
                    if (r == OPTICS_GFX_ERROR_TIMEOUT)
                        continue;
                    if (r != OPTICS_GFX_OK)
                        break;

                    if (cfg->prepare)
                        cfg->prepare(frame, canvas, device, pl->scale, cfg->user);

                    /* Recorded host content draws *under* ui's chrome. */
                    bool drew = false;
                    optics_window_ui_snapshot *snapshot = nullptr;
                    optics_gfx_display_list *host_list =
                        optics_window_record_host_canvas(cfg, pl->scale);

                    /* The set travels to the pass as a set (ADR-0149). */
                    const optics_window_pass_scope scope = optics_window_frame_pass_scope(frame);
                    optics_gfx_canvas_pass_desc pass_desc = {
                        .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                        .frame = frame,
                        .clear_color = pass_clear,
                        .damage = {.rects = scope.rects, .count = scope.count},
                        .clear_extent = scope.full,
                    };

                    if (optics_gfx_canvas_begin(canvas, &pass_desc) == OPTICS_GFX_OK) {
                        if (host_list) {
                            drew = optics_gfx_canvas_submit_display_list(
                                       canvas, &(optics_gfx_canvas_submit_display_list_opts){
                                                   .list = host_list}) == OPTICS_GFX_OK;
                        }
                        if (!ui) {
                            /* Canvas-only host: the cleared pass plus whatever the host
                             * recorded is the frame. */
                            drew = true;
                        } else if (optics_window__ui_snapshot_create(ui, &snapshot) ==
                                   OPTICS_GFX_OK) {
                            drew = (optics_window__ui_snapshot_submit(ui, snapshot, canvas) ==
                                    OPTICS_GFX_OK) ||
                                   drew;
                        }
                        if (optics_gfx_canvas_end(canvas) != OPTICS_GFX_OK)
                            drew = false;
                    }
                    optics_gfx_display_list_release(host_list);

                    if (!drew) {
                        optics_window__ui_snapshot_release(ui, snapshot);
                        goto fail;
                    }
                    optics_window__capture_job capture_job = {};
                    optics_window__capture_arm(surface, frame, &capture_job);
                    if (optics_gfx_frame_submit(frame) != OPTICS_GFX_OK) {
                        optics_window__ui_snapshot_release(ui, snapshot);
                        goto fail;
                    }
                    r = optics_gfx_frame_present(frame);
                    if (r == OPTICS_GFX_ERROR_SURFACE_LOST) {
                        view_physical_size(pl, &phys_w, &phys_h);
                        (void)optics_gfx_surface_resize(surface, phys_w, phys_h);
                        has_presented_clear = false;
                    } else if (r != OPTICS_GFX_OK) {
                        optics_window__ui_snapshot_release(ui, snapshot);
                        goto fail;
                    } else if (drew) {
                        optics_window__capture_write(surface, &capture_job);
                        if (ui &&
                            optics_window__ui_snapshot_activate(ui, snapshot) != OPTICS_GFX_OK) {
                            optics_window__ui_snapshot_release(ui, snapshot);
                            goto fail;
                        }
                        surface_needs_paint = false;
                        if (!cfg->no_clear) {
                            last_presented_clear = clear;
                            has_presented_clear = true;
                        } else {
                            has_presented_clear = false;
                        }
                    }

                    optics_window__ui_snapshot_release(ui, snapshot);

                    if (++frame_no == 1) {
                        /* Re-read: begin may have recreated the swapchain. */
                        optics_gfx_surface_get_info(surface, &info);
                        fprintf(stderr,
                                "first frame presented: %dx%d logical, %ux%u device (scale=%.1f)\n",
                                pl->width, pl->height, info.width, info.height, (double)pl->scale);
                    }
                }

                if (quiesced) {
                    optics_window__ui_quiesce(ui);
                }
            } /* @autoreleasepool (loop iteration) */
        }

        rc = 0; /* success — fall through to the unified cleanup below */

        /* --- Cleanup (shared by the success path and every goto fail) --- */
    fail:
        /* Let the host release every resource created from window's borrowed
         * device before that device, the ui context, or the canvas
         * disappears. Keep the active platform published during the
         * callback so thread-affine window helpers remain valid. */
        if (host_started && cfg->stop)
            cfg->stop(device, cfg->user);
        if (ui_started)
            optics_window__ui_stop(cfg->ui);

        /* Stop publishing this platform to the context-free APIs — any host
         * call after this returns is a no-op rather than a use-after-free. */
        g_active_pl = nil;

        /* Stop decoupled presenter thread before teardown (ADR-0124, INV-THREAD-04) */
        if (pl->has_presenter_thread) {
            atomic_store_explicit(&pl->presenter_running, false, memory_order_release);
            dispatch_semaphore_signal(pl->present_sem);
            pthread_join(pl->present_thread, nullptr);
            optics_window_mailbox_destroy(&pl->mailbox);
            pl->has_presenter_thread = false;
        }

        /* GPU side first: let in-flight work finish before tearing down. */
        if (device)
            optics_gfx_device_wait_idle(device);
        if (ui_started)
            optics_window__ui_destroy(cfg->ui);
        pl->ui = nullptr; /* after this, queued main-thread callbacks must not touch ui */
        if (pl->theme_watching)
            optics_window_theme__unwatch_backend();
        if (pl->a11y_prefs_watching)
            optics_window_a11y_prefs__unwatch_backend();
        if (pl->a11y_running)
            optics_window_a11y_shutdown();
        /* Wakeup seam teardown: unwatch above removed the KVO observer, so
         * nothing posts past this point — but a detached subsystem thread
         * still could, so unregister the kick first (late posts then fail
         * cleanly), then drain whatever was legitimately queued. */
        if (wakeup_registered) {
            optics_window_platform_wakeup_set_kick(nullptr, nullptr);
            optics_window_platform_wakeup_drain();
        }
        if (canvas)
            optics_gfx_canvas_release(canvas);
        if (surface)
            optics_gfx_surface_release(surface);
        if (vk_surface)
            destroy_vk_surface(device, vk_surface);
        if (device)
            optics_gfx_device_release(device);

        /* AppKit side: detach delegate/back-pointers first so no late
         * callback can touch torn-down state, then close the window. ARC
         * releases the NS objects when the strong locals go out of scope. */
        pl->ui = nullptr;
        pl->pending_paste = nil;
        if (view)
            view->_platform = nil;
        if (window) {
            [window setDelegate:nil];
            [window close];
        }
    } /* @autoreleasepool (function) */
    return rc;
}
