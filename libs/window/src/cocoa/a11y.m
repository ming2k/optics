/* cocoa/a11y.m — NSAccessibility bridge (the macOS transport for
 * <optics/window/a11y.h>), the counterpart of linux/a11y_atspi.c and win32/a11y.c.
 *
 * macOS accessibility is a pull-based object graph: VoiceOver asks a view for its
 * accessibility children, then asks each child for its role, label, value, frame
 * and actions. The window draws into a CAMetalLayer-backed NSView, so the graph
 * is built here from the ui layer's semantic walk — one element per semantic node,
 * rebuilt whenever optics_window_a11y_update() sees the tree.
 *
 * Every role -> AX role decision lives in a11y_util.c, which is compiled and
 * unit-tested on all platforms; this file is only the AppKit adapter.
 *
 * NOT YET VERIFIED ON A REAL MAC. Compile-checked by the macOS CI lane
 * (.github/workflows/ci-cross.yml, job `macos`) only. Needs on-hardware
 * validation with VoiceOver: that the element tree is walked rather than the view
 * treated as opaque, that frames stay correct after an NSWindow move, and that
 * AXPress reaches optics_window_ui_host.a11y_activate. */

#include "a11y/a11y_internal.h"
#include "a11y/a11y_util.h"

#import <AppKit/AppKit.h>

static const optics_window_ui_host *g_ui_host = nullptr;

/* File-scope accessor for the ObjC methods below; static so the bridge does not
 * export a symbol nothing outside this file should call. */
static const optics_window_ui_host *a11y_host(void) { return g_ui_host; }

/* One element per semantic node. Subclassing is what makes an element
 * actionable: AppKit sends AXPress to accessibilityPerformPress. */
@interface OpticsA11yElement : NSAccessibilityElement
@property(nonatomic, assign) optics_window_node_id node_id;
@end

@implementation OpticsA11yElement
/* AppKit sends this when VoiceOver moves focus to the element; it must not press. */
- (void)setAccessibilityFocused:(BOOL)focused {
    [super setAccessibilityFocused:focused];
    const optics_window_ui_host *host = a11y_host();
    if (focused && host && host->a11y_focus && self.node_id != 0)
        host->a11y_focus(host->user, self.node_id);
}

- (BOOL)accessibilityPerformPress {
    const optics_window_ui_host *host = a11y_host();
    if (host && host->a11y_activate && self.node_id != 0) {
        host->a11y_activate(host->user, self.node_id);
        return YES;
    }
    return NO;
}
@end

static NSMutableArray<NSAccessibilityElement *> *g_elements = nil;
static __weak NSView *g_view = nil;
static bool g_active = false;

/* One entry per semantic node, kept so the second pass can link the tree: the
 * walk hands parent ids, and VoiceOver reads the hierarchy, not a flat run. */
typedef struct cocoa_node {
    optics_window_node_id id;
    optics_window_node_id parent;
    __unsafe_unretained NSAccessibilityElement *element;
} cocoa_node;

#define COCOA_MAX_NODES 512

/* C visitor: optics_window_a11y_visit_fn is a function pointer, not a block. */
typedef struct cocoa_walk {
    NSView *view;
    NSPoint origin; /* view's frame origin in screen coordinates */
    CGFloat height;
    cocoa_node nodes[COCOA_MAX_NODES];
    uint32_t count;
} cocoa_walk;

static void cocoa_visit(const optics_window_semantics *sem, optics_gfx_rect b,
                        optics_window_node_id id, optics_window_node_id parent, void *user) {
    cocoa_walk *w = user;
    if (!sem || sem->role == OPTICS_WINDOW_ROLE_NONE || w->count >= COCOA_MAX_NODES)
        return;
    OpticsA11yElement *el = [[OpticsA11yElement alloc] init];
    el.node_id = id;
    [el setAccessibilityRole:@(optics_window_a11y__cocoa_role(sem->role))];
    if (sem->name)
        [el setAccessibilityLabel:@(sem->name)];
    /* AppKit has no aria-description; AXHelp is what VoiceOver reads after the
     * label, which is where a column's sort direction belongs. */
    if (sem->description)
        [el setAccessibilityHelp:@(sem->description)];
    if (sem->value)
        [el setAccessibilityValue:@(sem->value)];
    [el setAccessibilityElement:YES];
    [el setAccessibilityEnabled:(sem->flags & OPTICS_WINDOW_A11Y_DISABLED) == 0];
    /* AXFocused is deliberately not written from the snapshot: AppKit owns it,
     * and writing it here would route back through -setAccessibilityFocused: and
     * ask ui to focus a node ui already has focused. */
    if (sem->flags & OPTICS_WINDOW_A11Y_SELECTED)
        [el setAccessibilitySelected:YES];
    if (sem->flags & OPTICS_WINDOW_A11Y_EXPANDED)
        [el setAccessibilityExpanded:YES];
    /* -accessibilityFrame is in screen coordinates, bottom-left origin; ui bounds
     * are logical pixels from the view's top-left, so y is mirrored. */
    [el setAccessibilityFrame:NSMakeRect(w->origin.x + b.x, w->origin.y + w->height - b.y - b.h,
                                         b.w, b.h)];
    w->nodes[w->count].id = id;
    w->nodes[w->count].parent = parent;
    w->nodes[w->count].element = el;
    w->count++;
    [g_elements addObject:el];
}

/* Second pass: attach every element to its nearest semantic ancestor, so the graph
 * mirrors the tree instead of hanging every node off the view. A node whose
 * ancestor is not itself semantic (or is not in this walk) hangs off the view. */
static void link_hierarchy(cocoa_walk *w) {
    /* The walk is pre-order, so a node's nearest semantic ancestor always precedes
     * it: one backward scan finds it, instead of a full scan per node. Children are
     * appended in walk order, which is the order VoiceOver reads them in. */
    NSMutableArray *top = [NSMutableArray array];
    for (uint32_t i = 0; i < w->count; i++) {
        NSAccessibilityElement *parent_element = nil;
        for (uint32_t p = i; p-- > 0;) {
            if (w->nodes[p].id == w->nodes[i].parent) {
                parent_element = w->nodes[p].element;
                break;
            }
        }
        if (!parent_element) {
            /* A root of the semantic tree is a child of the view, and says so on
             * both sides: AppKit resolves the graph from either direction. */
            [w->nodes[i].element setAccessibilityParent:w->view];
            [top addObject:w->nodes[i].element];
            continue;
        }
        [w->nodes[i].element setAccessibilityParent:parent_element];
        NSArray *siblings = [parent_element accessibilityChildren];
        NSMutableArray *children = siblings ? [siblings mutableCopy] : [NSMutableArray array];
        [children addObject:w->nodes[i].element];
        [parent_element setAccessibilityChildren:children];
    }
    [w->view setAccessibilityChildren:top];
}

/* The content view of the application's window. Resolved here rather than handed
 * over by the backend: the bridge needs no hook in cocoa/run.m, and one window per
 * application is this library's contract. */
static NSView *bridge_view(void) {
    if (g_view)
        return g_view;
    NSWindow *window = [NSApp keyWindow] ? [NSApp keyWindow] : [NSApp mainWindow];
    NSView *view = [window contentView];
    if (view) {
        [view setAccessibilityElement:NO]; /* the window is a container of elements */
        g_view = view;
    }
    return view;
}

static void build_elements(void) {
    [g_elements removeAllObjects];
    NSView *view = bridge_view();
    if (!g_active || !g_ui_host || !g_ui_host->a11y_walk || !view)
        return;
    const NSRect in_window = [view convertRect:[view bounds] toView:nil];
    const NSRect on_screen =
        view.window ? [view.window convertRectToScreen:in_window] : in_window;
    cocoa_walk w = {};
    w.view = view;
    w.origin = on_screen.origin;
    w.height = [view bounds].size.height;
    g_ui_host->a11y_walk(g_ui_host->user, cocoa_visit, &w);
    link_hierarchy(&w);
}

const bool optics_window_a11y_bridge_present = true;

OPTICS_WINDOW_API int optics_window_a11y_init(void) {
    if (g_active)
        return 0;
    g_elements = [[NSMutableArray alloc] init];
    g_active = true;
    return 0;
}

OPTICS_WINDOW_API bool optics_window_a11y_is_active(void) {
    /* Pull-based: an installed element graph is what "active" means; VoiceOver's
     * queries are what make it observable. */
    return g_active;
}

OPTICS_WINDOW_API int optics_window_a11y_update(const optics_window_ui_host *ui) {
    if (!g_active || !ui)
        return -1;
    g_ui_host = ui;
    build_elements();
    /* VoiceOver re-reads the element graph on this notification; without it a
     * rebuilt tree is not noticed until something else changes. */
    if (g_view)
        NSAccessibilityPostNotification(g_view, NSAccessibilityLayoutChangedNotification);
    return 0;
}

OPTICS_WINDOW_API void optics_window_a11y_shutdown(void) {
    if (!g_active)
        return;
    [g_elements removeAllObjects];
    g_elements = nil;
    g_ui_host = nullptr;
    if (g_view)
        [g_view setAccessibilityChildren:@[]];
    g_active = false;
}
