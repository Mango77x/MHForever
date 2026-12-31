package io.github.mango77x.mhforever;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.util.SparseArray;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;

import java.util.Arrays;
import java.util.Collections;

// On-screen controls for playing without a controller, drawn over the game. They reach the game as one more SDL
// gamepad (platforms/android/touch_pad.cpp), so the bindings and the menu treat them like a real one.
//
// Left: the analog stick (moving), which comes to where the thumb lands, the D-pad and L. Right: the face buttons, R and
// the in-game menu; a PlayStation 2 game has L2, R2, L3 and R3 as well, a 3DS game the kick and the target camera. A finger on
// the 3DS's touch screen, where the game shows it, is the game's. A drag anywhere else on the right half turns the camera. Select and Start at the bottom. The player
// moves and resizes them, separates the groups, adds buttons and locks them (TouchLayout, TouchEditor). They hide as soon as a real controller is used and come back at the
// next touch, and step aside while the in-game menu is open (it takes touches itself).
public class TouchControls extends View {
    // SDL_GamepadButton numbers (and TouchArt's).
    private static final int SOUTH = TouchArt.SOUTH, EAST = TouchArt.EAST, WEST = TouchArt.WEST, NORTH = TouchArt.NORTH;
    private static final int UP = TouchArt.UP, DOWN = TouchArt.DOWN, LEFT = TouchArt.LEFT, RIGHT = TouchArt.RIGHT;
    // What each control that is not a group presses, up to the player's own (TouchLayout's order).
    private static final int[] PRESSES = {0, 0, 0, TouchArt.L, TouchArt.R, TouchArt.BACK, TouchArt.START, TouchArt.GUIDE,
            TouchArt.L2, TouchArt.R2, TouchArt.L3, TouchArt.R3,
            UP, DOWN, LEFT, RIGHT, NORTH, EAST, SOUTH, WEST};
    static final int RIGHT_PADDLE = 16, LEFT_PADDLE = 17;

    // What a finger holds.
    private static final int NONE = 0, STICK = 1, DPAD = 2, FACE = 3, BUTTON = 4, CAMERA = 5, SCREEN = 6;

    private static native void nativeSetState(int buttons, float lx, float ly, float rx, float ry);
    private static native boolean nativeMenuShown();
    private static native void nativeAttach();
    // The game's camera follows the drag itself (its mouse camera), instead of the right stick.
    private static native boolean nativeDragCamera();
    private static native void nativeDrag(float dx, float dy);
    // The game's menu asked for the editor (once).
    private static native boolean nativeTakeEdit();
    // The console the game is of (TouchArt).
    private static native int nativeConsole();
    // A 3DS game: whether its touch screen is at a point, in fractions of this view, and the finger on it (or no longer).
    private static native boolean nativeTouchScreenAt(float x, float y);
    private static native void nativeTouchScreen(float x, float y, boolean down);
    // The buttons that do an action (core/host/touch_buttons.hpp): their names, what each does now (an empty line: nothing)
    // and whether one is held.
    private static native String nativeActionNames();
    private static native String nativeActionLabels();
    private static native void nativeHoldAction(int button, boolean down);

    private static final class Finger {
        int kind;
        int button;           // FACE: the button under it (they follow the finger); BUTTON: the control (TouchLayout)
        long since;           // when it came down
        float startX, startY; // CAMERA: where the drag started; STICK: the stick's middle
        float x, y;
    }

    private final SparseArray<Finger> fingers = new SparseArray<>();
    private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private boolean shown;
    private int paddles; // the handheld's back buttons held (setPaddle)
    private boolean menu;
    private boolean dragCamera;
    private int sentButtons = -1;
    // A press reaches the game only when SDL next reads the pad: a quick tap is held this long so it is never lost.
    private static final long MIN_PRESS_MS = 60;
    private final long[] pressedUntil = new long[32];
    // Buttons that lock (TouchLayout.press): held by themselves until the next tap, a bit for each control. A finger that stays
    // longer than a tap is an ordinary press.
    private static final long TAP_MS = 300, DOUBLE_TAP_MS = 350;
    private long locked;
    private int heldActions; // the ones that do an action, a bit each
    private String actionNames = "", actionLabels = "";
    private final long[] lastTap = new long[TouchLayout.COUNT];
    private static final long RAPID_MS = 67; // pressed this long, then let go as long: two of the game's frames each
    private int rawButtons;
    private final Runnable resend = this::send;
    private float sentLx, sentLy, sentRx, sentRy;

    private final TouchLayout layout;
    private TouchEditor editor; // while the player moves the controls
    boolean editing() { return editor != null; }

    public TouchControls(Context context) {
        super(context);
        int console = nativeConsole();
        TouchArt.setConsole(console);
        layout = new TouchLayout(context, console);
        line.setStyle(Paint.Style.STROKE);
        fill.setStyle(Paint.Style.FILL);
        text.setTextAlign(Paint.Align.CENTER);
        shown = !controllerConnected();
        post(menuWatch);
    }

    // A real controller (or a handheld's built-in one) is there: start hidden.
    static boolean controllerConnected() {
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null || d.isVirtual()) continue;
            int s = d.getSources();
            if ((s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                    || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) return true;
        }
        return false;
    }

    // A real controller was used: out of the way until the next touch.
    public void controllerUsed() {
        if (!shown || editor != null) return;
        shown = false;
        release();
        invalidate();
    }

    // The in-game menu opens and closes on its own (its buttons, Back): follow it.
    private final Runnable menuWatch = new Runnable() {
        @Override
        public void run() {
            nativeAttach(); // the pad is there before the first press, which would be lost otherwise
            dragCamera = nativeDragCamera();
            if (nativeTakeEdit()) edit();
            watchActions();
            boolean now = nativeMenuShown();
            if (now != menu) {
                menu = now;
                if (menu) release();
                invalidate();
            }
            postDelayed(this, layout.actionCount() > 0 ? 60 : 200);
        }
    };

    private void watchActions() {
        String names = nativeActionNames();
        if (!names.equals(actionNames)) {
            actionNames = names;
            actionLabels = "";
            release();
            layout.setActions(names.isEmpty() ? new String[0] : names.split("\n"));
        }
        if (layout.actionCount() == 0) return;
        String labels = nativeActionLabels();
        if (labels.equals(actionLabels)) return;
        actionLabels = labels;
        if (!layout.setLabels(labels.split("\n", -1))) return;
        for (int i = TouchLayout.ACTION; i < TouchLayout.COUNT; ++i) {
            if (!layout.shown(i)) locked &= ~(1L << i);
        }
        send();
        invalidate();
    }

    @Override
    protected void onDetachedFromWindow() {
        removeCallbacks(menuWatch);
        super.onDetachedFromWindow();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        layout.resize(w, h);
        release();
        // Without this a thumb that starts at the edge of the screen is Android's Back.
        if (android.os.Build.VERSION.SDK_INT >= 29) setSystemGestureExclusionRects(Collections.singletonList(new Rect(0, 0, w, h)));
    }

    // The player moves and resizes the controls (the game's menu asks for it).
    private void edit() {
        release();
        shown = true;
        editor = new TouchEditor(layout, this::endEdit);
        invalidate();
    }

    // Done, or Back: false if the controls were not being edited.
    boolean endEdit() {
        if (editor == null) return false;
        layout.save();
        editor = null;
        invalidate();
        return true;
    }

    // The face button under a point, or -1.
    private int faceAt(float x, float y) {
        float dx = x - layout.x(TouchLayout.FACE), dy = y - layout.y(TouchLayout.FACE), reach = layout.radius(TouchLayout.FACE) * 1.12f;
        if (dx * dx + dy * dy > reach * reach) return -1;
        if (Math.abs(dx) > Math.abs(dy)) return dx > 0 ? EAST : WEST;
        return dy > 0 ? SOUTH : NORTH;
    }

    private static boolean near(float x, float y, float cx, float cy, float r) {
        float dx = x - cx, dy = y - cy;
        return dx * dx + dy * dy <= r * r;
    }

    // Whether (x, y) is on a control, its rectangle grown by `grow`.
    private boolean on(int control, float x, float y, float grow) {
        RectF r = layout.rect(control);
        return Math.abs(x - r.centerX()) <= r.width() / 2 * grow && Math.abs(y - r.centerY()) <= r.height() / 2 * grow;
    }

    // The button at (x, y) that is a control of its own, or -1: one drawn later is on top of the earlier ones.
    private int controlAt(float x, float y) {
        for (int i = TouchLayout.COUNT - 1; i >= TouchLayout.UP; --i) {
            if (layout.shown(i) && near(x, y, layout.x(i), layout.y(i), layout.radius(i) * 1.12f)) return i;
        }
        // The first ones stay behind the action buttons, which reach further than their circles.
        if (layout.shown(TouchLayout.FACE) && faceAt(x, y) >= 0) return -1;
        for (int i = TouchLayout.L2; i <= TouchLayout.R3; ++i) {
            if (layout.shown(i) && on(i, x, y, 1.1f)) return i;
        }
        if (on(TouchLayout.L, x, y, 1.15f)) return TouchLayout.L;
        if (on(TouchLayout.R, x, y, 1.15f)) return TouchLayout.R;
        if (on(TouchLayout.SELECT, x, y, 1.2f)) return TouchLayout.SELECT;
        if (on(TouchLayout.START, x, y, 1.2f)) return TouchLayout.START;
        return on(TouchLayout.MENU, x, y, 1.3f) ? TouchLayout.MENU : -1;
    }

    // The gamepad buttons a control of its own presses.
    private int pressedBy(int control) {
        return control < TouchLayout.CUSTOM ? 1 << PRESSES[control] : control < TouchLayout.ACTION ? layout.customButtons(control) : 0;
    }

    // A finger comes down on a button that locks. A locked one is let go, and the finger does nothing more; the second tap of
    // a double one locks it at once.
    private void lockDown(Finger f) {
        long bit = 1L << f.button;
        int press = layout.press(f.button);
        if (press != TouchLayout.TAP_LOCKS && press != TouchLayout.DOUBLE_TAP_LOCKS) return;
        boolean second = press == TouchLayout.DOUBLE_TAP_LOCKS && lastTap[f.button] != 0 && f.since - lastTap[f.button] < DOUBLE_TAP_MS;
        lastTap[f.button] = 0;
        if ((locked & bit) != 0) locked &= ~bit;
        else if (second) locked |= bit;
        else return;
        f.kind = NONE;
    }

    // It goes up again: a tap locks it, or is the first of two.
    private void lockUp(Finger f) {
        if (f == null || f.kind != BUTTON) return;
        long now = android.os.SystemClock.uptimeMillis();
        if (now - f.since >= TAP_MS) return;
        int press = layout.press(f.button);
        if (press == TouchLayout.TAP_LOCKS) locked |= 1L << f.button;
        else if (press == TouchLayout.DOUBLE_TAP_LOCKS) lastTap[f.button] = now;
    }

    private boolean onScreen(float x, float y) { return nativeTouchScreenAt(x / Math.max(1, getWidth()), y / Math.max(1, getHeight())); }

    // The finger on the 3DS's touch screen, which has one at a time.
    private void touchScreen(Finger f, boolean down) { nativeTouchScreen(f.x / Math.max(1, getWidth()), f.y / Math.max(1, getHeight()), down); }

    private boolean touchingScreen() {
        for (int i = 0; i < fingers.size(); ++i) {
            if (fingers.valueAt(i).kind == SCREEN) return true;
        }
        return false;
    }

    // What a new finger at (x, y) takes.
    private void grab(Finger f, float x, float y) {
        f.kind = NONE;
        f.startX = f.x = x;
        f.startY = f.y = y;
        f.since = android.os.SystemClock.uptimeMillis();
        if (!shown) { // hidden: a controller is in use, and only the touch screen takes a finger
            if (onScreen(x, y) && !touchingScreen()) f.kind = SCREEN;
            return;
        }
        int face = layout.shown(TouchLayout.FACE) ? faceAt(x, y) : -1;
        int control = controlAt(x, y);
        if (control >= 0) { f.kind = BUTTON; f.button = control; }
        else if (face >= 0) { f.kind = FACE; f.button = face; }
        else if (layout.shown(TouchLayout.DPAD) && near(x, y, layout.x(TouchLayout.DPAD), layout.y(TouchLayout.DPAD), layout.radius(TouchLayout.DPAD) * 1.1f)) f.kind = DPAD;
        else if (onScreen(x, y)) f.kind = touchingScreen() ? NONE : SCREEN;
        else if (near(x, y, layout.x(TouchLayout.STICK), layout.y(TouchLayout.STICK), layout.radius(TouchLayout.STICK) * 1.7f)) f.kind = STICK;
        else if (x > getWidth() * 0.5f) f.kind = CAMERA;
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (menu) return false; // the menu takes touches as the mouse
        if (editor != null) {
            editor.touch(e);
            invalidate();
            return true;
        }
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN && !shown && !onScreen(e.getX(), e.getY())) {
            shown = true;
            invalidate();
        }
        int index = e.getActionIndex();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                Finger f = new Finger();
                grab(f, e.getX(index), e.getY(index));
                if (f.kind == NONE && action == MotionEvent.ACTION_DOWN) return false; // not on a control: the game's
                if ((f.kind == BUTTON || f.kind == FACE || f.kind == DPAD) && layout.vibrate()) performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
                if (f.kind == BUTTON) lockDown(f);
                if (f.kind == SCREEN) touchScreen(f, true);
                fingers.put(e.getPointerId(index), f);
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getPointerCount(); ++i) {
                    Finger f = fingers.get(e.getPointerId(i));
                    if (f == null) continue;
                    float nx = e.getX(i), ny = e.getY(i);
                    if (f.kind == CAMERA && dragCamera) { // the same turn on every screen: in pixels of one 1080 high
                        float scale = 1080f / Math.max(1, Math.min(getWidth(), getHeight()));
                        if (nx != f.x || ny != f.y) nativeDrag((nx - f.x) * scale, (ny - f.y) * scale);
                    }
                    f.x = nx;
                    f.y = ny;
                    if (f.kind == SCREEN) touchScreen(f, true);
                    if (f.kind == FACE) { // slide between the face buttons
                        int face = faceAt(f.x, f.y);
                        if (face >= 0) f.button = face;
                    }
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                lockUp(fingers.get(e.getPointerId(index)));
                letGo(fingers.get(e.getPointerId(index)));
                fingers.remove(e.getPointerId(index));
                break;
            case MotionEvent.ACTION_CANCEL:
                clearFingers();
                break;
            default:
                break;
        }
        send();
        invalidate();
        return true;
    }

    // A back button of the handheld (the Odin's), which SDL's own gamepad leaves out: it goes through this pad.
    public void setPaddle(int button, boolean down) {
        if (down) paddles |= 1 << button;
        else paddles &= ~(1 << button);
        send();
    }

    private void letGo(Finger f) {
        if (f != null && f.kind == SCREEN) touchScreen(f, false);
    }

    private void clearFingers() {
        for (int i = 0; i < fingers.size(); ++i) letGo(fingers.valueAt(i));
        fingers.clear();
    }

    private void release() {
        clearFingers();
        locked = 0;
        Arrays.fill(lastTap, 0);
        send();
    }

    // The gamepad state from the fingers, sent when it changes.
    private void send() {
        int buttons = paddles;
        long now = android.os.SystemClock.uptimeMillis();
        long next = 0; // when something changes by itself
        int actions = 0;
        for (int i = 0; i < TouchLayout.COUNT; ++i) {
            if ((locked & (1L << i)) == 0) continue;
            buttons |= pressedBy(i);
            if (i >= TouchLayout.ACTION) actions |= 1 << (i - TouchLayout.ACTION);
        }
        float lx = 0, ly = 0, rx = 0, ry = 0;
        for (int i = 0; i < fingers.size(); ++i) {
            Finger f = fingers.valueAt(i);
            switch (f.kind) {
                case FACE:
                    buttons |= 1 << f.button;
                    break;
                case BUTTON:
                    if (layout.press(f.button) == TouchLayout.RAPID) {
                        long phase = (now - f.since) / RAPID_MS, change = f.since + (phase + 1) * RAPID_MS;
                        if (next == 0 || change < next) next = change;
                        if (phase % 2 != 0) break;
                    }
                    buttons |= pressedBy(f.button);
                    if (f.button >= TouchLayout.ACTION) actions |= 1 << (f.button - TouchLayout.ACTION);
                    break;
                case STICK: {
                    lx = (f.x - f.startX) / layout.radius(TouchLayout.STICK);
                    ly = (f.y - f.startY) / layout.radius(TouchLayout.STICK);
                    float push = (float) Math.hypot(lx, ly);
                    if (push > 1f) { // a round stick: the same push in every direction
                        lx /= push;
                        ly /= push;
                    }
                    break;
                }
                case DPAD: {
                    float dx = f.x - layout.x(TouchLayout.DPAD), dy = f.y - layout.y(TouchLayout.DPAD);
                    float dead = layout.radius(TouchLayout.DPAD) * 0.25f;
                    // Eight ways: a direction counts when it is at least half the other one.
                    if (Math.abs(dx) > dead && Math.abs(dx) >= Math.abs(dy) * 0.5f) buttons |= 1 << (dx > 0 ? RIGHT : LEFT);
                    if (Math.abs(dy) > dead && Math.abs(dy) >= Math.abs(dx) * 0.5f) buttons |= 1 << (dy > 0 ? DOWN : UP);
                    break;
                }
                case CAMERA:
                    if (dragCamera) break;
                    rx = clamp((f.x - f.startX) / (layout.unit() * 1.5f));
                    ry = clamp((f.y - f.startY) / (layout.unit() * 1.5f));
                    break;
                default:
                    break;
            }
        }
        for (int i = 0, changed = actions ^ heldActions; changed != 0; ++i, changed >>>= 1) {
            if ((changed & 1) != 0) nativeHoldAction(i, (actions >>> i & 1) != 0);
        }
        heldActions = actions;
        int pressed = buttons & ~rawButtons;
        rawButtons = buttons;
        for (int bit = 0; bit < 32; ++bit) {
            if ((pressed & (1 << bit)) != 0) pressedUntil[bit] = now + MIN_PRESS_MS;
            if (now < pressedUntil[bit]) {
                buttons |= 1 << bit;
                if (next == 0 || pressedUntil[bit] < next) next = pressedUntil[bit];
            }
        }
        removeCallbacks(resend);
        if (next != 0) postDelayed(resend, Math.max(1, next - now));
        if (buttons == sentButtons && lx == sentLx && ly == sentLy && rx == sentRx && ry == sentRy) return;
        sentButtons = buttons;
        sentLx = lx;
        sentLy = ly;
        sentRx = rx;
        sentRy = ry;
        nativeSetState(buttons, lx, ly, rx, ry);
        invalidate(); // a held tap ends here, after the touch that drew it
    }

    private static float clamp(float v) { return Math.max(-1f, Math.min(1f, v)); }

    private boolean held(int button) { return sentButtons != -1 && (sentButtons & (1 << button)) != 0; }

    private int alpha(int a) { return Math.round(Math.min(255, a * layout.opacity())); }

    private void shape(boolean down) { fill.setColor(down ? Color.argb(alpha(170), 255, 255, 255) : Color.argb(alpha(120), 0, 0, 0)); }

    private void circle(Canvas c, float x, float y, float r, boolean down) {
        shape(down);
        c.drawCircle(x, y, r, fill);
        c.drawCircle(x, y, r, line);
    }

    private boolean locked(int control) { return (locked & (1L << control)) != 0; }

    // A locked button's outline stands out: nothing else tells that it is held with no finger on it.
    private void outline(int control) {
        line.setColor(locked(control) ? Color.argb(alpha(255), 0xF4, 0xA6, 0x3F) : Color.argb(alpha(230), 255, 255, 255));
        line.setStrokeWidth(layout.unit() * (locked(control) ? 0.11f : 0.05f));
    }

    private void pill(Canvas c, int control, String s) {
        RectF r = layout.rect(control);
        float radius = r.height() / 2;
        shape(held(PRESSES[control]));
        outline(control);
        c.drawRoundRect(r, radius, radius, fill);
        c.drawRoundRect(r, radius, radius, line);
        TouchArt.label(c, s, r.centerX(), r.centerY(), r.height() * 0.48f, text);
    }

    // A round button with the signs of what it presses.
    private void round(Canvas c, float x, float y, float r, int buttons, boolean down) {
        circle(c, x, y, r, down);
        line.setColor(Color.argb(alpha(230), 255, 255, 255));
        line.setStrokeWidth(layout.unit() * 0.05f);
        TouchArt.signs(c, buttons, x, y, r, line, text);
    }

    private void round(Canvas c, int control) {
        if (!layout.shown(control)) return;
        boolean down = locked(control);
        for (int i = 0; i < fingers.size() && !down; ++i) down = fingers.valueAt(i).kind == BUTTON && fingers.valueAt(i).button == control;
        outline(control);
        if (control >= TouchLayout.ACTION) {
            circle(c, layout.x(control), layout.y(control), layout.radius(control), down);
            TouchArt.words(c, layout.label(control), layout.x(control), layout.y(control), layout.radius(control), text);
            return;
        }
        round(c, layout.x(control), layout.y(control), layout.radius(control), pressedBy(control), down);
    }

    @Override
    protected void onDraw(Canvas c) {
        if (!shown || menu) return;
        line.setColor(Color.argb(alpha(230), 255, 255, 255));
        line.setStrokeWidth(layout.unit() * 0.05f);
        text.setColor(Color.argb(alpha(255), 255, 255, 255));
        // A dark halo, or the white lines are lost over snow.
        line.setShadowLayer(layout.unit() * 0.07f, 0, 0, Color.argb(alpha(255), 0, 0, 0));
        text.setShadowLayer(layout.unit() * 0.07f, 0, 0, Color.argb(alpha(255), 0, 0, 0));
        // D-pad
        float x, y, r;
        if (layout.shown(TouchLayout.DPAD)) {
            x = layout.x(TouchLayout.DPAD);
            y = layout.y(TouchLayout.DPAD);
            r = layout.radius(TouchLayout.DPAD);
            float a = r * TouchLayout.DPAD_REACH, b = r * TouchLayout.DPAD_PART;
            round(c, x, y - a, b, 1 << UP, held(UP));
            round(c, x, y + a, b, 1 << DOWN, held(DOWN));
            round(c, x - a, y, b, 1 << LEFT, held(LEFT));
            round(c, x + a, y, b, 1 << RIGHT, held(RIGHT));
        }
        // Stick: the ring, where the thumb landed while it is held, and the knob
        x = layout.x(TouchLayout.STICK);
        y = layout.y(TouchLayout.STICK);
        r = layout.radius(TouchLayout.STICK);
        boolean moving = false;
        for (int i = 0; i < fingers.size(); ++i) {
            Finger f = fingers.valueAt(i);
            if (f.kind != STICK) continue;
            x = f.startX;
            y = f.startY;
            moving = true;
        }
        circle(c, x, y, r, false);
        circle(c, x + sentLx * r * 0.7f, y + sentLy * r * 0.7f, r * 0.45f, moving);
        // Face buttons
        if (layout.shown(TouchLayout.FACE)) {
            x = layout.x(TouchLayout.FACE);
            y = layout.y(TouchLayout.FACE);
            r = layout.radius(TouchLayout.FACE);
            float a = r * TouchLayout.FACE_REACH, b = r * TouchLayout.FACE_PART;
            round(c, x, y - a, b, 1 << NORTH, held(NORTH));
            round(c, x + a, y, b, 1 << EAST, held(EAST));
            round(c, x, y + a, b, 1 << SOUTH, held(SOUTH));
            round(c, x - a, y, b, 1 << WEST, held(WEST));
        }
        // Shoulders, Select, Start, menu
        pill(c, TouchLayout.L, TouchArt.left());
        pill(c, TouchLayout.R, TouchArt.right());
        if (layout.shown(TouchLayout.L2)) {
            pill(c, TouchLayout.L2, TouchArt.leftTrigger());
            pill(c, TouchLayout.R2, TouchArt.rightTrigger());
        }
        if (layout.shown(TouchLayout.L3)) {
            pill(c, TouchLayout.L3, TouchArt.leftStick());
            pill(c, TouchLayout.R3, TouchArt.rightStick());
        }
        pill(c, TouchLayout.SELECT, TouchArt.select());
        pill(c, TouchLayout.START, TouchArt.start());
        outline(TouchLayout.MENU);
        x = layout.x(TouchLayout.MENU);
        y = layout.y(TouchLayout.MENU);
        r = layout.radius(TouchLayout.MENU);
        circle(c, x, y, r, held(TouchArt.GUIDE));
        for (int i = -1; i <= 1; ++i) c.drawLine(x - r * 0.38f, y + i * r * 0.28f, x + r * 0.38f, y + i * r * 0.28f, line);
        // The separate buttons and the player's own
        for (int i = TouchLayout.UP; i < TouchLayout.COUNT; ++i) round(c, i);
        if (editor != null) editor.draw(c);
    }
}
