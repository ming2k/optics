/* The bridge copies the walk on the glue looper, then publishes one immutable
 * byte array to the Activity thread. Never let a borrowed UI pointer escape. */
#ifndef OPTICS_WINDOW_ANDROID_ACCESSIBILITY_TREE_H
#define OPTICS_WINDOW_ANDROID_ACCESSIBILITY_TREE_H

#include "a11y/a11y_util.h"
#include "input/platform_text.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Native byte order. Each header is followed by three UTF-8 strings without
 * terminators. See OpticsAccessibility.Node. No JNI modified UTF-8 conversion. */
typedef struct android_accessible {
    uint64_t id, parent;
    uint32_t role, flags;
    int32_t left, top, right, bottom;
    uint32_t actions, name, description, value;
} android_accessible;
static_assert(sizeof(android_accessible) == 56, "OpticsAccessibility node header");

typedef enum android_accessibility_action : uint32_t {
    ANDROID_A11Y_DISABLE = 0,
    ANDROID_A11Y_FOCUS = 1,
    ANDROID_A11Y_CLICK = 16,
    ANDROID_A11Y_ENABLE = 32,
} android_accessibility_action;

typedef struct android_accessibility_tree {
    unsigned char *data;
    size_t size, capacity;
    float scale;
    bool failed;
    bool focus, click;
} android_accessibility_tree;

static inline uint32_t android_accessible_length(const char *text, size_t cap) {
    return text ? (uint32_t)optics_window_utf8_floor_boundary(text, strlen(text), cap) : 0;
}

static inline void android_accessibility_visit(const optics_window_semantics *s, optics_gfx_rect b,
                                               optics_window_node_id id,
                                               optics_window_node_id parent, void *user) {
    android_accessibility_tree *tree = user;
    if (!id || !s || s->role == OPTICS_WINDOW_ROLE_NONE || tree->failed)
        return;
    const double l = floor((double)b.x * tree->scale);
    const double t = floor((double)b.y * tree->scale);
    const double r = ceil(((double)b.x + b.w) * tree->scale);
    const double bottom = ceil(((double)b.y + b.h) * tree->scale);
    if (!(b.w > 0 && b.h > 0 && l >= INT32_MIN && t >= INT32_MIN && r <= INT32_MAX &&
          bottom <= INT32_MAX && r > l && bottom > t))
        return;
    android_accessible node = {
        .id = id,
        .parent = parent,
        .role = s->role,
        .flags = s->flags,
        .left = (int32_t)l,
        .top = (int32_t)t,
        .right = (int32_t)r,
        .bottom = (int32_t)bottom,
        .name = android_accessible_length(s->name, OPTICS_WINDOW_A11Y__NODE_NAME_MAX),
        .description = android_accessible_length(s->description, OPTICS_WINDOW_A11Y__NODE_DESC_MAX),
    };
    /* An arbitrary host might supply private edit contents. Only transfer
     * numeric control readouts, never the backing text of an editor. */
    if (optics_window_a11y__supports_value(s->role))
        node.value = android_accessible_length(s->value, OPTICS_WINDOW_A11Y__NODE_VALUE_MAX);
    const bool invokes = optics_window_a11y__supports_action(s->role);
    if (!(s->flags & OPTICS_WINDOW_A11Y_DISABLED)) {
        if (tree->click && invokes)
            node.actions |= ANDROID_A11Y_CLICK;
        if (tree->focus &&
            (invokes || optics_window_a11y__supports_text(s->role) ||
             s->role == OPTICS_WINDOW_ROLE_SLIDER || s->role == OPTICS_WINDOW_ROLE_ROW))
            node.actions |= ANDROID_A11Y_FOCUS;
    }
    const size_t n = sizeof node + node.name + node.description + node.value;
    if (tree->size > INT32_MAX - n) {
        tree->failed = true;
        return;
    }
    if (tree->size + n > tree->capacity) {
        size_t cap = tree->capacity ? tree->capacity * 2 : 4096;
        if (cap > INT32_MAX)
            cap = INT32_MAX;
        unsigned char *buf = realloc(tree->data, cap);
        if (!buf) {
            tree->failed = true;
            return;
        }
        tree->capacity = cap;
        tree->data = buf;
    }
    unsigned char *dst = tree->data + tree->size;
    memcpy(dst, &node, sizeof node);
    dst += sizeof node;
    if (node.name)
        memcpy(dst, s->name, node.name);
    if (node.description)
        memcpy(dst + node.name, s->description, node.description);
    if (node.value)
        memcpy(dst + node.name + node.description, s->value, node.value);
    tree->size += n;
}

/* A stale Java action may arrive after the node vanished or became disabled. */
static inline bool android_accessibility_allows(const android_accessibility_tree *tree, uint64_t id,
                                                uint32_t action) {
    for (size_t offset = 0; offset < tree->size;) {
        android_accessible node;
        memcpy(&node, tree->data + offset, sizeof node);
        if (node.id == id)
            return (node.actions & action) != 0;
        offset += sizeof node + node.name + node.description + node.value;
    }
    return false;
}

#endif
