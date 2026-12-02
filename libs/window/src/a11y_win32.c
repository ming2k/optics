/* a11y_win32.c — UI Automation provider (the Windows transport for
 * <optics/window/a11y.h>), the counterpart of a11y_atspi.c.
 *
 * Windows has no pollable accessibility fd: clients call into a COM provider.
 * This file publishes one provider object per semantic node and answers their
 * queries from the snapshot optics_window_a11y_update() builds out of the ui
 * layer's semantic walk. The seam is WM_GETOBJECT with UiaRootObjectId, answered
 * from the window procedure through optics_window_a11y__win32_getobject().
 *
 * Every role decision (control type, affordance) lives in a11y_util.c, which is
 * compiled and unit-tested on all platforms; this file is only the COM adapter.
 *
 * NOT YET VERIFIED ON A REAL WINDOWS MACHINE. Compile-checked for
 * x86_64-windows-gnu by tools/ci/zig-win32-check.sh only — the same status
 * app_win32.c documents. Needs on-hardware validation: that Narrator and NVDA
 * walk the fragment tree, that pattern invocation reaches
 * optics_window_ui_host.a11y_activate, and that no provider is freed while a
 * client still holds it (the refcount reuses table slots). */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "a11y_internal.h"
#include "a11y_util.h"

#include <ole2.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <uiautomation.h>
#include <uiautomationclient.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>
#include <windows.h>

#define A11Y_WIN32_MAX_NODES 512

typedef struct w32_provider w32_provider;

/* One provider serves both the simple and the fragment interfaces: in COM a
 * fragment root *is* a fragment, so the derived vtable carries the base slots and
 * a QueryInterface for either returns the same object. */
struct w32_provider {
    IRawElementProviderFragmentRoot root_iface; /* fragment root (root object) */
    IRawElementProviderFragment frag_iface;     /* fragment (every object)      */
    IRawElementProviderSimple simple_iface;
    IInvokeProvider invoke_iface;
    IToggleProvider toggle_iface;
    IExpandCollapseProvider expand_iface;
    ISelectionItemProvider select_iface;
    IValueProvider value_iface;
    LONG refs;
    /* Identity is the semantic node id, never the snapshot index: the tree
     * reorders when a node disappears, so a slot-keyed provider would start
     * answering for whichever node moved into it. 0 = the window root. */
    optics_window_node_id node_id;
    int32_t slot; /* where it was cached; -1 once detached */
};

static struct {
    bool active;
    HWND hwnd;
    optics_window_a11y__node nodes[A11Y_WIN32_MAX_NODES];
    uint32_t count;
    w32_provider *providers[A11Y_WIN32_MAX_NODES];
    w32_provider root;
    bool root_ready;
    const optics_window_ui_host *ui_host;
} g_w32;

static IRawElementProviderSimpleVtbl simple_vtbl;
static IRawElementProviderFragmentRootVtbl root_vtbl;
static IRawElementProviderFragmentVtbl frag_vtbl;
static IInvokeProviderVtbl invoke_vtbl;
static IToggleProviderVtbl toggle_vtbl;
static IExpandCollapseProviderVtbl expand_vtbl;
static ISelectionItemProviderVtbl select_vtbl;
static IValueProviderVtbl value_vtbl;

/* ------------------------------------------------------------------ */
/*  Provider table and recovery                                       */
/* ------------------------------------------------------------------ */

/* Reference counting and id lookup are used by the cache, which is defined first;
 * declare them here rather than reordering the file around COM plumbing. */
static ULONG provider_add_ref(w32_provider *p);
static ULONG provider_release(w32_provider *p);
static int32_t slot_of_id(optics_window_node_id id);

static void provider_init(w32_provider *p, int32_t slot, optics_window_node_id node_id) {
    p->root_iface.lpVtbl = &root_vtbl;
    p->frag_iface.lpVtbl = &frag_vtbl;
    p->simple_iface.lpVtbl = &simple_vtbl;
    p->invoke_iface.lpVtbl = &invoke_vtbl;
    p->toggle_iface.lpVtbl = &toggle_vtbl;
    p->expand_iface.lpVtbl = &expand_vtbl;
    p->select_iface.lpVtbl = &select_vtbl;
    p->value_iface.lpVtbl = &value_vtbl;
    p->refs = 1;
    p->node_id = node_id;
    p->slot = slot;
}

/* The provider for snapshot `slot`, or nullptr when the slot is not part of the
 * current tree. The cache is keyed on the node id: a cached object that belongs to
 * a different node is evicted (its cache reference dropped, so it dies unless a
 * client still holds it) rather than handed out. */
static w32_provider *provider_for_slot(int32_t slot) {
    if (slot == -1)
        return g_w32.root_ready ? &g_w32.root : nullptr;
    if (slot < 0 || (uint32_t)slot >= g_w32.count)
        return nullptr;
    const optics_window_node_id id = g_w32.nodes[slot].id;
    w32_provider *p = g_w32.providers[slot];
    if (p && p->node_id != id) {
        g_w32.providers[slot] = nullptr;
        provider_release(p); /* drop the cache's reference, not the object */
        p = nullptr;
    }
    if (!p) {
        p = (w32_provider *)calloc(1, sizeof *p);
        if (!p)
            return nullptr;
        provider_init(p, slot, id);
        g_w32.providers[slot] = p;
    }
    return p;
}

static w32_provider *provider_from_root(IRawElementProviderFragmentRoot *iface) {
    return iface ? (w32_provider *)((char *)iface - offsetof(w32_provider, root_iface)) : nullptr;
}
static w32_provider *provider_from_frag(IRawElementProviderFragment *iface) {
    return iface ? (w32_provider *)((char *)iface - offsetof(w32_provider, frag_iface)) : nullptr;
}
static w32_provider *provider_from_simple(IRawElementProviderSimple *iface) {
    return iface ? (w32_provider *)((char *)iface - offsetof(w32_provider, simple_iface)) : nullptr;
}
static w32_provider *provider_from_invoke(IInvokeProvider *iface) {
    return iface ? (w32_provider *)((char *)iface - offsetof(w32_provider, invoke_iface)) : nullptr;
}
static w32_provider *provider_from_toggle(IToggleProvider *iface) {
    return iface ? (w32_provider *)((char *)iface - offsetof(w32_provider, toggle_iface)) : nullptr;
}
static w32_provider *provider_from_expand(IExpandCollapseProvider *iface) {
    return iface ? (w32_provider *)((char *)iface - offsetof(w32_provider, expand_iface)) : nullptr;
}
static w32_provider *provider_from_select(ISelectionItemProvider *iface) {
    return iface ? (w32_provider *)((char *)iface - offsetof(w32_provider, select_iface)) : nullptr;
}
static w32_provider *provider_from_value(IValueProvider *iface) {
    return iface ? (w32_provider *)((char *)iface - offsetof(w32_provider, value_iface)) : nullptr;
}

/* ------------------------------------------------------------------ */
/*  Snapshot queries                                                  */
/* ------------------------------------------------------------------ */

/* The node this provider currently stands for, resolved by id on every access:
 * the snapshot is rebuilt each frame, so a cached slot index would go stale. A
 * provider whose node left the tree has no node, and every query on it reports
 * UIA_E_ELEMENTNOTAVAILABLE instead of reading somebody else's row. */
static optics_window_a11y__node *node_of(const w32_provider *p) {
    if (!p || p->node_id == 0)
        return nullptr;
    const int32_t slot = slot_of_id(p->node_id);
    return slot >= 0 ? &g_w32.nodes[slot] : nullptr;
}

static int32_t slot_of_id(optics_window_node_id id) {
    for (uint32_t i = 0; i < g_w32.count; i++)
        if (g_w32.nodes[i].id == id)
            return (int32_t)i;
    return -1;
}

static bool snapshot_has_id(optics_window_node_id id) {
    return slot_of_id(id) >= 0;
}

static BSTR bstr_from_utf8(const char *utf8) {
    if (!utf8 || !utf8[0])
        return nullptr;
    const int need = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (need <= 0)
        return nullptr;
    BSTR b = SysAllocStringLen(nullptr, (UINT)need);
    if (!b)
        return nullptr;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, b, need);
    return b;
}

static VARIANT variant_string(const char *utf8) {
    VARIANT v;
    VariantInit(&v);
    BSTR b = bstr_from_utf8(utf8);
    if (b) {
        V_VT(&v) = VT_BSTR;
        V_BSTR(&v) = b;
    }
    return v;
}

static VARIANT variant_int(int32_t value) {
    VARIANT v;
    VariantInit(&v);
    V_VT(&v) = VT_I4;
    V_I4(&v) = value;
    return v;
}

static VARIANT variant_bool(bool value) {
    VARIANT v;
    VariantInit(&v);
    V_VT(&v) = VT_BOOL;
    V_BOOL(&v) = value ? VARIANT_TRUE : VARIANT_FALSE;
    return v;
}

/* ------------------------------------------------------------------ */
/*  IUnknown                                                          */
/* ------------------------------------------------------------------ */

static HRESULT provider_query_interface(w32_provider *p, REFIID riid, void **out) {
    if (!out)
        return E_INVALIDARG;
    *out = nullptr;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IRawElementProviderSimple))
        *out = &p->simple_iface;
    else if (IsEqualIID(riid, &IID_IRawElementProviderFragment))
        *out = &p->frag_iface;
    else if (IsEqualIID(riid, &IID_IRawElementProviderFragmentRoot))
        *out = &p->root_iface;
    else if (IsEqualIID(riid, &IID_IInvokeProvider))
        *out = &p->invoke_iface;
    else if (IsEqualIID(riid, &IID_IToggleProvider))
        *out = &p->toggle_iface;
    else if (IsEqualIID(riid, &IID_IExpandCollapseProvider))
        *out = &p->expand_iface;
    else if (IsEqualIID(riid, &IID_ISelectionItemProvider))
        *out = &p->select_iface;
    else if (IsEqualIID(riid, &IID_IValueProvider))
        *out = &p->value_iface;
    else
        return E_NOINTERFACE;
    /* COM contract: a successful QueryInterface returns an AddRef'd pointer. An
     * uncounted one would be freed from under the client on its next Release. */
    (void)provider_add_ref(p);
    return S_OK;
}

static ULONG provider_add_ref(w32_provider *p) {
    return (ULONG)InterlockedIncrement(&p->refs);
}

static ULONG provider_release(w32_provider *p) {
    /* The root is owned by the bridge for the window's lifetime and never dies:
     * clamp it so a client's stray Release cannot drive the count negative and
     * make every later AddRef report a dead object. */
    if (p == &g_w32.root) {
        LONG left = InterlockedDecrement(&p->refs);
        if (left < 1)
            left = InterlockedIncrement(&p->refs);
        return (ULONG)left;
    }
    const LONG left = InterlockedDecrement(&p->refs);
    if (left > 0)
        return (ULONG)left;
    /* Cache entries hold exactly one reference; dropping the last one clears the
     * slot (if this object is still the one cached there) and frees the object. */
    if (p->slot >= 0 && (uint32_t)p->slot < A11Y_WIN32_MAX_NODES && g_w32.providers[p->slot] == p)
        g_w32.providers[p->slot] = nullptr;
    free(p);
    return 0;
}

#define W32_UNKNOWN(iface_t, from, name)                                                           \
    static HRESULT name(iface_t *self, REFIID riid, void **out) {                                  \
        return provider_query_interface(from(self), riid, out);                                    \
    }                                                                                              \
    static ULONG name##_addref(iface_t *self) {                                                    \
        return provider_add_ref(from(self));                                                       \
    }                                                                                              \
    static ULONG name##_release(iface_t *self) {                                                   \
        return provider_release(from(self));                                                       \
    }

W32_UNKNOWN(IRawElementProviderSimple, provider_from_simple, simple_unknown)
W32_UNKNOWN(IRawElementProviderFragmentRoot, provider_from_root, root_unknown)
W32_UNKNOWN(IRawElementProviderFragment, provider_from_frag, frag_unknown)
W32_UNKNOWN(IInvokeProvider, provider_from_invoke, invoke_unknown)
W32_UNKNOWN(IToggleProvider, provider_from_toggle, toggle_unknown)
W32_UNKNOWN(IExpandCollapseProvider, provider_from_expand, expand_unknown)
W32_UNKNOWN(ISelectionItemProvider, provider_from_select, select_unknown)
W32_UNKNOWN(IValueProvider, provider_from_value, value_unknown)

/* ------------------------------------------------------------------ */
/*  IRawElementProviderSimple                                        */
/* ------------------------------------------------------------------ */

static HRESULT simple_get_options(IRawElementProviderSimple *self, enum ProviderOptions *out) {
    (void)self;
    if (!out)
        return E_INVALIDARG;
    *out = ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading;
    return S_OK;
}

static HRESULT simple_get_pattern(IRawElementProviderSimple *self, PATTERNID pattern,
                                  IUnknown **out) {
    w32_provider *p = provider_from_simple(self);
    if (!out)
        return E_INVALIDARG;
    *out = nullptr;
    const optics_window_a11y__node *n = node_of(p);
    if (!n)
        return S_OK; /* the window root exposes no patterns */
    const uint32_t aff = optics_window_a11y__affordances(n->role);
    IUnknown *iface = nullptr;
    switch (pattern) {
    case UIA_InvokePatternId:
        if (aff & OPTICS_WINDOW_A11Y__INVOKE)
            iface = (IUnknown *)&p->invoke_iface;
        break;
    case UIA_TogglePatternId:
        if (aff & OPTICS_WINDOW_A11Y__TOGGLE)
            iface = (IUnknown *)&p->toggle_iface;
        break;
    case UIA_ExpandCollapsePatternId:
        if (aff & OPTICS_WINDOW_A11Y__EXPAND_COLLAPSE)
            iface = (IUnknown *)&p->expand_iface;
        break;
    case UIA_SelectionItemPatternId:
        if (aff & OPTICS_WINDOW_A11Y__SELECT_ITEM)
            iface = (IUnknown *)&p->select_iface;
        break;
    case UIA_ValuePatternId:
        if (aff & OPTICS_WINDOW_A11Y__VALUE)
            iface = (IUnknown *)&p->value_iface;
        break;
    default:
        break;
    }
    if (iface)
        (void)provider_add_ref(p);
    *out = iface;
    return S_OK;
}

static HRESULT simple_get_property(IRawElementProviderSimple *self, PROPERTYID property,
                                   VARIANT *out) {
    w32_provider *p = provider_from_simple(self);
    if (!out)
        return E_INVALIDARG;
    VariantInit(out);
    const optics_window_a11y__node *n = node_of(p);
    if (!n) {
        if (property == UIA_ControlTypePropertyId)
            *out = variant_int(OPTICS_WINDOW_UIA_WINDOW);
        else if (property == UIA_IsControlElementPropertyId ||
                 property == UIA_IsContentElementPropertyId ||
                 property == UIA_IsKeyboardFocusablePropertyId)
            *out = variant_bool(true);
        return S_OK;
    }
    switch (property) {
    case UIA_NamePropertyId:
        *out = variant_string(n->name);
        break;
    case UIA_HelpTextPropertyId:
        /* The description: what the control *is*, not what it is called. */
        *out = variant_string(n->description);
        break;
    case UIA_ControlTypePropertyId:
        *out = variant_int((int32_t)optics_window_a11y__uia_control_type(n->role));
        break;
    case UIA_IsEnabledPropertyId:
    case UIA_IsKeyboardFocusablePropertyId:
        *out = variant_bool((n->flags & OPTICS_WINDOW_A11Y_DISABLED) == 0);
        break;
    case UIA_HasKeyboardFocusPropertyId:
        *out = variant_bool((n->flags & OPTICS_WINDOW_A11Y_FOCUSED) != 0);
        break;
    case UIA_IsControlElementPropertyId:
    case UIA_IsContentElementPropertyId:
        *out = variant_bool(n->role != OPTICS_WINDOW_ROLE_NONE);
        break;
    case UIA_IsOffscreenPropertyId:
        *out = variant_bool(n->bounds.w <= 0.0f || n->bounds.h <= 0.0f);
        break;
    default:
        break;
    }
    return S_OK;
}

static HRESULT simple_get_host_provider(IRawElementProviderSimple *self,
                                        IRawElementProviderSimple **out) {
    w32_provider *p = provider_from_simple(self);
    if (!out)
        return E_INVALIDARG;
    /* The window's own provider is the host for every fragment; the root has no
     * host above it. */
    *out = nullptr;
    if (p && p->slot != -1 && g_w32.hwnd) {
        IRawElementProviderSimple *host = nullptr;
        if (SUCCEEDED(UiaHostProviderFromHwnd(g_w32.hwnd, &host)))
            *out = host;
    }
    return S_OK;
}

static IRawElementProviderSimpleVtbl simple_vtbl = {
    .QueryInterface = simple_unknown,
    .AddRef = simple_unknown_addref,
    .Release = simple_unknown_release,
    .get_ProviderOptions = simple_get_options,
    .GetPatternProvider = simple_get_pattern,
    .GetPropertyValue = simple_get_property,
    .get_HostRawElementProvider = simple_get_host_provider,
};

/* ------------------------------------------------------------------ */
/*  IRawElementProviderFragment (and its Root derivation)             */
/* ------------------------------------------------------------------ */

static int32_t first_child_slot(int32_t slot) {
    const optics_window_node_id id = slot < 0 ? 0 : g_w32.nodes[slot].id;
    for (uint32_t i = 0; i < g_w32.count; i++)
        if (g_w32.nodes[i].parent == id)
            return (int32_t)i;
    return -1;
}

static int32_t next_sibling_slot(int32_t slot) {
    if (slot < 0 || (uint32_t)slot >= g_w32.count)
        return -1;
    const optics_window_node_id parent = g_w32.nodes[slot].parent;
    for (uint32_t i = (uint32_t)slot + 1; i < g_w32.count; i++)
        if (g_w32.nodes[i].parent == parent)
            return (int32_t)i;
    return -1;
}

static void link_fragment(w32_provider *p, IRawElementProviderFragment **out) {
    if (!p)
        return;
    (void)provider_add_ref(p);
    *out = &p->frag_iface;
}

static HRESULT frag_navigate(IRawElementProviderFragment *self, enum NavigateDirection dir,
                             IRawElementProviderFragment **out) {
    w32_provider *p = provider_from_frag(self);
    if (!out)
        return E_INVALIDARG;
    *out = nullptr;
    const int32_t slot = p ? p->slot : -1;
    switch (dir) {
    case NavigateDirection_Parent: {
        if (slot < 0)
            return S_OK; /* the root has no parent */
        const optics_window_node_id parent = g_w32.nodes[slot].parent;
        link_fragment(parent ? provider_for_slot(slot_of_id(parent)) : &g_w32.root, out);
        return S_OK;
    }
    case NavigateDirection_FirstChild:
        link_fragment(provider_for_slot(first_child_slot(slot)), out);
        return S_OK;
    case NavigateDirection_LastChild: {
        int32_t last = -1;
        for (int32_t c = first_child_slot(slot); c >= 0; c = next_sibling_slot(c))
            last = c;
        link_fragment(provider_for_slot(last), out);
        return S_OK;
    }
    case NavigateDirection_NextSibling:
        link_fragment(provider_for_slot(next_sibling_slot(slot)), out);
        return S_OK;
    case NavigateDirection_PreviousSibling: {
        int32_t prev = -1;
        for (int32_t c = first_child_slot(slot); c >= 0 && c != slot; c = next_sibling_slot(c))
            prev = c;
        link_fragment(provider_for_slot(prev), out);
        return S_OK;
    }
    default:
        return S_OK;
    }
}

static HRESULT frag_get_runtime_id(IRawElementProviderFragment *self, SAFEARRAY **out) {
    w32_provider *p = provider_from_frag(self);
    if (!out)
        return E_INVALIDARG;
    *out = nullptr;
    SAFEARRAY *sa = SafeArrayCreateVector(VT_I4, 0, 3);
    if (!sa)
        return E_OUTOFMEMORY;
    int32_t *data = nullptr;
    if (FAILED(SafeArrayAccessData(sa, (void **)&data))) {
        SafeArrayDestroy(sa);
        return E_FAIL;
    }
    const int32_t slot = p ? p->slot : -1;
    data[0] = UiaAppendRuntimeId;
    data[1] = slot < 0 ? 0 : (int32_t)(uint32_t)(g_w32.nodes[slot].id & 0xFFFFFFFFu);
    data[2] = slot < 0 ? 0 : (int32_t)(uint32_t)(g_w32.nodes[slot].id >> 32);
    SafeArrayUnaccessData(sa);
    *out = sa;
    return S_OK;
}

static HRESULT frag_get_bounds(IRawElementProviderFragment *self, struct UiaRect *out) {
    w32_provider *p = provider_from_frag(self);
    if (!out)
        return E_INVALIDARG;
    out->left = out->top = out->width = out->height = 0.0;
    if (!g_w32.hwnd)
        return S_OK;
    const optics_window_a11y__node *n = node_of(p);
    if (!n) {
        RECT rc = {0, 0, 0, 0};
        if (GetWindowRect(g_w32.hwnd, &rc)) {
            out->left = (double)rc.left;
            out->top = (double)rc.top;
            out->width = (double)(rc.right - rc.left);
            out->height = (double)(rc.bottom - rc.top);
        }
        return S_OK;
    }
    /* Semantics are logical client px; UIA wants physical screen px. */
    POINT origin = {0, 0};
    ClientToScreen(g_w32.hwnd, &origin);
    out->left = (double)origin.x + (double)n->bounds.x;
    out->top = (double)origin.y + (double)n->bounds.y;
    out->width = (double)n->bounds.w;
    out->height = (double)n->bounds.h;
    return S_OK;
}

static HRESULT frag_get_embedded_roots(IRawElementProviderFragment *self, SAFEARRAY **out) {
    (void)self;
    if (out)
        *out = nullptr; /* in-surface rendering: no embedded fragment roots */
    return S_OK;
}

static HRESULT frag_set_focus(IRawElementProviderFragment *self) {
    w32_provider *p = provider_from_frag(self);
    const optics_window_a11y__node *n = node_of(p);
    /* SetFocus focuses. It must not activate: a client moves focus on every arrow
     * key, and pressing on the way would fire the control it passes over. */
    if (n && g_w32.ui_host && g_w32.ui_host->a11y_focus)
        g_w32.ui_host->a11y_focus(g_w32.ui_host->user, n->id);
    return S_OK;
}

static HRESULT frag_get_root(IRawElementProviderFragment *self,
                             IRawElementProviderFragmentRoot **out) {
    (void)self;
    if (!out)
        return E_INVALIDARG;
    if (!g_w32.root_ready) {
        *out = nullptr;
        return S_OK;
    }
    (void)provider_add_ref(&g_w32.root);
    *out = &g_w32.root.root_iface;
    return S_OK;
}

static HRESULT root_from_point(IRawElementProviderFragmentRoot *self, double x, double y,
                               IRawElementProviderFragment **out) {
    (void)self;
    if (!out)
        return E_INVALIDARG;
    *out = nullptr;
    POINT origin = {0, 0};
    if (g_w32.hwnd)
        ClientToScreen(g_w32.hwnd, &origin);
    const double cx = x - (double)origin.x;
    const double cy = y - (double)origin.y;
    for (uint32_t i = 0; i < g_w32.count; i++) {
        const optics_gfx_rect b = g_w32.nodes[i].bounds;
        /* Snapshot order is pre-order, so the deepest hit is the last match. */
        if (cx >= (double)b.x && cx < (double)(b.x + b.w) && cy >= (double)b.y &&
            cy < (double)(b.y + b.h))
            link_fragment(provider_for_slot((int32_t)i), out);
    }
    return S_OK;
}

static HRESULT root_get_focus(IRawElementProviderFragmentRoot *self,
                              IRawElementProviderFragment **out) {
    (void)self;
    if (!out)
        return E_INVALIDARG;
    *out = nullptr;
    for (uint32_t i = 0; i < g_w32.count; i++) {
        if ((g_w32.nodes[i].flags & OPTICS_WINDOW_A11Y_FOCUSED) != 0) {
            link_fragment(provider_for_slot((int32_t)i), out);
            break;
        }
    }
    return S_OK;
}

static IRawElementProviderFragmentVtbl frag_vtbl = {
    .QueryInterface = frag_unknown,
    .AddRef = frag_unknown_addref,
    .Release = frag_unknown_release,
    .Navigate = frag_navigate,
    .GetRuntimeId = frag_get_runtime_id,
    .get_BoundingRectangle = frag_get_bounds,
    .GetEmbeddedFragmentRoots = frag_get_embedded_roots,
    .SetFocus = frag_set_focus,
    .get_FragmentRoot = frag_get_root,
};

static IRawElementProviderFragmentRootVtbl root_vtbl = {
    .QueryInterface = root_unknown,
    .AddRef = root_unknown_addref,
    .Release = root_unknown_release,
    .ElementProviderFromPoint = root_from_point,
    .GetFocus = root_get_focus,
};

/* ------------------------------------------------------------------ */
/*  Patterns: every write goes through the host activation seam      */
/* ------------------------------------------------------------------ */

static void activate_slot(const w32_provider *p) {
    const optics_window_a11y__node *n = node_of(p);
    if (n && g_w32.ui_host && g_w32.ui_host->a11y_activate)
        g_w32.ui_host->a11y_activate(g_w32.ui_host->user, n->id);
}

static HRESULT invoke_invoke(IInvokeProvider *self) {
    w32_provider *p = provider_from_invoke(self);
    if (!node_of(p))
        return UIA_E_ELEMENTNOTAVAILABLE;
    activate_slot(p);
    return S_OK;
}

static IInvokeProviderVtbl invoke_vtbl = {
    .QueryInterface = invoke_unknown,
    .AddRef = invoke_unknown_addref,
    .Release = invoke_unknown_release,
    .Invoke = invoke_invoke,
};

static HRESULT toggle_get_state(IToggleProvider *self, enum ToggleState *out) {
    w32_provider *p = provider_from_toggle(self);
    if (!out)
        return E_INVALIDARG;
    const optics_window_a11y__node *n = node_of(p);
    *out = (n && (n->flags & OPTICS_WINDOW_A11Y_CHECKED) != 0) ? ToggleState_On : ToggleState_Off;
    return S_OK;
}

static HRESULT toggle_toggle(IToggleProvider *self) {
    w32_provider *p = provider_from_toggle(self);
    if (!node_of(p))
        return UIA_E_ELEMENTNOTAVAILABLE;
    activate_slot(p);
    return S_OK;
}

static IToggleProviderVtbl toggle_vtbl = {
    .QueryInterface = toggle_unknown,
    .AddRef = toggle_unknown_addref,
    .Release = toggle_unknown_release,
    .Toggle = toggle_toggle,
    .get_ToggleState = toggle_get_state,
};

static HRESULT expand_get_state(IExpandCollapseProvider *self, enum ExpandCollapseState *out) {
    w32_provider *p = provider_from_expand(self);
    if (!out)
        return E_INVALIDARG;
    const optics_window_a11y__node *n = node_of(p);
    *out = (n && (n->flags & OPTICS_WINDOW_A11Y_EXPANDED) != 0) ? ExpandCollapseState_Expanded
                                                                : ExpandCollapseState_Collapsed;
    return S_OK;
}

/* The ui layer owns the toggle, so both directions are the same verb: activating
 * an expanded disclosure collapses it. */
static HRESULT expand_expand(IExpandCollapseProvider *self) {
    w32_provider *p = provider_from_expand(self);
    if (!node_of(p))
        return UIA_E_ELEMENTNOTAVAILABLE;
    activate_slot(p);
    return S_OK;
}

static HRESULT expand_collapse(IExpandCollapseProvider *self) {
    return expand_expand(self);
}

static IExpandCollapseProviderVtbl expand_vtbl = {
    .QueryInterface = expand_unknown,
    .AddRef = expand_unknown_addref,
    .Release = expand_unknown_release,
    .Expand = expand_expand,
    .Collapse = expand_collapse,
    .get_ExpandCollapseState = expand_get_state,
};

static HRESULT select_select(ISelectionItemProvider *self) {
    w32_provider *p = provider_from_select(self);
    if (!node_of(p))
        return UIA_E_ELEMENTNOTAVAILABLE;
    activate_slot(p);
    return S_OK;
}

static HRESULT select_remove(ISelectionItemProvider *self) {
    (void)self;
    return S_OK; /* single selection: removing is a no-op */
}

static HRESULT select_get_selected(ISelectionItemProvider *self, BOOL *out) {
    w32_provider *p = provider_from_select(self);
    if (!out)
        return E_INVALIDARG;
    const optics_window_a11y__node *n = node_of(p);
    *out = (n && (n->flags & OPTICS_WINDOW_A11Y_SELECTED) != 0) ? TRUE : FALSE;
    return S_OK;
}

static HRESULT select_get_container(ISelectionItemProvider *self, IRawElementProviderSimple **out) {
    w32_provider *p = provider_from_select(self);
    if (!out)
        return E_INVALIDARG;
    *out = nullptr;
    const optics_window_a11y__node *n = node_of(p);
    if (!n)
        return S_OK;
    w32_provider *parent = provider_for_slot(n->parent ? slot_of_id(n->parent) : -1);
    if (parent) {
        (void)provider_add_ref(parent);
        *out = &parent->simple_iface;
    }
    return S_OK;
}

static ISelectionItemProviderVtbl select_vtbl = {
    .QueryInterface = select_unknown,
    .AddRef = select_unknown_addref,
    .Release = select_unknown_release,
    .Select = select_select,
    .AddToSelection = select_select,
    .RemoveFromSelection = select_remove,
    .get_IsSelected = select_get_selected,
    .get_SelectionContainer = select_get_container,
};

static HRESULT value_set(IValueProvider *self, LPCWSTR value) {
    (void)self;
    (void)value;
    return UIA_E_NOTSUPPORTED; /* read-only until a widget publishes an edit verb */
}

static HRESULT value_get(IValueProvider *self, BSTR *out) {
    w32_provider *p = provider_from_value(self);
    if (!out)
        return E_INVALIDARG;
    const optics_window_a11y__node *n = node_of(p);
    *out = bstr_from_utf8(n ? n->value : nullptr);
    return S_OK;
}

static HRESULT value_get_readonly(IValueProvider *self, BOOL *out) {
    (void)self;
    if (!out)
        return E_INVALIDARG;
    *out = TRUE;
    return S_OK;
}

static IValueProviderVtbl value_vtbl = {
    .QueryInterface = value_unknown,
    .AddRef = value_unknown_addref,
    .Release = value_unknown_release,
    .SetValue = value_set,
    .get_Value = value_get,
    .get_IsReadOnly = value_get_readonly,
};

/* ------------------------------------------------------------------ */
/*  Public bridge (<optics/window/a11y.h>)                            */
/* ------------------------------------------------------------------ */

const bool optics_window_a11y_bridge_present = true;

/* Visits the ui semantic tree into the snapshot. The walk hands out this frame's
 * arena strings, so everything is copied (`node_fill` deep-copies, truncating on
 * a code-point boundary). */
typedef struct w32_walk {
    uint32_t count;
} w32_walk;

static void w32_visit(const optics_window_semantics *s, optics_gfx_rect bounds,
                      optics_window_node_id id, optics_window_node_id parent, void *user) {
    w32_walk *w = user;
    const uint32_t i = w->count;
    if (i >= A11Y_WIN32_MAX_NODES)
        return;
    optics_window_a11y__node *slot = &g_w32.nodes[i];
    optics_window_a11y__node_fill(slot, s, id, parent, g_w32.nodes, i);
    slot->bounds = bounds;
    w->count = i + 1;
}

OPTICS_WINDOW_API int optics_window_a11y_init(void) {
    if (g_w32.active)
        return 0;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)))
        return -1;
    memset(&g_w32, 0, sizeof g_w32);
    provider_init(&g_w32.root, -1, 0);
    g_w32.root_ready = true;
    g_w32.active = true;
    return 0;
}

OPTICS_WINDOW_API bool optics_window_a11y_is_active(void) {
    /* UIA is pull-based: an initialised provider is what "active" means; a
     * client's calls are what make it observable. */
    return g_w32.active;
}

OPTICS_WINDOW_API int optics_window_a11y_update(const optics_window_ui_host *ui) {
    if (!g_w32.active || !ui)
        return -1;
    g_w32.ui_host = ui;
    if (!ui->a11y_walk)
        return -1;
    w32_walk w = {};
    ui->a11y_walk(ui->user, w32_visit, &w);
    /* A node that left the tree takes its provider out of the cache: the object
     * survives while a client still holds it (it answers "unavailable"), and dies
     * with the cache's reference otherwise. Without this the cache both leaked and
     * kept answering for nodes that no longer exist. */
    for (uint32_t i = 0; i < A11Y_WIN32_MAX_NODES; i++) {
        w32_provider *p = g_w32.providers[i];
        if (!p)
            continue;
        if (snapshot_has_id(p->node_id))
            continue;
        g_w32.providers[i] = nullptr;
        p->slot = -1;
        provider_release(p);
    }
    g_w32.count = w.count;
    return 0;
}

OPTICS_WINDOW_API void optics_window_a11y_shutdown(void) {
    if (!g_w32.active)
        return;
    for (uint32_t i = 0; i < A11Y_WIN32_MAX_NODES; i++) {
        if (g_w32.providers[i]) {
            free(g_w32.providers[i]);
            g_w32.providers[i] = nullptr;
        }
    }
    g_w32.root_ready = false;
    g_w32.count = 0;
    g_w32.active = false;
    CoUninitialize();
}

bool optics_window_a11y__win32_getobject(HWND hwnd, WPARAM wparam, LPARAM lparam, LRESULT *out) {
    if (!g_w32.active || !g_w32.root_ready)
        return false;
    if ((LONG)wparam != (LONG)UiaRootObjectId)
        return false;
    g_w32.hwnd = hwnd;
    const LRESULT rc = UiaReturnRawElementProvider(hwnd, wparam, lparam, &g_w32.root.simple_iface);
    if (out)
        *out = rc;
    return true;
}
