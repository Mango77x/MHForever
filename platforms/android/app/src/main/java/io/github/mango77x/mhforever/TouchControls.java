package io.github.mango77x.mhforever;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.util.SparseArray;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;

import java.util.Collections;

// On-screen controls for playing without a controller, drawn over the game. They reach the game as one more SDL
// gamepad (platforms/android/touch_pad.cpp), so the bindings and the menu treat them like a real one.
//
// Left: the analog stick (moving), which comes to where the thumb lands, the D-pad and L. Right: the face buttons, R and
// the in-game menu; a drag anywhere else on the right half turns the camera. Select and Start at the bottom. The player
// moves and resizes them (TouchLayout, TouchEditor). They hide as soon as a real controller is used and come back at the
// next touch, and step aside while the in-game menu is open (it takes touches itself).
public class TouchControls extends View {
    // SDL_GamepadButton numbers.
    private static final int SOUTH = 0, EAST = 1, WEST = 2, NORTH = 3, BACK = 4, GUIDE = 5, START = 6;
    private static final int L = 9, R = 10, UP = 11, DOWN = 12, LEFT = 13, RIGHT = 14;
    static final int RIGHT_PADDLE = 16, LEFT_PADDLE = 17;

    // What a finger holds.
    private static final int NONE = 0, STICK = 1, DPAD = 2, BUTTON = 3, CAMERA = 4;

    private static native void nativeSetState(int buttons, float lx, float ly, float rx, float ry);
    private static native boolean nativeMenuShown();
    private static native void nativeAttach();
    // The game's camera follows the drag itself (its mouse camera), instead of the right stick.
    private static native boolean nativeDragCamera();
    private static native void nativeDrag(float dx, float dy);
    // The game's menu asked for the editor (once).
    private static native boolean nativeTakeEdit();

    private static final class Finger {
        int kind;
        int button;           // BUTTON: the button under it (face buttons follow the finger)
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
    private int rawButtons;
    private final Runnable resend = this::send;
    private float sentLx, sentLy, sentRx, sentRy;

    private final TouchLayout layout;
    private TouchEditor editor; // while the player moves the controls

    public TouchControls(Context context) {
        super(context);
        layout = new TouchLayout(context);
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
            boolean now = nativeMenuShown();
            if (now != menu) {
                menu = now;
                if (menu) release();
                invalidate();
            }
            postDelayed(this, 200);
        }
    };

    @Override
    protected void onDetachedFromWindow() {
        removeCallbacks(menuWatch);
        super.onDetachedFromWindow();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        layout.resize(w, h);
        fingers.clear();
        // Without this a thumb that starts at the edge of the screen is Android's Back.
        if (android.os.Build.VERSION.SDK_INT >= 29) setSystemGestureExclusionRects(Collections.singletonList(new Rect(0, 0, w, h)));
    }

    // The player moves and resizes the controls (the game's menu asks for it).
    private void edit() {
        release();
        shown = true;
        editor = new TouchEditor(layout, () -> {
            layout.save();
            editor = null;
            invalidate();
        });
        invalidate();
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

    // What a new finger at (x, y) takes.
    private void grab(Finger f, float x, float y) {
        f.kind = NONE;
        f.startX = f.x = x;
        f.startY = f.y = y;
        int face = faceAt(x, y);
        if (face >= 0) { f.kind = BUTTON; f.button = face; }
        else if (on(TouchLayout.L, x, y, 1.15f)) { f.kind = BUTTON; f.button = L; }
        else if (on(TouchLayout.R, x, y, 1.15f)) { f.kind = BUTTON; f.button = R; }
        else if (on(TouchLayout.SELECT, x, y, 1.2f)) { f.kind = BUTTON; f.button = BACK; }
        else if (on(TouchLayout.START, x, y, 1.2f)) { f.kind = BUTTON; f.button = START; }
        else if (on(TouchLayout.MENU, x, y, 1.3f)) { f.kind = BUTTON; f.button = GUIDE; }
        else if (near(x, y, layout.x(TouchLayout.DPAD), layout.y(TouchLayout.DPAD), layout.radius(TouchLayout.DPAD) * 1.1f)) f.kind = DPAD;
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
        if (action == MotionEvent.ACTION_DOWN && !shown) {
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
                if ((f.kind == BUTTON || f.kind == DPAD) && layout.vibrate()) performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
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
                    if (f.kind == BUTTON && f.button <= NORTH) { // slide between the face buttons
                        int face = faceAt(f.x, f.y);
                        if (face >= 0) f.button = face;
                    }
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                fingers.remove(e.getPointerId(index));
                break;
            case MotionEvent.ACTION_CANCEL:
                fingers.clear();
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

    private void release() {
        fingers.clear();
        send();
    }

    // The gamepad state from the fingers, sent when it changes.
    private void send() {
        int buttons = paddles;
        float lx = 0, ly = 0, rx = 0, ry = 0;
        for (int i = 0; i < fingers.size(); ++i) {
            Finger f = fingers.valueAt(i);
            switch (f.kind) {
                case BUTTON:
                    buttons |= 1 << f.button;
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
        long now = android.os.SystemClock.uptimeMillis();
        int pressed = buttons & ~rawButtons;
        rawButtons = buttons;
        long next = 0;
        for (int bit = 0; bit < 32; ++bit) {
            if ((pressed & (1 << bit)) != 0) pressedUntil[bit] = now + MIN_PRESS_MS;
            if (now < pressedUntil[bit]) {
                buttons |= 1 << bit;
                if (next == 0 || pressedUntil[bit] < next) next = pressedUntil[bit];
            }
        }
        removeCallbacks(resend);
        if (next != 0) postDelayed(resend, next - now);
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

    private void label(Canvas c, String s, float x, float y, float size) {
        text.setTextSize(size);
        c.drawText(s, x, y - (text.descent() + text.ascent()) / 2, text);
    }

    private void pill(Canvas c, int control, String s, int button) {
        RectF r = layout.rect(control);
        float radius = r.height() / 2;
        shape(held(button));
        c.drawRoundRect(r, radius, radius, fill);
        c.drawRoundRect(r, radius, radius, line);
        label(c, s, r.centerX(), r.centerY(), r.height() * 0.48f);
    }

    // The face buttons' signs, drawn (a font may lack them): 0 up the triangle, 1 right the circle, 2 the cross, 3 the square.
    private void sign(Canvas c, int which, float x, float y, float r) {
        switch (which) {
            case 0:
                path.reset();
                path.moveTo(x, y - r);
                path.lineTo(x + r * 0.95f, y + r * 0.7f);
                path.lineTo(x - r * 0.95f, y + r * 0.7f);
                path.close();
                c.drawPath(path, line);
                break;
            case 1: c.drawCircle(x, y, r * 0.9f, line); break;
            case 2:
                c.drawLine(x - r * 0.75f, y - r * 0.75f, x + r * 0.75f, y + r * 0.75f, line);
                c.drawLine(x - r * 0.75f, y + r * 0.75f, x + r * 0.75f, y - r * 0.75f, line);
                break;
            default: c.drawRect(x - r * 0.8f, y - r * 0.8f, x + r * 0.8f, y + r * 0.8f, line); break;
        }
    }

    private final Path path = new Path();

    // An arrow of the cross, pointing to (dx, dy).
    private void arrow(Canvas c, float x, float y, float dx, float dy, float r, int button) {
        circle(c, x, y, r, held(button));
        float s = r * 0.42f;
        path.reset();
        path.moveTo(x + dx * s, y + dy * s);
        path.lineTo(x - dx * s * 0.7f + dy * s, y - dy * s * 0.7f + dx * s);
        path.lineTo(x - dx * s * 0.7f - dy * s, y - dy * s * 0.7f - dx * s);
        path.close();
        fill.setColor(text.getColor());
        c.drawPath(path, fill);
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
        float x = layout.x(TouchLayout.DPAD), y = layout.y(TouchLayout.DPAD), r = layout.radius(TouchLayout.DPAD);
        float a = r * 0.64f, b = r * 0.36f;
        arrow(c, x, y - a, 0, -1, b, UP);
        arrow(c, x, y + a, 0, 1, b, DOWN);
        arrow(c, x - a, y, -1, 0, b, LEFT);
        arrow(c, x + a, y, 1, 0, b, RIGHT);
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
        x = layout.x(TouchLayout.FACE);
        y = layout.y(TouchLayout.FACE);
        r = layout.radius(TouchLayout.FACE);
        a = r * 0.65f;
        b = r * 0.35f;
        int[] buttons = {NORTH, EAST, SOUTH, WEST};
        for (int i = 0; i < 4; ++i) {
            float bx = x + (i == 1 ? a : i == 3 ? -a : 0), by = y + (i == 0 ? -a : i == 2 ? a : 0);
            circle(c, bx, by, b, held(buttons[i]));
            sign(c, i, bx, by, b * 0.42f);
        }
        // Shoulders, Select, Start, menu
        pill(c, TouchLayout.L, "L", L);
        pill(c, TouchLayout.R, "R", R);
        pill(c, TouchLayout.SELECT, "SELECT", BACK);
        pill(c, TouchLayout.START, "START", START);
        x = layout.x(TouchLayout.MENU);
        y = layout.y(TouchLayout.MENU);
        r = layout.radius(TouchLayout.MENU);
        circle(c, x, y, r, held(GUIDE));
        for (int i = -1; i <= 1; ++i) c.drawLine(x - r * 0.38f, y + i * r * 0.28f, x + r * 0.38f, y + i * r * 0.28f, line);
        if (editor != null) editor.draw(c);
    }
}
