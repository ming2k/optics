package org.optics.window;

import android.graphics.Rect;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.LongSparseArray;
import android.util.SparseArray;
import android.view.MotionEvent;
import android.view.View;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityManager;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeProvider;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

import static android.view.accessibility.AccessibilityEvent.*;
import static android.view.accessibility.AccessibilityNodeInfo.*;

/** Virtual descendants of the native canvas. Only the Activity looper touches Views. */
@SuppressWarnings("deprecation")
final class OpticsAccessibility extends AccessibilityNodeProvider
        implements AccessibilityManager.AccessibilityStateChangeListener {
    private static final int NONE = Integer.MIN_VALUE;
    private static final int ENABLE = 32, DISABLE = 0;
    private static final int FOCUSED = 1, DISABLED = 2, CHECKED = 4, EXPANDED = 8,
            READONLY = 16, SELECTED = 32;
    private static final int CHECKBOX = 4, DISCLOSURE = 6, FIELD = 8, AREA = 9,
            RADIO = 11, HEADER = 18, TREE_ITEM = 20;
    // Indexed by optics_window_role.
    private static final String[] CLASSES = {
        "android.view.View", "android.view.ViewGroup", "android.widget.TextView",
        "android.widget.Button", "android.widget.CheckBox", "android.widget.SeekBar",
        "android.widget.ToggleButton", "android.widget.ScrollView", "android.widget.EditText",
        "android.widget.EditText", "android.widget.ListView", "android.widget.RadioButton",
        "android.app.Dialog", "android.widget.ProgressBar", "android.widget.TableLayout",
        "android.widget.TableRow", "android.view.MenuItem", "android.widget.TextView",
        "android.widget.Button", "android.widget.ExpandableListView", "android.widget.TextView"
    };

    private static final class Node {
        final long key;
        final int id, role, flags, actions;
        final Node parent;
        final Rect bounds;
        final String name, description, value;
        final ArrayList<Node> children = new ArrayList<>();

        // Header and UTF-8 payload are written by android_accessibility_visit.
        Node(ByteBuffer data, long key, int id, Node parent) {
            this.key = key;
            this.id = id;
            this.parent = parent;
            role = data.getInt();
            flags = data.getInt();
            bounds = new Rect(data.getInt(), data.getInt(), data.getInt(), data.getInt());
            actions = data.getInt();
            int a = data.getInt(), b = data.getInt(), c = data.getInt();
            name = read(data, a);
            description = read(data, b);
            value = read(data, c);
        }

        private static String read(ByteBuffer data, int length) {
            String s = new String(data.array(), data.position(), length, StandardCharsets.UTF_8);
            data.position(data.position() + length);
            return s;
        }

        String className() {
            return role >= 0 && role < CLASSES.length ? CLASSES[role] : "android.view.View";
        }

        boolean has(int flag) { return (flags & flag) != 0; }
        boolean supports(int action) { return (actions & action) != 0; }
    }

    private final Handler main = new Handler(Looper.getMainLooper());
    private View view;
    private AccessibilityManager manager;
    private LongSparseArray<Node> byKey = new LongSparseArray<>();
    private final SparseArray<Node> nodes = new SparseArray<>();
    private final ArrayList<Node> roots = new ArrayList<>();
    private final ArrayList<Node> order = new ArrayList<>();
    private int nextId = 1, focused = NONE, accessible = NONE, hovered = NONE;
    private long token;
    private byte[] pending;
    private boolean enabled;

    private native boolean request(long token, long key, int action);

    void attach(View host) {
        view = host;
        manager = host.getContext().getSystemService(AccessibilityManager.class);
        if (manager != null) {
            manager.addAccessibilityStateChangeListener(this);
            onAccessibilityStateChanged(manager.isEnabled());
        }
    }

    void detach() {
        if (manager != null) manager.removeAccessibilityStateChangeListener(this);
        onAccessibilityStateChanged(false);
        view = null;
        manager = null;
    }

    // Called on the glue looper, including during NativeActivity.onCreate.
    private synchronized void connect(long session) {
        token = session;
        pending = null;
        main.post(this::refresh);
    }

    private void refresh() {
        onAccessibilityStateChanged(manager != null && manager.isEnabled());
    }

    @Override public synchronized void onAccessibilityStateChanged(boolean active) {
        boolean enable = active && token != 0 && view != null;
        if (token != 0 && enable != enabled && !request(token, 0, enable ? ENABLE : DISABLE))
            enable = false;
        enabled = enable;
        if (!enabled) {
            pending = null;
            clear();
        }
    }

    private void clear() {
        byKey.clear();
        nodes.clear();
        roots.clear();
        order.clear();
        focused = accessible = hovered = NONE;
    }

    // Coalesce a busy native producer into one queued main-thread task.
    private synchronized void publish(long session, byte[] snapshot) {
        if (session != token || !enabled) return;
        if (pending == null) main.post(this::apply);
        pending = snapshot;
    }

    private void apply() {
        byte[] current;
        synchronized (this) {
            current = pending;
            pending = null;
            if (current == null || !enabled || view == null || token == 0) return;
        }
        ByteBuffer data = ByteBuffer.wrap(current).order(ByteOrder.nativeOrder());
        int previousFocus = focused;
        focused = NONE;
        LongSparseArray<Node> previous = byKey;
        byKey = new LongSparseArray<>();
        nodes.clear();
        roots.clear();
        order.clear();
        while (data.hasRemaining()) {
            long key = data.getLong(), parent = data.getLong();
            Node old = previous.get(key);
            Node n = new Node(data, key, old == null ? nextId++ : old.id, byKey.get(parent));
            if (key == 0 || byKey.get(key) != null) continue;
            (n.parent == null ? roots : n.parent.children).add(n);
            byKey.put(key, n);
            nodes.put(n.id, n);
            order.add(n);
            if (n.has(FOCUSED)) focused = n.id;
        }
        if (nodes.get(accessible) == null) accessible = NONE;
        if (nodes.get(hovered) == null) hovered = NONE;
        event(HOST_VIEW_ID, TYPE_WINDOW_CONTENT_CHANGED);
        if (focused != previousFocus && focused != NONE) event(focused, TYPE_VIEW_FOCUSED);
    }

    @Override public AccessibilityNodeInfo createAccessibilityNodeInfo(int id) {
        if (view == null) return null;
        if (id == HOST_VIEW_ID) {
            AccessibilityNodeInfo host = new AccessibilityNodeInfo(view);
            view.onInitializeAccessibilityNodeInfo(host);
            if (focused != NONE) host.setFocused(false);
            for (Node root : roots) host.addChild(view, root.id);
            return host;
        }
        Node n = nodes.get(id);
        if (!enabled || n == null) return null;
        AccessibilityNodeInfo info = new AccessibilityNodeInfo(view, id);
        info.setPackageName(view.getContext().getPackageName());
        info.setClassName(n.className());
        Rect relative = new Rect(n.bounds);
        if (n.parent == null) {
            info.setParent(view);
        } else {
            info.setParent(view, n.parent.id);
            relative.offset(-n.parent.bounds.left, -n.parent.bounds.top);
        }
        info.setBoundsInParent(relative);
        for (Node child : n.children) info.addChild(view, child.id);
        Rect visible = new Rect();
        boolean shown = view.isShown() && view.getLocalVisibleRect(visible)
                && visible.intersect(n.bounds);
        info.setVisibleToUser(shown);
        if (!shown) visible.set(n.bounds);
        int[] origin = new int[2];
        view.getLocationOnScreen(origin);
        visible.offset(origin[0], origin[1]);
        info.setBoundsInScreen(visible);
        if (!n.name.isEmpty()) info.setText(n.name);
        if (!n.description.isEmpty()) info.setContentDescription(n.description);
        if (!n.value.isEmpty()) info.setStateDescription(n.value);
        info.setEnabled(!n.has(DISABLED));
        info.setSelected(n.has(SELECTED));
        info.setHeading(n.role == HEADER);
        if (n.role == CHECKBOX || n.role == RADIO || n.role == DISCLOSURE) {
            info.setCheckable(true);
            info.setChecked(n.has(n.role == DISCLOSURE ? EXPANDED : CHECKED));
        }
        if (n.role == DISCLOSURE || n.role == TREE_ITEM)
            info.setStateDescription(n.has(EXPANDED) ? "Expanded" : "Collapsed");
        if (n.role == FIELD || n.role == AREA) {
            info.setEditable(!n.has(READONLY) && !n.has(DISABLED));
            info.setMultiLine(n.role == AREA);
        }
        info.setFocusable(n.supports(ACTION_FOCUS));
        info.setFocused(id == focused);
        if (n.supports(ACTION_FOCUS) && id != focused) info.addAction(ACTION_FOCUS);
        info.setClickable(n.supports(ACTION_CLICK));
        if (n.supports(ACTION_CLICK)) info.addAction(ACTION_CLICK);
        info.setAccessibilityFocused(id == accessible);
        info.addAction(id == accessible ? ACTION_CLEAR_ACCESSIBILITY_FOCUS : ACTION_ACCESSIBILITY_FOCUS);
        return info;
    }

    @Override public AccessibilityNodeInfo findFocus(int focus) {
        return createAccessibilityNodeInfo(focus == FOCUS_ACCESSIBILITY ? accessible : focused);
    }

    @Override public List<AccessibilityNodeInfo> findAccessibilityNodeInfosByText(String text, int id) {
        ArrayList<AccessibilityNodeInfo> result = new ArrayList<>();
        if (!enabled || text == null || text.isEmpty()) return result;
        String needle = text.toLowerCase(Locale.ROOT);
        for (Node n : order) {
            if (!n.name.toLowerCase(Locale.ROOT).contains(needle)
                    && !n.description.toLowerCase(Locale.ROOT).contains(needle)) continue;
            Node p = n;
            while (p != null && p.id != id) p = p.parent;
            if (id == HOST_VIEW_ID || p != null) result.add(createAccessibilityNodeInfo(n.id));
        }
        return result;
    }

    @Override public boolean performAction(int id, int action, Bundle arguments) {
        if (view == null) return false;
        if (id == HOST_VIEW_ID) return view.performAccessibilityAction(action, arguments);
        Node n = nodes.get(id);
        if (!enabled || n == null) return false;
        if (action == ACTION_ACCESSIBILITY_FOCUS) {
            if (accessible == id) return false;
            int old = accessible;
            accessible = id;
            event(old, TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED);
            event(id, TYPE_VIEW_ACCESSIBILITY_FOCUSED);
            view.invalidate();
            return true;
        }
        if (action == ACTION_CLEAR_ACCESSIBILITY_FOCUS && id == accessible) {
            accessible = NONE;
            event(id, TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED);
            view.invalidate();
            return true;
        }
        if ((action != ACTION_CLICK && action != ACTION_FOCUS) || !n.supports(action)) return false;
        synchronized (this) {
            if (token == 0 || !view.hasWindowFocus() || !request(token, n.key, action)) return false;
        }
        if (action == ACTION_CLICK) event(id, TYPE_VIEW_CLICKED);
        return true;
    }

    private void event(int id, int type) {
        if (id == NONE || view == null || view.getParent() == null || !enabled) return;
        Node n = nodes.get(id);
        AccessibilityEvent e = new AccessibilityEvent(type);
        e.setPackageName(view.getContext().getPackageName());
        if (n == null) {
            e.setSource(view);
            e.setClassName(view.getClass().getName());
            e.setContentChangeTypes(CONTENT_CHANGE_TYPE_SUBTREE);
        } else {
            e.setSource(view, id);
            e.setClassName(n.className());
            e.setEnabled(!n.has(DISABLED));
            e.setChecked(n.has(CHECKED));
            if (!n.name.isEmpty()) e.getText().add(n.name);
            if (!n.description.isEmpty()) e.setContentDescription(n.description);
        }
        view.getParent().requestSendAccessibilityEvent(view, e);
    }

    boolean dispatchHoverEvent(MotionEvent e) {
        if (!enabled || manager == null || !manager.isTouchExplorationEnabled()) return false;
        int hit = NONE;
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_HOVER_ENTER:
            case MotionEvent.ACTION_HOVER_MOVE:
                for (int i = order.size() - 1; i >= 0; --i) {
                    Node n = order.get(i);
                    if (n.bounds.contains((int)e.getX(), (int)e.getY())) {
                        hit = n.id;
                        break;
                    }
                }
                break;
            case MotionEvent.ACTION_HOVER_EXIT:
                break;
            default:
                return false;
        }
        int old = hovered;
        hovered = hit;
        if (old != hit) {
            event(hit, TYPE_VIEW_HOVER_ENTER);
            event(old, TYPE_VIEW_HOVER_EXIT);
        }
        return hit != NONE || old != NONE;
    }
}
