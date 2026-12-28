package org.optics.window;

import android.app.Activity;
import android.app.Instrumentation;
import android.app.UiAutomation;
import android.graphics.Rect;
import android.os.Bundle;
import android.os.SystemClock;
import android.view.View;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

import java.util.function.BooleanSupplier;
import java.util.function.Supplier;

import static android.view.accessibility.AccessibilityNodeInfo.*;

/** Debug APK only. Exercise the framework and JNI paths without an IME-specific UI,
 * changing the user's accessibility settings, or touching the clipboard. */
@SuppressWarnings("deprecation")
public final class OpticsChecks extends Instrumentation {
    private static native void inject(boolean device);
    private static native boolean presented(int devices, int surfaces);

    private UiAutomation automation;
    private Activity activity;

    @Override public void onCreate(Bundle args) {
        super.onCreate(args);
        start();
    }

    private static void require(boolean ok, String message) {
        if (!ok) throw new AssertionError(message);
    }

    private void await(String step, BooleanSupplier condition) {
        long until = SystemClock.uptimeMillis() + 8000;
        do {
            if (condition.getAsBoolean()) return;
            SystemClock.sleep(80);
        } while (SystemClock.uptimeMillis() < until);
        throw new AssertionError("timeout " + step);
    }

    // Never throw on the app's main thread on a failed assertion.
    private <T> T main(Supplier<T> operation) {
        java.util.concurrent.FutureTask<T> result = new java.util.concurrent.FutureTask<>(operation::get);
        runOnMainSync(result);
        try {
            return result.get();
        } catch (Exception e) {
            throw new AssertionError(e);
        }
    }

    private AccessibilityNodeInfo find(AccessibilityNodeInfo node, String type, int depth) {
        if (node == null || depth > 16) return null;
        if (type.contentEquals(node.getClassName()) && node.isVisibleToUser()) return node;
        for (int i = 0; i < node.getChildCount(); ++i) {
            AccessibilityNodeInfo child = find(node.getChild(i), type, depth + 1);
            if (child != null) return child;
        }
        return null;
    }

    private AccessibilityNodeInfo node(String type) {
        AccessibilityNodeInfo root = automation.getRootInActiveWindow();
        if (root == null || !getTargetContext().getPackageName().equals(root.getPackageName()))
            return null;
        return find(root, "android.widget." + type, 0);
    }

    private boolean editing() {
        return main(() -> {
            View v = activity.getCurrentFocus();
            return v != null && v.onCheckIsTextEditor();
        });
    }

    private void focusEditor() {
        await("editor node", () -> node("EditText") != null);
        AccessibilityNodeInfo field = node("EditText");
        require(field.isEditable() && field.isFocusable(), "editor semantics");
        require(field.isFocused() || field.performAction(ACTION_FOCUS), "editor focus");
        await("native editor session", this::editing);
    }

    private InputConnection connection() {
        return activity.getCurrentFocus().onCreateInputConnection(new EditorInfo());
    }

    private void exercise() throws java.io.IOException {
        automation = getUiAutomation(UiAutomation.FLAG_DONT_SUPPRESS_ACCESSIBILITY_SERVICES);
        ActivityMonitor monitor = addMonitor(OpticsActivity.class.getName(), null, false);
        // Some systems block Activity launches from background contexts,
        // even under instrumentation. Use the test shell's explicit intent.
        String component = getTargetContext().getPackageName() + "/" + OpticsActivity.class.getName();
        try (var output = new android.os.ParcelFileDescriptor.AutoCloseInputStream(
                automation.executeShellCommand("am start -W -n " + component))) {
            byte[] buffer = new byte[256];
            while (output.read(buffer) > 0) { /* drain the finite am response */ }
        }
        activity = waitForMonitorWithTimeout(monitor, 8000);
        require(activity != null, "Activity launch");
        System.loadLibrary("optics_demo");
        await("first present", () -> presented(1, 1));
        inject(false);
        await("surface replacement", () -> presented(1, 2));
        inject(true);
        await("device replacement", () -> presented(2, 3));
        await("Optics button", () -> node("Button") != null);
        AccessibilityNodeInfo button = node("Button");
        Rect r = new Rect();
        button.getBoundsInScreen(r);
        require(!r.isEmpty() && button.isClickable() && button.getText().toString().contains("Rotate"),
                "button bounds, label and action");
        require(button.performAction(ACTION_ACCESSIBILITY_FOCUS), "screen reader focus");
        focusEditor();
        InputConnection old = main(() -> {
            InputConnection c = connection();
            require(c != null && c.commitText("中文😀", 1), "unicode commit");
            require(c.setComposingText("拼", 1) && c.finishComposingText(), "composition");
            require(c.deleteSurroundingTextInCodePoints(2, 0), "scalar deletion");
            require(c.setSelection(1, 2) && c.commitText("国", 1), "selection");
            require(c.performEditorAction(EditorInfo.IME_ACTION_DONE), "submit");
            return c;
        });
        await("editor dismissal", () -> !editing());
        require(!main(() -> old.commitText("x", 1)), "stale connection accepted");
        // Reopening discards the framework Editable. Only the native field can
        // supply these bytes through a new session and an independent connection.
        focusEditor();
        require(main(() -> {
            InputConnection c = connection();
            return c != null && "中国".equals("" + c.getTextBeforeCursor(64, 0)
                    + c.getTextAfterCursor(64, 0));
        }), "native round trip");
        require(main(() -> connection().performEditorAction(EditorInfo.IME_ACTION_DONE)), "done");
        await("focus release", () -> !editing());
        int orientation = activity.getResources().getConfiguration().orientation;
        await("button after editing", () -> node("Button") != null);
        require(node("Button").performAction(ACTION_CLICK), "button click");
        await("native rotation", () -> activity.getResources().getConfiguration().orientation != orientation);
    }

    @Override public void onStart() {
        Bundle result = new Bundle();
        try {
            exercise();
            result.putString(REPORT_KEY_STREAMRESULT, "OPTICS_CHECKS_OK pid=" + android.os.Process.myPid());
            finish(Activity.RESULT_OK, result);
        } catch (Throwable e) {
            result.putString(REPORT_KEY_STREAMRESULT, "OPTICS_CHECKS_FAILED " + e);
            finish(Activity.RESULT_CANCELED, result);
        }
    }
}
