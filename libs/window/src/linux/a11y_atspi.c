/* linux/a11y_atspi.c — minimum-viable AT-SPI bridge via sd-bus.
 *
 * Connects to the AT-SPI bus (discovered via org.a11y.Bus on the session
 * bus), registers the application as org.a11y.atspi.Application at
 * /org/a11y/atspi/accessible/root, and exposes a fallback vtable covering
 * /org/a11y/atspi/accessible/<node id> for every widget that ui's
 * optics_window_ui_host.a11y_walk reports.
 *
 * Reconciliation (optics_window_a11y_update):
 *   - Walk ui semantics, deep-copying names/values into bridge-owned
 *     storage (the ui pointers are per-frame arena memory).
 *   - Diff against last frame (optics_window_a11y__diff, a11y_util.c): emit
 *     ChildrenChanged for added/removed ids, PropertyChange for
 *     name/role/value changes, StateChanged for checked/expanded/selected
 *     flips; focus is pointer-tracked and emits StateChanged:focused.
 *
 * Event wire contract (mirrors at-spi2-atk's atk-adaptor/event.c): all
 * object events are signals on the org.a11y.atspi.Event.Object interface
 * with signature "siiva{sv}" — detail name (e.g. "add"/"remove"/
 * "focused"/"accessible-name"), detail1, detail2, a variant payload
 * (child reference "(so)" for ChildrenChanged; new name "s" for
 * accessible-name; int 0 otherwise), and an (empty) properties dict.
 * This is what orca / pyatspi actually subscribe to through the registry.
 *
 * Clients can traverse the widget tree, read text and values, and invoke
 * DoAction through optics_window_ui_host.a11y_activate (ADR-0062).
 * The host interface does not support writing values or selections.
 * Live-region announcements are not wired to the bus.
 *
 * Build gate: OPTICS_WINDOW_HAVE_ATSPI (defined when libsystemd is available).
 */

#include "a11y/a11y_internal.h"

#ifdef OPTICS_WINDOW_HAVE_ATSPI

/* The capability answer is this symbol, not a table literal (ADR-0191). */
const bool optics_window_a11y_bridge_present = true;

/* _GNU_SOURCE is provided by the build system (add_project_arguments). */
#include "a11y/a11y_util.h"
#include <errno.h>
#include <optics/window/a11y.h>
#include <optics/window/host.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>

/* ------------------------------------------------------------------ */
/*  AT-SPI role/state constants and the ui→AT-SPI mapping live in    */
/*  a11y_util.c (pure, unit-tested against at-spi2-core's              */
/*  atspi-constants.h): optics_window_a11y__map_role / optics_window_a11y__role_name /   */
/*  optics_window_a11y__state_bits and the OPTICS_WINDOW_ATSPI_ROLE_* /                  */
/*  OPTICS_WINDOW_ATSPI_STATE_* enums come from there.                          */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/*  Per-frame snapshot of the semantic tree                            */
/* ------------------------------------------------------------------ */

#define OPTICS_WINDOW_A11Y_MAX_NODES 1024

typedef struct {
    optics_window_a11y__node nodes[OPTICS_WINDOW_A11Y_MAX_NODES];
    size_t n;

    /* Previous frame's snapshot, for the diff. */
    optics_window_a11y__node prev[OPTICS_WINDOW_A11Y_MAX_NODES];
    size_t n_prev;

    /* Tracks the currently focused id (0 = none). Focus is pointer-tracked
     * rather than diffed so a focused node that vanishes still produces a
     * focused-off event. */
    optics_window_node_id focused;

    /* Set by the walk when the tree exceeds OPTICS_WINDOW_A11Y_MAX_NODES. */
    bool truncated;
} a11y_state;

static a11y_state g_state;

/* find_node: returns ptr into g_state.nodes or NULL */
static optics_window_a11y__node *find_node(optics_window_node_id id) {
    if (id == 0)
        return nullptr; /* root */
    for (size_t i = 0; i < g_state.n; i++) {
        if (g_state.nodes[i].id == id)
            return &g_state.nodes[i];
    }
    return nullptr;
}

/* find_prev: same lookup against the previous frame's snapshot. */
static const optics_window_a11y__node *find_prev(optics_window_node_id id) {
    for (size_t i = 0; i < g_state.n_prev; i++) {
        if (g_state.prev[i].id == id)
            return &g_state.prev[i];
    }
    return nullptr;
}

/* ------------------------------------------------------------------ */
/*  D-Bus connection + registration                                    */
/* ------------------------------------------------------------------ */

static sd_bus *g_a11y_bus = nullptr;
static const char *g_unique; /* borrowed from g_a11y_bus */

/* Path helpers. Root is /org/a11y/atspi/accessible/root; widgets use
 * /org/a11y/atspi/accessible/<node id>. */
static void format_path(char *buf, size_t cap, optics_window_node_id id) {
    if (id == 0)
        snprintf(buf, cap, "/org/a11y/atspi/accessible/root");
    else
        snprintf(buf, cap, "/org/a11y/atspi/accessible/%llu", (unsigned long long)id);
}

static int parse_path(const char *path, optics_window_node_id *out) {
    const char *prefix = "/org/a11y/atspi/accessible/";
    size_t plen = strlen(prefix);
    if (strncmp(path, prefix, plen) != 0)
        return -1;
    const char *rest = path + plen;
    if (strcmp(rest, "root") == 0) {
        *out = 0;
        return 0;
    }
    char *end = nullptr;
    unsigned long long v = strtoull(rest, &end, 10);
    if (end == rest || *end != '\0')
        return -1;
    *out = (optics_window_node_id)v;
    return 0;
}

/* ------------------------------------------------------------------ */
/*  Action.DoAction → optics_window_ui_host.a11y_activate (ADR-0062)                    */
/* ------------------------------------------------------------------ */

/* The live ui context, captured each optics_window_a11y_update. DoAction handlers
 * run on the main thread inside the bus pump, so calling straight into
 * ui is safe; the activation lands next frame like any input. Cleared on
 * shutdown. */
static const optics_window_ui_host *g_ui_host = nullptr;

/* ------------------------------------------------------------------ */
/*  org.a11y.atspi.Accessible method handlers                          */
/* ------------------------------------------------------------------ */

static int accessible_property(sd_bus *bus, const char *path, const char *iface,
                               const char *property, sd_bus_message *reply, void *user,
                               sd_bus_error *error) {
    (void)bus;
    (void)iface;
    (void)user;
    (void)error;
    optics_window_node_id id = 0;
    if (parse_path(path, &id) != 0)
        return -ENOENT;
    const optics_window_a11y__node *node = find_node(id);
    if (strcmp(property, "Name") == 0)
        return sd_bus_message_append(reply, "s",
                                     !id    ? "window application"
                                     : node ? node->name
                                            : "");
    if (strcmp(property, "Description") == 0)
        return sd_bus_message_append(reply, "s", node ? node->description : "");
    if (strcmp(property, "Parent") == 0) {
        if (!node)
            return sd_bus_message_append(reply, "(so)", "", "/org/a11y/atspi/null");
        char parent[64];
        format_path(parent, sizeof parent, node->parent);
        return sd_bus_message_append(reply, "(so)", g_unique, parent);
    }

    /* ChildCount counts immediate children in the current semantic snapshot. */
    int32_t count = 0;
    for (size_t i = 0; i < g_state.n; i++)
        if (g_state.nodes[i].parent == id)
            count++;
    return sd_bus_message_append(reply, "i", count);
}

static int m_get_role(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    const char *path = sd_bus_message_get_path(m);
    optics_window_node_id id = 0;
    if (parse_path(path, &id) != 0)
        return sd_bus_reply_method_return(m, "u", (uint32_t)OPTICS_WINDOW_ATSPI_ROLE_UNKNOWN);
    optics_window_atspi_role r;
    if (id == 0) {
        r = OPTICS_WINDOW_ATSPI_ROLE_FRAME;
    } else {
        optics_window_a11y__node *n = find_node(id);
        r = n ? optics_window_a11y__map_role(n->role) : OPTICS_WINDOW_ATSPI_ROLE_UNKNOWN;
    }
    return sd_bus_reply_method_return(m, "u", (uint32_t)r);
}

static int m_get_role_name(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    const char *path = sd_bus_message_get_path(m);
    optics_window_node_id id = 0;
    optics_window_atspi_role r = OPTICS_WINDOW_ATSPI_ROLE_UNKNOWN;
    if (parse_path(path, &id) == 0) {
        if (id == 0)
            r = OPTICS_WINDOW_ATSPI_ROLE_FRAME;
        else {
            optics_window_a11y__node *n = find_node(id);
            if (n)
                r = optics_window_a11y__map_role(n->role);
        }
    }
    return sd_bus_reply_method_return(m, "s", optics_window_a11y__role_name(r));
}

static int m_get_child_at_index(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    int32_t want = 0;
    int rc = sd_bus_message_read(m, "i", &want);
    if (rc < 0)
        return rc;

    const char *path = sd_bus_message_get_path(m);
    optics_window_node_id id = 0;
    if (parse_path(path, &id) != 0)
        return sd_bus_reply_method_return(m, "(so)", "", "/org/a11y/atspi/null");

    int32_t idx = 0;
    for (size_t i = 0; i < g_state.n; i++) {
        if (g_state.nodes[i].parent != id)
            continue;
        if (idx == want) {
            char cpath[64];
            format_path(cpath, sizeof cpath, g_state.nodes[i].id);
            return sd_bus_reply_method_return(m, "(so)", g_unique, cpath);
        }
        idx++;
    }
    return sd_bus_reply_method_return(m, "(so)", "", "/org/a11y/atspi/null");
}

static int m_get_state(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    /* AT-SPI state is two uint32 bitfields returned as an ARRAY of two
     * uint32 ("au" — the vtable declares it and sd-bus validates outgoing
     * replies against the declaration; a "uu" reply is rejected). Built
     * from ui's OPTICS_WINDOW_A11Y_* flags by the shared mapper (a11y_util.c). */
    uint32_t lo = 0, hi = 0;
    const char *path = sd_bus_message_get_path(m);
    optics_window_node_id id = 0;
    if (parse_path(path, &id) == 0 && id != 0) {
        optics_window_a11y__node *n = find_node(id);
        if (n)
            optics_window_a11y__state_bits(n->flags, &lo, &hi);
    } else if (id == 0) {
        /* Root: the not-DISABLED default set (enabled/sensitive/showing/
         * focusable) with no per-widget bits. */
        optics_window_a11y__state_bits(0, &lo, &hi);
    }

    return sd_bus_reply_method_return(m, "au", 2, lo, hi);
}

static int m_get_application(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    return sd_bus_reply_method_return(m, "(so)", g_unique, "/org/a11y/atspi/accessible/root");
}

static int m_get_index_in_parent(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    const char *path = sd_bus_message_get_path(m);
    optics_window_node_id id = 0;
    if (parse_path(path, &id) != 0 || id == 0)
        return sd_bus_reply_method_return(m, "i", (int32_t)0);
    optics_window_a11y__node *n = find_node(id);
    if (!n)
        return sd_bus_reply_method_return(m, "i", (int32_t)-1);
    int32_t idx = 0;
    for (size_t i = 0; i < g_state.n; i++) {
        if (g_state.nodes[i].parent != n->parent)
            continue;
        if (g_state.nodes[i].id == id)
            return sd_bus_reply_method_return(m, "i", idx);
        idx++;
    }
    return sd_bus_reply_method_return(m, "i", (int32_t)-1);
}

static int m_get_attributes(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    return sd_bus_reply_method_return(m, "a{ss}", 0);
}

static int m_get_interfaces(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    optics_window_node_id id = 0;
    (void)parse_path(sd_bus_message_get_path(m), &id);
    const optics_window_a11y__node *node = find_node(id);
    optics_window_role role = node ? node->role : OPTICS_WINDOW_ROLE_NONE;
    sd_bus_message *reply = nullptr;
    int rc = sd_bus_message_new_method_return(m, &reply);
    if (rc >= 0)
        rc = sd_bus_message_open_container(reply, 'a', "s");
    if (rc >= 0)
        rc = sd_bus_message_append(reply, "s", "org.a11y.atspi.Accessible");
    if (rc >= 0 && !id)
        rc = sd_bus_message_append(reply, "s", "org.a11y.atspi.Application");
    if (rc >= 0 && optics_window_a11y__supports_action(role))
        rc = sd_bus_message_append(reply, "s", "org.a11y.atspi.Action");
    if (rc >= 0 && optics_window_a11y__supports_text(role))
        rc = sd_bus_message_append(reply, "s", "org.a11y.atspi.Text");
    if (rc >= 0 && optics_window_a11y__supports_value(role))
        rc = sd_bus_message_append(reply, "s", "org.a11y.atspi.Value");
    if (rc >= 0)
        rc = sd_bus_message_close_container(reply);
    if (rc >= 0)
        rc = sd_bus_send(nullptr, reply, nullptr);
    sd_bus_message_unref(reply);
    return rc;
}

/* org.a11y.atspi.Application */
static int32_t g_app_id;

static int app_property(sd_bus *bus, const char *path, const char *iface, const char *property,
                        sd_bus_message *reply, void *user, sd_bus_error *error) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)user;
    (void)error;
    /* Both spellings identify the toolkit. AtspiVersion is the protocol. */
    if (strcmp(property, "ToolkitVersion") == 0 || strcmp(property, "Version") == 0)
        return sd_bus_message_append(reply, "s", optics_window_version_string());
    if (strcmp(property, "AtspiVersion") == 0)
        return sd_bus_message_append(reply, "s", "2.1");
    return sd_bus_message_append(reply, "s", "window");
}

static int m_get_locale(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    /* lctype = 0 (messages), return the session locale using standard POSIX
     * precedence. */
    uint32_t lctype = 0;
    (void)sd_bus_message_read(m, "u", &lctype);
    (void)lctype;
    static const char *const k_vars[] = {"LC_ALL", "LC_MESSAGES", "LANGUAGE", "LANG"};
    const char *loc = nullptr;
    for (size_t i = 0; i < sizeof k_vars / sizeof k_vars[0]; i++) {
        const char *v = getenv(k_vars[i]);
        if (v && v[0] != '\0') {
            loc = v;
            break;
        }
    }
    if (!loc)
        loc = "C";
    return sd_bus_reply_method_return(m, "s", loc);
}

/* ------------------------------------------------------------------ */
/*  Vtables                                                            */
/* ------------------------------------------------------------------ */

static const sd_bus_vtable g_accessible_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Name", "s", accessible_property, 0, 0),
    SD_BUS_PROPERTY("Description", "s", accessible_property, 0, 0),
    SD_BUS_PROPERTY("Parent", "(so)", accessible_property, 0, 0),
    SD_BUS_PROPERTY("ChildCount", "i", accessible_property, 0, 0),
    SD_BUS_METHOD("GetRole", nullptr, "u", m_get_role, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetRoleName", nullptr, "s", m_get_role_name, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetChildAtIndex", "i", "(so)", m_get_child_at_index, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetState", nullptr, "au", m_get_state, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetApplication", nullptr, "(so)", m_get_application, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetIndexInParent", nullptr, "i", m_get_index_in_parent,
                  SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetAttributes", nullptr, "a{ss}", m_get_attributes, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetInterfaces", nullptr, "as", m_get_interfaces, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

/* org.a11y.atspi.Event.Object — the interface AT clients actually
 * subscribe to (orca/pyatspi register "object:<signal>[:<detail>]" with
 * the registry, which forwards signals from this interface). One fixed
 * "siiva{sv}" shape for every member: detail name, detail1, detail2,
 * variant payload, properties dict. Declared here so introspection shows
 * the events each object can emit; emission is in optics_window_a11y_update. */
static const sd_bus_vtable g_event_object_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_SIGNAL("ChildrenChanged", "siiva{sv}", 0),
    SD_BUS_SIGNAL("PropertyChange", "siiva{sv}", 0),
    SD_BUS_SIGNAL("StateChanged", "siiva{sv}", 0),
    SD_BUS_SIGNAL("TextChanged", "siiva{sv}", 0),
    SD_BUS_VTABLE_END,
};

/* ------------------------------------------------------------------ */
/*  org.a11y.atspi.Action                                              */
/* ------------------------------------------------------------------ */

static const optics_window_a11y__node *node_at_path(const char *path) {
    optics_window_node_id id = 0;
    return parse_path(path, &id) == 0 ? find_node(id) : nullptr;
}

static const char *action_name(const char *path) {
    const optics_window_a11y__node *node = node_at_path(path);
    return node ? optics_window_a11y__action_name(node->role) : nullptr;
}

static int action_count(sd_bus *bus, const char *path, const char *iface, const char *property,
                        sd_bus_message *reply, void *user, sd_bus_error *error) {
    (void)bus;
    (void)iface;
    (void)property;
    (void)user;
    (void)error;
    return sd_bus_message_append(reply, "i", action_name(path) ? 1 : 0);
}

static const char action_description[] = "activate the control";

static int action_detail(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    int32_t index = 0;
    (void)sd_bus_message_read(m, "i", &index);
    const char *name = action_name(sd_bus_message_get_path(m));
    const char *method = sd_bus_message_get_member(m);
    if (index != 0 || !name || strcmp(method, "GetKeyBinding") == 0)
        return sd_bus_reply_method_return(m, "s", "");
    return sd_bus_reply_method_return(
        m, "s", strcmp(method, "GetDescription") == 0 ? action_description : name);
}

static int action_get_actions(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    const char *name = action_name(sd_bus_message_get_path(m));
    if (!name)
        return sd_bus_reply_method_return(m, "a(sss)", 0);
    return sd_bus_reply_method_return(m, "a(sss)", 1, name, action_description, "");
}

static int action_do(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    int32_t idx = 0;
    int rc = sd_bus_message_read(m, "i", &idx);
    if (rc < 0)
        return rc;
    optics_window_node_id id = 0;
    optics_window_a11y__node *n =
        (parse_path(sd_bus_message_get_path(m), &id) == 0 && id != 0) ? find_node(id) : nullptr;
    int ok = 0;
    if (n && idx == 0 && optics_window_a11y__supports_action(n->role) && g_ui_host &&
        g_ui_host->a11y_activate) {
        /* ADR-0062: hand the activation to ui's interaction path; it
         * reports clicked for the node next frame (disabled is respected,
         * pointer occlusion is not). No pointer synthesis. */
        g_ui_host->a11y_activate(g_ui_host->user, id);
        ok = 1;
    }
    return sd_bus_reply_method_return(m, "b", ok);
}

static const sd_bus_vtable g_action_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("NActions", "i", action_count, 0, 0),
    SD_BUS_METHOD("GetName", "i", "s", action_detail, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetLocalizedName", "i", "s", action_detail, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetDescription", "i", "s", action_detail, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetKeyBinding", "i", "s", action_detail, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetActions", nullptr, "a(sss)", action_get_actions, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DoAction", "i", "b", action_do, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

/* ------------------------------------------------------------------ */
/*  org.a11y.atspi.Text                                                */
/* ------------------------------------------------------------------ */

/* Slice `value` by code-point range [start, end) into a static buffer.
 * end < 0 (AT-SPI convention) means "to end". Runs on the single pump
 * thread, so a shared static buffer is safe. */
static const char *text_slice(const char *value, int32_t start, int32_t end) {
    static char buf[1024];
    if (!value)
        value = "";
    int total = optics_window_a11y__char_count_utf8(value);
    if (start < 0)
        start = 0;
    if (end < 0 || end > total)
        end = total;
    if (start > end)
        start = end;

    size_t out = 0;
    int cp = -1; /* -1: no code point seen yet; ++ on each UTF-8 lead byte */
    for (const unsigned char *p = (const unsigned char *)value; *p; p++) {
        if ((*p & 0xC0) != 0x80)
            cp++;
        if (cp >= end)
            break;
        if (cp >= start && out + 1 < sizeof buf)
            buf[out++] = (char)*p;
    }
    buf[out] = '\0';
    return buf;
}

static const char *text_value(const char *path) {
    const optics_window_a11y__node *node = node_at_path(path);
    return node && optics_window_a11y__supports_text(node->role) ? node->value : "";
}

static int text_length(sd_bus *bus, const char *path, const char *iface, const char *property,
                       sd_bus_message *reply, void *user, sd_bus_error *error) {
    (void)bus;
    (void)iface;
    (void)property;
    (void)user;
    (void)error;
    /* The host gives us text but no caret offset. Report the end of the text. */
    return sd_bus_message_append(reply, "i",
                                 (int32_t)optics_window_a11y__char_count_utf8(text_value(path)));
}

static int text_get(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    int32_t start = 0, end = 0;
    int rc = sd_bus_message_read(m, "ii", &start, &end);
    if (rc < 0)
        return rc;
    return sd_bus_reply_method_return(
        m, "s", text_slice(text_value(sd_bus_message_get_path(m)), start, end));
}

static int text_n_selections(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    return sd_bus_reply_method_return(m, "i", (int32_t)0);
}

static int text_get_selection(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    int32_t num = 0;
    (void)sd_bus_message_read(m, "i", &num);
    return sd_bus_reply_method_return(m, "ii", (int32_t)0, (int32_t)0);
}

static int text_no_op_b(sd_bus_message *m, void *u, sd_bus_error *e) {
    (void)u;
    (void)e;
    /* No host API to change the caret or selection. */
    return sd_bus_reply_method_return(m, "b", 0);
}

static const sd_bus_vtable g_text_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("CharacterCount", "i", text_length, 0, 0),
    SD_BUS_PROPERTY("CaretOffset", "i", text_length, 0, 0),
    SD_BUS_METHOD("GetText", "ii", "s", text_get, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SetCaretOffset", "i", "b", text_no_op_b, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetNSelections", nullptr, "i", text_n_selections, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetSelection", "i", "ii", text_get_selection, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AddSelection", "ii", "b", text_no_op_b, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RemoveSelection", "i", "b", text_no_op_b, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SetSelection", "iii", "b", text_no_op_b, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

/* ------------------------------------------------------------------ */
/*  org.a11y.atspi.Value                                               */
/* ------------------------------------------------------------------ */

/* Value is a property interface. The host supplies a readout, with no
 * setter or min/max/step metadata in optics_window_semantics. */
static int value_prop_current(sd_bus *bus, const char *path, const char *iface,
                              const char *property, sd_bus_message *reply, void *userdata,
                              sd_bus_error *ret_error) {
    (void)bus;
    (void)iface;
    (void)property;
    (void)userdata;
    (void)ret_error;
    const optics_window_a11y__node *node = node_at_path(path);
    double value = node && optics_window_a11y__supports_value(node->role)
                       ? optics_window_a11y__parse_value(node->value)
                       : 0.0;
    return sd_bus_message_append(reply, "d", value);
}

static int value_prop_zero(sd_bus *bus, const char *path, const char *iface, const char *property,
                           sd_bus_message *reply, void *userdata, sd_bus_error *ret_error) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)property;
    (void)userdata;
    (void)ret_error;
    return sd_bus_message_append(reply, "d", 0.0);
}

static const sd_bus_vtable g_value_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("CurrentValue", "d", value_prop_current, 0,
                    SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("MinimumValue", "d", value_prop_zero, 0, 0),
    SD_BUS_PROPERTY("MaximumValue", "d", value_prop_zero, 0, 0),
    SD_BUS_PROPERTY("MinimumIncrement", "d", value_prop_zero, 0, 0),
    SD_BUS_VTABLE_END,
};

static const sd_bus_vtable g_application_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("ToolkitName", "s", app_property, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("ToolkitVersion", "s", app_property, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Version", "s", app_property, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("AtspiVersion", "s", app_property, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_METHOD("GetLocale", "u", "s", m_get_locale, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_WRITABLE_PROPERTY("Id", "i", nullptr, nullptr, 0, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

/* ------------------------------------------------------------------ */
/*  Init / shutdown / active state (ADR-0103)                         */
/* ------------------------------------------------------------------ */

static bool g_a11y_active = false;
static void visit_fn(const optics_window_semantics *s, optics_gfx_rect bounds,
                     optics_window_node_id id, optics_window_node_id parent, void *user);

OPTICS_WINDOW_API bool optics_window_a11y_is_active(void) {
    return g_a11y_bus != nullptr && g_a11y_active;
}

static int on_bus_message_filter(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)userdata;
    (void)ret_error;
    /* The registry sets Application.Id during Embed, before a client
     * requests the semantic tree. Registration must not trigger a walk. */
    if (sd_bus_message_is_method_call(m, "org.freedesktop.DBus.Properties", "Set") > 0)
        return 0;
    uint8_t type = 0;
    if (sd_bus_message_get_type(m, &type) >= 0 && type == SD_BUS_MESSAGE_METHOD_CALL) {
        if (!g_a11y_active) {
            g_a11y_active = true;
            if (g_state.n == 0 && g_ui_host && g_ui_host->a11y_walk)
                g_ui_host->a11y_walk(g_ui_host->user, visit_fn, nullptr);
        }
    }
    return 0; /* Pass through to vtables */
}

static bool status_enabled(sd_bus *session, const char *property) {
    int enabled = 0;
    return sd_bus_get_property_trivial(session, "org.a11y.Bus", "/org/a11y/bus", "org.a11y.Status",
                                       property, nullptr, 'b', &enabled) >= 0 &&
           enabled;
}

OPTICS_WINDOW_API int optics_window_a11y_init(void) {
    if (g_a11y_bus)
        return 0;
    const char *no_at_bridge = getenv("NO_AT_BRIDGE");
    if (no_at_bridge && strcmp(no_at_bridge, "1") == 0)
        return -1;

    /* An explicit bus address bypasses session discovery (ADR-0103). */
    const char *address = getenv("AT_SPI_BUS_ADDRESS");
    bool active = address && *address;
    sd_bus_message *reply = nullptr;
    if (!active) {
        sd_bus *session = nullptr;
        if (sd_bus_open_user(&session) < 0)
            return -1;
        (void)sd_bus_set_method_call_timeout(session, 50000);

        /* Some brokers expose only IsEnabled. A screen reader or explicit
         * opt-in starts reconciliation immediately. Otherwise wait for the
         * first incoming call before walking the tree. */
        const char *force = getenv("OPTICS_WINDOW_A11Y_FORCE");
        if (!force)
            force = getenv("GTK_A11Y");
        active = (force && *force && strcmp(force, "0") != 0 && strcmp(force, "none") != 0) ||
                 status_enabled(session, "ScreenReaderEnabled");
        if (!active && !status_enabled(session, "IsEnabled")) {
            sd_bus_unref(session);
            return 0;
        }

        int rc = sd_bus_call_method(session, "org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus",
                                    "GetAddress", nullptr, &reply, "");
        sd_bus_unref(session);
        if (rc < 0 || sd_bus_message_read(reply, "s", &address) <= 0 || !*address) {
            sd_bus_message_unref(reply);
            return -1;
        }
    }

    /* sd_bus_set_address copies the address borrowed from the reply. Open a
     * private bus client without mutating DBUS_SESSION_BUS_ADDRESS. */
    int rc = sd_bus_new(&g_a11y_bus);
    if (rc >= 0)
        rc = sd_bus_set_address(g_a11y_bus, address);
    sd_bus_message_unref(reply);
    if (rc >= 0)
        rc = sd_bus_set_bus_client(g_a11y_bus, true);
    if (rc >= 0)
        rc = sd_bus_set_method_call_timeout(g_a11y_bus, 50000);
    if (rc >= 0)
        rc = sd_bus_start(g_a11y_bus);
    if (rc >= 0)
        rc = sd_bus_get_unique_name(g_a11y_bus, &g_unique);
    if (rc < 0) {
        g_a11y_bus = sd_bus_unref(g_a11y_bus);
        return -1;
    }
    g_a11y_active = active;

    /* Register the root accessible + Application interface. */
    rc = sd_bus_add_object_vtable(g_a11y_bus, nullptr, "/org/a11y/atspi/accessible/root",
                                  "org.a11y.atspi.Application", g_application_vtable, &g_app_id);
    (void)rc;
    rc = sd_bus_add_object_vtable(g_a11y_bus, nullptr, "/org/a11y/atspi/accessible/root",
                                  "org.a11y.atspi.Accessible", g_accessible_vtable, nullptr);
    (void)rc;

    /* Fallback vtable for /org/a11y/atspi/accessible/<node id> paths.
     * This catches every widget without us registering each one. */
    rc = sd_bus_add_fallback_vtable(g_a11y_bus, nullptr, "/org/a11y/atspi/accessible",
                                    "org.a11y.atspi.Accessible", g_accessible_vtable, nullptr,
                                    nullptr);
    (void)rc;

    /* Action / Text / Value interfaces — same fallback path prefix, one
     * vtable each. Each method handler no-ops for roles that do not
     * support the interface, so orca querying e.g. Text on a button gets
     * a benign empty answer rather than an unknown-method error. */
    (void)sd_bus_add_fallback_vtable(g_a11y_bus, nullptr, "/org/a11y/atspi/accessible",
                                     "org.a11y.atspi.Action", g_action_vtable, nullptr, nullptr);
    (void)sd_bus_add_fallback_vtable(g_a11y_bus, nullptr, "/org/a11y/atspi/accessible",
                                     "org.a11y.atspi.Text", g_text_vtable, nullptr, nullptr);
    (void)sd_bus_add_fallback_vtable(g_a11y_bus, nullptr, "/org/a11y/atspi/accessible",
                                     "org.a11y.atspi.Value", g_value_vtable, nullptr, nullptr);

    /* Event.Object on the root and the fallback prefix: declares the
     * signals optics_window_a11y_update emits (ChildrenChanged / PropertyChange /
     * StateChanged, "siiva{sv}") so introspection advertises them. */
    (void)sd_bus_add_object_vtable(g_a11y_bus, nullptr, "/org/a11y/atspi/accessible/root",
                                   "org.a11y.atspi.Event.Object", g_event_object_vtable, nullptr);
    (void)sd_bus_add_fallback_vtable(g_a11y_bus, nullptr, "/org/a11y/atspi/accessible",
                                     "org.a11y.atspi.Event.Object", g_event_object_vtable, nullptr,
                                     nullptr);

    /* Register with the AT-SPI registry (links our root into the
     * desktop-wide accessibility tree). Ignore failures — at-spi2-core
     * may not be running and we still want object exposure.
     * Must be asynchronous so we never stall application startup if the
     * registry service is absent or unresponsive (a synchronous call
     * with default timeout blocks the main thread for 25s waiting for
     * bus activation). */
    (void)sd_bus_call_method_async(g_a11y_bus, nullptr, "org.a11y.atspi.Registry",
                                   "/org/a11y/atspi/accessible/root", "org.a11y.atspi.Socket",
                                   "Embed", nullptr, nullptr, "(so)", g_unique,
                                   "/org/a11y/atspi/accessible/root");

    /* Install message filter to detect incoming AT-SPI client activity
     *    and lazy-activate detailed signal emissions (ADR-0103). */
    (void)sd_bus_add_filter(g_a11y_bus, nullptr, on_bus_message_filter, nullptr);

    return 0;
}

/* Event-loop integration point (src/a11y/a11y_internal.h): the backend polls
 * this fd and pumps on signal, so AT-SPI method calls are answered on the
 * window main thread, serialized with optics_window_a11y_update(). Not exported. */
int optics_window_a11y__fd(void) {
    if (!g_a11y_bus)
        return -1;
    int fd = sd_bus_get_fd(g_a11y_bus);
    return fd < 0 ? -1 : fd;
}

short optics_window_a11y__poll_events(void) {
    if (!g_a11y_bus)
        return 0;
    int ev = sd_bus_get_events(g_a11y_bus);
    return ev < 0 ? 0 : (short)ev;
}

void optics_window_a11y__pump(void) {
    if (!g_a11y_bus)
        return;
    for (;;) {
        int rc = sd_bus_process(g_a11y_bus, nullptr);
        if (rc <= 0)
            break;
    }
}

OPTICS_WINDOW_API void optics_window_a11y_shutdown(void) {
    if (!g_a11y_bus)
        return;
    sd_bus_unref(g_a11y_bus);
    g_a11y_bus = nullptr;
    g_a11y_active = false;
    g_unique = nullptr;
    g_app_id = 0;
    g_state.n = 0;
    g_state.n_prev = 0;
    g_state.focused = 0;
    g_state.truncated = false;
    g_ui_host = nullptr;
}

/* ------------------------------------------------------------------ */
/*  Per-frame walk + diff                                              */
/* ------------------------------------------------------------------ */
static void visit_fn(const optics_window_semantics *s, optics_gfx_rect bounds,
                     optics_window_node_id id, optics_window_node_id parent, void *user) {
    (void)user;
    if (g_state.n >= OPTICS_WINDOW_A11Y_MAX_NODES) {
        g_state.truncated = true;
        return;
    }
    /* Deep copy: s->name / s->value point into ui's per-frame arena and
     * dangle past the next UI frame; the snapshot must own its strings
     * so AT-SPI method handlers (which run whenever the bus is pumped)
     * never read reclaimed arena memory. */
    optics_window_a11y__node_fill(&g_state.nodes[g_state.n], s, id, parent, g_state.nodes,
                                  g_state.n);
    g_state.nodes[g_state.n].bounds = bounds; /* for BoundsChanged (below) */
    g_state.n++;
}

/* Emit one org.a11y.atspi.Event.Object signal — the "siiva{sv}" shape
 * AT clients subscribe to (see the file header). `any_type` selects the
 * variant payload: "(so)" (child reference: any_s = bus name, any_o =
 * object path), "s" (string), "u" (uint32), or "i" (int32 any_i). The
 * trailing properties dict is always empty. */
static void emit_object_event(optics_window_node_id path_id, const char *member, const char *detail,
                              int32_t detail1, int32_t detail2, const char *any_type,
                              const char *any_s, const char *any_o, int32_t any_i) {
    if (!g_a11y_bus)
        return;
    char path[64];
    format_path(path, sizeof path, path_id);

    sd_bus_message *sig = nullptr;
    int rc =
        sd_bus_message_new_signal(g_a11y_bus, &sig, path, "org.a11y.atspi.Event.Object", member);
    if (rc < 0)
        return;
    rc = sd_bus_message_append(sig, "sii", detail, detail1, detail2);
    if (rc >= 0)
        rc = sd_bus_message_open_container(sig, 'v', any_type);
    if (rc >= 0) {
        if (strcmp(any_type, "(so)") == 0)
            rc = sd_bus_message_append(sig, "(so)", any_s, any_o);
        else if (strcmp(any_type, "s") == 0)
            rc = sd_bus_message_append(sig, "s", any_s ? any_s : "");
        else if (strcmp(any_type, "u") == 0)
            rc = sd_bus_message_append(sig, "u", (uint32_t)any_i);
        else
            rc = sd_bus_message_append(sig, "i", any_i);
    }
    if (rc >= 0)
        rc = sd_bus_message_close_container(sig); /* v  */
    if (rc >= 0)
        rc = sd_bus_message_open_container(sig, 'a', "{sv}");
    if (rc >= 0)
        rc = sd_bus_message_close_container(sig); /* a{sv} */
    if (rc >= 0)
        (void)sd_bus_send(nullptr, sig, nullptr); /* sig carries the bus ref */
    sd_bus_message_unref(sig);
}

/* StateChanged:focused — detail1 is 1/0, payload an int 0 (the shape
 * at-spi2-atk emits; clients re-read the object). */
static void emit_state_changed(optics_window_node_id id, const char *state_name, int enabled) {
    emit_object_event(id, "StateChanged", state_name, enabled, 0, "i", nullptr, nullptr, 0);
}

/* Translate one diff event (a11y_util.c) into its Event.Object signal. */
static void emit_diff_event(const optics_window_a11y__event *ev) {
    switch (ev->kind) {
    case OPTICS_WINDOW_A11Y__EV_ADD:
    case OPTICS_WINDOW_A11Y__EV_REMOVE: {
        /* Emitted on the parent; the payload is the child reference. For a
         * removal the child path no longer resolves — clients drop their
         * cached copy, which is the point. */
        const optics_window_a11y__node *child = ev->node ? ev->node : ev->prev_node;
        char child_path[64];
        format_path(child_path, sizeof child_path, child->id);
        emit_object_event(ev->parent, "ChildrenChanged",
                          ev->kind == OPTICS_WINDOW_A11Y__EV_ADD ? "add" : "remove", ev->index, 0,
                          "(so)", g_unique, child_path, 0);
        break;
    }
    case OPTICS_WINDOW_A11Y__EV_NAME:
        emit_object_event(ev->id, "PropertyChange", "accessible-name", 0, 0, "s", ev->node->name,
                          nullptr, 0);
        break;
    case OPTICS_WINDOW_A11Y__EV_VALUE:
        /* at-spi2-atk sends an int-0 payload here too; clients re-query
         * the Value interface for the new CurrentValue. */
        emit_object_event(ev->id, "PropertyChange", "accessible-value", 0, 0, "i", nullptr, nullptr,
                          0);
        break;
    case OPTICS_WINDOW_A11Y__EV_ROLE:
        emit_object_event(ev->id, "PropertyChange", "accessible-role", 0, 0, "u", nullptr, nullptr,
                          (int32_t)optics_window_a11y__map_role(ev->role));
        break;
    case OPTICS_WINDOW_A11Y__EV_STATE_ON:
    case OPTICS_WINDOW_A11Y__EV_STATE_OFF: {
        const char *name = ev->state == OPTICS_WINDOW_ATSPI_STATE_CHECKED    ? "checked"
                           : ev->state == OPTICS_WINDOW_ATSPI_STATE_EXPANDED ? "expanded"
                           : ev->state == OPTICS_WINDOW_ATSPI_STATE_SELECTED ? "selected"
                                                                             : "unknown";
        emit_state_changed(ev->id, name, ev->kind == OPTICS_WINDOW_A11Y__EV_STATE_ON ? 1 : 0);
        break;
    }
    case OPTICS_WINDOW_A11Y__EV_TEXT: {
        /* at-spi2-atk shape: detail1 = code-point offset of the edit,
         * detail2 = run length in code points, payload = the run itself.
         * A replace (both runs non-empty) is delete-then-insert. */
        const optics_window_a11y__text_delta *d = &ev->text;
        char buf[OPTICS_WINDOW_A11Y__NODE_VALUE_MAX + 1];
        if (d->removed > 0) {
            size_t nb = d->removed_bytes < sizeof buf - 1 ? d->removed_bytes : sizeof buf - 1;
            memcpy(buf, d->removed_text, nb);
            buf[nb] = '\0';
            emit_object_event(ev->id, "TextChanged", "delete", d->offset, d->removed, "s", buf,
                              nullptr, 0);
        }
        if (d->inserted > 0) {
            size_t nb = d->inserted_bytes < sizeof buf - 1 ? d->inserted_bytes : sizeof buf - 1;
            memcpy(buf, d->inserted_text, nb);
            buf[nb] = '\0';
            emit_object_event(ev->id, "TextChanged", "insert", d->offset, d->inserted, "s", buf,
                              nullptr, 0);
        }
        break;
    }
    }
}

OPTICS_WINDOW_API int optics_window_a11y_update(const optics_window_ui_host *ui) {
    if (!g_a11y_bus)
        return -1;
    if (!ui || !ui->a11y_walk)
        return -1;
    g_ui_host = ui; /* for Action.DoAction → ui->a11y_activate (ADR-0062) */

    /* Zero-Cost Inactive Invariant (ADR-0103):
     * If no screen reader or assistive technology client is actively
     * consuming the tree, skip per-frame walk, diffing, and signal emissions. */
    if (!g_a11y_active)
        return 0;

    /* Retire the current frame into `prev`, then walk the new one. */
    g_state.n_prev = g_state.n;
    memcpy(g_state.prev, g_state.nodes, g_state.n * sizeof g_state.prev[0]);
    g_state.n = 0;
    g_state.truncated = false;
    ui->a11y_walk(ui->user, visit_fn, nullptr);
    if (g_state.truncated) {
        /* Once per process: a tree this big is a real defect, but a warning
         * per frame would drown the log. */
        static bool warned = false;
        if (!warned) {
            fprintf(stderr,
                    "window a11y: semantic tree exceeds %d nodes; the accessibility "
                    "view is silently truncated past that (fix the host UI or raise "
                    "OPTICS_WINDOW_A11Y_MAX_NODES)\n",
                    OPTICS_WINDOW_A11Y_MAX_NODES);
            warned = true;
        }
    }

    /* Diff prev vs cur and emit the corresponding Event.Object signals.
     * Worst case is every node removed + re-added plus a property change
     * each; the event buffer is sized for that. */
    static optics_window_a11y__event events[OPTICS_WINDOW_A11Y_MAX_NODES * 2 + 64];
    size_t n_events = optics_window_a11y__diff(g_state.prev, g_state.n_prev, g_state.nodes,
                                               g_state.n, events, sizeof events / sizeof events[0]);
    if (n_events > sizeof events / sizeof events[0])
        n_events = sizeof events / sizeof events[0];
    for (size_t i = 0; i < n_events; i++)
        emit_diff_event(&events[i]);

    /* Track focus changes and emit StateChanged:focused. Pointer-tracked
     * (not diffed) so a focused node that vanishes still unfocuses. */
    optics_window_node_id now_focused = 0;
    for (size_t i = 0; i < g_state.n; i++) {
        if (g_state.nodes[i].flags & OPTICS_WINDOW_A11Y_FOCUSED) {
            now_focused = g_state.nodes[i].id;
            break;
        }
    }
    if (now_focused != g_state.focused) {
        if (g_state.focused)
            emit_state_changed(g_state.focused, "focused", 0);
        if (now_focused)
            emit_state_changed(now_focused, "focused", 1);
        g_state.focused = now_focused;
    }

    /* Bounds-changed: screen readers magnify/highlight around widgets, so
     * a node whose solved rect moved or resized must announce it. Emitted
     * only on an actual geometry change (a same-bounds re-walk is the
     * common steady state — one scroll frame moves many nodes, a static
     * frame moves none). Bounds are UI-logical pixels; the AT maps them
     * with the window position, same as GetApplicationBusAddress clients
     * do for the focus highlight. */
    for (size_t i = 0; i < g_state.n; i++) {
        const optics_window_a11y__node *cur = &g_state.nodes[i];
        const optics_window_a11y__node *was = find_prev(cur->id);
        if (!was)
            continue; /* new node — ChildrenChanged already announced it */
        if (was->bounds.x != cur->bounds.x || was->bounds.y != cur->bounds.y ||
            was->bounds.w != cur->bounds.w || was->bounds.h != cur->bounds.h) {
            /* BoundsChanged detail1/2 carry (x + w, y + h) per at-spi2's
             * Component convention; the payload variant carries the same
             * as "ii" packed into any_i is unavailable — the siiva{sv}
             * shape only has the two int slots, which the reference
             * bridges use for the right/bottom edges. */
            emit_object_event(cur->id, "BoundsChanged", "",
                              (int32_t)(cur->bounds.x + cur->bounds.w),
                              (int32_t)(cur->bounds.y + cur->bounds.h), "i", nullptr, nullptr, 0);
        }
    }

    return 0;
}

#endif /* OPTICS_WINDOW_HAVE_ATSPI */
