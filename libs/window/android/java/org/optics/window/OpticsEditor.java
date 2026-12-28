package org.optics.window;

import android.graphics.Insets;
import android.graphics.Matrix;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.InputType;
import android.text.Selection;
import android.text.SpannableStringBuilder;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.CursorAnchorInfo;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;

import java.util.Arrays;

import static java.nio.charset.StandardCharsets.UTF_8;

/** The IME sees a cursor-local Editable on the Android main thread. The
 * native widget owns committed text and acknowledges each ordered batch. */
final class OpticsEditor {
    private static native boolean nativeEdit(long session, int revision, int before, int after,
            byte[] insert, byte[] preedit, int composingCursor, int cursor, int anchor, int action);

    private final Handler main = new Handler(Looper.getMainLooper());
    private final SpannableStringBuilder text = new SpannableStringBuilder();
    private View view;
    private InputMethodManager manager;
    private Connection connection;
    private long session;
    private int revision, origin, cursor, anchor;
    private int left, top, bottom;
    private boolean multiline, password;
    private String committed = "", composition = "";
    private int composingCursor;

    void attach(View target) {
        view = target;
        manager = target.getContext().getSystemService(InputMethodManager.class);
    }

    void detach() {
        main.removeCallbacksAndMessages(null);
        close();
        view = null;
        manager = null;
    }

    private void close() {
        if (session != 0 && manager != null)
            manager.hideSoftInputFromWindow(view.getWindowToken(), 0);
        session = 0;
        if (connection != null) connection.pendingSecret = "";
        connection = null;
        committed = composition = "";
        text.clear();
        text.clearSpans();
    }

    boolean onCheckIsTextEditor() {
        return session != 0;
    }

    InputConnection onCreateInputConnection(EditorInfo info) {
        if (session == 0) return null;
        info.inputType = InputType.TYPE_CLASS_TEXT;
        info.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN;
        if (password) {
            info.inputType |= InputType.TYPE_TEXT_VARIATION_PASSWORD | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
            info.imeOptions |= EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING;
        }
        if (multiline) {
            info.inputType |= InputType.TYPE_TEXT_FLAG_MULTI_LINE;
            info.imeOptions |= EditorInfo.IME_FLAG_NO_ENTER_ACTION | EditorInfo.IME_ACTION_NONE;
        } else {
            info.imeOptions |= EditorInfo.IME_ACTION_DONE;
        }
        info.initialSelStart = Selection.getSelectionStart(text);
        info.initialSelEnd = Selection.getSelectionEnd(text);
        if (!password) info.setInitialSurroundingText(text);
        if (connection != null) connection.pendingSecret = "";
        return connection = new Connection();
    }

    // Called on the glue thread via JNI. No Java view state is read there.
    void update(long token, int acknowledged, byte[] utf8, int caret, int mark, int offset,
                boolean lines, boolean secret, boolean show, int x, int y, int endY) {
        main.post(() -> {
            if (view == null || manager == null) return;
            if (token == 0) {
                close();
                return;
            }
            boolean start = session != token;
            if (start) {
                if (connection != null) connection.pendingSecret = "";
                connection = null;
                session = token;
                multiline = lines;
                password = secret;
                revision = 0;
            }
            left = x;
            top = y;
            bottom = endY;
            // A native frame that predates a batch must not undo the IME's
            // speculative Editable while the looper drains earlier edits.
            if (start || acknowledged == revision) {
                String value = new String(utf8, UTF_8);
                int nextCursor = new String(utf8, 0, caret, UTF_8).length();
                int nextAnchor = new String(utf8, 0, mark, UTF_8).length();
                if (start || !committed.equals(value) || cursor != nextCursor || anchor != nextAnchor
                        || origin != offset) {
                    // A native pointer move, keyboard edit or programmatic
                    // replacement also ends the native composition overlay.
                    if (!start && connection != null && !composition.isEmpty())
                        connection.send(0, 0, "", "", 0, -1, -1, 0);
                    origin = offset;
                    committed = value;
                    cursor = nextCursor;
                    anchor = nextAnchor;
                    composition = "";
                    composingCursor = 0;
                    text.clearSpans();
                    text.replace(0, text.length(), value);
                    Selection.setSelection(text, anchor, cursor);
                    if (!start) manager.invalidateInput(view);
                }
            }
            if (show) view.requestFocus();
            if (start) manager.restartInput(view);
            if (show) manager.showSoftInput(view, 0);
            if (connection != null) connection.notifySelection();
        });
    }

    private static int floor(String s, int i) {
        if (i <= 0) return 0;
        if (i >= s.length()) return s.length();
        return Character.isLowSurrogate(s.charAt(i)) ? i - 1 : i;
    }

    private static int bytes(String s, int start, int end) {
        return s.substring(start, end).getBytes(UTF_8).length;
    }

    private final class Connection extends BaseInputConnection {
        private int depth;
        private boolean monitor;
        private String pendingSecret = "";

        Connection() {
            super(view, true);
        }

        @Override public Editable getEditable() {
            return connection == this && !password ? text : null;
        }

        @Override public void closeConnection() {
            super.closeConnection();
            pendingSecret = "";
            if (connection == this) connection = null;
        }

        @Override public boolean beginBatchEdit() {
            if (connection != this) return false;
            ++depth;
            return true;
        }

        @Override public boolean endBatchEdit() {
            if (connection != this || depth == 0) return false;
            if (--depth == 0) publish();
            return depth != 0;
        }

        @Override public boolean setSelection(int a, int b) {
            if (connection != this || password) return false;
            boolean ok = super.setSelection(a, b);
            if (ok && depth == 0) publish();
            return ok;
        }

        private boolean send(int before, int after, String insert, String preedit, int position,
                             int caret, int mark, int key) {
            if (connection != this) return false;
            byte[] payload = insert.replace("\u0000", "").getBytes(UTF_8);
            boolean accepted = nativeEdit(session, revision + 1, before, after, payload,
                    preedit.getBytes(UTF_8), position, caret, mark, key);
            if (password) Arrays.fill(payload, (byte) 0);
            if (!accepted) return false;
            ++revision;
            return true;
        }

        // BaseInputConnection applies all UTF-16 edits, including code point
        // deletion and reconversion, to the same Editable inside a batch.
        // Strip the composing span before comparing the committed snapshots.
        private void publish() {
            if (password || connection != this) return;
            String all = text.toString();
            int a = floor(all, getComposingSpanStart(text));
            int b = floor(all, getComposingSpanEnd(text));
            boolean composing = b > a;
            String current = composing ? all.substring(0, a) + all.substring(b) : all;
            String preedit = composing ? all.substring(a, b) : "";
            int position = floor(all, Selection.getSelectionEnd(text));
            int nextCursor = composing ? a : position;
            int nextAnchor = composing ? a : floor(all, Selection.getSelectionStart(text));
            int point = composing ? Math.max(0, Math.min(b, position) - a) : 0;
            boolean changed = !committed.equals(current);
            if (!changed && cursor == nextCursor && anchor == nextAnchor
                    && composition.equals(preedit) && composingCursor == point) return;
            int before = 0, after = 0;
            String insert = "";
            if (changed) {
                // Replace a range spanning the old caret and selection,
                // keeping equal Unicode prefixes and suffixes untouched.
                int lo = 0, hi = committed.length(), end = current.length();
                while (lo < Math.min(cursor, anchor) && lo < end
                        && committed.charAt(lo) == current.charAt(lo)) ++lo;
                lo = Math.min(floor(committed, lo), floor(current, lo));
                while (hi > Math.max(cursor, anchor) && end > lo
                        && committed.codePointBefore(hi) == current.codePointBefore(end)) {
                    int count = Character.charCount(current.codePointBefore(end));
                    hi -= count;
                    end -= count;
                }
                before = bytes(committed, lo, cursor);
                after = bytes(committed, cursor, hi);
                insert = current.substring(lo, end);
            }
            if (send(before, after, insert, preedit, bytes(preedit, 0, point),
                     origin + bytes(current, 0, nextCursor), origin + bytes(current, 0, nextAnchor), 0)) {
                committed = current;
                cursor = nextCursor;
                anchor = nextAnchor;
                composition = preedit;
                composingCursor = point;
                notifySelection();
            }
        }

        @Override public boolean commitText(CharSequence value, int move) {
            if (connection != this) return false;
            if (!multiline && "\n".contentEquals(value)) return performEditorAction(EditorInfo.IME_ACTION_DONE);
            if (!password) return super.commitText(value, move);
            pendingSecret = "";
            return send(0, 0, value.toString(), "", 0, -1, -1, 0);
        }

        @Override public boolean setComposingText(CharSequence value, int move) {
            if (connection != this) return false;
            if (!password) return super.setComposingText(value, move);
            pendingSecret = value.toString();
            return true;
        }

        @Override public boolean finishComposingText() {
            if (connection != this) return false;
            if (!password) return super.finishComposingText();
            return pendingSecret.isEmpty() || commitText(pendingSecret, 1);
        }

        @Override public boolean deleteSurroundingText(int before, int after) {
            if (connection != this || before < 0 || after < 0) return false;
            if (password) {
                if ((long)before + after > 128) return false;
                for (int i = 0; i < before; ++i)
                    if (!key(KeyEvent.KEYCODE_DEL)) return false;
                for (int i = 0; i < after; ++i)
                    if (!key(KeyEvent.KEYCODE_FORWARD_DEL)) return false;
                return true;
            }
            // Keep legacy UTF-16 deletion requests on scalar boundaries.
            int a = Math.min(Selection.getSelectionStart(text), Selection.getSelectionEnd(text));
            int b = Math.max(Selection.getSelectionStart(text), Selection.getSelectionEnd(text));
            if (getComposingSpanStart(text) >= 0) a = Math.min(a, getComposingSpanStart(text));
            b = Math.max(b, getComposingSpanEnd(text));
            int start = Math.max(0, a - before);
            int end = b + Math.min(text.length() - b, after);
            if (start > 0 && start < text.length() && Character.isLowSurrogate(text.charAt(start))) --start;
            if (end < text.length() && Character.isLowSurrogate(text.charAt(end))) ++end;
            return super.deleteSurroundingText(a - start, end - b);
        }

        @Override public boolean deleteSurroundingTextInCodePoints(int before, int after) {
            if (password) return deleteSurroundingText(before, after);
            return connection == this && super.deleteSurroundingTextInCodePoints(before, after);
        }

        private boolean key(int code) {
            return send(0, 0, "", "", 0, -1, -1, code);
        }

        @Override public boolean sendKeyEvent(KeyEvent e) {
            if (connection != this) return false;
            int code = e.getKeyCode();
            int cp = e.getUnicodeChar();
            if (code != KeyEvent.KEYCODE_DEL && code != KeyEvent.KEYCODE_FORWARD_DEL
                    && code != KeyEvent.KEYCODE_ENTER && (cp < 0x20 || !Character.isValidCodePoint(cp)))
                return super.sendKeyEvent(e);
            if (e.getAction() != KeyEvent.ACTION_DOWN) return true;
            if (code == KeyEvent.KEYCODE_ENTER) return performEditorAction(EditorInfo.IME_ACTION_DONE);
            if (code == KeyEvent.KEYCODE_DEL || code == KeyEvent.KEYCODE_FORWARD_DEL) {
                if (password) return key(code);
                if (Selection.getSelectionStart(text) != Selection.getSelectionEnd(text))
                    return commitText("", 1);
                // Unlike deleteSurroundingText, a raw Backspace inside the
                // composing span edits that span, not the prior word.
                int caret = Selection.getSelectionEnd(text);
                int first = getComposingSpanStart(text), last = getComposingSpanEnd(text);
                if (first >= 0 && first <= caret && caret <= last) {
                    boolean back = code == KeyEvent.KEYCODE_DEL;
                    if (back ? caret > first : caret < last) {
                        int other = Character.offsetByCodePoints(text, caret, back ? -1 : 1);
                        beginBatchEdit();
                        text.delete(Math.min(other, caret), Math.max(other, caret));
                        endBatchEdit();
                        return true;
                    }
                }
                return deleteSurroundingTextInCodePoints(code == KeyEvent.KEYCODE_DEL ? 1 : 0,
                        code == KeyEvent.KEYCODE_FORWARD_DEL ? 1 : 0);
            }
            return commitText(new String(Character.toChars(cp)), 1);
        }

        @Override public boolean performEditorAction(int action) {
            if (connection != this) return false;
            if (multiline) return commitText("\n", 1);
            finishComposingText();
            if (action == EditorInfo.IME_ACTION_DONE)
                manager.hideSoftInputFromWindow(view.getWindowToken(), 0);
            return key(KeyEvent.KEYCODE_ENTER);
        }

        @Override public boolean requestCursorUpdates(int mode) {
            if (connection != this) return false;
            monitor = (mode & CURSOR_UPDATE_MONITOR) != 0;
            if ((mode & CURSOR_UPDATE_IMMEDIATE) != 0) notifyAnchor();
            return true;
        }

        private void notifyAnchor() {
            Matrix transform = new Matrix();
            view.transformMatrixToGlobal(transform);
            // ServicesView fills the window. Match the native surface's
            // margins when reporting its local caret to the keyboard.
            WindowInsets insets = view.getRootWindowInsets();
            if (insets != null) {
                Insets safe = insets.getInsets(WindowInsets.Type.systemBars()
                        | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                transform.preTranslate(safe.left, safe.top);
            }
            manager.updateCursorAnchorInfo(view, new CursorAnchorInfo.Builder()
                    .setMatrix(transform)
                    .setSelectionRange(Selection.getSelectionStart(text), Selection.getSelectionEnd(text))
                    .setInsertionMarkerLocation(left, top, bottom, bottom, CursorAnchorInfo.FLAG_HAS_VISIBLE_REGION)
                    .build());
        }

        private void notifySelection() {
            manager.updateSelection(view, Selection.getSelectionStart(text), Selection.getSelectionEnd(text),
                    getComposingSpanStart(text), getComposingSpanEnd(text));
            if (monitor) notifyAnchor();
        }
    }
}
